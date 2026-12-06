// Flare.cpp - Peacock Flare: a creative distortion for the MPC.
//
// SPDX-License-Identifier: MIT
//
// Signal flow, per channel (docs/DESIGN.md, Flare):
//
//   in -> Band: Full, or a Linkwitz-Riley split at Crossover where only the low or the high
//         band goes on to the circuit
//      -> Low Cut (2nd-order high pass, on what goes to the circuit)
//      -> + Feedback (the loop's delay line, read Fb Time or one period of Fb Note ago)
//      -> pre-emphasis (first-order tilt into the circuit)
//      -> the circuit, 4x oversampled: Drive, Bias and Character shape it; Motion moves all three
//         (Tube, Fuzz, Fold, Rectify, Shred, Slew: flare_dsp.h). A Circuit change crossfades.
//      -> the circuit's voicing low pass -> de-emphasis (the exact inverse tilt) -> DC blocker
//      -> Tone (tilt and a low pass that closes as Tone goes dark), which Motion can move
//      -> [tap: normalised by the circuit's small-signal gain, loop low pass, soft clip,
//          into the delay line: the Feedback loop]
//      -> the alignment: an allpass that makes the wet path's phase a whole-sample delay
//      -> Auto Gain (inside each circuit's output scale), times Mix
//      -> + what went round the circuit: the band left clean (Band Low/High) and the unmixed
//         share of the band it took, only delayed, by the same whole samples -> Output
//
// Motion: an LFO (seven shapes, free or on the tempo) and an envelope follower on the input,
// each with its own depth into Drive, Bias, Character and Tone. Stereo offsets the right side's
// LFO, gives it its own random stream and unlinks the follower.
//
// Control rate: every 32 samples (kSub) the plugin advances smoothers, Motion and crossfades
// and sets every per-sample ramp to land on the new values at the end of the sub-block. The
// sound does not depend on the host block size, and nothing zippers.

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/noise.h"
#include "dsp/onepole.h"
#include "dsp/tempo.h"
#include "flare_dsp.h"
#include "autogain_table.h"
#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/units.h"

#include <cmath>
#include <cstring>
#include <string>
#include <utility>

namespace {

using namespace mpc::dsp;
using flare::kCircuits;
using flare::kNumCircuits;

enum ParamIndex
{
    kOut = 0,     // Output, dB
    kDrive,       // Drive into the circuit, dB
    kMix,         // dry/wet, %
    kCircuit,     // Tube, Fuzz, Fold, Rectify, Shred, Slew
    kBias,        // asymmetry, -100..100 %
    kChar,        // Character: the circuit's own shape (sag, gate, fold shape, wave, crush, slew), %
    kLowCut,      // high pass before the circuit, Hz
    kEmph,        // pre-emphasis tilt into the circuit (undone after it), -100 lows .. +100 highs
    kTone,        // tilt and low pass after the circuit, -100 dark .. +100 bright
    kBand,        // Full, Low, High: which band goes through the circuit
    kXover,       // crossover for Band Low/High, Hz
    kAutoGain,    // keep the loudness steady across Drive, Circuit and Character
    kFb,          // feedback around the circuit, -100..100 % (negative inverts the loop)
    kFbTime,      // loop length, ms
    kFbTune,      // loop length from Fb Note instead of Fb Time
    kFbNote,      // the loop's pitch, C0..B4
    kLfoShape,    // Sine, Triangle, Saw Up, Saw Dn, Square, S&H, Drift
    kLfoSync,     // LFO on the host tempo
    kLfoRate,     // Hz
    kLfoDiv,      // tempo division
    kLfoDrive,    // LFO depth into Drive, % (100 % = +-18 dB)
    kLfoBias,     // into Bias
    kLfoChar,     // into Character
    kLfoTone,     // into Tone
    kEnvTime,     // envelope follower release, ms
    kEnvDrive,    // envelope depth into Drive, % (+: more on the transients, -: more on the tail)
    kEnvBias,
    kEnvChar,
    kEnvTone,
    kStereo,      // how differently left and right move, %
    kVizIn,       // viz: input level
    kVizHeat,     // viz: how hard the circuit is driven
    kVizOut,      // viz: output level
    kVizMotion,   // viz: the Motion modulation
    kDice,        // the Dice button (momentary): a random patch
    kDiceMode,    // what Dice rolls: All, Sound, Motion, Nudge
    kNumParams
};

enum Band { kBandFull, kBandLow, kBandHigh };

constexpr int kSub = 32;
constexpr int kChannels = 2;
constexpr float kDriveModDb = 18.0f;    // Drive depth at 100 %
constexpr float kFbMax = 1.2f;          // small-signal loop gain at Feedback 100 %: it sings above ~83 %
constexpr float kLoopLpHz = 9000.0f;    // the loop's damping
// How fast the loop's length may glide, in samples per sample: the read point never runs back
// through the line, and a big jump (Fb Time 1 -> 50 ms) sweeps the pitch at most about 2
// semitones on its way (half a second) instead of tearing it.
constexpr float kMaxLoopSweep = 0.1f;
constexpr float kLoopDuckMs = 15.0f;    // after a program change: the loop fades out, retunes, fades in
// The loop's soft clip, in circuit-input units (1 = what a 0 dBFS input brings): a loop that
// sings on its own settles about 9 dB under that, the level of a loud mix rather than a full
// scale tone. Small signals pass at unity: the clip does not change the loop gain.
constexpr float kLoopCeiling = 0.35f, kInvLoopCeiling = 1.0f / kLoopCeiling;
constexpr float kXfadeMs = 40.0f;       // Circuit crossfade
constexpr float kBandFadeMs = 30.0f;
constexpr int kFirstNote = 24;          // Fb Note C0 (MIDI 24, 32.7 Hz) .. B4 (MIDI 83, 987.8 Hz); C3 = MIDI 60
constexpr int kNumNotes = 60;

std::vector<std::string> noteNames()
{
    static const char* kNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    std::vector<std::string> v;
    for (int i = 0; i < kNumNotes; ++i) v.push_back(std::string(kNames[(kFirstNote + i) % 12]) + std::to_string((kFirstNote + i) / 12 - 2));
    return v;
}

// Auto Gain makeup for circuit k at Drive d dB and Character c (0..1): bilinear in the table.
float autoGainDb(int k, float d, float c)
{
    const float x = clamp(d / flare::kAgDriveStep, 0.0f, (float)(flare::kAgDrives - 1));
    const float y = clamp(c * (float)(flare::kAgChars - 1), 0.0f, (float)(flare::kAgChars - 1));
    const int xi = (int)x >= flare::kAgDrives - 1 ? flare::kAgDrives - 2 : (int)x;
    const int yi = (int)y >= flare::kAgChars - 1 ? flare::kAgChars - 2 : (int)y;
    const float tx = x - (float)xi, ty = y - (float)yi;
    const float (&t)[flare::kAgChars][flare::kAgDrives] = flare::kAutoGainDb[k];
    const float a = t[yi][xi] + tx * (t[yi][xi + 1] - t[yi][xi]);
    const float b = t[yi + 1][xi] + tx * (t[yi + 1][xi + 1] - t[yi + 1][xi]);
    return a + ty * (b - a);
}

// A one-pole smoother advanced once per sub-block; snaps when close so it settles exactly.
struct ControlSmoother
{
    float value = 0.0f;
    float coeff = 1.0f;
    void setTime(float ms, double sr) { coeff = 1.0f - std::exp(-(float)kSub / (ms * 0.001f * (float)sr)); }
    float follow(float target, int n)
    {
        value += coeff * (float)n * (1.0f / (float)kSub) * (target - value);
        if (std::fabs(target - value) < 1.0e-6f * (1.0f + std::fabs(target))) value = target;
        return value;
    }
    // The same, never moving faster than maxPerSample per sample.
    float follow(float target, int n, float maxPerSample)
    {
        const float lim = maxPerSample * (float)n;
        value += clamp(coeff * (float)n * (1.0f / (float)kSub) * (target - value), -lim, lim);
        if (std::fabs(target - value) < 1.0e-6f * (1.0f + std::fabs(target))) value = target;
        return value;
    }
};

// A value that ramps linearly across one sub-block.
struct Ramp
{
    float value = 0.0f, step = 0.0f;
    void to(float target, int n) { step = (target - value) / (float)n; }
    void snap(float v) { value = v; step = 0.0f; }
    void land(int n) { value += step * (float)n; }
};

// Fills out[0..n) with the ramp's next n values and advances it.
FLARE_INLINE void fill(Ramp& r, float* out, int n)
{
    float v = r.value;
    for (int i = 0; i < n; ++i) { v += r.step; out[i] = v; }
    r.value = v;
}

// Per circuit and channel: the 4x round trip and the circuit's own memory.
struct CircuitChannel
{
    flare::Oversampler os;
    float prev = 0.0f;           // ADAA: previous oversampled input
    flare::FuzzCurve fuzz;       // its gate moves per sample
    flare::ShredState shred;
    flare::SlewState slew;
    float voice = 0.0f;          // voicing low pass
    float sag = 0.0f;            // Tube: supply sag envelope
    float drag = 0.0f;           // Fuzz: input envelope that drags the bias
    float outMs = 0.0f;          // mean square of the last sub-block's output (Tube's sag reads it)
    float agKey[3] = {-1.0f, -1.0f, -1.0f}, makeup = 1.0f;   // Auto Gain, recomputed when its inputs move
    // Control ramps: input gain, offset, three circuit parameters, static DC and output scale.
    Ramp g, o, p1, p2, p3, dc, out;
    void clear()
    {
        os.reset();
        prev = voice = sag = drag = outMs = 0.0f;
        shred.reset();
        slew.reset();
    }
};

// The circuits' per-sample shapers, called four times per base sample: (state, oversampled
// input, previous oversampled input, then up to three ramped circuit parameters).
struct TubeShape
{
    flare::TubeCurve t;
    FLARE_INLINE float operator()(CircuitChannel&, float v, float pv, float, float, float) const { return t.adaa(v, pv); }
};
struct FuzzShape
{
    FLARE_INLINE float operator()(CircuitChannel& cc, float v, float pv, float gate, float, float) const
    {
        cc.fuzz.setGate(gate);
        return cc.fuzz.adaa(v, pv);
    }
};
struct FoldShape
{
    FLARE_INLINE float operator()(CircuitChannel&, float v, float pv, float c, float, float) const { return flare::FoldCurve::adaa(v, pv, c); }
};
struct RectifyShape
{
    flare::RectifyCurve r;
    FLARE_INLINE float operator()(CircuitChannel&, float v, float pv, float c, float, float) const { return r.adaa(v, pv, c); }
};
struct ShredShape
{
    float rel;
    FLARE_INLINE float operator()(CircuitChannel& cc, float v, float pv, float frac, float hyst, float shift) const
    {
        return cc.shred.process(v, pv, frac, hyst, shift, rel);
    }
};
struct SlewShape
{
    flare::KneeSide diode;
    flare::SlewSat sat;
    FLARE_INLINE float operator()(CircuitChannel& cc, float v, float pv, float inv, float up, float down) const
    {
        return cc.slew.process(v, pv, inv, up, down, sat, diode);
    }
};

struct Channel
{
    flare::Svf lowCut, xA, xLo, xHi, toneLp;
    flare::RampedFirstOrder emph, deemph;
    DCBlocker dc;
    float tilt = 0.0f, loopLp = 0.0f, env = 0.0f;
    flare::HermiteDelay loop, dry;
    flare::WetAlign align;
    void clear()
    {
        for (flare::Svf* s : {&lowCut, &xA, &xLo, &xHi, &toneLp}) s->reset();
        emph.reset(); deemph.reset(); dc.reset();
        tilt = loopLp = env = 0.0f;
        loop.reset(); dry.reset(); align.reset();
    }
};

} // namespace

class Flare : public mpc::Plugin
{
public:
    Flare() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        // The defaults are Init: a Tube pushed into warm saturation, Mix 100 %, Auto Gain on,
        // nothing moving and no feedback.
        addParam(mpc::floatParam("drive", "Drive", 0.0f, 40.0f, 12.0f, "dB", 1));
        addParam(mpc::floatParam("mix", "Mix", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(mpc::choiceParam("circuit", "Circuit", {"Tube", "Fuzz", "Fold", "Rectify", "Shred", "Slew"}, flare::kTube));
        addParam(mpc::floatParam("bias", "Bias", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("char", "Character", 0.0f, 100.0f, 30.0f, "%", 0));
        addParam(mpc::logParam("lowcut", "Low Cut", 20.0f, 1000.0f, 20.0f, "Hz", 0));
        addParam(mpc::floatParam("emph", "Emphasis", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("tone", "Tone", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::choiceParam("band", "Band", {"Full", "Low", "High"}, kBandFull));
        addParam(mpc::logParam("xover", "Crossover", 80.0f, 6000.0f, 300.0f, "Hz", 0));
        addParam(mpc::boolParam("autog", "Auto Gain", true));
        addParam(mpc::floatParam("fb", "Feedback", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::logParam("fbtime", "Fb Time", 1.0f, 50.0f, 12.0f, "ms", 1));
        addParam(mpc::boolParam("fbtune", "Fb Tune", false));
        addParam(mpc::choiceParam("fbnote", "Fb Note", noteNames(), 45 - kFirstNote));   // A1, 110 Hz
        addParam(mpc::choiceParam("lfoshape", "LFO Shape", {"Sine", "Triangle", "Saw Up", "Saw Dn", "Square", "S&H", "Drift"},
                                  flare::kSine));
        addParam(mpc::boolParam("lfosync", "LFO Sync", false));
        addParam(mpc::logParam("lforate", "LFO Rate", 0.02f, 20.0f, 0.5f, "Hz", 2));
        addParam(mpc::choiceParam("lfodiv", "LFO Div", divisionNames(), kDivisionBar));
        addParam(mpc::floatParam("lfodrive", "LFO>Drive", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("lfobias", "LFO>Bias", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("lfochar", "LFO>Char", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("lfotone", "LFO>Tone", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::logParam("envtime", "Env Time", 10.0f, 2000.0f, 150.0f, "ms", 0));
        addParam(mpc::floatParam("envdrive", "Env>Drive", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("envbias", "Env>Bias", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("envchar", "Env>Char", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("envtone", "Env>Tone", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("stereo", "Stereo", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(peacock::vizParam("vin", "Viz In"));
        addParam(peacock::vizParam("vheat", "Viz Heat"));
        addParam(peacock::vizParam("vout", "Viz Out"));
        addParam(peacock::vizParam("vmotion", "Viz Motion"));
        addParam(mpc::boolParam("dice", "Dice", false));
        addParam(mpc::choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Flare: parameter count mismatch");

        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = (float)sampleRate;
        for (int k = 0; k < kNumCircuits; ++k) voiceCoeff_[k] = 1.0f - std::exp(-2.0f * kPi * kCircuits[k].voiceHz / sr_);
        // The latency: the wet path's whole-sample delay (flare_dsp.h WetAlign) with each
        // circuit's voicing made up to the next whole sample over the longest (one sample at
        // 44.1 and 48 kHz, two at 96). The dry is delayed by exactly this much.
        float voiceMax = 0.0f;
        for (int k = 0; k < kNumCircuits; ++k) voiceMax = std::fmax(voiceMax, flare::onePoleDelay(voiceCoeff_[k]));
        const int voiceWhole = (int)voiceMax + 1;
        for (int k = 0; k < kNumCircuits; ++k) voiceAlign_[k] = (float)voiceWhole - flare::onePoleDelay(voiceCoeff_[k]);
        latency_ = flare::kAlignDelay + voiceWhole;
        if (latency_ != info().latencySamples) setLatency(latency_);
        // The loop's longest period (50 ms) and the dry path's latency, with room to spare.
        const int loopMax = (int)(0.055f * sr_) + 8;
        for (Channel& c : ch_)
        {
            c.loop.prepare(loopMax);
            c.dry.prepare(latency_ + kSub + 4);
            c.dc.prepare(sampleRate, 10.0f);
        }
        for (ControlSmoother* s : {&drive_, &bias_, &char_, &tone_, &emph_, &mix_, &out_, &fb_, &stereo_, &autoGain_})
            s->setTime(30.0f, sampleRate);
        for (ControlSmoother* s : {&lowCutN_, &xoverN_}) s->setTime(40.0f, sampleRate);
        for (ControlSmoother& s : depth_) s.setTime(30.0f, sampleRate);
        loopT_.setTime(20.0f, sampleRate);
        loopT2_.setTime(20.0f, sampleRate);
        xfadeStep_ = (float)kSub / (kXfadeMs * 0.001f * sr_);
        bandStep_ = (float)kSub / (kBandFadeMs * 0.001f * sr_);
        loopFadeStep_ = 1.0f / (0.01f * sr_);   // the loop's first writes fade in over 10 ms
        duckStep_ = 1.0f / (kLoopDuckMs * 0.001f * sr_);
        tiltCoeff_ = 1.0f - std::exp(-2.0f * kPi * 1000.0f / sr_);
        loopLpCoeff_ = 1.0f - std::exp(-2.0f * kPi * kLoopLpHz / sr_);
        lfoSmooth_ = 1.0f - std::exp(-(float)kSub / (0.003f * sr_));
        lfoGlideSmooth_ = 1.0f - std::exp(-(float)kSub / (0.02f * sr_));
        envAtk_ = 1.0f - std::exp(-(float)kSub / (0.003f * sr_));
        envKey_ = -1.0f;
        for (int i = 0; i < kNumParams; ++i) cacheNorm_[i] = -1.0f;
        auto perSub = [this](float seconds) { return 1.0f - std::exp(-(float)kSub / (seconds * sr_)); };
        sagAtk_ = perSub(0.008f); sagRel_ = perSub(0.15f);
        dragAtk_ = perSub(0.002f); dragRel_ = perSub(0.09f);
        shredRel_ = 1.0f - std::exp(-1.0f / (0.025f * 4.0f * sr_));
        vizIn_.prepare(sampleRate, 300.0f);
        vizHeat_.prepare(sampleRate, 250.0f);
        vizOut_.prepare(sampleRate, 300.0f);
        vizMotion_.prepare(sampleRate, 0.0f);
        fresh_ = true;
    }

    // The framework calls reset() on resume and after every program change or state load.
    // Only the first call after prepare() clears the audio state; later ones let the smoothers
    // and the circuit crossfade glide to the new settings, so a program change never clicks.
    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
        vizIn_.reset(); vizHeat_.reset(); vizOut_.reset(); vizMotion_.reset();
        if (!fresh_)
        {
            loopRetune_ = loopActive_ && ran_;   // a loop that has sounded: retune it (see updateControls)
            return;
        }
        fresh_ = false;
        ran_ = false;
        loopRetune_ = false;
        duck_ = 1.0f;
        for (Channel& c : ch_) c.clear();
        for (auto& cc : cc_) for (CircuitChannel& c : cc) c.clear();
        const int k = clamp(getInt(kCircuit), 0, kNumCircuits - 1);
        for (int j = 0; j < kNumCircuits; ++j) weight_[j] = j == k ? 1.0f : 0.0f;
        const int band = clamp(getInt(kBand), 0, 2);
        bandW_[0] = band == kBandFull ? 1.0f : 0.0f;
        bandW_[1] = band == kBandLow ? 1.0f : 0.0f;
        bandW_[2] = band == kBandHigh ? 1.0f : 0.0f;
        lfoPhase_ = 0.0f;
        lfoRng_[0].reseed(0xF1A3E1u);
        lfoRng_[1].reseed(0x5EED42u);
        for (int s = 0; s < 2; ++s) { lfoFrom_[s] = 0.0f; lfoTo_[s] = lfoRng_[s].nextBipolar(); }
        lfoOut_[0] = lfoOut_[1] = 0.0f;
        lfoShapeKey_ = -1;
        lfoGlide_ = 0.0f;
        dryActive_ = get(kMix) < 100.0f || band != kBandFull;
        emphKey_ = -2.0f;
        lowCutKey_ = xoverKey_ = -1.0f;
        lowCutOn_ = false;
        toneKey_[0] = toneKey_[1] = -2.0f;
        toneLpOn_ = false;
        updateControls(kSub, true);
    }

    // The MPC shows value text without the unit label, so the unit goes into the text.
    bool formatValue(int index, float plainValue, std::string& out) override
    {
        return peacock::valueWithUnit(param(index), plainValue, out);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        takeDice();
        if (fresh_) reset();
        transport_ = ctx.transport;
        const int numFrames = ctx.numFrames;
        const float* inL = ctx.inputs != nullptr && ctx.numInputs > 0 ? ctx.inputs[0] : nullptr;
        const float* inR = ctx.inputs != nullptr && ctx.numInputs > 1 && ctx.inputs[1] != nullptr ? ctx.inputs[1] : inL;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 && ctx.outputs[1] != nullptr ? ctx.outputs[1] : nullptr;

        inPeak_ = outPeak_ = heatPeak_ = 0.0f;
        for (int pos = 0; pos < numFrames; pos += kSub)
        {
            const int n = numFrames - pos < kSub ? numFrames - pos : kSub;
            float buf[kChannels][kSub];
            float peak[kChannels] = {0.0f, 0.0f};
            for (int i = 0; i < n; ++i)   // read the inputs first: processing is in place
            {
                buf[0][i] = inL != nullptr ? inL[pos + i] : 0.0f;
                buf[1][i] = inR != nullptr ? inR[pos + i] : 0.0f;
                peak[0] = std::fmax(peak[0], std::fabs(buf[0][i]));
                peak[1] = std::fmax(peak[1], std::fabs(buf[1][i]));
            }
            subPeak_[0] = peak[0];
            subPeak_[1] = peak[1];
            inPeak_ = std::fmax(inPeak_, std::fmax(peak[0], peak[1]));
            samplePos_ = pos;
            updateControls(n, false);
            processStereo(buf, n);
            for (int i = 0; i < n; ++i)
            {
                outL[pos + i] = buf[0][i];
                if (outR != nullptr) outR[pos + i] = buf[1][i];
                outPeak_ = std::fmax(outPeak_, std::fmax(std::fabs(buf[0][i]), std::fabs(buf[1][i])));
            }
            frames_ += (uint32_t)n;
            ran_ = true;
        }

        vizIn_.update(*this, kVizIn, peacock::levelToUnit(inPeak_), numFrames);
        // How hard the circuit is hit: the peak at the curve against its knee, -12..+30 dB.
        const float heatDb = 20.0f * std::log10(heatPeak_ + 1.0e-9f);
        vizHeat_.update(*this, kVizHeat, inPeak_ > 1.0e-4f ? (heatDb + 12.0f) / 42.0f : 0.0f, numFrames);
        vizOut_.update(*this, kVizOut, peacock::levelToUnit(outPeak_), numFrames);
        vizMotion_.update(*this, kVizMotion, motionViz_, numFrames);
        dice_.publish(numFrames, sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Flare";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'f', 'L', 'a');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.tailSamples = 0;   // unknown: with Feedback up the loop can sing on its own
        info.latencySamples = flare::kAlignDelay + 1;   // at 44.1 and 48 kHz; prepare() sets it at other rates
        return info;
    }

    // ---- programs and the Dice ---------------------------------------------------------

    // Every program is Init (the parameter defaults) plus what it changes, keyed by parameter,
    // so a row lists only its own sound and cannot be the wrong length. Programs stop before
    // the Viz parameters: loading one leaves the Dice Mode the user picked.
    void addPrograms()
    {
        auto program = [this](const char* name, std::initializer_list<std::pair<int, float>> changes) {
            std::vector<float> values((size_t)kVizIn);
            for (int i = 0; i < kVizIn; ++i) values[(size_t)i] = param(i).def;
            for (const auto& c : changes)
            {
                if (c.first >= 0 && c.first < kVizIn) values[(size_t)c.first] = c.second;
                else mpc::log("Flare: program '%s' sets parameter %d, which programs do not hold", name, c.first);
            }
            addProgram(name, std::move(values));
        };
        constexpr float Fuzz = flare::kFuzz, Fold = flare::kFold, Rect = flare::kRectify,
                        Shred = flare::kShred, Slew = flare::kSlew;
        constexpr float Tri = flare::kTriangle, SawUp = flare::kSawUp, Square = flare::kSquare,
                        SH = flare::kSampleHold, Drift = flare::kDrift;
        constexpr float Low = kBandLow, High = kBandHigh, On = 1.0f;
        constexpr float D16 = kDivisionSixteenth, D8 = kDivisionEighth, D8D = 9.0f, D4 = kDivisionQuarter,
                        D1 = kDivisionBar;
        auto note = [](int midi) { return (float)(midi - kFirstNote); };   // C3 = 60

        program("Init", {});

        // WARM: the tube and the slewing op-amp, gently.
        program("WARM Valve Glow",       {{kDrive, 10}, {kChar, 20}, {kTone, -10}});
        program("WARM Soft Saturate",    {{kDrive, 6}, {kChar, 10}, {kEmph, 20}});
        program("WARM Sagging Amp",      {{kDrive, 22}, {kChar, 70}, {kBias, 10}, {kTone, -20}});
        program("WARM Even Harmonics",   {{kDrive, 14}, {kBias, 40}, {kChar, 30}});
        program("WARM Tape Lean",        {{kCircuit, Slew}, {kDrive, 10}, {kChar, 25}, {kTone, -25}});
        program("WARM Dark Bloom",       {{kDrive, 18}, {kChar, 50}, {kTone, -45}, {kLowCut, 40}});
        program("WARM Low Thicken",      {{kDrive, 20}, {kChar, 40}, {kBand, Low}, {kXover, 220}});
        program("WARM Breathing Tube",   {{kDrive, 12}, {kChar, 40}, {kEnvDrive, -30}, {kEnvTime, 200}});

        // FUZZ: transistors clipping hard, the gate closing on the decays.
        program("FUZZ Gated Wool",       {{kCircuit, Fuzz}, {kDrive, 24}, {kChar, 60}, {kTone, -20}});
        program("FUZZ Zipper Sputter",   {{kCircuit, Fuzz}, {kDrive, 18}, {kChar, 90}, {kBias, -20}, {kTone, -10}});
        program("FUZZ Bright Buzz",      {{kCircuit, Fuzz}, {kDrive, 30}, {kChar, 20}, {kTone, 25}, {kLowCut, 120}});
        program("FUZZ Starved Battery",  {{kCircuit, Fuzz}, {kDrive, 16}, {kChar, 100}, {kBias, 30}});
        program("FUZZ Thick Wall",       {{kCircuit, Fuzz}, {kDrive, 34}, {kChar, 30}, {kTone, -30}, {kEmph, -30}, {kOut, 3}});
        program("FUZZ Sputtering Hats",  {{kCircuit, Fuzz}, {kDrive, 20}, {kChar, 80}, {kBand, High}, {kXover, 2500}});
        program("FUZZ Parallel Grit",    {{kCircuit, Fuzz}, {kDrive, 30}, {kChar, 40}, {kMix, 45}, {kTone, 10}});
        program("FUZZ Choked Decay",     {{kCircuit, Fuzz}, {kDrive, 22}, {kChar, 70}, {kEnvChar, 40}, {kEnvTime, 300}});

        // FOLD: the wave folded back on itself, sine lobes to triangle ripples.
        program("FOLD Glass Folds",      {{kCircuit, Fold}, {kDrive, 14}, {kChar, 30}});
        program("FOLD Lobe Machine",     {{kCircuit, Fold}, {kDrive, 22}, {kChar, 60}});
        program("FOLD Asymmetric",       {{kCircuit, Fold}, {kDrive, 18}, {kBias, 50}, {kChar, 40}});
        program("FOLD Triangle Ripples", {{kCircuit, Fold}, {kDrive, 26}, {kChar, 100}, {kTone, -20}});
        program("FOLD Bell Metal",       {{kCircuit, Fold}, {kDrive, 20}, {kChar, 10}, {kEmph, 40}, {kLowCut, 80}, {kTone, -10}});
        program("FOLD Sweeping Lobes",   {{kCircuit, Fold}, {kDrive, 16}, {kChar, 40}, {kLfoSync, On}, {kLfoDiv, D1}, {kLfoDrive, 50}});
        program("FOLD Bass Harmonics",   {{kCircuit, Fold}, {kDrive, 18}, {kChar, 20}, {kBand, Low}, {kXover, 180}});

        // OCTAVE: the rectifier, half wave to full wave, the octave up.
        program("OCTAVE Full Wave Up",   {{kCircuit, Rect}, {kDrive, 12}, {kChar, 100}, {kTone, -10}, {kOut, -2}});
        program("OCTAVE Half Wave Grit", {{kCircuit, Rect}, {kDrive, 14}, {kChar, 0}, {kBias, 10}, {kOut, -2}});
        program("OCTAVE Ghost Octave",   {{kCircuit, Rect}, {kDrive, 10}, {kChar, 100}, {kMix, 50}, {kOut, -1.5f}});
        program("OCTAVE Ring Shimmer",   {{kCircuit, Rect}, {kDrive, 16}, {kChar, 80}, {kBand, High}, {kXover, 1200}, {kTone, 15}, {kOut, -1.5f}});
        program("OCTAVE Bias Shift",     {{kCircuit, Rect}, {kDrive, 12}, {kChar, 60}, {kBias, 30}, {kOut, -3.5f}});
        program("OCTAVE Bass Doubler",   {{kCircuit, Rect}, {kDrive, 14}, {kChar, 100}, {kBand, Low}, {kXover, 200}, {kOut, -1.5f}});
        program("OCTAVE Tidal Wave",     {{kCircuit, Rect}, {kDrive, 12}, {kChar, 50}, {kLfoShape, Tri}, {kLfoRate, 0.2f}, {kLfoChar, 60}, {kOut, -3}});

        // SHRED: the signal cut into steps that follow its own level.
        program("SHRED Crumbled",        {{kCircuit, Shred}, {kDrive, 16}, {kChar, 40}});
        program("SHRED Coarse Steps",    {{kCircuit, Shred}, {kDrive, 20}, {kChar, 75}, {kTone, -20}});
        program("SHRED Data Hiss",       {{kCircuit, Shred}, {kDrive, 12}, {kChar, 20}, {kBand, High}, {kXover, 3000}});
        program("SHRED Tracking Error",  {{kCircuit, Shred}, {kDrive, 18}, {kChar, 55}, {kBias, 40}, {kEnvChar, 40}});
        program("SHRED Broken Radio",    {{kCircuit, Shred}, {kDrive, 22}, {kChar, 60}, {kLowCut, 300}, {kTone, -40}, {kOut, 4}});
        program("SHRED Parallel Bits",   {{kCircuit, Shred}, {kDrive, 20}, {kChar, 85}, {kMix, 40}});
        program("SHRED Stutter Floor",   {{kCircuit, Shred}, {kDrive, 16}, {kChar, 70}, {kLfoShape, SH}, {kLfoSync, On},
                                          {kLfoDiv, D16}, {kLfoChar, 50}});

        // MOTION: the distortion moving by itself, on the LFO, the tempo or the input's envelope.
        program("MOTION Drift Engine",   {{kDrive, 16}, {kChar, 40}, {kLfoShape, Drift}, {kLfoRate, 0.3f}, {kLfoDrive, 40},
                                          {kLfoTone, 30}});
        program("MOTION Bar Swell",      {{kCircuit, Fold}, {kDrive, 14}, {kLfoShape, SawUp}, {kLfoSync, On}, {kLfoDiv, D1},
                                          {kLfoDrive, 60}});
        program("MOTION Quarter Pump",   {{kCircuit, Fuzz}, {kDrive, 22}, {kChar, 30}, {kLfoShape, Square}, {kLfoSync, On},
                                          {kLfoDiv, D4}, {kLfoDrive, 40}});
        program("MOTION Random Steps",   {{kCircuit, Shred}, {kDrive, 16}, {kLfoShape, SH}, {kLfoSync, On}, {kLfoDiv, D8},
                                          {kLfoChar, 50}, {kLfoTone, 40}});
        program("MOTION Envelope Bite",  {{kDrive, 10}, {kEnvDrive, 60}, {kEnvTone, 40}, {kEnvTime, 80}});
        program("MOTION Wandering Bias", {{kCircuit, Fold}, {kDrive, 18}, {kLfoShape, Drift}, {kLfoRate, 0.15f}, {kLfoBias, 60}});
        program("MOTION Stereo Wobble",  {{kDrive, 14}, {kLfoRate, 0.8f}, {kLfoTone, 50}, {kStereo, 70}});
        program("MOTION Slew Breath",    {{kCircuit, Slew}, {kDrive, 16}, {kChar, 40}, {kLfoShape, Tri}, {kLfoRate, 0.25f},
                                          {kLfoChar, 30}, {kEnvChar, -50}});
        program("MOTION Dotted Dance",   {{kCircuit, Rect}, {kDrive, 12}, {kLfoShape, Tri}, {kLfoSync, On}, {kLfoDiv, D8D},
                                          {kLfoChar, 60}, {kOut, -3}});

        // RING: the feedback loop, a short delay or a note, singing through the circuit.
        program("RING A Drone",          {{kDrive, 16}, {kFb, 70}, {kFbTune, On}, {kFbNote, note(45)}});
        program("RING Metallic Comb",    {{kCircuit, Fold}, {kDrive, 16}, {kFb, 60}, {kFbTime, 3}});
        program("RING Negative Bark",    {{kCircuit, Fuzz}, {kDrive, 22}, {kChar, 30}, {kFb, -70}, {kFbTime, 8}});
        program("RING Singing D",        {{kDrive, 14}, {kChar, 10}, {kFb, 85}, {kFbTune, On}, {kFbNote, note(50)}});
        program("RING Short Room",       {{kDrive, 12}, {kFb, 45}, {kFbTime, 22}, {kTone, -20}});
        program("RING Rising Howl",      {{kDrive, 18}, {kFb, 85}, {kFbTime, 40}, {kTone, -30}});
        program("RING Octave Bell",      {{kCircuit, Rect}, {kDrive, 12}, {kChar, 100}, {kFb, 65}, {kFbTune, On}, {kFbNote, note(52)}, {kOut, -1}});

        // BUS: parallel and band-split colour for drums, bass and groups.
        program("BUS Glue Tube",         {{kDrive, 10}, {kMix, 60}});
        program("BUS Drum Crunch",       {{kCircuit, Fuzz}, {kDrive, 18}, {kChar, 20}, {kMix, 35}, {kLowCut, 60}});
        program("BUS Low End Weight",    {{kDrive, 18}, {kChar, 40}, {kBand, Low}, {kXover, 150}});
        program("BUS Air Excite",        {{kDrive, 20}, {kBand, High}, {kXover, 3500}, {kTone, 20}, {kMix, 50}});
        program("BUS Parallel Fold",     {{kCircuit, Fold}, {kDrive, 16}, {kMix, 30}});
        program("BUS Snare Edge",        {{kCircuit, Fuzz}, {kDrive, 16}, {kChar, 10}, {kBand, High}, {kXover, 1500}, {kMix, 60}});
        program("BUS Tape Rounding",     {{kCircuit, Slew}, {kDrive, 8}, {kChar, 20}, {kTone, -15}});

        // FX: further out.
        program("FX Radio Voice",        {{kCircuit, Fuzz}, {kDrive, 24}, {kChar, 20}, {kLowCut, 500}, {kTone, -50}, {kOut, 6}});
        program("FX Blown Speaker",      {{kCircuit, Fuzz}, {kDrive, 36}, {kChar, 50}, {kBias, 60}, {kTone, -40}});
        program("FX Robot Voice",        {{kCircuit, Shred}, {kDrive, 16}, {kChar, 60}, {kFb, 50}, {kFbTune, On}, {kFbNote, note(48)}});
        program("FX Destroyer",          {{kCircuit, Fuzz}, {kDrive, 40}, {kChar, 60}, {kFb, 40}, {kFbTime, 5}, {kTone, 10}});
        program("FX Underwater",         {{kCircuit, Slew}, {kDrive, 20}, {kChar, 90}, {kLfoRate, 0.4f}, {kLfoChar, 40}});
        program("FX Telephone Fold",     {{kCircuit, Fold}, {kDrive, 20}, {kLowCut, 600}, {kTone, -45}, {kOut, 10}});
        program("FX Bitter Dust",        {{kCircuit, Shred}, {kDrive, 26}, {kChar, 95}, {kBias, 30}, {kTone, -30}, {kOut, 2}});
        program("FX Alien Swarm",        {{kCircuit, Rect}, {kDrive, 14}, {kChar, 70}, {kLfoShape, SH}, {kLfoRate, 6},
                                          {kLfoChar, 60}, {kLfoBias, 40}, {kFb, 40}, {kFbTime, 6}, {kOut, -2.5f}});
    }

    // The Dice. Sound: the circuit and its shape, the filters around it, in musical ranges;
    // Drive is drawn on each circuit's own useful span (never a drive that only makes noise).
    // Motion: the LFO, the envelope follower and the feedback loop, each left off part of the
    // time. Output, Mix and Auto Gain are never rolled.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.pick(kCircuit, kDiceSound, {flare::kTube, flare::kTube, flare::kFuzz, flare::kFuzz, flare::kFold, flare::kFold,
                                      flare::kRectify, flare::kShred, flare::kSlew, flare::kSlew});
        d.lin(kDrive, kDiceSound, 0.0f, 40.0f);   // a position on the circuit's span: takeDice maps it
        d.lin(kBias, kDiceSound, -45.0f, 45.0f).rest(0.0f, 0.35f);
        d.lin(kChar, kDiceSound, 0.0f, 100.0f);
        d.log(kLowCut, kDiceSound, 20.0f, 150.0f).rest(20.0f, 0.5f);
        d.lin(kEmph, kDiceSound, -60.0f, 60.0f).rest(0.0f, 0.35f);
        d.lin(kTone, kDiceSound, -55.0f, 35.0f);
        d.pick(kBand, kDiceSound, {kBandFull, kBandFull, kBandFull, kBandFull, kBandLow, kBandHigh});
        d.log(kXover, kDiceSound, 150.0f, 2500.0f);

        d.lin(kFb, kDiceMotion, -75.0f, 75.0f).rest(0.0f, 0.4f);
        d.log(kFbTime, kDiceMotion, 2.0f, 40.0f);
        d.pick(kFbTune, kDiceMotion, {0.0f, 0.0f, 1.0f});
        d.lin(kFbNote, kDiceMotion, 12.0f, 47.0f);   // C1 .. B3
        d.pick(kLfoShape, kDiceMotion, {flare::kSine, flare::kTriangle, flare::kSawUp, flare::kSawDown, flare::kSquare,
                                        flare::kSampleHold, flare::kDrift, flare::kDrift, flare::kDrift});
        d.pick(kLfoSync, kDiceMotion, {0.0f, 1.0f});
        d.log(kLfoRate, kDiceMotion, 0.05f, 6.0f);
        d.pick(kLfoDiv, kDiceMotion, {(float)kDivisionSixteenth, (float)kDivisionEighth, 9.0f /* 1/8D */, (float)kDivisionQuarter,
                                      (float)kDivisionHalf, (float)kDivisionBar, (float)kDivisionBar, 16.0f /* 2 bars */});
        for (int i : {kLfoDrive, kLfoBias, kLfoChar, kLfoTone}) d.lin(i, kDiceMotion, -60.0f, 60.0f).rest(0.0f, 0.5f);
        d.log(kEnvTime, kDiceMotion, 30.0f, 800.0f);
        for (int i : {kEnvDrive, kEnvBias, kEnvChar, kEnvTone}) d.lin(i, kDiceMotion, -60.0f, 60.0f).rest(0.0f, 0.6f);
        d.lin(kStereo, kDiceMotion, 0.0f, 70.0f).rest(0.0f, 0.4f);
    }

    // Each circuit's useful Drive, dB: where it starts to colour to where more only adds noise.
    static constexpr float kDiceDrive[kNumCircuits][2] = {{6, 28}, {10, 32}, {4, 26}, {6, 24}, {6, 28}, {8, 30}};

    // A press of Dice (audio thread). Then the fix-ups the ranges cannot express: Drive onto the
    // circuit's span, a wide Fuzz gate only with the drive to open it, and with Auto Gain off
    // Drive is the level as much as the colour, so the roll leaves it where it was.
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clamp(getInt(kDiceMode), 0, (int)peacock::kNumDiceModes - 1);
        const float drive = getNormalised(kDrive);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        if (mode == peacock::kDiceAll || mode == peacock::kDiceSoundOnly)
        {
            const int k = clamp(getInt(kCircuit), 0, kNumCircuits - 1);
            float d = kDiceDrive[k][0] + get(kDrive) / 40.0f * (kDiceDrive[k][1] - kDiceDrive[k][0]);
            if (k == flare::kFuzz && get(kChar) > 50.0f) d = std::fmax(d, 16.0f);
            set(kDrive, std::round(d));
            if (k == flare::kSlew) set(kChar, std::round(0.75f * get(kChar)));   // slower only filters the bass
            if (k == flare::kRectify) set(kBias, std::round(0.5f * get(kBias)));  // a rectifier is biased already
            dice_.mark(kChar);
            dice_.mark(kBias);
        }
        if (!getBool(kAutoGain)) setNormalised(kDrive, drive);
        dice_.mark(kDrive);
    }

    // ---- control rate -----------------------------------------------------------------

    // The LFO for this sub-block: phase from the host's bar position while it plays and Sync
    // is on, free running otherwise. Writes lfoOut_[ch] in -1..1.
    void stepLfo(int n, float stereo)
    {
        const int shape = clamp(getInt(kLfoShape), 0, flare::kNumShapes - 1);
        const bool sync = getBool(kLfoSync);
        // A new shape, or Sync switched (the phase jumps to the bar's): the output glides to the
        // new curve over about 60 ms instead of stepping, so a menu turn or a program change does
        // not click. Otherwise the 3 ms smoothing keeps the edges of Square and S&H sharp.
        if (shape != lfoShapeKey_ || sync != lfoSyncKey_)
        {
            if (lfoShapeKey_ >= 0) lfoGlide_ = 0.06f * sr_;
            lfoShapeKey_ = shape;
            lfoSyncKey_ = sync;
        }
        float phase = lfoPhase_;
        if (sync)
        {
            const float beats = divisionBeats(getInt(kLfoDiv));
            const float bpm = safeBpm(transport_.bpm);
            if (transport_.playing && transport_.ppqValid)
            {
                const double ppq = transport_.ppqPos + (double)(samplePos_ + n) * (double)bpm / (60.0 * (double)sr_);
                phase = ppqPhase(ppq, beats);
            }
            else phase += (float)n * bpm / (60.0f * beats * sr_);
        }
        else phase += (float)n * getCached(kLfoRate) / sr_;
        phase -= std::floor(phase);
        if (phase < lfoPhase_)   // a new cycle
            for (int s = 0; s < 2; ++s) { lfoFrom_[s] = lfoTo_[s]; lfoTo_[s] = lfoRng_[s].nextBipolar(); }
        lfoPhase_ = phase;

        const bool random = shape == flare::kSampleHold || shape == flare::kDrift;
        float v[2];
        v[0] = flare::lfoShape(shape, phase, lfoFrom_[0], lfoTo_[0]);
        if (random)
        {
            const float from = lfoFrom_[0] + stereo * (lfoFrom_[1] - lfoFrom_[0]);
            const float to = lfoTo_[0] + stereo * (lfoTo_[1] - lfoTo_[0]);
            v[1] = flare::lfoShape(shape, phase, from, to);
        }
        else
        {
            float pr = phase + 0.5f * stereo;
            pr -= std::floor(pr);
            v[1] = flare::lfoShape(shape, pr, 0.0f, 0.0f);
        }
        float a = lfoSmooth_;
        if (lfoGlide_ > 0.0f) { a = lfoGlideSmooth_; lfoGlide_ -= (float)n; }
        a *= (float)n / (float)kSub;
        for (int ch = 0; ch < kChannels; ++ch) lfoOut_[ch] += a * (v[ch] - lfoOut_[ch]);
    }

    // The envelope follower: the sub-block's input peak, attack 3 ms, release Env Time,
    // mapped -48..-6 dBFS onto 0..1. Linked (the louder side) at Stereo 0, per side at 100 %.
    void stepEnvelope(int n, float stereo, float* e)
    {
        const float envMs = getCached(kEnvTime);
        if (envMs != envKey_) { envKey_ = envMs; envRel_ = 1.0f - std::exp(-(float)kSub / (envMs * 0.001f * sr_)); }
        const float t = (float)n / (float)kSub;
        const float rel = envRel_ * t, atk = envAtk_ * t;
        float own[2];
        for (int ch = 0; ch < kChannels; ++ch)
        {
            float& env = ch_[ch].env;
            const float p = subPeak_[ch];
            env += (p > env ? atk : rel) * (p - env);
            own[ch] = clamp((20.0f * std::log10(env + 1.0e-9f) + 48.0f) / 42.0f, 0.0f, 1.0f);
        }
        const float linked = std::fmax(own[0], own[1]);
        for (int ch = 0; ch < kChannels; ++ch) e[ch] = linked + stereo * (own[ch] - linked);
    }

    void updateControls(int n, bool snap)
    {
        const float t = (float)n / (float)kSub;
        if (snap)
        {
            drive_.value = get(kDrive);
            bias_.value = get(kBias) * 0.01f;
            char_.value = get(kChar) * 0.01f;
            tone_.value = get(kTone) * 0.01f;
            emph_.value = get(kEmph) * 0.01f;
            mix_.value = get(kMix) * 0.01f;
            out_.value = get(kOut);
            fb_.value = get(kFb) * 0.01f;
            stereo_.value = get(kStereo) * 0.01f;
            autoGain_.value = getBool(kAutoGain) ? 1.0f : 0.0f;
            lowCutN_.value = getNormalised(kLowCut);
            xoverN_.value = getNormalised(kXover);
            for (int d = 0; d < 8; ++d) depth_[d].value = depthParam(d);
            loopT_.value = loopT2_.value = loopTarget();
        }
        const float drive = drive_.follow(get(kDrive), n);
        const float bias = bias_.follow(get(kBias) * 0.01f, n);
        const float chr = char_.follow(get(kChar) * 0.01f, n);
        const float tone = tone_.follow(get(kTone) * 0.01f, n);
        const float emph = emph_.follow(get(kEmph) * 0.01f, n);
        const float mix = mix_.follow(get(kMix) * 0.01f, n);
        const float outDb = out_.follow(get(kOut), n);
        const float fb = fb_.follow(get(kFb) * 0.01f, n);
        const float stereo = stereo_.follow(get(kStereo) * 0.01f, n);
        const float ag = autoGain_.follow(getBool(kAutoGain) ? 1.0f : 0.0f, n);
        // Low Cut and Crossover glide on their (logarithmic) knob position.
        const float lowCutN = lowCutN_.follow(getNormalised(kLowCut), n);
        const float xoverN = xoverN_.follow(getNormalised(kXover), n);
        float depth[8];
        for (int d = 0; d < 8; ++d) depth[d] = depth_[d].follow(depthParam(d), n);

        // Motion.
        stepLfo(n, stereo);
        float env[2];
        stepEnvelope(n, stereo, env);
        {
            float wl = 0.0f, we = 0.0f;
            for (int d = 0; d < 4; ++d) { wl += std::fabs(depth[d]); we += std::fabs(depth[4 + d]); }
            motionViz_ = wl + we > 1.0e-4f ? 0.5f + 0.5f * (wl * lfoOut_[0] + we * (2.0f * env[0] - 1.0f)) / (wl + we) : 0.5f;
        }

        // Circuit crossfade weights.
        const int target = clamp(getInt(kCircuit), 0, kNumCircuits - 1);
        for (int k = 0; k < kNumCircuits; ++k)
        {
            const float to = k == target ? 1.0f : 0.0f;
            if (snap) weight_[k] = to;
            else weight_[k] += clamp(to - weight_[k], -xfadeStep_ * t, xfadeStep_ * t);
        }
        float wsum = 0.0f;
        for (int k = 0; k < kNumCircuits; ++k) wsum += weight_[k];
        for (int k = 0; k < kNumCircuits; ++k)
        {
            const float w = weight_[k] / wsum;
            if (snap) wRamp_[k].snap(w); else wRamp_[k].to(w, n);
        }

        // Per channel: Drive, Bias, Character and Tone with Motion on them, then each live
        // circuit's own controls.
        float gSmall[kChannels] = {0.0f, 0.0f};   // small-signal gain of the wet path: the loop divides by it
        float loopLatency = 0.0f;                  // samples the wet path adds to the loop, weighted
        float voiceAlign = 0.0f;                   // what makes the voicing's delay whole, weighted
        float heat = 0.0f;
        for (int ch = 0; ch < kChannels; ++ch)
        {
            const float lfo = lfoOut_[ch], e = env[ch];
            const float dDb = clamp(drive + kDriveModDb * (depth[0] * lfo + depth[4] * e), 0.0f, 40.0f);
            const float b = clamp(bias + depth[1] * lfo + depth[5] * e, -1.0f, 1.0f);
            const float c = clamp(chr + depth[2] * lfo + depth[6] * e, 0.0f, 1.0f);
            const float tn = clamp(tone + depth[3] * lfo + depth[7] * e, -1.0f, 1.0f);
            if (dDb != driveKey_[ch]) { driveKey_[ch] = dDb; driveGain_[ch] = dbToGain(dDb); }
            const float gDrive = driveGain_[ch];
            for (int k = 0; k < kNumCircuits; ++k)
            {
                if (weight_[k] <= 0.0f && wRamp_[k].value <= 0.0f) continue;
                const bool cold = wRamp_[k].value <= 0.0f;   // fading in from silence: no glide
                const float gk = circuitControls(k, ch, n, snap || cold, gDrive, dDb, b, c, ag);
                gSmall[ch] += wRamp_[k].value * gk;
                if (ch == 0)
                {
                    loopLatency += (weight_[k] / wsum) * circuitLatency(k);
                    voiceAlign += (weight_[k] / wsum) * voiceAlign_[k];
                }
                if (k == target)
                {
                    const flare::CircuitSpec& s = kCircuits[k];
                    heat = std::fmax(heat, (gDrive * s.inCal * subPeak_[ch] + std::fabs(b * s.biasScale)) / s.knee);
                }
            }
            // Tone: the band above 1 kHz moves +-6 dB, the lows stay (bright trims them 2 dB), so
            // the loudness, which the lows carry, hardly moves; below 0 a low pass also comes in,
            // closing from 19 kHz to about 4 kHz at -100 (blended in over the first quarter of
            // the range, so Tone 0 is transparent and the filter can sleep).
            if (tn != toneKey_[ch])
            {
                toneKey_[ch] = tn;
                toneCoefs_[ch] = flare::Svf::coefs(19000.0f * std::exp2(2.2f * std::fmin(tn, 0.0f)), 0.6f, sr_);
                toneGain_[ch] = dbToGain(6.0f * tn);
                toneLowGain_[ch] = dbToGain(-2.0f * std::fmax(tn, 0.0f));
            }
            const float lpMix = clamp(-4.0f * tn, 0.0f, 1.0f);
            if (snap)
            {
                toneLow_[ch].snap(toneLowGain_[ch]);
                toneHigh_[ch].snap(toneGain_[ch]);
                toneMix_[ch].snap(lpMix);
            }
            else
            {
                toneLow_[ch].to(toneLowGain_[ch], n);
                toneHigh_[ch].to(toneGain_[ch], n);
                toneMix_[ch].to(lpMix, n);
            }
        }
        heatPeak_ = std::fmax(heatPeak_, heat);
        const bool lpOn = toneMix_[0].value > 0.0f || toneMix_[0].step != 0.0f || toneMix_[1].value > 0.0f || toneMix_[1].step != 0.0f;
        if (lpOn && !toneLpOn_) for (Channel& c : ch_) c.toneLp.reset();
        toneLpOn_ = lpOn;

        // Filters before the circuit.
        // Low Cut at its 20 Hz minimum is off: the high pass sleeps.
        if (lowCutN != lowCutKey_)
        {
            lowCutKey_ = lowCutN;
            lowCutCoefs_ = flare::Svf::coefs(param(kLowCut).toPlain(lowCutN), 0.7071f, sr_);
        }
        const bool lowCutOn = lowCutN > 0.0f;
        if (lowCutOn && !lowCutOn_) for (Channel& c : ch_) c.lowCut.reset();
        lowCutOn_ = lowCutOn;
        if (xoverN != xoverKey_)
        {
            xoverKey_ = xoverN;
            xoverCoefs_ = flare::Svf::coefs(param(kXover).toPlain(xoverN), 0.7071f, sr_);
        }
        const int band = clamp(getInt(kBand), 0, 2);
        for (int j = 0; j < 3; ++j)
        {
            const float to = j == band ? 1.0f : 0.0f;
            if (snap) bandW_[j] = to;
            else bandW_[j] += clamp(to - bandW_[j], -bandStep_ * t, bandStep_ * t);
            if (snap) bandRamp_[j].snap(bandW_[j]); else bandRamp_[j].to(bandW_[j], n);
        }
        bandActive_ = bandW_[0] < 1.0f || bandRamp_[0].value < 1.0f;

        // Emphasis: a first-order tilt around 900 Hz, up to 14 dB, into the circuit, and its
        // exact inverse after it. Recomputed only while it moves; the coefficients ramp.
        if (emph != emphKey_)
        {
            const bool first = emphKey_ < -1.5f;
            emphKey_ = emph;
            const float G = dbToGain(14.0f * std::fabs(emph)), r = std::sqrt(G), fc = 900.0f;
            flare::FirstOrder pre, post;
            if (emph >= 0.0f) pre.setShelf(sr_, fc / r, fc * r);
            else pre.setShelf(sr_, fc * r, fc / r, G);
            post.setInverseOf(pre);
            for (Channel& c : ch_)
            {
                if (snap || first) { c.emph.set(pre); c.deemph.set(post); }
                else { c.emph.rampTo(pre, n); c.deemph.rampTo(post, n); }
            }
            emphRamping_ = !(snap || first);
        }
        else if (emphRamping_)
        {
            emphRamping_ = false;
            for (Channel& c : ch_) { c.emph.land(); c.deemph.land(); }
        }
        // At Emphasis 0 both filters are the identity: skip them (their state is let go).
        const bool emphOn = emph != 0.0f || emphRamping_;
        if (!emphOn && emphActive_) for (Channel& c : ch_) { c.emph.reset(); c.deemph.reset(); }
        emphActive_ = emphOn;

        // Feedback: loop gain, and the delay that makes the whole loop Fb Time (or one period of
        // Fb Note) long. The wet path's own latency comes off the delay line's share.
        // The loop's length glides through two smoothers, so the read point eases into its
        // sweep (a stepped speed would splatter), and never faster than kMaxLoopSweep.
        // After a program change the loop does not glide to its new length through every
        // resonance in between: it fades out, starts again silent at the new length (its first
        // writes faded in) and fades back in.
        float duckTo = 1.0f;
        if (loopRetune_ && !snap)
        {
            if (duck_ <= 0.0f)
            {
                loopRetune_ = false;
                loopT_.value = loopT2_.value = loopTarget();
                for (Channel& c : ch_) { c.loop.reset(); c.loopLp = 0.0f; }
                loopFade_.snap(0.0f);
            }
            else duckTo = 0.0f;
        }
        duck_ = snap ? 1.0f : duck_ + clamp(duckTo - duck_, -duckStep_ * (float)n, duckStep_ * (float)n);
        const float T = loopT2_.follow(loopT_.follow(loopTarget(), n), n, kMaxLoopSweep);
        const float loopGain = kFbMax * fb * duck_;
        const bool loopOn = std::fabs(loopGain) > 1.0e-5f || std::fabs(fbGain_.value) > 1.0e-5f;
        if (loopOn && !loopActive_)   // the line was not written while idle: start it silent,
        {                             // and fade what is written in, so one loop later it does not step
            for (Channel& c : ch_) { c.loop.reset(); c.loopLp = 0.0f; }
            loopFade_.snap(0.0f);
        }
        loopActive_ = loopOn;
        fbGain_.to(loopGain, n);
        loopFade_.to(std::fmin(1.0f, loopFade_.value + (float)n * loopFadeStep_), n);
        // Auto Gain also holds the level as Feedback comes up. A linear loop's average power
        // gain on a broad signal is 1 / (1 - a^2); the circuit's saturation takes about half of
        // that back, so the input into the loop takes (1 - a^2)^(1/4) (a held under 0.9, so a
        // loop that sings on its own still hears its input). Measured: tests/measure.py feedback.
        {
            const float a = std::fmin(std::fabs(kFbMax * fb), 0.9f);   // the set gain: not the program-change duck
            fbInput_.to(1.0f + ag * (std::sqrt(std::sqrt(1.0f - a * a)) - 1.0f), n);
        }
        loopDelay_.to(clamp(T - loopLatency, (float)kSub + 2.0f, 0.055f * sr_), n);
        for (int ch = 0; ch < kChannels; ++ch) invG_[ch].to(1.0f / std::fmax(gSmall[ch], 1.0e-3f), n);

        // Output.
        const float voiceAp = flare::thiranCoef(voiceAlign);
        if (snap) voiceAp_.snap(voiceAp); else voiceAp_.to(voiceAp, n);
        mixRamp_.to(mix, n);
        outGain_.to(dbToGain(outDb), n);
        dryActive_ = mix < 1.0f || mixRamp_.value < 1.0f || bandActive_;

        if (snap)
        {
            for (Ramp* r : {&fbGain_, &fbInput_, &loopDelay_, &invG_[0], &invG_[1], &mixRamp_, &outGain_}) r->snap(r->value + r->step * (float)n);
        }
    }

    // A parameter's plain value, converted again only when it moves (the log ones cost a pow).
    float getCached(int i)
    {
        const float v = getNormalised(i);
        if (v != cacheNorm_[i]) { cacheNorm_[i] = v; cachePlain_[i] = get(i); }
        return cachePlain_[i];
    }

    float depthParam(int d) const { return get(kLfoDrive + (d < 4 ? d : d + 1)) * 0.01f; }

    // The loop's length in samples.
    float loopTarget()
    {
        if (getBool(kFbTune))
        {
            const int note = kFirstNote + clamp(getInt(kFbNote), 0, kNumNotes - 1);
            return sr_ / midiToHz((float)note);
        }
        return getCached(kFbTime) * 0.001f * sr_;
    }

    // Samples the wet path of circuit k adds to the loop at low frequencies: the 4x round trip,
    // its voicing low pass and the loop's damping (a one pole at fc delays by 1 / (2 pi fc)).
    float circuitLatency(int k) const
    {
        return flare::kOuterDelay + flare::kInnerDelay + flare::onePoleDelay(voiceCoeff_[k]) + flare::onePoleDelay(loopLpCoeff_);
    }

    // Sets circuit k's ramps for channel ch. Returns its small-signal gain from the circuit
    // input to the wet output (before Tone), for the loop's normalisation.
    float circuitControls(int k, int ch, int n, bool snap, float gDrive, float driveDb, float b, float c, float ag)
    {
        const flare::CircuitSpec& s = kCircuits[k];
        CircuitChannel& cc = cc_[k][ch];
        float g = gDrive * s.inCal, o = b * s.biasScale, p1 = 0.0f, p2 = 0.0f, p3 = 0.0f, dc = 0.0f;
        // Auto Gain off: unity small-signal gain at Drive 0 (Bias 0), except that Fold and Rectify,
        // which take less gain into the curve, keep their ceiling near +6 dBFS.
        float outScale = 1.0f / std::fmax(s.inCal, 0.5f);
        const float t = (float)n / (float)kSub;
        switch (k)
        {
            case flare::kTube:
            {
                // Sag: the supply droops under the output's level (8 ms in, 150 ms out). Less
                // gain in (bloom), the operating point slides toward cutoff (more even
                // harmonics while it is loaded), the ceiling drops a little.
                const float lvl = std::sqrt(cc.outMs);
                cc.sag += (lvl > cc.sag ? sagAtk_ : sagRel_) * t * (lvl - cc.sag);
                const float load = c * cc.sag;
                g /= 1.0f + 2.5f * load;
                o -= 0.22f * load;
                outScale *= 1.0f - 0.12f * load;
                dc = tube_.f(o);
                break;
            }
            case flare::kFuzz:
            {
                // Gate opens a dead zone; the input envelope drags the bias down as the signal
                // pushes the first transistor into saturation, and lets it back up as the note
                // decays, so the gate and the clipping drift against each other: sputter.
                const float lvl = std::fmin(g * subPeak_[ch], 2.0f);
                cc.drag += (lvl > cc.drag ? dragAtk_ : dragRel_) * t * (lvl - cc.drag);
                o -= 0.3f * c * cc.drag;
                p1 = 0.30f * c * c;   // gate half-width: a 0 dBFS peak still opens it at Drive 0
                cc.fuzz.setGate(p1);
                dc = cc.fuzz.f(o);
                break;
            }
            case flare::kFold:
                p1 = c;               // round sine folds .. sharp triangle folds
                dc = flare::FoldCurve::f(o, c);
                break;
            case flare::kRectify:
                p1 = c;               // half wave .. full wave
                dc = rect_.f(o, c);
                break;
            case flare::kShred:
            {
                // Resolution from about 10 bits (Character 0) to 1.5; the dead band grows with it
                // (but stays under a full swing, so the coarsest setting still moves).
                const float bits = 10.0f - 8.5f * c;
                p1 = std::exp2(1.0f - bits);
                p2 = 0.15f + 0.55f * c;
                p3 = 0.5f * b;        // grid offset in steps
                o = 0.0f;
                break;
            }
            case flare::kSlew:
            {
                // Closed-loop bandwidth shrinks as the gain rises (gain-bandwidth product); the
                // slew limit is where a full-scale sine starts to turn into a triangle: 20 kHz
                // at Character 0, 120 Hz at 100 %.
                const float fs4 = 4.0f * sr_;
                const float bw = clamp(30000.0f / std::pow(gDrive, 0.45f), 1500.0f, 40000.0f);
                const float alpha = 1.0f - std::exp(-2.0f * kPi * bw / fs4);
                const float slewHz = 20000.0f * std::pow(0.006f, c);
                const float step = 2.0f * kPi * slewHz / fs4;   // most the output moves per sample
                p1 = alpha / step;                                // 1 / S: where the input stage saturates
                p2 = step * (1.0f + 0.7f * b);
                p3 = step * (1.0f - 0.7f * b);
                o = 0.0f;
                break;
            }
            default: break;
        }
        if (driveDb != cc.agKey[0] || c != cc.agKey[1] || ag != cc.agKey[2])
        {
            cc.agKey[0] = driveDb; cc.agKey[1] = c; cc.agKey[2] = ag;
            cc.makeup = dbToGain(ag * autoGainDb(k, driveDb, c));
        }
        const float makeup = cc.makeup;
        const float out = outScale * makeup;
        if (snap)
        {
            cc.g.snap(g); cc.o.snap(o); cc.p1.snap(p1); cc.p2.snap(p2); cc.p3.snap(p3); cc.dc.snap(dc); cc.out.snap(out);
        }
        else
        {
            cc.g.to(g, n); cc.o.to(o, n); cc.p1.to(p1, n); cc.p2.to(p2, n); cc.p3.to(p3, n); cc.dc.to(dc, n); cc.out.to(out, n);
        }
        return g * out;
    }

    // ---- audio rate --------------------------------------------------------------------
    //
    // Both channels run through each stage in the same loop, with their state in locals: the
    // recursive filters of the two sides are independent, so the CPU overlaps them (Ferro).

    // Runs circuit k on both channels: x is the circuit input (base rate), y receives the
    // circuit's output after its voicing filter, at the wet level.
    template <class Shape>
    FLARE_INLINE void runCircuit(int k, const float (*x)[kSub], float (*y)[kSub], int n, Shape shape)
    {
        const float vc = voiceCoeff_[k];
        CircuitChannel& c0 = cc_[k][0];
        CircuitChannel& c1 = cc_[k][1];
        float g[kChannels][kSub], o[kChannels][kSub], p1[kChannels][kSub], p2[kChannels][kSub], p3[kChannels][kSub];
        float dc[kChannels][kSub], out[kChannels][kSub];
        for (int ch = 0; ch < kChannels; ++ch)
        {
            CircuitChannel& cc = cc_[k][ch];
            fill(cc.g, g[ch], n); fill(cc.o, o[ch], n); fill(cc.p1, p1[ch], n); fill(cc.p2, p2[ch], n);
            fill(cc.p3, p3[ch], n); fill(cc.dc, dc[ch], n); fill(cc.out, out[ch], n);
        }
        flare::Oversampler os0 = c0.os, os1 = c1.os;
        float prev0 = c0.prev, prev1 = c1.prev, voice0 = c0.voice, voice1 = c1.voice, ms0 = 0.0f, ms1 = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            float s0[4], s1[4];
            os0.up(g[0][i] * x[0][i] + o[0][i], s0);
            os1.up(g[1][i] * x[1][i] + o[1][i], s1);
            for (int j = 0; j < 4; ++j)
            {
                const float a0 = s0[j], a1 = s1[j];
                s0[j] = shape(c0, a0, prev0, p1[0][i], p2[0][i], p3[0][i]);
                s1[j] = shape(c1, a1, prev1, p1[1][i], p2[1][i], p3[1][i]);
                prev0 = a0;
                prev1 = a1;
            }
            const float r0 = os0.down(s0) - dc[0][i];
            const float r1 = os1.down(s1) - dc[1][i];
            ms0 += r0 * r0;
            ms1 += r1 * r1;
            voice0 += vc * (r0 - voice0);
            voice1 += vc * (r1 - voice1);
            y[0][i] = voice0 * out[0][i];
            y[1][i] = voice1 * out[1][i];
        }
        c0.os = os0; c1.os = os1;
        c0.prev = prev0; c1.prev = prev1;
        c0.voice = voice0; c1.voice = voice1;
        c0.outMs = ms0 / (float)n;
        c1.outMs = ms1 / (float)n;
    }

    void runCircuitK(int k, const float (*x)[kSub], float (*y)[kSub], int n)
    {
        switch (k)
        {
            case flare::kTube: runCircuit(k, x, y, n, TubeShape{tube_}); break;
            case flare::kFuzz: runCircuit(k, x, y, n, FuzzShape{}); break;
            case flare::kFold: runCircuit(k, x, y, n, FoldShape{}); break;
            case flare::kRectify: runCircuit(k, x, y, n, RectifyShape{rect_}); break;
            case flare::kShred: runCircuit(k, x, y, n, ShredShape{shredRel_}); break;
            case flare::kSlew: runCircuit(k, x, y, n, SlewShape{diode_, slewSat_}); break;
            default: break;
        }
    }

    // Band, Low Cut and the feedback into the circuit input, then the pre-emphasis. What goes
    // round the circuit goes to `clean`, for the dry path: the band the circuit does not take,
    // and the unmixed share (1 - Mix) of the band it does. So Mix blends within the circuit's
    // band, and at any Mix a clean circuit sums the two bands flat (dry against the bands'
    // allpass sum would notch at the crossover). Low Cut comes after the split (both are linear,
    // so the order does not change what the circuit hears) and only on the circuit's input.
    void processInput(const float (*dry)[kSub], const float (*fbs)[kSub], const float* wF, const float* wL, const float* wH,
                      const float* mx, float (*cin)[kSub], float (*clean)[kSub], int n)
    {
        Channel& c0 = ch_[0];
        Channel& c1 = ch_[1];
        if (bandActive_)
        {
            const flare::Svf::Coefs xc = xoverCoefs_;
            flare::Svf a0 = c0.xA, a1 = c1.xA, l0 = c0.xLo, l1 = c1.xLo, h0 = c0.xHi, h1 = c1.xHi;
            for (int i = 0; i < n; ++i)
            {
                float bp0, hp0, bp1, hp1;
                const float lp0 = a0.process(dry[0][i], xc, bp0, hp0);
                const float lp1 = a1.process(dry[1][i], xc, bp1, hp1);
                const float lo0 = l0.lowpass(lp0, xc), lo1 = l1.lowpass(lp1, xc);
                const float hi0 = h0.highpass(hp0, xc), hi1 = h1.highpass(hp1, xc);
                cin[0][i] = wF[i] * dry[0][i] + wL[i] * lo0 + wH[i] * hi0;
                cin[1][i] = wF[i] * dry[1][i] + wL[i] * lo1 + wH[i] * hi1;
                clean[0][i] = (1.0f - mx[i]) * cin[0][i] + wL[i] * hi0 + wH[i] * lo0;
                clean[1][i] = (1.0f - mx[i]) * cin[1][i] + wL[i] * hi1 + wH[i] * lo1;
            }
            c0.xA = a0; c1.xA = a1; c0.xLo = l0; c1.xLo = l1; c0.xHi = h0; c1.xHi = h1;
        }
        else
        {
            std::memcpy(cin, dry, sizeof(float) * kChannels * kSub);
            for (int ch = 0; ch < kChannels; ++ch)
                for (int i = 0; i < n; ++i) clean[ch][i] = (1.0f - mx[i]) * dry[ch][i];
        }
        if (lowCutOn_)
        {
            const flare::Svf::Coefs lc = lowCutCoefs_;
            flare::Svf h0 = c0.lowCut, h1 = c1.lowCut;
            for (int i = 0; i < n; ++i)
            {
                cin[0][i] = h0.highpass(cin[0][i], lc);
                cin[1][i] = h1.highpass(cin[1][i], lc);
            }
            c0.lowCut = h0; c1.lowCut = h1;
        }
        if (loopActive_)
        {
            float k[kSub];
            fill(fbInput_, k, n);
            for (int ch = 0; ch < kChannels; ++ch)
                for (int i = 0; i < n; ++i) cin[ch][i] = k[i] * cin[ch][i] + fbs[ch][i];
        }
        else fbInput_.land(n);
        if (emphActive_)
        {
            flare::RampedFirstOrder e0 = c0.emph, e1 = c1.emph;
            if (emphRamping_)
                for (int i = 0; i < n; ++i) { cin[0][i] = e0.process<true>(cin[0][i]); cin[1][i] = e1.process<true>(cin[1][i]); }
            else
                for (int i = 0; i < n; ++i) { cin[0][i] = e0.process<false>(cin[0][i]); cin[1][i] = e1.process<false>(cin[1][i]); }
            c0.emph = e0; c1.emph = e1;
        }
    }

    // DC blocker and Tone: the tilt, and the low pass while Tone is below 0.
    template <bool kLp>
    FLARE_INLINE void toneLoop(float (*wet)[kSub], int n)
    {
        Channel& c0 = ch_[0];
        Channel& c1 = ch_[1];
        float tl0[kSub], th0[kSub], tl1[kSub], th1[kSub], m0[kSub], m1[kSub];
        fill(toneLow_[0], tl0, n); fill(toneHigh_[0], th0, n);
        fill(toneLow_[1], tl1, n); fill(toneHigh_[1], th1, n);
        fill(toneMix_[0], m0, n); fill(toneMix_[1], m1, n);
        const flare::Svf::Coefs tc0 = toneCoefs_[0], tc1 = toneCoefs_[1];
        const float tk = tiltCoeff_;
        DCBlocker dc0 = c0.dc, dc1 = c1.dc;
        flare::Svf lp0 = c0.toneLp, lp1 = c1.toneLp;
        float t0 = c0.tilt, t1 = c1.tilt;
        for (int i = 0; i < n; ++i)
        {
            const float v0 = dc0.process(wet[0][i]), v1 = dc1.process(wet[1][i]);
            t0 += tk * (v0 - t0);
            t1 += tk * (v1 - t1);
            float y0 = tl0[i] * t0 + th0[i] * (v0 - t0);
            float y1 = tl1[i] * t1 + th1[i] * (v1 - t1);
            if (kLp)
            {
                y0 += m0[i] * (lp0.lowpass(y0, tc0) - y0);
                y1 += m1[i] * (lp1.lowpass(y1, tc1) - y1);
            }
            wet[0][i] = y0;
            wet[1][i] = y1;
        }
        c0.dc = dc0; c1.dc = dc1; c0.toneLp = lp0; c1.toneLp = lp1; c0.tilt = t0; c1.tilt = t1;
    }

    // De-emphasis, DC blocker and Tone on the wet signal, and the loop's tap.
    void processWet(float (*wet)[kSub], int n)
    {
        Channel& c0 = ch_[0];
        Channel& c1 = ch_[1];
        if (emphActive_)
        {
            flare::RampedFirstOrder d0 = c0.deemph, d1 = c1.deemph;
            if (emphRamping_)
                for (int i = 0; i < n; ++i) { wet[0][i] = d0.process<true>(wet[0][i]); wet[1][i] = d1.process<true>(wet[1][i]); }
            else
                for (int i = 0; i < n; ++i) { wet[0][i] = d0.process<false>(wet[0][i]); wet[1][i] = d1.process<false>(wet[1][i]); }
            c0.deemph = d0; c1.deemph = d1;
        }
        if (toneLpOn_) toneLoop<true>(wet, n);
        else toneLoop<false>(wet, n);
        if (loopActive_)
        {
            float ig0[kSub], ig1[kSub], fd[kSub];
            fill(invG_[0], ig0, n);
            fill(invG_[1], ig1, n);
            fill(loopFade_, fd, n);
            const float lk = loopLpCoeff_;
            float l0 = c0.loopLp, l1 = c1.loopLp;
            for (int i = 0; i < n; ++i)
            {
                l0 += lk * (wet[0][i] * ig0[i] - l0);
                l1 += lk * (wet[1][i] * ig1[i] - l1);
                c0.loop.write(fd[i] * kLoopCeiling * softClip(l0 * kInvLoopCeiling));
                c1.loop.write(fd[i] * kLoopCeiling * softClip(l1 * kInvLoopCeiling));
            }
            c0.loopLp = l0; c1.loopLp = l1;
        }
        else
        {
            invG_[0].land(n);
            invG_[1].land(n);
            loopFade_.land(n);
        }
        // The alignment, after the loop's tap (the loop's length counts the path without it):
        // the wet becomes a whole-sample delay, the latency, at every frequency.
        float va[kSub];
        fill(voiceAp_, va, n);
        flare::WetAlign al0 = c0.align, al1 = c1.align;
        for (int i = 0; i < n; ++i)
        {
            wet[0][i] = al0.process(wet[0][i], va[i]);
            wet[1][i] = al1.process(wet[1][i], va[i]);
        }
        c0.align = al0; c1.align = al1;
    }

    void processStereo(float (*x)[kSub], int n)
    {
        float dry[kChannels][kSub];
        std::memcpy(dry, x, sizeof(dry));

        // Feedback, read before anything is written this sub-block. The loop is longer than a
        // sub-block, so every sample it needs was written already.
        float fbs[kChannels][kSub];
        if (loopActive_)
        {
            float gain[kSub], del[kSub];
            fill(fbGain_, gain, n);
            fill(loopDelay_, del, n);
            for (int ch = 0; ch < kChannels; ++ch)
                for (int i = 0; i < n; ++i) fbs[ch][i] = gain[i] * ch_[ch].loop.read(del[i] - 1.0f - (float)i);
        }
        else
        {
            fbGain_.land(n);
            loopDelay_.land(n);
        }

        float wF[kSub], wL[kSub], wH[kSub];
        fill(bandRamp_[0], wF, n); fill(bandRamp_[1], wL, n); fill(bandRamp_[2], wH, n);
        float mx[kSub], og[kSub];
        fill(mixRamp_, mx, n);
        fill(outGain_, og, n);
        float cin[kChannels][kSub], clean[kChannels][kSub];
        processInput(dry, fbs, wF, wL, wH, mx, cin, clean, n);

        // The circuits: every one with weight, crossfaded.
        float wet[kChannels][kSub];
        bool first = true;
        for (int k = 0; k < kNumCircuits; ++k)
        {
            Ramp& wr = wRamp_[k];
            if (wr.value <= 0.0f && wr.step <= 0.0f) { wr.land(n); continue; }
            if (first && wr.value >= 1.0f && wr.step == 0.0f)   // the only one: no crossfade
            {
                runCircuitK(k, cin, wet, n);
                wr.land(n);
                first = false;
                continue;
            }
            float yk[kChannels][kSub], w[kSub];
            runCircuitK(k, cin, yk, n);
            fill(wr, w, n);
            for (int ch = 0; ch < kChannels; ++ch)
                for (int i = 0; i < n; ++i) wet[ch][i] = (first ? 0.0f : wet[ch][i]) + w[i] * yk[ch][i];
            first = false;
        }
        if (first) std::memset(wet, 0, sizeof(wet));
        for (int k = 0; k < kNumCircuits; ++k)   // a circuit that faded out starts cold next time
            if (weight_[k] <= 0.0f && wRamp_[k].value <= 0.0f && wRamp_[k].step == 0.0f && cc_[k][0].outMs != 0.0f)
                for (CircuitChannel& c : cc_[k]) c.clear();

        processWet(wet, n);

        // The dry path: what goes round the circuit (processInput's `clean`), only delayed, by the
        // latency in whole samples, so it is the input itself. Mix is applied before the delay (a
        // few samples, under a ramp tens of milliseconds long), so one delay carries the unmixed
        // share and the band left clean together. It is written every block and read while Mix
        // is under 100 % or a band is left clean.
        for (int ch = 0; ch < kChannels; ++ch)
            for (int i = 0; i < n; ++i) ch_[ch].dry.write(clean[ch][i]);
        if (!dryActive_)
        {
            for (int ch = 0; ch < kChannels; ++ch)
                for (int i = 0; i < n; ++i) x[ch][i] = wet[ch][i] * og[i];
            return;
        }
        for (int ch = 0; ch < kChannels; ++ch)
            for (int i = 0; i < n; ++i) x[ch][i] = (ch_[ch].dry.tap(latency_ + n - 1 - i) + wet[ch][i] * mx[i]) * og[i];
    }

    // ---- state -------------------------------------------------------------------------

    Channel ch_[kChannels];
    CircuitChannel cc_[kNumCircuits][kChannels];
    flare::TubeCurve tube_;
    flare::RectifyCurve rect_;
    float shredRel_ = 0.001f;
    flare::SlewSat slewSat_;
    flare::KneeSide diode_ = [] { flare::KneeSide k; k.set(1.0f, 0.45f); return k; }();
    float sr_ = 44100.0f;
    bool fresh_ = true;
    mpc::Transport transport_;
    int samplePos_ = 0;

    ControlSmoother drive_, bias_, char_, tone_, emph_, mix_, out_, fb_, stereo_, autoGain_, lowCutN_, xoverN_, loopT_, loopT2_;
    ControlSmoother depth_[8];

    float weight_[kNumCircuits] = {1.0f};
    Ramp wRamp_[kNumCircuits];
    float xfadeStep_ = 0.02f, bandStep_ = 0.02f;
    float bandW_[3] = {1.0f, 0.0f, 0.0f};
    Ramp bandRamp_[3];
    bool bandActive_ = false;

    flare::Svf::Coefs lowCutCoefs_, xoverCoefs_, toneCoefs_[kChannels];
    bool lowCutOn_ = false;
    float lowCutKey_ = -1.0f, xoverKey_ = -1.0f, toneKey_[kChannels] = {-2.0f, -2.0f}, toneGain_[kChannels] = {1.0f, 1.0f}, toneLowGain_[kChannels] = {1.0f, 1.0f};
    Ramp toneLow_[kChannels], toneHigh_[kChannels], toneMix_[kChannels];
    bool toneLpOn_ = false;
    float cacheNorm_[kNumParams] = {}, cachePlain_[kNumParams] = {};
    float envKey_ = -1.0f, envRel_ = 0.01f, envAtk_ = 0.5f;
    float driveKey_[kChannels] = {-1.0f, -1.0f}, driveGain_[kChannels] = {1.0f, 1.0f};
    float sagAtk_ = 0.1f, sagRel_ = 0.01f, dragAtk_ = 0.3f, dragRel_ = 0.01f;
    float tiltCoeff_ = 0.1f, loopLpCoeff_ = 0.5f, voiceCoeff_[kNumCircuits] = {};
    float emphKey_ = -2.0f;
    bool emphRamping_ = false, emphActive_ = false;

    float lfoPhase_ = 0.0f, lfoFrom_[2] = {}, lfoTo_[2] = {}, lfoOut_[2] = {}, lfoSmooth_ = 0.1f, lfoGlideSmooth_ = 0.01f, lfoGlide_ = 0.0f;
    int lfoShapeKey_ = -1;
    bool lfoSyncKey_ = false;
    Xorshift32 lfoRng_[2];

    Ramp fbGain_, fbInput_, loopDelay_, invG_[kChannels], loopFade_;
    float loopFadeStep_ = 0.002f, duck_ = 1.0f, duckStep_ = 0.002f;
    bool loopRetune_ = false, ran_ = false;
    bool loopActive_ = false;

    Ramp mixRamp_, outGain_, voiceAp_;
    bool dryActive_ = false;
    int latency_ = flare::kAlignDelay + 1;
    float voiceAlign_[kNumCircuits] = {};   // per circuit: the Thiran delay that makes its voicing whole

    float subPeak_[kChannels] = {}, inPeak_ = 0.0f, outPeak_ = 0.0f, heatPeak_ = 0.0f, motionViz_ = 0.5f;
    peacock::VizValue vizIn_, vizHeat_, vizOut_, vizMotion_;

    peacock::Dice dice_;
    uint32_t frames_ = 0;   // samples processed: varies each roll
};

MPC_PLUGIN_ENTRY(Flare)
