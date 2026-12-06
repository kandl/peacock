// Cryo - freeze delay for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// A tempo delay that can freeze its buffer into a loop, slice the loop and re-pitch it.
//
// Signal flow (per sample, stereo):
//
//   delay read (8 s ring, Hermite, Tape wow on the read head)
//     |-- forward read --+-- Pitch: peacock::PitchShifter, 40 ms window, fed latency-early
//     |                  |   so the shifted signal stays on the beat (bypassed at 0 st)
//     |                  +-> feedback signal
//     +-- Reverse: each delay period read backwards (5 ms chunk crossfades) -> live wet
//
//   write = kneeClip(dc(tone(diffuse(character(input + Feedback x feedback signal)))))
//           with Ping Pong routing: mono input into L, L's feedback into R and R's into L
//
//   wet = live wet <-> frozen loop (20 ms crossfade, see cryo_freeze.h)
//   out = (dry + (wet - dry) x Mix) x Output
//
// The input is written unshifted and the shifter sits on the feedback signal only, so with
// Pitch +12 the first repeat is at the played pitch and each further repeat one octave above
// the one before. Character, Diffuse and Tone act on everything written, so the first repeat
// already sounds like tape. Diffusion is two allpasses per channel whose fixed delay is
// subtracted from the read time, so echoes stay on the grid at every Diffuse setting.
//
// Freeze captures the last delay period (what the delay was about to play), stops writing,
// and loops it at Speed, sliced to Slice. Pitch, Character and the rest of the loop processing
// do not touch the frozen loop; Speed re-pitches it. The state machines (freeze, loop player,
// reverse chunks, pitch bypass, character fade) are documented in cryo_freeze.h and cryo_dsp.h.
//
// Parameters (order and ids are permanent):
//    0 out     Output      -24..12 dB         master level (the host nudges it on load: harmless)
//    1 mix     Mix         0..100 %           dry/wet
//    2 sync    Sync        Off/On             Division (On) or Time (Off)
//    3 time    Time        10..2000 ms        free delay time
//    4 div     Division    1/64..2/1          synced delay time
//    5 fb      Feedback    0..100 %           100 % sustains; the loop's soft knee bounds it
//    6 freeze  Freeze      Off/On             capture and loop the last delay period
//    7 slice   Slice       1/1..1/16          play only the first fraction of the frozen loop
//    8 speed   Speed       Rev 2x..2x         frozen loop playback rate and direction
//    9 pitch   Pitch       -12..12 st         pitch shift per repeat (feedback path)
//   10 rev     Reverse     Off/On             reverse delay
//   11 tone    Tone        -100..100 %        darker (-) or thinner (+) with every repeat
//   12 char    Character   Clean/Tape/Lo-Fi   colour of every pass
//   13 pp      Ping Pong   Off/On             alternate repeats left and right
//   14 diff    Diffuse     0..100 %           smear repeats into a wash
//   15 vpos    Viz Pos     0..1               loop playhead while frozen, delay phase otherwise
//   16 vlvl    Viz Level   0..1               wet peak
//   17 dice    Dice        Off/On             press: roll a new patch (springs back)
//   18 dmode   Dice Mode   All/Sound/Motion/Nudge   what a press rolls
//
// Dice (shared/peacock/dice.h): Sound is the echo (Sync, Time, Division, Feedback, Tone,
// Character, Diffuse), Motion is how the repeats move (Pitch, Reverse, Ping Pong, and the
// frozen loop's Slice and Speed). Output, Mix and Freeze are never rolled. Programs stop
// before the Dice controls, so browsing keeps the Dice Mode.

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/smoother.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/units.h"

#include "cryo_dsp.h"
#include "cryo_freeze.h"

#include <atomic>
#include <cmath>

using namespace mpc::dsp;
using cryo::Character;

namespace {

enum ParamIndex
{
    kOut = 0, kMix, kSync, kTime, kDiv, kFb, kFreeze, kSlice, kSpeed, kPitch, kRev, kTone, kChar,
    kPp, kDiff, kVizPos, kVizLvl, kDice, kDiceMode, kNumParams
};
static_assert(kVizLvl == 16 && kDice == 17 && kNumParams == 19, "DESIGN.md order");

const int kSliceDivs[] = {1, 2, 4, 8, 16};
const float kSpeedRates[] = {-2.0f, -1.0f, -0.5f, 0.5f, 1.0f, 2.0f};
enum { kSpeedRev2x = 0, kSpeedRev1x, kSpeedRevHalf, kSpeedHalf, kSpeed1x, kSpeed2x };
enum { kSlice1 = 0, kSlice2, kSlice4, kSlice8, kSlice16 };
// Division indices into mpc::dsp::divisionNames().
enum { kDiv16 = 4, kDiv8T, kDiv16D, kDiv8, kDiv4T, kDiv8D, kDiv4, kDiv2T, kDiv4D, kDiv2, kDiv2D, kDiv1 };
enum { kClean = 0, kTape, kLoFi };   // Character
static_assert(kDiv16 == mpc::dsp::kDivisionSixteenth && kDiv8 == mpc::dsp::kDivisionEighth &&
              kDiv4 == mpc::dsp::kDivisionQuarter && kDiv2 == mpc::dsp::kDivisionHalf && kDiv1 == mpc::dsp::kDivisionBar,
              "Division indices");

constexpr float kDicePitchedFeedback = 55.0f;   // a roll's Feedback (%) when the repeats are pitched
constexpr float kDiceNudgeStep = 0.2f;          // a Nudge fix moves a knob by at most this much of its travel

constexpr double kMaxDelaySeconds = 8.0;
constexpr float kPitchWindowMs = 40.0f;

// Diffuser delays (ms). Each channel's pair sums to the same total, which the read head
// subtracts so the echoes land on time.
constexpr float kApMs[2] = {2.97f, 3.38f};
constexpr float kApTotalMs = 7.76f;

// Tape wow: two slow sines on the read head, about 0.25 % peak pitch deviation.
constexpr float kWowHz[2] = {0.63f, 0.29f};
constexpr float kWowMs[2] = {0.50f, 0.32f};

inline float parabolicSine(float phase01)   // phase in [0, 1)
{
    const float x = 1.0f - 2.0f * phase01;
    return 4.0f * x * (1.0f - std::fabs(x));
}

} // namespace

class Cryo : public mpc::Plugin
{
public:
    Cryo() : mpc::Plugin(makeInfo())
    {
        using mpc::floatParam;
        using mpc::logParam;
        using mpc::intParam;
        using mpc::boolParam;
        using mpc::choiceParam;
        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(floatParam("mix", "Mix", 0.0f, 100.0f, 40.0f, "%", 0));
        addParam(boolParam("sync", "Sync", true));
        addParam(logParam("time", "Time", 10.0f, 2000.0f, 375.0f, "ms", 0));
        addParam(choiceParam("div", "Division", divisionNames(), kDiv8D));
        addParam(floatParam("fb", "Feedback", 0.0f, 100.0f, 45.0f, "%", 0));
        addParam(boolParam("freeze", "Freeze", false));
        addParam(choiceParam("slice", "Slice", {"1/1", "1/2", "1/4", "1/8", "1/16"}, 0));
        addParam(choiceParam("speed", "Speed", {"Rev 2x", "Rev 1x", "Rev 1/2", "1/2x", "1x", "2x"}, kSpeed1x));
        addParam(intParam("pitch", "Pitch", -12, 12, 0, "st"));
        addParam(boolParam("rev", "Reverse", false));
        addParam(floatParam("tone", "Tone", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("char", "Character", {"Clean", "Tape", "Lo-Fi"}, kClean));
        addParam(boolParam("pp", "Ping Pong", false));
        addParam(floatParam("diff", "Diffuse", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(peacock::vizParam("vpos", "Viz Pos"));
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Cryo: parameter count mismatch");
        addPrograms();
        setupDice();

    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = sampleRate;
        int capacity = 1 << 16;
        while ((double)capacity < sampleRate * (kMaxDelaySeconds + 0.5)) capacity <<= 1;
        ring_.prepare(capacity);
        maxDelay_ = kMaxDelaySeconds * sampleRate;

        apTotal_ = (int)std::lround(kApTotalMs * 0.001 * sampleRate);
        for (int c = 0; c < 2; ++c)
        {
            const int first = (int)std::lround(kApMs[c] * 0.001 * sampleRate);
            ap_[c][0].prepare(first);
            ap_[c][1].prepare(apTotal_ - first);
        }
        minDelay_ = std::fmax(0.010 * sampleRate, (double)apTotal_ + 4.0);

        time_.prepare(sampleRate);
        time_.snap(targetDelay(120.0));
        pitch_.prepare(sampleRate, kPitchWindowMs);
        character_.prepare(sampleRate);
        character_.snap((Character)getInt(kChar));
        reverse_.prepare(sampleRate, ring_.capacity());
        freeze_.prepare(sampleRate);

        mix_.setTime(20.0f, sampleRate);      mix_.snap(get(kMix) * 0.01f);
        gain_.setTime(20.0f, sampleRate);     gain_.snap(dbToGain(get(kOut)));
        fb_.setTime(30.0f, sampleRate);       fb_.snap(get(kFb) * 0.01f);
        pp_.setTime(30.0f, sampleRate);       pp_.snap(getBool(kPp) ? 1.0f : 0.0f);
        diff_.setTime(50.0f, sampleRate);     diff_.snap(get(kDiff) * 0.01f);
        wowDepth_.setTime(150.0f, sampleRate); wowDepth_.snap(getInt(kChar) == (int)Character::Tape ? 1.0f : 0.0f);
        tone_ = get(kTone) * 0.01f;
        setToneCoeffs();

        for (int k = 0; k < 2; ++k)
        {
            wowInc_[k] = kWowHz[k] / (float)sampleRate;
            wowAmp_[k] = kWowMs[k] * 0.001f * (float)sampleRate;
        }
        // 2 Hz: a 30 Hz kick loses 0.02 dB per pass, so Feedback 100 % keeps its low end for a
        // minute (at 20 Hz it lost 0.5 dB per pass at 55 Hz and drained within seconds). The
        // blocker's job is only to keep DC (Tape's even harmonics) from integrating in the loop.
        dcR_ = 1.0f - 2.0f * 3.14159265f * 2.0f / (float)sampleRate;
        duckLen_ = (int)(0.01 * sampleRate);
        inRampLen_ = (int)(0.01 * sampleRate);

        vizPos_.prepare(sampleRate, 0.0f);
        vizLevel_.prepare(sampleRate, 300.0f);
        clearDspState();
    }

    // Called on resume and after a program change or state load. The clear itself runs in
    // process() behind a 10 ms fade of the wet signal, so a program change never clicks.
    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
        clearRequested_.store(true, std::memory_order_release);
        vizPos_.reset();
        vizLevel_.reset();
    }

    // The MPC shows value text without the unit label, so the unit goes into the text.
    bool formatValue(int index, float plainValue, std::string& out) override
    {
        return peacock::valueWithUnit(param(index), plainValue, out);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        takeDice();
        frames_ += (uint32_t)ctx.numFrames;
        const int n = ctx.numFrames;
        const float* inL = ctx.inputs[0];
        const float* inR = ctx.numInputs > 1 ? ctx.inputs[1] : ctx.inputs[0];
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];

        if (clearRequested_.exchange(false, std::memory_order_acq_rel) && duckLeft_ == 0) duckLeft_ = duckLen_;

        // ----- per block: parameters ----------------------------------------------------------
        const double period = targetDelay(ctx.transport.bpm);
        mix_.setTarget(get(kMix) * 0.01f);
        gain_.setTarget(dbToGain(get(kOut)));
        fb_.setTarget(get(kFb) * 0.01f);
        pp_.setTarget(getBool(kPp) ? 1.0f : 0.0f);
        diff_.setTarget(get(kDiff) * 0.01f);
        const Character character = (Character)getInt(kChar);
        wowDepth_.setTarget(character == Character::Tape ? 1.0f : 0.0f);
        character_.select(character);
        pitch_.setSemitones(getInt(kPitch));

        const int periodLen = (int)std::lround(period);
        const int sliceLen = periodLen / kSliceDivs[clampIndex(getInt(kSlice), 5)];
        const float rate = kSpeedRates[clampIndex(getInt(kSpeed), 6)];

        cryo::FreezeMachine::Capture cap{periodLen, sliceLen, rate, -(time_.current() - (double)apTotal_)};
        if (freeze_.request(getBool(kFreeze), ring_, cap) == cryo::FreezeMachine::Transition::Resumed)
        {
            reverse_.shift(-freeze_.rewind);
            restartWritePath();
        }
        if (freeze_.loopRuns()) freeze_.loop.setTargets(periodLen, sliceLen, rate);
        if (freeze_.liveRuns()) time_.setTarget(period);
        else time_.snap(period);   // paused: the next resume starts on time
        reverse_.setWanted(getBool(kRev), ring_.write, periodLen);

        // Tone: a per-block smoothed tilt that sets a one-pole low pass (darker, 20 kHz down to
        // 1.2 kHz) or high pass (thinner, 0 up to 1 kHz along 1000 * tone^2) applied on every
        // pass. At 0 both are exactly transparent, so Feedback 100 % holds the low end. While
        // Tone moves, the two coefficients ramp across the block from the last block's: stepped
        // once per block, a quick turn clicked at the block boundaries and wrote it into the echo.
        const float toneTarget = get(kTone) * 0.01f;
        tone_ += (toneTarget - tone_) * (1.0f - std::exp(-(float)n / (0.03f * (float)sr_)));
        const float toneLpFrom = toneLpA_, toneHpFrom = toneHpA_;
        setToneCoeffs();
        const bool toneGliding = toneLpFrom != toneLpA_ || toneHpFrom != toneHpA_;
        const float invN = 1.0f / (float)n;

        const float shiftLead = pitch_.latency;
        float peak = 0.0f;

        // ----- per sample ---------------------------------------------------------------------
        for (int i = 0; i < n; ++i)
        {
            const float dryL = inL[i], dryR = inR[i];   // read before writing (in place)
            const float mix = mix_.process();
            const float gain = gain_.process();
            const float fb = fb_.process();
            const float pp = pp_.process();
            const float apG = 0.7f * diff_.process();
            const float wowDepth = wowDepth_.process();

            float live[2] = {0.0f, 0.0f};
            if (freeze_.liveRuns())
            {
                float oldW, newW;
                const double d = time_.next(oldW, newW) - (double)apTotal_;
                const bool jumping = oldW > 0.0f;
                const double dOld = time_.from - (double)apTotal_;
                double dc[2], dcOld[2];
                for (int c = 0; c < 2; ++c)
                {
                    float w = 0.0f;
                    if (wowDepth > 0.0f)
                    {
                        for (int k = 0; k < 2; ++k)
                        {
                            float& ph = wowPhase_[c][k];
                            ph += wowInc_[k];
                            if (ph >= 1.0f) ph -= 1.0f;
                            w += wowAmp_[k] * parabolicSine(ph);
                        }
                    }
                    dc[c] = clampRead(d + (double)(w * wowDepth));
                    live[c] = ring_.readDelay(c, dc[c]);
                    if (jumping)
                    {
                        dcOld[c] = clampRead(dOld + (double)(w * wowDepth));
                        live[c] = newW * live[c] + oldW * ring_.readDelay(c, dcOld[c]);
                    }
                }

                float fbSig[2] = {live[0], live[1]};
                if (pitch_.running())
                {
                    float lead[2];
                    for (int c = 0; c < 2; ++c)
                    {
                        lead[c] = ring_.readDelay(c, clampRead(dc[c] - shiftLead));
                        if (jumping)
                            lead[c] = newW * lead[c] + oldW * ring_.readDelay(c, clampRead(dcOld[c] - shiftLead));
                    }
                    pitch_.process(lead, fbSig);
                }
                reverse_.process(ring_, live);

                const float mono = 0.5f * (dryL + dryR);
                float x[2];
                x[0] = dryL + (mono - dryL) * pp + fb * (fbSig[0] + (fbSig[1] - fbSig[0]) * pp);
                x[1] = dryR - dryR * pp + fb * (fbSig[1] + (fbSig[0] - fbSig[1]) * pp);
                if (inRampLeft_ > 0)
                {
                    const float r = cryo::smooth((float)(inRampLen_ - inRampLeft_ + 1) / (float)inRampLen_);
                    x[0] *= r;
                    x[1] *= r;
                    --inRampLeft_;
                }

                character_.process(x);
                float toneLpA = toneLpA_, toneHpA = toneHpA_;
                if (toneGliding)
                {
                    const float f = (float)(i + 1) * invN;
                    toneLpA = toneLpFrom + (toneLpA_ - toneLpFrom) * f;
                    toneHpA = toneHpFrom + (toneHpA_ - toneHpFrom) * f;
                }
                for (int c = 0; c < 2; ++c)
                {
                    float y = ap_[c][1].process(ap_[c][0].process(x[c], apG), apG);
                    toneLp_[c] += toneLpA * (y - toneLp_[c]);
                    y = toneLp_[c];
                    toneHp_[c] += toneHpA * (y - toneHp_[c]);
                    y -= toneHp_[c];
                    const float blocked = y - dcX_[c] + dcR_ * dcY_[c];
                    dcX_[c] = y;
                    dcY_[c] = blocked;
                    y = cryo::kneeClip(blocked);
                    if (freeze_.blendLeft > 0)
                        y = freeze_.blendWrite(ring_.at(c, ring_.write), y);
                    ring_.put(c, ring_.write, y);
                }
                if (freeze_.blendLeft > 0) --freeze_.blendLeft;
                ++ring_.write;
            }

            float wetL = live[0], wetR = live[1];
            if (freeze_.loopRuns())
            {
                float loop[2];
                freeze_.loop.process(ring_, (double)(ring_.write - 3 - freeze_.loop.end), loop);
                const float g = cryo::smooth(freeze_.g);
                wetL += (loop[0] - wetL) * g;
                wetR += (loop[1] - wetR) * g;
            }
            freeze_.advance(ring_);

            if (duckLeft_ > 0)
            {
                const float duck = cryo::smooth((float)(duckLeft_ - 1) / (float)duckLen_);
                wetL *= duck;
                wetR *= duck;
                if (--duckLeft_ == 0) clearDspState();
            }

            const float a = std::fabs(wetL) > std::fabs(wetR) ? std::fabs(wetL) : std::fabs(wetR);
            if (a > peak) peak = a;
            outL[i] = (dryL + (wetL - dryL) * mix) * gain;
            outR[i] = (dryR + (wetR - dryR) * mix) * gain;
        }

        // ----- per block: visualiser -----------------------------------------------------------
        float pos;
        if (freeze_.loopRuns())
        {
            pos = freeze_.loop.position01();
        }
        else if (getBool(kSync) && ctx.transport.playing && ctx.transport.ppqValid)
        {
            pos = ppqPhase(ctx.transport.ppqPos, divisionBeats(getInt(kDiv)));
        }
        else
        {
            phase_ += (double)n / period;
            phase_ -= std::floor(phase_);
            pos = (float)phase_;
        }
        vizPos_.update(*this, kVizPos, pos, n);
        vizLevel_.update(*this, kVizLvl, peacock::levelToUnit(peak), n);
        dice_.publish(n, (float)sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Cryo";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'B', 'E', 'E');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.tailSamples = 0;   // unknown: depends on Feedback and Freeze
        return info;
    }

    static int clampIndex(int i, int n) { return i < 0 ? 0 : (i >= n ? n - 1 : i); }
    static double clampRead(double d) { return d < 3.0 ? 3.0 : d; }

    // The delay period in samples for the current parameters and tempo.
    double targetDelay(double bpm) const
    {
        const double secs = getBool(kSync) ? (double)beatsToSeconds(divisionBeats(getInt(kDiv)), bpm)
                                           : (double)get(kTime) * 0.001;
        const double d = secs * sr_;
        return d < minDelay_ ? minDelay_ : (d > maxDelay_ ? maxDelay_ : d);
    }

    float onePole(float hz) const
    {
        const float a = 1.0f - std::exp(-2.0f * 3.14159265f * hz / (float)sr_);
        return a > 1.0f ? 1.0f : a;
    }

    // The tilt's coefficients at the smoothed tone_ (1 and 0 are transparent).
    void setToneCoeffs()
    {
        const float lpHz = tone_ < 0.0f ? 20000.0f * std::pow(1200.0f / 20000.0f, -tone_) : 0.0f;
        const float hpHz = tone_ > 0.0f ? 1000.0f * tone_ * tone_ : 0.0f;
        toneLpA_ = lpHz > 0.0f ? onePole(lpHz) : 1.0f;
        toneHpA_ = hpHz > 0.0f ? onePole(hpHz) : 0.0f;
    }

    // Empties the delay (free: the ring just forgets) and every filter memory. Audio thread.
    void clearDspState()
    {
        ring_.clear();
        freeze_.reset();
        reverse_.reset();
        restartWritePath();
    }

    // The write path (shifter, character, diffusers, tone, DC blocker) restarts from silence
    // with its input faded in over 10 ms. Used after a clear and when writing resumes after a
    // freeze: its memories would otherwise replay audio from before, and the jump between
    // that and the new input would be written into the delay as a click.
    void restartWritePath()
    {
        pitch_.reset();
        pitch_.setSemitones(getInt(kPitch));
        character_.reset();
        for (int c = 0; c < 2; ++c)
        {
            ap_[c][0].reset();
            ap_[c][1].reset();
            toneLp_[c] = toneHp_[c] = dcX_[c] = dcY_[c] = 0.0f;
        }
        inRampLeft_ = inRampLen_;
    }

    // Programs: keyed overrides of the defaults, so a row lists only what differs from Init and
    // cannot be the wrong length. A program covers every parameter before the Dice controls:
    // browsing keeps the Dice Mode. Init is the defaults; the old programs keep their values.
    // None loads frozen: the FREEZE programs set up Slice, Speed and the loop length for a
    // press of Freeze.
    void addPrograms()
    {
        auto program = [this](const char* name, std::initializer_list<std::pair<int, float>> overrides) {
            std::vector<float> values((size_t)numParams());
            for (int i = 0; i < numParams(); ++i) values[(size_t)i] = param(i).def;
            for (const auto& o : overrides) values[(size_t)o.first] = o.second;
            values.resize(kDice);
            addProgram(name, std::move(values));
        };
        program("Init", {});

        program("ECHO Dotted Echo", {{kChar, kTape}, {kPp, 1}});
        program("ECHO Quarter Note", {{kDiv, kDiv4}, {kFb, 35}, {kTone, -10}});
        program("ECHO Eighth Clean", {{kMix, 35}, {kDiv, kDiv8}, {kFb, 30}, {kTone, 10}});
        program("ECHO Tape Quarter", {{kDiv, kDiv4}, {kFb, 50}, {kTone, -20}, {kChar, kTape}});
        program("ECHO Triplet Echo", {{kDiv, kDiv8T}, {kFb, 40}, {kChar, kTape}, {kDiff, 10}});
        program("ECHO Long Echo", {{kMix, 35}, {kDiv, kDiv2}, {kFb, 40}, {kTone, -25}, {kChar, kTape}});
        program("ECHO Sixteenth Ripple", {{kMix, 30}, {kDiv, kDiv16}, {kFb, 55}, {kTone, -30}, {kDiff, 20}});
        program("ECHO Free Time", {{kSync, 0}, {kTime, 300}, {kFb, 40}, {kChar, kTape}});
        program("ECHO Soft Repeats", {{kDiv, kDiv4D}, {kTone, -45}, {kChar, kTape}, {kDiff, 25}});
        program("ECHO Single Tap", {{kMix, 35}, {kDiv, kDiv4}, {kFb, 0}});

        program("SLAP Slapback", {{kMix, 35}, {kSync, 0}, {kTime, 110}, {kFb, 10}, {kChar, kTape}});
        program("SLAP Doubler", {{kMix, 30}, {kSync, 0}, {kTime, 35}, {kFb, 0}, {kPp, 1}, {kDiff, 30}});
        program("SLAP Rockabilly", {{kSync, 0}, {kTime, 140}, {kFb, 20}, {kTone, -15}, {kChar, kTape}});
        program("SLAP Room Tap", {{kMix, 30}, {kSync, 0}, {kTime, 60}, {kFb, 25}, {kTone, -20}, {kDiff, 60}});
        program("SLAP Wide Double", {{kMix, 35}, {kSync, 0}, {kTime, 25}, {kFb, 0}, {kTone, 15}, {kPp, 1}});
        program("SLAP Tape Slap", {{kSync, 0}, {kTime, 90}, {kFb, 30}, {kTone, -30}, {kChar, kTape}});
        program("SLAP Lo-Fi Slap", {{kMix, 35}, {kSync, 0}, {kTime, 120}, {kFb, 15}, {kChar, kLoFi}});
        program("SLAP Metallic", {{kMix, 30}, {kSync, 0}, {kTime, 15}, {kFb, 60}, {kTone, 20}});

        program("PING Ping Pong Ice", {{kTime, 250}, {kDiv, kDiv8}, {kFb, 55}, {kTone, 30}, {kPp, 1}, {kDiff, 20}});
        program("PING Wide Eighths", {{kDiv, kDiv8}, {kPp, 1}});
        program("PING Dotted Bounce", {{kFb, 50}, {kTone, -15}, {kPp, 1}});
        program("PING Tape Ping", {{kDiv, kDiv4}, {kTone, -20}, {kChar, kTape}, {kPp, 1}});
        program("PING Triplet Ping", {{kDiv, kDiv8T}, {kFb, 50}, {kTone, 10}, {kPp, 1}});
        program("PING Sixteenth Spray", {{kMix, 30}, {kDiv, kDiv16}, {kFb, 40}, {kTone, 25}, {kPp, 1}});
        program("PING Long Ping", {{kDiv, kDiv4D}, {kFb, 55}, {kTone, -25}, {kPp, 1}, {kDiff, 30}});
        program("PING Lo-Fi Ping", {{kDiv, kDiv8}, {kFb, 50}, {kChar, kLoFi}, {kPp, 1}});
        program("PING Diffuse Ping", {{kDiv, kDiv4}, {kFb, 50}, {kTone, -10}, {kPp, 1}, {kDiff, 60}});

        program("PITCH Rising Repeats", {{kTime, 500}, {kDiv, kDiv4}, {kFb, 50}, {kPitch, 12}, {kTone, -15}, {kPp, 1},
                                         {kDiff, 15}});
        program("PITCH Falling Snow", {{kTime, 750}, {kDiv, kDiv4D}, {kFb, 60}, {kPitch, -12}, {kTone, 15}, {kChar, kTape},
                                       {kPp, 1}, {kDiff, 70}});
        program("PITCH Fifth Climb", {{kDiv, kDiv4}, {kPitch, 7}, {kTone, -10}, {kPp, 1}});
        program("PITCH Fourth Fall", {{kPitch, -5}, {kChar, kTape}});
        program("PITCH Octave Down", {{kDiv, kDiv4}, {kFb, 40}, {kPitch, -12}, {kPp, 1}});
        program("PITCH Octave Ladder", {{kFb, 45}, {kPitch, 12}, {kTone, -25}, {kChar, kTape}});
        program("PITCH Sinking Steps", {{kDiv, kDiv8}, {kFb, 55}, {kPitch, -1}, {kTone, -15}, {kChar, kTape}});
        program("PITCH Whole Tone Rise", {{kDiv, kDiv8T}, {kFb, 55}, {kPitch, 2}, {kPp, 1}});
        program("PITCH Major Third", {{kDiv, kDiv4}, {kFb, 50}, {kPitch, 4}, {kChar, kTape}, {kDiff, 20}});
        program("PITCH Minor Fall", {{kFb, 50}, {kPitch, -3}, {kTone, -20}, {kPp, 1}});

        program("REVERSE Reverse Glide", {{kMix, 45}, {kTime, 1000}, {kDiv, kDiv2}, {kSpeed, kSpeedRev1x}, {kRev, 1},
                                          {kTone, -10}, {kChar, kTape}, {kDiff, 35}});
        program("REVERSE Backwards 1/4", {{kMix, 45}, {kDiv, kDiv4}, {kFb, 30}, {kRev, 1}});
        program("REVERSE Bar Reverse", {{kMix, 45}, {kDiv, kDiv1}, {kFb, 25}, {kRev, 1}, {kTone, -15}, {kDiff, 20}});
        program("REVERSE Swell Pad", {{kMix, 45}, {kDiv, kDiv2}, {kFb, 55}, {kRev, 1}, {kTone, -30}, {kDiff, 70}});
        program("REVERSE Reverse Ping", {{kDiv, kDiv4}, {kFb, 40}, {kRev, 1}, {kPp, 1}});
        program("REVERSE Rising Reverse", {{kDiv, kDiv2}, {kFb, 40}, {kPitch, 12}, {kRev, 1}, {kDiff, 30}});
        program("REVERSE Tape Rewind", {{kDiv, kDiv4D}, {kRev, 1}, {kTone, -25}, {kChar, kTape}});
        program("REVERSE Lo-Fi Reverse", {{kDiv, kDiv4}, {kFb, 35}, {kRev, 1}, {kChar, kLoFi}});
        program("REVERSE Eighth Flip", {{kDiv, kDiv8}, {kFb, 35}, {kRev, 1}, {kTone, 10}});

        program("LOFI Telephone Echo", {{kFb, 40}, {kTone, 10}, {kChar, kLoFi}});
        program("LOFI Radio Ghost", {{kDiv, kDiv4}, {kFb, 55}, {kTone, -20}, {kChar, kLoFi}, {kDiff, 30}});
        program("LOFI Bit Rain", {{kMix, 30}, {kDiv, kDiv16}, {kFb, 60}, {kTone, 20}, {kChar, kLoFi}});
        program("LOFI Walkie Talkie", {{kSync, 0}, {kTime, 200}, {kFb, 30}, {kTone, 40}, {kChar, kLoFi}});
        program("LOFI Dusty Dub", {{kDiv, kDiv4D}, {kFb, 65}, {kTone, -40}, {kChar, kLoFi}});
        program("LOFI Cassette Octave", {{kDiv, kDiv4}, {kPitch, -12}, {kChar, kLoFi}});
        program("LOFI Broken Speaker", {{kDiv, kDiv8T}, {kFb, 50}, {kTone, 30}, {kChar, kLoFi}, {kPp, 1}});
        program("LOFI Toy Reverse", {{kDiv, kDiv4}, {kFb, 40}, {kPitch, 12}, {kRev, 1}, {kChar, kLoFi}});

        program("DUB Dub Echo", {{kMix, 35}, {kDiv, kDiv4D}, {kFb, 65}, {kTone, -40}, {kChar, kTape}});
        program("DUB Steppers", {{kMix, 35}, {kFb, 70}, {kTone, -50}, {kChar, kTape}, {kPp, 1}});
        program("DUB Spring Tape", {{kDiv, kDiv4}, {kFb, 60}, {kTone, -35}, {kChar, kTape}, {kDiff, 40}});
        program("DUB Skank Delay", {{kMix, 30}, {kDiv, kDiv8}, {kFb, 55}, {kTone, -25}, {kChar, kTape}, {kPp, 1}});
        program("DUB Deep Feedback", {{kMix, 35}, {kDiv, kDiv2}, {kFb, 75}, {kTone, -55}, {kChar, kTape}});
        program("DUB Dark Triplets", {{kDiv, kDiv4T}, {kFb, 65}, {kTone, -60}, {kChar, kTape}});
        program("DUB Lo-Fi Dub", {{kFb, 70}, {kTone, -20}, {kChar, kLoFi}, {kPp, 1}, {kDiff, 20}});
        program("DUB Half Triplet", {{kMix, 30}, {kDiv, kDiv2T}, {kFb, 60}, {kTone, -45}, {kChar, kTape}});
        program("DUB Falling Dub", {{kDiv, kDiv4D}, {kFb, 55}, {kPitch, -12}, {kTone, -35}, {kChar, kTape}});

        program("WASH Ambient Smear", {{kMix, 45}, {kTime, 1500}, {kDiv, kDiv2D}, {kFb, 75}, {kSpeed, kSpeedHalf},
                                       {kTone, -30}, {kChar, kTape}, {kPp, 1}, {kDiff, 85}});
        program("WASH Cloud Delay", {{kDiv, kDiv4}, {kFb, 65}, {kTone, -20}, {kPp, 1}, {kDiff, 80}});
        program("WASH Glass Wash", {{kFb, 60}, {kTone, 25}, {kDiff, 90}});
        program("WASH Dark Haze", {{kDiv, kDiv2}, {kFb, 70}, {kTone, -60}, {kChar, kTape}, {kDiff, 85}});
        program("WASH Soft Bloom", {{kMix, 35}, {kDiv, kDiv4D}, {kFb, 55}, {kTone, -30}, {kDiff, 60}});
        program("WASH Endless Hall", {{kDiv, kDiv1}, {kFb, 80}, {kTone, -40}, {kDiff, 100}});
        program("WASH Shimmer Wash", {{kDiv, kDiv2}, {kFb, 55}, {kPitch, 12}, {kTone, -25}, {kPp, 1}, {kDiff, 90}});
        program("WASH Under Water", {{kDiv, kDiv4T}, {kFb, 60}, {kTone, -75}, {kChar, kTape}, {kDiff, 75}});
        program("WASH Lo-Fi Fog", {{kDiv, kDiv4}, {kFb, 65}, {kTone, -10}, {kChar, kLoFi}, {kDiff, 85}});

        program("FREEZE Stutter Freeze", {{kMix, 55}, {kTime, 1000}, {kDiv, kDiv2}, {kFb, 20}, {kSlice, kSlice8}});
        program("FREEZE Bar Loop", {{kMix, 60}, {kDiv, kDiv1}, {kFb, 30}});
        program("FREEZE Half Speed", {{kMix, 60}, {kDiv, kDiv2}, {kFb, 30}, {kSpeed, kSpeedHalf}, {kChar, kTape}});
        program("FREEZE Reverse Loop", {{kMix, 60}, {kDiv, kDiv1}, {kFb, 25}, {kSpeed, kSpeedRev1x}});
        program("FREEZE Roll 1/16", {{kMix, 70}, {kDiv, kDiv4}, {kFb, 20}, {kSlice, kSlice4}});
        program("FREEZE Octave Up Loop", {{kMix, 55}, {kDiv, kDiv2}, {kFb, 25}, {kSpeed, kSpeed2x}});
        program("FREEZE Slow Rewind", {{kMix, 60}, {kDiv, kDiv2}, {kFb, 35}, {kSpeed, kSpeedRevHalf}, {kChar, kTape}});
        program("FREEZE Buzz Roll", {{kMix, 65}, {kDiv, kDiv4}, {kFb, 25}, {kSlice, kSlice16}, {kChar, kLoFi}});
        program("FREEZE Frozen Pad", {{kMix, 55}, {kDiv, kDiv1}, {kFb, 60}, {kTone, -20}, {kChar, kTape}, {kDiff, 70}});
        program("FREEZE Reverse Stutter", {{kMix, 65}, {kDiv, kDiv4}, {kFb, 20}, {kSlice, kSlice2}, {kSpeed, kSpeedRev1x}});
    }

    // What the Dice may roll and over what range (shared/peacock/dice.h). Sound is the echo,
    // Motion how the repeats move: in pitch, direction and space, and how a frozen loop plays.
    // Never Output, Mix, Freeze, the Viz values or the dice's own controls. Delay times stay
    // between a 1/16 and a 1/2 note (90..900 ms free), Feedback under 70 %: repeats fade.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.pick(kSync, kDiceSound, {1, 1, 1, 1, 0});
        d.log(kTime, kDiceSound, 90, 900);
        d.pick(kDiv, kDiceSound, {kDiv16, kDiv8T, kDiv8, kDiv8, kDiv4T, kDiv8D, kDiv8D, kDiv4, kDiv4, kDiv4D, kDiv2});
        d.lin(kFb, kDiceSound, 15, 70);
        d.lin(kTone, kDiceSound, -50, 30).rest(0, 0.35f);
        d.pick(kChar, kDiceSound, {kClean, kTape, kTape, kLoFi});
        d.lin(kDiff, kDiceSound, 0, 60).rest(0, 0.5f);

        d.pick(kPitch, kDiceMotion, {0, 0, 0, 0, 0, 0, 0, 12, -12, 7, -5, 5, -7});
        d.pick(kRev, kDiceMotion, {0, 0, 0, 1});
        d.pick(kPp, kDiceMotion, {0, 1, 1});
        d.pick(kSlice, kDiceMotion, {kSlice1, kSlice1, kSlice1, kSlice1, kSlice2, kSlice4, kSlice8, kSlice16});
        d.pick(kSpeed, kDiceMotion, {kSpeed1x, kSpeed1x, kSpeed1x, kSpeed1x, kSpeedHalf, kSpeedHalf, kSpeed2x,
                                     kSpeedRev1x, kSpeedRev1x, kSpeedRevHalf});
    }

    // A press of Dice (audio thread): roll, then keep pitched repeats from piling up. Nudge is a
    // variation of what was there: dice.h steps each knob by a tenth of its range at most; when
    // the fix after a redrawn Pitch moves Feedback further than kDiceNudgeStep of its travel,
    // the draw is tried again, as is a draw that changes nothing you can hear (Motion is all
    // choices here, and Slice and Speed are silent until Freeze is on).
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clampIndex(getInt(kDiceMode), (int)peacock::kNumDiceModes);
        float before[kNumParams];
        for (int i = 0; i < kNumParams; ++i) before[i] = getNormalised(i);
        for (int attempt = 0;; ++attempt)
        {
            dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
            fixRoll(mode);
            if (attempt == 3) return;
            const bool frozen = getBool(kFreeze);
            bool changed = false, small = true;
            for (int i = 0; i < kNumParams; ++i)
            {
                const float step = std::fabs(getNormalised(i) - before[i]);
                const bool heard = i != kDice && (frozen || (i != kSlice && i != kSpeed));
                changed = changed || (heard && step > 1.0e-6f);
                small = small && (param(i).kind != mpc::Param::Kind::Float || step <= kDiceNudgeStep + 1.0e-6f);
            }
            if (changed && (small || mode != peacock::kDiceNudge)) return;
            for (int i = 0; i < kNumParams; ++i)
                if (i != kDice) setNormalised(i, before[i]);
        }
    }

    // What no roll may leave behind (mode is what was rolled). Each repeat is shifted again, so
    // pitched repeats at high Feedback climb or fall for many passes: the roll keeps Feedback
    // at kDicePitchedFeedback or lower, or (rolling Motion only) leaves the repeats unpitched.
    void fixRoll(int mode)
    {
        if (getInt(kPitch) == 0 || get(kFb) <= kDicePitchedFeedback) return;
        if (mode == peacock::kDiceMotionOnly)
        {
            set(kPitch, 0.0f);
            dice_.mark(kPitch);
        }
        else
        {
            set(kFb, kDicePitchedFeedback);
            dice_.mark(kFb);
        }
    }

    double sr_ = 44100.0, maxDelay_ = 8.0 * 44100.0, minDelay_ = 441.0, phase_ = 0.0;
    int apTotal_ = 342;

    cryo::Ring ring_;
    cryo::DelayTime time_;
    cryo::PitchStage pitch_;
    cryo::CharacterStage character_;
    cryo::Allpass ap_[2][2];
    cryo::ReverseReader reverse_;
    cryo::FreezeMachine freeze_;

    Smoother mix_, gain_, fb_, pp_, diff_, wowDepth_;
    float tone_ = 0.0f;
    float toneLpA_ = 1.0f, toneHpA_ = 0.0f;   // the tilt's coefficients at the end of the last block
    float toneLp_[2] = {0, 0}, toneHp_[2] = {0, 0}, dcX_[2] = {0, 0}, dcY_[2] = {0, 0};
    float dcR_ = 0.9972f;
    float wowPhase_[2][2] = {{0.0f, 0.0f}, {0.25f, 0.4f}};
    float wowInc_[2] = {0, 0}, wowAmp_[2] = {0, 0};

    std::atomic<bool> clearRequested_{false};
    int duckLeft_ = 0, duckLen_ = 441;
    int inRampLeft_ = 0, inRampLen_ = 441;

    peacock::VizValue vizPos_, vizLevel_;
    peacock::Dice dice_;
    uint32_t frames_ = 0;   // samples processed: each Dice press draws from a different seed
};

MPC_PLUGIN_ENTRY(Cryo)
