// Helix - spiral frequency shifter for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// One engine: a single-sideband frequency shifter sitting inside a short feedback delay. That
// is all it is, and it is enough for barber-pole sweeps that rise forever, echoes that climb or
// fall a little further on every repeat, and hard metallic ring modulation.
//
// Signal flow (per sample, per channel):
//
//   s   = shift(dry + Feedback x d)       single-sideband shift by Shift Hz, Up or Down
//   w   = softClip(s)                     the knee that bounds the loop (helix_dsp.h)
//   d   = delay(tone(w))                  Delay ms of memory, tilt and DC blocker in the loop
//   o   = softClip(highPass20Hz(s))       the output: without the rumble a downward shift leaves
//   out = (dry + (o - dry) x Mix) x Output   near 0 Hz, bounded by the same knee
//
// `shift` splits the signal into two paths 90 degrees apart (helix::Hilbert) and multiplies them
// by a quadrature oscillator (helix::Rotator):
//
//   Up:   s = I x cos(phi) - Q x sin(phi)       a tone at f comes out at f + Shift
//   Down: the oscillator runs backwards, which is the same as s = I x cos + Q x sin, so f - Shift
//
// The other sideband (the "image", at f - Shift when shifting up) is what a shifter is judged on.
// It is set by the phase error of the two allpass chains alone: their magnitudes match exactly,
// so rejection is 20 log10 |tan(error / 2)|. The 7 + 7 sections here were fitted for about
// -58 dB across 20 Hz .. 16 kHz and measure better than that in float32. With the render
// harness, Feedback 0, Mix 100, Shift 100 Hz:
//
//   input    100 Hz   150 Hz   220 Hz   440 Hz   1 kHz   2.2 kHz   5 kHz   10 kHz   15 kHz
//   Up       -68 dB   -64 dB   -67 dB   -73 dB   -65 dB   -62 dB   -67 dB   -69 dB   -67 dB
//   Down          -        -   -66 dB   -73 dB   -66 dB   -62 dB   -67 dB   -71 dB        -
//
// Worst over the band: -61.5 dB. At 40 Hz with a 100 Hz shift the image lands on -60 Hz, folds
// back to +60 Hz and measures -74 dB; a 1 kHz tone shifted up 1500 Hz folds to 500 Hz at -65 dB.
//
// Why it sweeps forever. Every trip round the loop shifts the signal by Shift again, so the
// loop's comb peaks never stand still: they slide by one comb spacing every 1 / Shift seconds,
// always in the same direction, and the pattern repeats without ever turning back. That is the
// barber-pole illusion, and it is why Shift is in Hz and not in semitones: a fixed offset in Hz
// is inharmonic, so there is no octave to come home to. With a long Delay the same mechanism
// reads as echoes that climb (or fall) by Shift on every repeat. With Shift up at a few hundred
// Hz nothing sounds like a pitch any more and the loop rings metallically.
//
// What bounds it. The loop gain is at most 0.97, the knee clipper bends anything above 0.7
// towards that ceiling, and a 2 Hz DC blocker keeps the subsonic energy that the shifter folds
// around 0 Hz from piling up. Feedback 100 % with noise into it settles against the knee.
//
// The output's own high pass. The loop's 2 Hz blocker keeps the loop clean, but the wet output
// is taken before it, and a downward shift moves whatever sat just above Shift Hz to just above
// 0 Hz: a kick shifted down 100 Hz is mostly rumble. A Butterworth high pass at 20 Hz on the
// output's path only holds a tone shifted to 5 Hz 24 dB down and costs 0.2 dB at 40 Hz
// (check.py's subsonic check). It filters the shifter's output before its own copy of the knee,
// not after the loop's: a high pass after a clipper overshoots it (+0.3 dBFS at Feedback 100 %),
// one before it cannot. It sits before the duck, so a Clear resets it while the output is silent.
//
// Dice (shared/peacock/dice.h). Motion is the sweep: Shift (0.05 to 4 Hz), Direction, Sync and
// Division. Sound is the loop: Feedback (30 to 85 %, well under the knee's ceiling), Delay
// (1.5 to 40 ms, the comb region where the barber pole lives), Tone, and Stereo (0 to 80 %,
// mono a quarter of the time, never the antiphase end that cancels in mono). Mix and Output
// are never rolled, and programs stop before Dice, so a program change keeps Dice Mode. A roll can
// only build the barber pole and its flanger-like neighbours; the long-delay echoes and the
// metallic shifts stay in the programs.
//
// Parameters (order and ids are permanent):
//    0 out     Output      -24..12 dB      master level (the host nudges it on load: harmless)
//    1 mix     Mix         0..100 %        dry/wet
//    2 sync    Sync        Off/On          Shift from Division and tempo (On) or from Shift (Off)
//    3 shift   Shift       0.01..2000 Hz   how far the sideband moves; 1 / Shift is one sweep
//    4 div     Division    1/64..2/1       one sweep per division when Sync is on
//    5 dir     Direction   Up/Down         which way the spiral turns
//    6 fb      Feedback    0..100 %        how many times round; 100 % maps to a loop gain of 0.97
//    7 delay   Delay       0.5..1000 ms    the loop's length: comb spacing short, echoes long
//    8 tone    Tone        -100..100 %     darker (-) or thinner (+) with every pass
//    9 stereo  Stereo      0..100 %        the right channel's oscillator phase, up to 180 degrees
//   10 vphase  Viz Phase   0..1            sweep phase for the skin's spiral
//   11 vlvl    Viz Level   0..1            wet peak
//   12 dice    Dice        Off/On          momentary: roll a patch
//   13 dmode   Dice Mode   All..Nudge      what a roll touches

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/smoother.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/units.h"

#include "helix_dsp.h"

#include <atomic>
#include <cmath>
#include <initializer_list>
#include <utility>

using namespace mpc::dsp;

namespace {

enum ParamIndex
{
    kOut = 0, kMix, kSync, kShift, kDiv, kDir, kFb, kDelay, kTone, kStereo, kVizPhase, kVizLvl,
    kDice, kDiceMode,             // the Dice button (momentary) and what it rolls
    kNumParams,
    kNumSoundParams = kVizPhase   // what a program carries
};
static_assert(kVizPhase == 10 && kDice == 12 && kNumParams == 14, "DESIGN.md order");

enum { kDirUp = 0, kDirDown = 1 };
// Indices in dsp/tempo.h's division table.
enum
{
    kDiv16th = 4, kDiv8thT = 5, kDiv8th = 7, kDiv4thT = 8, kDiv8thD = 9, kDiv4th = 10, kDiv2nd = 13, kDiv2ndD = 14,
    kDiv1Bar = 15, kDiv2Bars = 16
};

constexpr float kShiftMin = 0.01f, kShiftMax = 2000.0f;
constexpr float kDelayMinMs = 0.5f, kDelayMaxMs = 1000.0f;
constexpr float kSubsonicHz = 20.0f;   // the wet output's high pass
constexpr float kMaxLoopGain = 0.97f;

// Above one turn per second the skin's spiral is slowed down, so it keeps reading as motion in
// the sweep's direction instead of flickering: the MPC repaints a film strip about 30 times a
// second and the strip has 32 frames, so anything much past one turn per second would alias.
inline float vizTurnsPerSecond(float shiftHz)
{
    return shiftHz <= 1.0f ? shiftHz : 1.0f + 0.25f * std::log10(shiftHz);
}

} // namespace

class Helix : public mpc::Plugin
{
public:
    Helix() : mpc::Plugin(makeInfo())
    {
        using mpc::floatParam;
        using mpc::logParam;
        using mpc::boolParam;
        using mpc::choiceParam;
        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(floatParam("mix", "Mix", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(boolParam("sync", "Sync", false));
        addParam(logParam("shift", "Shift", kShiftMin, kShiftMax, 0.2f, "Hz", 2));
        addParam(choiceParam("div", "Division", divisionNames(), kDiv1Bar));
        addParam(choiceParam("dir", "Direction", {"Up", "Down"}, kDirUp));
        addParam(floatParam("fb", "Feedback", 0.0f, 100.0f, 60.0f, "%", 0));
        addParam(logParam("delay", "Delay", kDelayMinMs, kDelayMaxMs, 6.0f, "ms", 1));
        addParam(floatParam("tone", "Tone", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("stereo", "Stereo", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(peacock::vizParam("vphase", "Viz Phase"));
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Helix: parameter count mismatch");

        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = sampleRate;
        int capacity = 1 << 12;
        while ((double)capacity < sampleRate * (kDelayMaxMs * 0.001 + 0.05)) capacity <<= 1;
        ring_.prepare(capacity);

        minDelay_ = 4.0;                                        // Hermite needs four written taps
        maxDelay_ = (double)kDelayMaxMs * 0.001 * sampleRate;
        glide_.prepare(sampleRate, minDelay_, maxDelay_);
        glide_.snap(targetDelay());

        shiftLog_ = std::log2(targetShift(120.0));
        dirSign_ = getInt(kDir) == kDirDown ? -1.0f : 1.0f;
        stereoPhase_ = (double)get(kStereo) * 0.01 * (double)kPi;
        for (int c = 0; c < 2; ++c)
        {
            tone_[c].prepare(sampleRate);
            hilbert_[c].reset();
            subsonic_[c].setHighPass(kSubsonicHz, sampleRate);
            subsonic_[c].reset();
        }
        rot_[0].reset(0.0f);
        rot_[1].reset((float)stereoPhase_);

        mix_.setTime(20.0f, sampleRate);  mix_.snap(get(kMix) * 0.01f);
        gain_.setTime(20.0f, sampleRate); gain_.snap(dbToGain(get(kOut)));
        fb_.setTime(30.0f, sampleRate);   fb_.snap(get(kFb) * 0.01f * kMaxLoopGain);
        tilt_ = get(kTone) * 0.01f;
        for (int c = 0; c < 2; ++c) tone_[c].setTilt(tilt_, sampleRate, 0);

        duckLen_ = (int)(0.01 * sampleRate);
        inRampLen_ = (int)(0.01 * sampleRate);

        vizPhase_.prepare(sampleRate, 0.0f);
        vizLevel_.prepare(sampleRate, 300.0f);
        clearDspState();
    }

    // Called on resume and after a program change or state load. The clear itself runs in
    // process() behind a 10 ms fade of the wet signal, so a program change never clicks.
    void reset() override
    {
        clearRequested_.store(true, std::memory_order_release);
        vizPhase_.reset();
        vizLevel_.reset();
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
    }

    // The MPC shows value text without the unit label, so the unit goes into the text.
    bool formatValue(int index, float plainValue, std::string& out) override
    {
        return peacock::valueWithUnit(param(index), plainValue, out);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        const float* inL = ctx.inputs[0];
        const float* inR = ctx.numInputs > 1 ? ctx.inputs[1] : ctx.inputs[0];
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];

        takeDice();
        frames_ += (uint32_t)n;
        if (clearRequested_.exchange(false, std::memory_order_acq_rel) && duckLeft_ == 0) duckLeft_ = duckLen_;

        // ----- per block: parameters ----------------------------------------------------------
        mix_.setTarget(get(kMix) * 0.01f);
        gain_.setTarget(dbToGain(get(kOut)));
        fb_.setTarget(get(kFb) * 0.01f * kMaxLoopGain);
        glide_.setTarget(targetDelay());

        // Shift glides in the log domain, so a knob move, a Division step and a tempo change all
        // sound like one gesture. Only the rate moves: the oscillator's phase stays continuous,
        // which is why none of this can click.
        const float blockCoeff = 1.0f - std::exp(-(float)n / (0.1f * (float)sr_));
        shiftLog_ += (std::log2(targetShift(ctx.transport.bpm)) - shiftLog_) * blockCoeff;
        const float shiftHz = std::exp2(shiftLog_);
        // Direction is a sign on the rate, and it eases across zero over about 60 ms rather than
        // flipping: a flip at a large Shift would otherwise reverse the oscillator's slope in one
        // sample, which is a kink the ear hears as a tick. Easing makes the sweep slow, stop and
        // turn round, which is both inaudible and what the control means.
        const float dirTarget = getInt(kDir) == kDirDown ? -1.0f : 1.0f;
        dirSign_ += (dirTarget - dirSign_) * (1.0f - std::exp(-(float)n / (0.06f * (float)sr_)));
        const double w = 2.0 * (double)kPi * (double)shiftHz * (double)dirSign_ / sr_;

        // Stereo: the right channel's oscillator carries the same rate plus however much extra
        // rotation it needs this block to reach its target phase offset. The offset therefore
        // glides instead of jumping, and the two sides sweep at exactly the same speed.
        const double stereoTarget = (double)get(kStereo) * 0.01 * (double)kPi;
        const double next = stereoPhase_ + (stereoTarget - stereoPhase_) * (double)blockCoeff;
        const double stereoRate = (next - stereoPhase_) / (double)n;
        stereoPhase_ = next;
        rot_[0].setRate(w);
        rot_[1].setRate(w + stereoRate);

        const float tiltTarget = get(kTone) * 0.01f;
        tilt_ += (tiltTarget - tilt_) * (1.0f - std::exp(-(float)n / (0.15f * (float)sr_)));
        for (int c = 0; c < 2; ++c) tone_[c].setTilt(tilt_, sr_, n);

        float peak = 0.0f;

        // ----- per sample ---------------------------------------------------------------------
        for (int i = 0; i < n; ++i)
        {
            const float dry[2] = {inL[i], inR[i]};   // read before writing (in place)
            const float mix = mix_.process();
            const float gain = gain_.process();
            const float fb = fb_.process();
            float oldW, newW;
            const double delay = glide_.next(oldW, newW);
            const bool jumping = oldW > 0.0f;

            float ramp = 1.0f;
            if (inRampLeft_ > 0)
            {
                ramp = helix::smooth((float)(inRampLen_ - inRampLeft_ + 1) / (float)inRampLen_);
                --inRampLeft_;
            }

            float wet[2], loop[2];
            for (int c = 0; c < 2; ++c)
            {
                float cosPhi, sinPhi;
                rot_[c].step(cosPhi, sinPhi);
                float d = ring_.read(c, delay);
                if (jumping) d = newW * d + oldW * ring_.read(c, glide_.from);
                const float x = (dry[c] + fb * d) * ramp;
                float inPhase, quadrature;
                hilbert_[c].process(x, inPhase, quadrature);
                const float shifted = inPhase * cosPhi - quadrature * sinPhi;
                loop[c] = helix::kneeClip(shifted);
                wet[c] = helix::kneeClip(subsonic_[c].process(shifted));
            }
            for (int c = 0; c < 2; ++c) ring_.put(c, tone_[c].process(loop[c]));
            ++ring_.write;

            if (duckLeft_ > 0)
            {
                const float duck = helix::smooth((float)(duckLeft_ - 1) / (float)duckLen_);
                wet[0] *= duck;
                wet[1] *= duck;
                if (--duckLeft_ == 0) clearDspState();
            }

            const float a = std::fabs(wet[0]) > std::fabs(wet[1]) ? std::fabs(wet[0]) : std::fabs(wet[1]);
            if (a > peak) peak = a;
            outL[i] = (dry[0] + (wet[0] - dry[0]) * mix) * gain;
            outR[i] = (dry[1] + (wet[1] - dry[1]) * mix) * gain;
        }

        // ----- per block: visualiser -----------------------------------------------------------
        vizTurns_ += (double)dirSign_ * (double)vizTurnsPerSecond(shiftHz) * (double)n / sr_;
        vizTurns_ -= std::floor(vizTurns_);
        vizPhase_.update(*this, kVizPhase, (float)vizTurns_, n);
        vizLevel_.update(*this, kVizLvl, peacock::levelToUnit(peak), n);
        dice_.publish(n, (float)sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Helix";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'h', 'L', 'x');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.tailSamples = 0;   // unknown: depends on Feedback
        return info;
    }

    // The shift in Hz for the current parameters and tempo. Sync On turns the spiral exactly
    // once per Division, so Shift is the reciprocal of that division in seconds.
    float targetShift(double bpm) const
    {
        if (!getBool(kSync)) return get(kShift);
        const float secs = beatsToSeconds(divisionBeats(getInt(kDiv)), bpm);
        const float hz = secs > 0.0f ? 1.0f / secs : kShiftMin;
        return hz < kShiftMin ? kShiftMin : (hz > kShiftMax ? kShiftMax : hz);
    }

    // The loop length in samples. Whole samples only: Ring::read is then exact, so a loop at
    // Feedback 100 % keeps its top end instead of losing it to repeated interpolation.
    double targetDelay() const
    {
        const double d = (double)get(kDelay) * 0.001 * sr_;
        return d < minDelay_ ? minDelay_ : (d > maxDelay_ ? maxDelay_ : d);
    }

    // One program: Init's values with `overrides` on top, so a row names only what differs and
    // always carries every sound parameter (none can inherit a value from the program before it).
    // The vector stops before the Viz parameters, which the plugin writes, and before Dice and
    // Dice Mode, so a program change leaves the player's Dice Mode where they put it.
    void program(const char* name, std::initializer_list<std::pair<int, float>> overrides)
    {
        std::vector<float> v((size_t)kNumSoundParams);
        for (int i = 0; i < kNumSoundParams; ++i) v[(size_t)i] = param(i).def;
        for (const auto& o : overrides)
            if (o.first >= 0 && o.first < kNumSoundParams) v[(size_t)o.first] = o.second;
        addProgram(name, std::move(v));
    }

    void addPrograms();

    // What the Dice may roll and over what range (shared/peacock/dice.h).
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.lin(kFb, kDiceSound, 30, 85);                    // an audible loop, well under the knee
        d.log(kDelay, kDiceSound, 1.5f, 40);               // jet to short comb; echoes are a program's
        d.lin(kTone, kDiceSound, -50, 40);                 // darker or thinner per pass, never extreme
        d.lin(kStereo, kDiceSound, 0, 80).rest(0, 0.25f);  // mono (Init's) a quarter of the time

        d.pick(kSync, kDiceMotion, {0, 0, 1});
        d.pick(kDiv, kDiceMotion, {kDiv8th, kDiv4th, kDiv2nd, kDiv1Bar, kDiv1Bar, kDiv2Bars, kDiv2Bars});
        d.log(kShift, kDiceMotion, 0.05f, 4);              // the sweep: barber-pole to fast spiral
        d.pick(kDir, kDiceMotion, {kDirUp, kDirDown});
    }

    // A press of Dice (audio thread). The ranges need no fix-up between them: the loop is bounded
    // by its knee whatever Feedback and Delay land on, and tests/check.py measures every roll
    // within 2 dB of Init at Init's Mix and within 7 dB at Mix 100.
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clamp(getInt(kDiceMode), 0, (int)peacock::kNumDiceModes - 1);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
    }

    // Empties the loop and every filter memory. Audio thread; runs behind the 10 ms duck.
    void clearDspState()
    {
        ring_.clear();
        for (int c = 0; c < 2; ++c)
        {
            hilbert_[c].reset();
            tone_[c].reset();
            subsonic_[c].reset();
        }
        vizTurns_ = 0.0;
        inRampLeft_ = inRampLen_;
    }

    double sr_ = 44100.0, minDelay_ = 4.0, maxDelay_ = 44100.0;
    double stereoPhase_ = 0.0, vizTurns_ = 0.0;
    float shiftLog_ = -2.32f, tilt_ = 0.0f, dirSign_ = 1.0f;

    helix::Ring ring_;
    helix::DelayGlide glide_;
    helix::Hilbert hilbert_[2];
    helix::Rotator rot_[2];
    helix::LoopTone tone_[2];
    helix::Biquad subsonic_[2];

    Smoother mix_, gain_, fb_;

    std::atomic<bool> clearRequested_{false};
    peacock::Dice dice_;
    uint32_t frames_ = 0;         // seeds each roll
    int duckLeft_ = 0, duckLen_ = 441;
    int inRampLeft_ = 0, inRampLen_ = 441;

    peacock::VizValue vizPhase_, vizLevel_;
};

// The factory bank. Init first (the host selects program 0 on load), then one block per
// category; each row names only what differs from Init (Mix 50, Shift 0.2 Hz Up, Feedback 60,
// Delay 6 ms, Tone 0, Stereo 0, Sync Off).
void Helix::addPrograms()
{
    const float down = kDirDown;

    program("Init", {});

    // Barber poles: a short loop whose comb climbs or falls forever.
    program("SWEEP Endless Rise", {{kFb, 70}, {kStereo, 50}});
    program("SWEEP Endless Fall", {{kDir, down}, {kFb, 70}, {kStereo, 50}});
    program("SWEEP Down the Drain", {{kMix, 65}, {kShift, 0.8f}, {kDir, down}, {kFb, 84}, {kDelay, 14}, {kTone, -25},
                                     {kStereo, 60}});
    program("SWEEP Glacial Rise", {{kMix, 55}, {kShift, 0.05f}, {kFb, 75}, {kDelay, 8}, {kTone, -10}, {kStereo, 60}});
    program("SWEEP Glacial Fall", {{kMix, 55}, {kShift, 0.05f}, {kDir, down}, {kFb, 75}, {kDelay, 10}, {kTone, -20},
                                   {kStereo, 60}});
    program("SWEEP Rising Tide", {{kMix, 60}, {kShift, 0.12f}, {kFb, 82}, {kDelay, 11}, {kTone, -30}, {kStereo, 40}});
    program("SWEEP Bright Ascent", {{kShift, 0.3f}, {kFb, 78}, {kDelay, 4}, {kTone, 30}, {kStereo, 70}});
    program("SWEEP Quick Rise", {{kShift, 1.0f}, {kFb, 70}, {kDelay, 5}, {kStereo, 50}});
    program("SWEEP Quick Fall", {{kShift, 1.0f}, {kDir, down}, {kFb, 72}, {kDelay, 7}, {kTone, -10}, {kStereo, 50}});
    program("SWEEP Deep Spiral", {{kMix, 60}, {kShift, 0.15f}, {kDir, down}, {kFb, 90}, {kDelay, 18}, {kTone, -40},
                                  {kStereo, 80}});
    program("SWEEP Gentle Climb", {{kMix, 40}, {kShift, 0.1f}, {kFb, 50}, {kStereo, 30}});
    program("SWEEP Wide Barber", {{kShift, 0.25f}, {kFb, 72}, {kDelay, 7}, {kStereo, 90}});
    program("SWEEP Mono Barber", {{kMix, 60}, {kShift, 0.4f}, {kDir, down}, {kFb, 75}, {kDelay, 5}});
    program("SWEEP Long Comb Rise", {{kShift, 0.18f}, {kFb, 80}, {kDelay, 25}, {kTone, -15}, {kStereo, 50}});
    program("SWEEP Tight Comb Fall", {{kShift, 0.35f}, {kDir, down}, {kFb, 80}, {kDelay, 2}, {kTone, 10},
                                      {kStereo, 50}});
    program("SWEEP Phase Rise", {{kShift, 0.5f}, {kFb, 65}, {kDelay, 1}, {kStereo, 50}});

    // Synced: one turn of the spiral per Division at the MPC's tempo.
    program("SYNC Slow Barber", {{kMix, 55}, {kSync, 1}, {kDiv, kDiv2Bars}, {kDir, down}, {kFb, 78}, {kDelay, 9},
                                 {kTone, -15}, {kStereo, 70}});
    program("SYNC Bar Rise", {{kSync, 1}, {kFb, 72}, {kStereo, 50}});
    program("SYNC Half Bar Fall", {{kSync, 1}, {kDiv, kDiv2nd}, {kDir, down}, {kFb, 74}, {kDelay, 8}, {kTone, -10},
                                   {kStereo, 60}});
    program("SYNC Beat Spin", {{kSync, 1}, {kDiv, kDiv4th}, {kFb, 65}, {kDelay, 5}, {kTone, 10}, {kStereo, 50}});
    program("SYNC Quarter Sink", {{kSync, 1}, {kDiv, kDiv4th}, {kDir, down}, {kFb, 75}, {kDelay, 10}, {kTone, -25},
                                  {kStereo, 40}});
    program("SYNC Eighth Whirl", {{kSync, 1}, {kDiv, kDiv8th}, {kDelay, 4}, {kStereo, 60}});
    program("SYNC 16th Flutter", {{kMix, 45}, {kSync, 1}, {kDiv, kDiv16th}, {kFb, 50}, {kDelay, 3}});
    program("SYNC Triplet Twist", {{kSync, 1}, {kDiv, kDiv4thT}, {kDir, down}, {kFb, 68}, {kDelay, 7}, {kStereo, 70}});
    program("SYNC Dotted Drift", {{kSync, 1}, {kDiv, kDiv8thD}, {kFb, 70}, {kDelay, 9}, {kTone, -20}});
    program("SYNC Two Bar Sink", {{kMix, 60}, {kSync, 1}, {kDiv, kDiv2Bars}, {kDir, down}, {kFb, 85}, {kDelay, 12},
                                  {kTone, -30}, {kStereo, 50}});
    program("SYNC Dotted Half Rise", {{kSync, 1}, {kDiv, kDiv2ndD}, {kFb, 76}, {kTone, 15}, {kStereo, 80}});

    // Echoes: a long loop, each repeat shifted once more.
    program("ECHO Spiral Echoes", {{kMix, 45}, {kShift, 25}, {kFb, 72}, {kDelay, 375}, {kTone, -20}, {kStereo, 60}});
    program("ECHO Falling Echoes", {{kMix, 45}, {kShift, 12}, {kDir, down}, {kFb, 70}, {kDelay, 333}, {kTone, 20},
                                    {kStereo, 60}});
    program("ECHO Quarter Climb", {{kMix, 40}, {kShift, 12}, {kFb, 65}, {kDelay, 500}, {kTone, -25}});
    program("ECHO Eighth Ladder", {{kMix, 40}, {kShift, 40}, {kDelay, 250}, {kTone, -10}, {kStereo, 50}});
    program("ECHO Dark Descent", {{kMix, 40}, {kShift, 5}, {kDir, down}, {kFb, 55}, {kDelay, 375}, {kTone, -35},
                                  {kStereo, 80}});
    program("ECHO Slapback Shift", {{kMix, 35}, {kShift, 8}, {kFb, 25}, {kDelay, 90}, {kTone, -10}});
    program("ECHO Microtonal", {{kMix, 40}, {kShift, 3}, {kDelay, 180}, {kStereo, 50}});
    program("ECHO Shimmer Steps", {{kMix, 35}, {kShift, 120}, {kFb, 55}, {kDelay, 300}, {kTone, 20}, {kStereo, 70}});
    program("ECHO Sinking Dub", {{kMix, 45}, {kShift, 6}, {kDir, down}, {kFb, 78}, {kDelay, 420}, {kTone, -60},
                                 {kStereo, 40}});
    program("ECHO Long Spiral", {{kMix, 35}, {kShift, 30}, {kFb, 70}, {kDelay, 900}, {kTone, -20}, {kStereo, 60}});
    program("ECHO Wide Climb", {{kMix, 40}, {kShift, 60}, {kFb, 50}, {kDelay, 200}, {kStereo, 90}});
    program("ECHO Ghost Repeats", {{kMix, 30}, {kShift, 2}, {kDir, down}, {kFb, 82}, {kDelay, 600}, {kTone, -45}});
    program("ECHO Sparkle Trail", {{kMix, 30}, {kShift, 200}, {kFb, 45}, {kDelay, 150}, {kTone, 40}, {kStereo, 60}});

    // Metal: shifts large enough that nothing reads as a pitch any more.
    program("METAL Metal Ring", {{kMix, 100}, {kShift, 180}, {kFb, 38}, {kDelay, 2.5f}, {kStereo, 30}});
    program("METAL Bell Tower", {{kMix, 70}, {kShift, 420}, {kFb, 55}, {kDelay, 12}, {kTone, 10}, {kStereo, 40}});
    program("METAL Tin Can", {{kShift, 900}, {kFb, 30}, {kDelay, 1.2f}, {kTone, 40}, {kMix, 60}});
    program("METAL Gong Bath", {{kMix, 55}, {kShift, 75}, {kFb, 80}, {kDelay, 30}, {kTone, -30},
                                {kStereo, 60}});
    program("METAL Robot Voice", {{kMix, 100}, {kShift, 140}, {kFb, 0}});
    program("METAL Alien Radio", {{kMix, 55}, {kShift, 1200}, {kFb, 45}, {kDelay, 0.8f}, {kTone, 60}, {kStereo, 20}});
    program("METAL Steel Drum", {{kShift, 260}, {kFb, 65}, {kDelay, 4}, {kTone, -10}, {kMix, 60}, {kStereo, 50}});
    program("METAL Low Clank", {{kMix, 60}, {kShift, 35}, {kFb, 20}, {kTone, -40}});
    program("METAL Clang", {{kMix, 60}, {kShift, 600}, {kDir, down}, {kFb, 50}, {kDelay, 7}});
    program("METAL Wire Harp", {{kShift, 90}, {kFb, 85}, {kDelay, 9}, {kTone, 25}, {kStereo, 70}});
    program("METAL Shattered", {{kMix, 45}, {kShift, 1800}, {kFb, 35}, {kDelay, 0.6f}, {kTone, 70}});
    program("METAL Sonar", {{kMix, 40}, {kShift, 50}, {kFb, 88}, {kDelay, 60}, {kTone, 30}, {kStereo, 40}});

    // Detune: little or no feedback, a slow shift: width and beating rather than a sweep.
    program("DETUNE Wide Detune", {{kShift, 0.4f}, {kFb, 0}, {kStereo, 100}});
    program("DETUNE Slow Beat", {{kMix, 45}, {kShift, 0.15f}, {kFb, 15}, {kStereo, 70}});
    program("DETUNE Chorus Shift", {{kMix, 40}, {kShift, 1.2f}, {kFb, 20}, {kDelay, 12}, {kStereo, 80}});
    program("DETUNE Phase Drift", {{kShift, 0.3f}, {kDir, down}, {kFb, 30}, {kDelay, 1.5f}, {kStereo, 50}});
    program("DETUNE Subtle Shimmer", {{kMix, 25}, {kShift, 2.5f}, {kFb, 10}, {kStereo, 90}});
    program("DETUNE Warm Wobble", {{kMix, 40}, {kShift, 0.7f}, {kDir, down}, {kFb, 25}, {kDelay, 9}, {kTone, -30},
                                   {kStereo, 60}});
    program("DETUNE Thick Double", {{kMix, 40}, {kShift, 3}, {kDir, down}, {kFb, 0}, {kStereo, 100}});
    program("DETUNE Rotor", {{kShift, 6}, {kFb, 15}, {kDelay, 1}, {kStereo, 100}});
    program("DETUNE Gentle Phaser", {{kFb, 40}, {kDelay, 0.8f}, {kStereo, 50}});
    program("DETUNE Shifted Air", {{kMix, 20}, {kShift, 9}, {kFb, 0}, {kStereo, 80}});

    // Jets: the shortest loops at high feedback, a flanger that never turns round.
    program("JET Jet Stream", {{kMix, 60}, {kShift, 1.5f}, {kFb, 86}, {kDelay, 3.5f}, {kTone, 10}, {kStereo, 85}});
    program("JET Slow Flyover", {{kMix, 55}, {kShift, 0.3f}, {kFb, 85}, {kDelay, 1.5f}, {kTone, 20}, {kStereo, 70}});
    program("JET Landing", {{kMix, 55}, {kShift, 0.6f}, {kDir, down}, {kFb, 88}, {kDelay, 2.5f}, {kStereo, 80}});
    program("JET Turbine", {{kShift, 3}, {kFb, 80}, {kDelay, 0.8f}, {kTone, 30}, {kStereo, 60}});
    program("JET Afterburner", {{kMix, 60}, {kShift, 5}, {kDir, down}, {kFb, 90}, {kDelay, 1.2f}, {kTone, 40},
                                {kStereo, 90}});
    program("JET Wind Tunnel", {{kOut, -2}, {kMix, 65}, {kShift, 0.12f}, {kFb, 92}, {kDelay, 4.5f}, {kTone, -20},
                                {kStereo, 50}});
    program("JET Dive Bomb", {{kMix, 60}, {kShift, 2}, {kDir, down}, {kFb, 86}, {kTone, -10}});
    program("JET Thin Jet", {{kMix, 45}, {kShift, 1}, {kFb, 84}, {kDelay, 0.6f}, {kTone, 50}, {kStereo, 70}});

    // Effects: the far ends of the knobs.
    program("FX Infinite Riser", {{kOut, -3}, {kMix, 70}, {kShift, 0.6f}, {kFb, 95}, {kDelay, 20}, {kTone, 15},
                                  {kStereo, 80}});
    program("FX Bottomless Pit", {{kOut, -3}, {kMix, 70}, {kShift, 0.4f}, {kDir, down}, {kFb, 95}, {kDelay, 30},
                                  {kTone, -50}, {kStereo, 60}});
    program("FX Underwater", {{kMix, 60}, {kShift, 3}, {kDir, down}, {kFb, 70}, {kDelay, 15}, {kTone, -80}});
    program("FX Telephone Ghost", {{kMix, 45}, {kShift, 300}, {kDir, down}, {kDelay, 40}, {kTone, 70}});
    program("FX Spin Cycle", {{kSync, 1}, {kDiv, kDiv16th}, {kFb, 88}, {kDelay, 2}, {kStereo, 100}});
    program("FX Tape Haunt", {{kMix, 40}, {kShift, 0.9f}, {kDir, down}, {kFb, 75}, {kDelay, 120}, {kTone, -40},
                              {kStereo, 70}});
    program("FX Arcade Laser", {{kMix, 45}, {kShift, 700}, {kFb, 88}, {kDelay, 3}, {kTone, 20}});
    program("FX Frozen Wind", {{kOut, -3}, {kMix, 70}, {kShift, 0.08f}, {kDir, down}, {kFb, 96}, {kDelay, 45},
                               {kTone, -35}});
    program("FX Vortex", {{kShift, 12}, {kFb, 93}, {kDelay, 8}, {kStereo, 100}});
}

MPC_PLUGIN_ENTRY(Helix)
