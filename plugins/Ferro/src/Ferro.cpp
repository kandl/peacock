// Ferro.cpp - Peacock Ferro: a tape machine for the MPC.
//
// SPDX-License-Identifier: MIT
//
// Signal flow, per channel (docs/DESIGN.md, Ferro):
//
//   in -> Drive -> record pre-emphasis (first-order high shelf: highs reach the tape hotter)
//      -> 2x oversampled saturation:
//           halfband up -> ADAA droop compensation -> + bias offset (asymmetry: even harmonics)
//           -> TapeCurve with ADAA (soft knee, ceiling 1) -> signal-dependent lag (the deeper
//           into the curve, the lower its cutoff: hysteresis-like softening of highs)
//           -> halfband down
//      -> playback de-emphasis (the exact inverse shelf) -> DC blocker
//      -> head bump (peak) and a dip one octave above -> machine HF loss (2nd-order low pass)
//      -> wow and flutter (Hermite-read delay: wow sine + flutter sine + slow random drift,
//         L/R slightly decorrelated)
//      -> age (smooth dropouts that take the highs first, static HF shelf, level wander,
//         crinkle bursts)
//      -> hiss (pink noise coloured per machine) -> tone tilt -> auto gain
//      -> mix with the dry signal (delayed and allpassed to line up with the wet path)
//      -> output gain
//
// Everything that differs between machines is data: kMachines in ferro_dsp.h. A working copy
// of the selected row glides toward a newly selected one, so a machine change never clicks.
//
// Control rate: every 32 samples (kSub) the plugin advances its smoothers, glides, random
// events and coefficients; inside a sub-block every gain and coefficient ramps linearly.
// So the sound does not depend on the host block size, and nothing zippers.

#include "mpc_plugin.h"
#include "dsp/biquad.h"
#include "dsp/math.h"
#include "dsp/noise.h"
#include "dsp/onepole.h"
#include "ferro_dsp.h"
#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/units.h"

#include <cmath>
#include <cstring>
#include <utility>

namespace {

using namespace mpc::dsp;
using ferro::kMachines;
using ferro::MachineModel;

enum ParamIndex
{
    kOut = 0,     // Output, dB
    kDrive,       // Drive into the tape, dB
    kMix,         // dry/wet, %
    kMachine,     // 30 IPS, 15 IPS, 7.5 IPS, Cassette, VHS
    kBias,        // -100 (under-biased: gritty, bright) .. +100 (over-biased: soft, dark), %
    kWow,         // slow pitch wobble, %
    kFlutter,     // fast pitch wobble, %
    kHiss,        // tape hiss, % (100 % is about -48 dBFS)
    kAge,         // dropouts, HF loss, crinkle, %
    kTone,        // tilt EQ, -100 darker .. +100 brighter, %
    kBump,        // head bump amount, % (50 % = the machine's nominal bump)
    kAutoGain,    // keep the loudness steady while Drive changes
    kVizVu,       // viz: output VU
    kVizSat,      // viz: saturation depth
    kDice,        // the Dice button (momentary): a random patch
    kDiceMode,    // what Dice rolls: All, Sound, Motion, Nudge
    kNumParams
};

constexpr int kSub = 32;              // control-rate period, samples
constexpr int kChannels = 2;
constexpr int kDryPrime = 192;        // samples the dry allpass runs over when the dry path wakes

// Gain staging. A 0 dBFS peak at Drive 0 reaches the curve at 0.7, where it bends by ~1 dB.
constexpr float kCurveCal = 0.7f;
// ADAA averages adjacent samples, a gentle low pass in the linear region; this 3-tap FIR at the
// 2x rate undoes it to within 0.1 dB up to 18 kHz (tests: analysis in README).
constexpr float kAdaaComp = 0.16f;
// Low-frequency delay of the wet path that is not an allpass: the FIR (1 sample at 2x) and
// ADAA (half a sample at 2x). The halfband pair itself is matched exactly by DryAllpass.
constexpr float kWetDelay = 0.75f;
// Envelope of y^2 that steers the lag: one pole at 300 Hz at the 2x rate (88.2 kHz).
constexpr float kLagEnvelope = 0.02114f;   // 1 - exp(-2 pi 300 / 88200)
// Hiss reference: pink noise RMS ~0.24 scaled to -48 dBFS.
constexpr float kHissRef = 0.00398f / 0.24f;
// Auto Gain. With it off, the wet loudness changes by Drive (the curve is unity gain in its
// linear region) plus a compression loss C <= 0. C depends on how hard the curve is hit: the
// effective drive e = Drive - headroomDb - 3.01 * bias + 0.3 * (emphDb - 6) (the knee moves
// 3.01 dB per unit of bias; record pre-emphasis pushes the highs of drums into the curve
// earlier). Measured on the drums input of tools/render for 5 machines and 3 biases, C(e) is
// one curve to within 0.39 LU (tests/autogain_fit.py). The makeup is -Drive - C(e).
constexpr int kCompPoints = 16;
constexpr float kCompFirstDb = -6.0f, kCompStepDb = 3.0f;
constexpr float kCompDb[kCompPoints] = {-0.00f, -0.06f, -0.12f, -0.25f, -0.50f, -0.96f, -1.76f, -2.88f,
                                        -4.50f, -6.16f, -8.29f, -10.32f, -12.88f, -15.09f, -18.39f, -19.10f};
constexpr float kCompEmphasis = 0.3f;

float autoGainDb(float driveDb, float bias, const MachineModel& m)
{
    const float e = driveDb - m.headroomDb - 3.01f * bias + kCompEmphasis * (m.emphDb - 6.0f);
    const float pos = clamp((e - kCompFirstDb) / kCompStepDb, 0.0f, (float)(kCompPoints - 1));
    const int i = (int)pos >= kCompPoints - 1 ? kCompPoints - 2 : (int)pos;
    const float t = pos - (float)i;
    return -driveDb - (kCompDb[i] + t * (kCompDb[i + 1] - kCompDb[i]));
}

// A one-pole smoother advanced once per sub-block; snaps when close so it settles exactly.
struct ControlSmoother
{
    float value = 0.0f;
    float coeff = 1.0f;   // for one full sub-block
    void setTime(float ms, double sr) { coeff = 1.0f - std::exp(-(float)kSub / (ms * 0.001f * (float)sr)); }
    float follow(float target, int n)
    {
        value += coeff * (float)n * (1.0f / (float)kSub) * (target - value);
        if (std::fabs(target - value) < 1.0e-6f * (1.0f + std::fabs(target))) value = target;
        return value;
    }
};

// Two one-pole smoothers in series: a critically damped glide whose slope starts at zero.
// The wow/flutter delay amplitudes use it, because the base delay follows them: a one-pole
// would move the base delay at full speed the moment a knob moves, which is a pitch step.
struct GlideSmoother
{
    ControlSmoother a, b;
    void setTime(float ms, double sr) { a.setTime(ms, sr); b.setTime(ms, sr); }
    void snap(float v) { a.value = b.value = v; }
    float follow(float target, int n) { return b.follow(a.follow(target, n), n); }
};

// A value that ramps linearly across one sub-block.
struct Ramp
{
    float value = 0.0f, step = 0.0f;
    void to(float target, int n) { step = (target - value) / (float)n; }
    void snap(float v) { value = v; step = 0.0f; }
    float next() { value += step; return value; }
};

// The base-rate equivalent of the linear halfband up+down chain: the six allpass stages of
// both branches in series. Run on the dry signal so dry and wet line up at every frequency.
struct DryAllpass
{
    float x[ferro::kHalfbandCoefs] = {}, y[ferro::kHalfbandCoefs] = {};
    void reset() { std::memset(x, 0, sizeof(x)); std::memset(y, 0, sizeof(y)); }
    float process(float s)
    {
        for (int i = 0; i < ferro::kHalfbandCoefs; ++i)
        {
            const float out = (s - y[i]) * ferro::kHalfband[i] + x[i];
            x[i] = s;
            y[i] = out;
            s = out;
        }
        return s;
    }
};

// Age events shared by both channels: dropouts, crinkle bursts, level wander.
struct AgeEvents
{
    Xorshift32 rng{0xA6EDu};
    ferro::SmoothRandom wander;
    float drop = 0.0f, dropTarget = 0.0f, dropAtk = 1.0f, dropRel = 1.0f, dropSkew = 1.0f;
    int dropHold = 0;
    bool dropLeft = true;       // which channel takes the full depth (the other gets dropSkew)
    float crinkle = 0.0f;
    int crinkleHold = 0;
    float wanderValue = 0.0f;

    void reset(float controlRate)
    {
        rng.reseed(0xA6EDu);
        wander.configure(0x5EEDu, 3.0f, controlRate, 300);
        drop = dropTarget = crinkle = wanderValue = 0.0f;
        dropHold = crinkleHold = 0;
    }
    bool idle() const { return drop == 0.0f && crinkle == 0.0f && dropHold <= 0 && crinkleHold <= 0; }

    void step(float age, int n, float sr)
    {
        const float dt = (float)n / sr;
        // Dropouts: rate grows with age squared (age 30 %: one every ~4 s; 100 %: ~3 per second).
        if (dropHold > 0)
        {
            dropHold -= n;
            if (dropHold <= 0) dropTarget = 0.0f;
        }
        else if (age > 0.0f && dropTarget == 0.0f && rng.nextFloat() < 3.0f * age * age * dt)
        {
            const float r = rng.nextFloat();
            dropTarget = (0.25f + 0.75f * rng.nextFloat()) * (0.4f + 0.6f * age);
            dropHold = (int)((0.02f + 0.2f * r * r) * sr);                     // 20..220 ms, mostly short
            dropAtk = 1.0f - std::exp(-(float)kSub / ((0.003f + 0.007f * rng.nextFloat()) * sr));
            dropRel = 1.0f - std::exp(-(float)kSub / ((0.012f + 0.03f * rng.nextFloat()) * sr));
            dropSkew = 0.65f + 0.35f * rng.nextFloat();
            dropLeft = rng.nextFloat() < 0.5f;
        }
        const float c = (dropTarget > drop ? dropAtk : dropRel) * (float)n / (float)kSub;
        drop += c * (dropTarget - drop);
        if (dropTarget == 0.0f && drop < 1.0e-4f) drop = 0.0f;

        // Crinkle bursts: short stretches of crackle, rarer than dropouts.
        if (crinkleHold > 0) crinkleHold -= n;
        else if (age > 0.0f && rng.nextFloat() < 1.5f * age * age * dt)
            crinkleHold = (int)((0.03f + 0.09f * rng.nextFloat()) * sr);
        const float ct = crinkleHold > 0 ? age : 0.0f;
        crinkle += 0.25f * (float)n / (float)kSub * (ct - crinkle);
        if (ct == 0.0f && crinkle < 1.0e-4f) crinkle = 0.0f;

        wanderValue = wander.step();
    }
    float depth(int ch) const { return drop * ((ch == 0) == dropLeft ? 1.0f : dropSkew); }
};

// Record path of one channel: pre-emphasis and the 2x oversampled curve.
struct Record
{
    ferro::RampedFirstOrder emph;
    ferro::Halfband2x up, down;
    float fir1 = 0.0f, fir2 = 0.0f;   // ADAA droop compensation memory (2x rate)
    float vPrev = 0.0f;               // ADAA: previous curve input
    float lag = 0.0f;                 // hysteresis-like lag state (curve units)
    float depth = 0.0f;               // smoothed y^2: how deep into the curve the signal sits

    // g: gain into the curve, o: bias offset, kd: lag depth. Returns curve units (DC offset
    // still in); tracks the peak curve input in `peak`.
    // The lag is a one-pole low pass whose cutoff falls as the signal goes deeper into the
    // curve: saturated passages lose highs, as on tape. Its coefficient follows y^2 through a
    // 300 Hz envelope, not y^2 itself: a coefficient that swings with every half cycle would be
    // a second, un-anti-aliased nonlinearity (measured: it costs 16 dB of alias rejection).
    template <bool kRamp> FERRO_INLINE float process(float x, float g, float o, float kd, float& peak)
    {
        float s[2];
        up.up(emph.process<kRamp>(x) * g, s[0], s[1]);
        for (float& u : s)
        {
            const float v = (1.0f + 2.0f * kAdaaComp) * fir1 - kAdaaComp * (u + fir2) + o;
            fir2 = fir1;
            fir1 = u;
            const float y = ferro::TapeCurve::adaa(v, vPrev);
            vPrev = v;
            const float av = std::fabs(v);
            peak = av > peak ? av : peak;
            depth += kLagEnvelope * (y * y - depth);
            lag += (1.0f - kd * depth) * (y - lag);
            u = lag;
        }
        return down.down(s[0], s[1]);
    }
    void reset() { emph.reset(); up.reset(); down.reset(); fir1 = fir2 = vPrev = lag = depth = 0.0f; }
};

// Playback path of one channel: de-emphasis, DC blocker, head bump and dip, HF loss.
struct Playback
{
    ferro::RampedFirstOrder deemph;
    DCBlocker dc;
    ferro::RampedBiquad bump, dip, hfLoss;

    template <bool kRamp> FERRO_INLINE float process(float x)
    {
        return hfLoss.process<kRamp>(dip.process<kRamp>(bump.process<kRamp>(dc.process(deemph.process<kRamp>(x)))));
    }
    void reset() { deemph.reset(); dc.reset(); bump.reset(); dip.reset(); hfLoss.reset(); }
};

// Age stage of one channel: a first-order HF shelf whose coefficients ramp per sample (static
// HF loss plus the HF-first part of dropouts), the dropout level dip, and crinkle clicks.
struct AgeStage
{
    ferro::RampedFirstOrder shelf;
    Ramp gain;
    Biquad crinkleBp;
    Xorshift32 crinkleRng{1u};

    void setIdentity()
    {
        shelf.set(ferro::FirstOrder());
        shelf.reset();
        gain.snap(1.0f);
        crinkleBp.reset();
    }
    float process(float x, float crinkleAmp, bool crinkleOn)
    {
        float out = shelf.process<true>(x) * gain.next();
        if (crinkleOn)
        {
            float click = 0.0f;
            if (crinkleAmp > 0.0f && (crinkleRng.next() & 31u) == 0u) click = crinkleAmp * crinkleRng.nextBipolar();
            out += crinkleBp.process(click);
        }
        return out;
    }
};

struct Channel
{
    Record rec;
    Playback play;
    AgeStage age;
    ferro::HermiteDelay wow, dry;
    DryAllpass dryAp;
    ferro::SmoothRandom decorr;
    PinkNoise pink;
    float hissLp = 0.0f;
    float toneLp = 0.0f;

    void clear()
    {
        rec.reset();
        play.reset();
        age.setIdentity();
        wow.reset(); dry.reset(); dryAp.reset();
        pink.reset();
        hissLp = toneLp = 0.0f;
    }
};

} // namespace

class Ferro : public mpc::Plugin
{
public:
    Ferro() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        // The defaults are Init: 15 IPS hit at the middle of Drive's travel, no wow, flutter,
        // hiss or age. A plain tape machine, and the sound the plugin makes when loaded.
        addParam(mpc::floatParam("drive", "Drive", -12.0f, 30.0f, 9.0f, "dB", 1));
        addParam(mpc::floatParam("mix", "Mix", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(mpc::choiceParam("machine", "Machine", {"30 IPS", "15 IPS", "7.5 IPS", "Cassette", "VHS"}, ferro::k15Ips));
        addParam(mpc::floatParam("bias", "Bias", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("wow", "Wow", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("flutter", "Flutter", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("hiss", "Hiss", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("age", "Age", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("tone", "Tone", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("bump", "Head Bump", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(mpc::boolParam("autog", "Auto Gain", true));
        addParam(peacock::vizParam("vvu", "Viz VU"));
        addParam(peacock::vizParam("vsat", "Viz Sat"));
        addParam(mpc::boolParam("dice", "Dice", false));
        addParam(mpc::choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Ferro: parameter count mismatch");

        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = (float)sampleRate;
        controlRate_ = sr_ / (float)kSub;
        // Room for the deepest wow (VHS, 100 %) plus drift and age drift: well under 2048 samples.
        const int maxDelay = (int)(0.045f * sr_);
        for (int ch = 0; ch < kChannels; ++ch)
        {
            Channel& c = ch_[ch];
            c.wow.prepare(maxDelay);
            c.dry.prepare(maxDelay);
            c.play.dc.prepare(sampleRate, 8.0f);
            c.decorr.configure(0xD1CEu + 77u * (uint32_t)ch, 0.6f, controlRate_, 900);
            c.pink.reseed(0x1234567u + 0x9E37u * (uint32_t)ch);
            c.age.crinkleRng.reseed(0xC41Cu + 31u * (uint32_t)ch);
            c.age.crinkleBp.setCoeffs(BiquadCoeffs::bandpass(sampleRate, ch == 0 ? 3200.0f : 3600.0f, 0.8f));
        }
        drive_.setTime(30.0f, sampleRate);
        bias_.setTime(50.0f, sampleRate);
        bumpAmt_.setTime(50.0f, sampleRate);
        mix_.setTime(20.0f, sampleRate);
        // Two 10 ms stages: one 20 ms one-pole started a turn of Output at full speed, a corner
        // in the level that clicked on a quick turn.
        out_.setTime(10.0f, sampleRate);
        tone_.setTime(30.0f, sampleRate);
        hiss_.setTime(50.0f, sampleRate);
        age_.setTime(100.0f, sampleRate);
        autoGain_.setTime(30.0f, sampleRate);
        for (GlideSmoother* g : {&wowAmpS_, &flutterAmpS_, &driftAmpS_}) g->setTime(350.0f, sampleRate);
        machineGlide_ = 1.0f - std::exp(-(float)kSub / (0.06f * sr_));
        toneCoeff_ = 1.0f - std::exp(-2.0f * kPi * 900.0f / sr_);
        hissLpCoeff_ = 1.0f - std::exp(-2.0f * kPi * 3000.0f / sr_);
        vu_.prepare(sampleRate, 0.0f);             // ballistics are in vuMs_ below
        sat_.prepare(sampleRate, 250.0f);
        vuCoeff_ = 1.0f - std::exp(-(float)kSub / (0.065f * sr_));   // 99 % in ~300 ms
        fresh_ = true;
    }

    // The framework calls reset() on resume and after every program change or state load.
    // Only the first call after prepare() clears the audio state; later ones let the
    // smoothers glide to the new settings, so a program change never clicks.
    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
        vu_.reset();
        sat_.reset();
        if (!fresh_) return;
        fresh_ = false;
        for (Channel& c : ch_) c.clear();
        model_ = kMachines[clamp(getInt(kMachine), 0, ferro::kNumMachines - 1)];
        drive_.value = get(kDrive);
        bias_.value = get(kBias) * 0.01f;
        bumpAmt_.value = get(kBump) * 0.01f;
        mix_.value = get(kMix) * 0.01f;
        out_.snap(get(kOut));
        tone_.value = get(kTone) * 0.01f;
        hiss_.value = get(kHiss) * 0.01f;
        age_.value = get(kAge) * 0.01f;
        autoGain_.value = getBool(kAutoGain) ? 1.0f : 0.0f;
        wowOsc_.setPhase(0.0f);
        flutterOsc_.setPhase(0.0f);
        wowRate_.configure(0xB0B0u, 0.3f, controlRate_, 1400);
        drift_.configure(0xD71Fu, 0.5f, controlRate_, 1700);
        events_.reset(controlRate_);
        buzzPhase_ = 0.0f;
        dryActive_ = mix_.value < 1.0f;
        dryPrime_ = false;
        vuMs_ = 0.0f;
        eqValid_ = false;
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
        const int numFrames = ctx.numFrames;
        const float* inL = ctx.inputs != nullptr && ctx.numInputs > 0 ? ctx.inputs[0] : nullptr;
        const float* inR = ctx.inputs != nullptr && ctx.numInputs > 1 && ctx.inputs[1] != nullptr ? ctx.inputs[1] : inL;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 && ctx.outputs[1] != nullptr ? ctx.outputs[1] : nullptr;

        satPeak_ = 0.0f;
        for (int pos = 0; pos < numFrames; pos += kSub)
        {
            const int n = numFrames - pos < kSub ? numFrames - pos : kSub;
            updateControls(n, false);
            float buf[kChannels][kSub];
            for (int i = 0; i < n; ++i)   // read the inputs first: processing is in place
            {
                buf[0][i] = inL != nullptr ? inL[pos + i] : 0.0f;
                buf[1][i] = inR != nullptr ? inR[pos + i] : 0.0f;
            }
            renderModulation(n);
            processStereo(buf, n);
            float sumSq = 0.0f;
            for (int ch = 0; ch < kChannels; ++ch)
                for (int i = 0; i < n; ++i) sumSq += buf[ch][i] * buf[ch][i];
            vuMs_ += vuCoeff_ * (float)n / (float)kSub * (sumSq / (float)(2 * n) - vuMs_);
            for (int i = 0; i < n; ++i)
            {
                outL[pos + i] = buf[0][i];
                if (outR != nullptr) outR[pos + i] = buf[1][i];
            }
        }

        // Viz: VU (-20..+3 VU over 0..1) and saturation depth. 0 VU = -12 dBFS RMS: typical
        // MPC drums (about -16 dBFS RMS) swing around -4..0 VU, and only hot material pins it.
        const float vuDb = 10.0f * std::log10(vuMs_ + 1.0e-12f) + 12.0f;
        vu_.update(*this, kVizVu, (vuDb + 20.0f) / 23.0f, numFrames);
        const float p = satPeak_;
        sat_.update(*this, kVizSat, p > 1.0e-6f ? 1.0f - ferro::TapeCurve::f(p) / p : 0.0f, numFrames);
        dice_.publish(numFrames, sr_, [this](int i) { notifyHostParameterChanged(i); });
        frames_ += (uint32_t)numFrames;
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Ferro";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'l', 'n', 'B');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.tailSamples = 0;   // unknown: hiss runs while Hiss is up, and the wow delay holds up to ~20 ms
        return info;
    }

    // ---- programs and the Dice ---------------------------------------------------------

    // Every program is Init (the parameter defaults) plus what it changes, keyed by parameter,
    // so a row lists only its own sound and cannot be the wrong length. Programs stop before
    // Dice: loading one leaves the Dice Mode the user picked. Names are a category tag and a
    // name, 24 characters at most (tests/check.py names).
    void addPrograms()
    {
        auto program = [this](const char* name, std::initializer_list<std::pair<int, float>> changes) {
            std::vector<float> values((size_t)kDice);
            for (int i = 0; i < kDice; ++i) values[(size_t)i] = param(i).def;
            for (const auto& c : changes)
            {
                if (c.first >= 0 && c.first < kDice) values[(size_t)c.first] = c.second;
                else mpc::log("Ferro: program '%s' sets parameter %d, which programs do not hold", name, c.first);
            }
            addProgram(name, std::move(values));
        };
        const float m30 = ferro::k30Ips, m7 = ferro::k7Ips, mCas = ferro::kCassette, mVhs = ferro::kVhs;
        program("Init", {});
        // BUS: mix bus and master glue
        program("BUS Studio Glue", {{kDrive, 6}, {kWow, 10}, {kFlutter, 10}});
        program("BUS Master 30", {{kMachine, m30}, {kDrive, 4}, {kBias, 10}, {kWow, 4}, {kFlutter, 4}, {kTone, 5},
                                  {kBump, 45}});
        program("BUS Half Inch", {{kDrive, 10}, {kBias, 15}, {kWow, 8}, {kFlutter, 6}, {kTone, -5}, {kBump, 60}});
        program("BUS Soft Knee", {{kMachine, m30}, {kDrive, 12}, {kBias, 35}, {kWow, 5}, {kFlutter, 5}, {kTone, -10},
                                  {kBump, 40}});
        program("BUS Low End Lift", {{kDrive, 7}, {kWow, 6}, {kFlutter, 6}, {kTone, -5}, {kBump, 85}});
        program("BUS Bright Print", {{kDrive, 8}, {kBias, -20}, {kWow, 3}, {kFlutter, 3}, {kTone, 20}, {kBump, 35}});
        program("BUS Warm Night", {{kMachine, m7}, {kDrive, 11}, {kBias, 25}, {kWow, 8}, {kFlutter, 8}, {kTone, -15},
                                   {kBump, 55}});
        program("BUS Parallel Glue", {{kDrive, 16}, {kBias, 10}, {kBump, 60}, {kMix, 50}});
        program("BUS Hot Print", {{kMachine, m30}, {kDrive, 15}, {kBias, -10}, {kWow, 5}, {kFlutter, 5}, {kTone, 5}});
        program("BUS Tight Lows", {{kDrive, 8}, {kBias, -5}, {kTone, 10}, {kBump, 10}});
        // DRUM: drums and loops
        program("DRUM Hot 15", {{kDrive, 14}, {kBias, -15}, {kWow, 12}, {kFlutter, 12}, {kHiss, 8}, {kTone, 10},
                                {kBump, 60}});
        program("DRUM Lo-Fi Drums", {{kMachine, m7}, {kDrive, 18}, {kBias, -30}, {kWow, 5}, {kFlutter, 15},
                                     {kHiss, 10}, {kAge, 10}, {kTone, 15}, {kBump, 80}});
        program("DRUM Kick Thump", {{kMachine, m7}, {kDrive, 12}, {kBias, 10}, {kTone, -10}, {kBump, 95}});
        program("DRUM Snare Crack", {{kMachine, m30}, {kDrive, 16}, {kBias, -45}, {kTone, 25}, {kBump, 30}});
        program("DRUM Smash", {{kDrive, 26}, {kBias, -20}, {kTone, 5}, {kBump, 60}});
        program("DRUM Parallel Smash", {{kDrive, 28}, {kBias, -30}, {kBump, 70}, {kMix, 40}});
        program("DRUM Loop Glue", {{kMachine, m7}, {kDrive, 12}, {kBias, -10}, {kFlutter, 10}, {kHiss, 6}, {kTone, 5},
                                   {kBump, 75}});
        program("DRUM Dusty Break", {{kMachine, mCas}, {kDrive, 15}, {kBias, -10}, {kWow, 8}, {kFlutter, 18},
                                     {kHiss, 18}, {kAge, 15}, {kTone, -20}, {kBump, 70}});
        program("DRUM Boom Bap", {{kMachine, m7}, {kDrive, 17}, {kBias, 20}, {kHiss, 8}, {kTone, -25}, {kBump, 90}});
        program("DRUM Crunch Hats", {{kMachine, m30}, {kDrive, 20}, {kBias, -70}, {kTone, 40}, {kBump, 20}});
        program("DRUM Room Squash", {{kMachine, m7}, {kDrive, 22}, {kBias, -5}, {kFlutter, 6}, {kTone, -5},
                                     {kMix, 70}});
        program("DRUM Soft Transient", {{kDrive, 18}, {kBias, 60}, {kTone, -10}, {kBump, 55}});
        // BASS: bass
        program("BASS Round Body", {{kDrive, 12}, {kBias, 30}, {kTone, -10}, {kBump, 75}});
        program("BASS Sub Bloom", {{kMachine, m30}, {kDrive, 8}, {kBias, 10}, {kTone, -5}, {kBump, 100}});
        program("BASS Growl", {{kMachine, m7}, {kDrive, 22}, {kBias, -40}, {kTone, 15}, {kBump, 60}});
        program("BASS Warm Felt", {{kMachine, mCas}, {kDrive, 10}, {kBias, 40}, {kFlutter, 4}, {kTone, -30},
                                   {kBump, 65}});
        program("BASS Grit Edge", {{kMachine, m30}, {kDrive, 24}, {kBias, -60}, {kTone, 30}, {kBump, 40},
                                   {kMix, 60}});
        program("BASS Boom Tape", {{kDrive, 16}, {kBias, 15}, {kFlutter, 3}, {kTone, -15}, {kBump, 90}});
        program("BASS Dub Tape", {{kMachine, m7}, {kDrive, 14}, {kBias, 35}, {kWow, 8}, {kFlutter, 5}, {kHiss, 5},
                                  {kTone, -35}, {kBump, 85}});
        program("BASS Tight Mid", {{kMachine, m30}, {kDrive, 18}, {kTone, 20}, {kBump, 15}});
        // KEYS: keys, synths and guitars
        program("KEYS EP Warmth", {{kDrive, 14}, {kBias, 40}, {kWow, 18}, {kFlutter, 10}, {kTone, -25}, {kBump, 60}});
        program("KEYS Synth Glue", {{kMachine, m30}, {kDrive, 13}, {kBias, 20}, {kFlutter, 6}, {kBump, 60}});
        program("KEYS Saturated Pad", {{kMachine, m7}, {kDrive, 18}, {kBias, 20}, {kWow, 15}, {kFlutter, 10},
                                       {kTone, -20}});
        program("KEYS Organ Drive", {{kMachine, m7}, {kDrive, 20}, {kBias, -15}, {kWow, 6}, {kFlutter, 12},
                                     {kTone, 10}});
        program("KEYS Piano Bloom", {{kMachine, m30}, {kDrive, 7}, {kBias, 30}, {kWow, 6}, {kFlutter, 3}, {kTone, -5},
                                     {kBump, 65}});
        program("KEYS Guitar Tape", {{kDrive, 15}, {kBias, -35}, {kWow, 5}, {kFlutter, 10}, {kTone, 15},
                                     {kBump, 45}});
        program("KEYS Dark Felt", {{kMachine, mCas}, {kDrive, 10}, {kBias, 50}, {kWow, 12}, {kFlutter, 8}, {kHiss, 6},
                                   {kTone, -40}});
        program("KEYS Bright Air", {{kMachine, m30}, {kDrive, 6}, {kBias, -30}, {kTone, 35}, {kBump, 30}});
        program("KEYS Lead Bite", {{kMachine, m30}, {kDrive, 20}, {kBias, -50}, {kTone, 20}, {kBump, 35},
                                   {kMix, 80}});
        program("KEYS Silk Strings", {{kDrive, 8}, {kBias, 45}, {kWow, 10}, {kFlutter, 4}, {kTone, -10},
                                      {kBump, 40}});
        // VOX: vocals and chops
        program("VOX Vocal Sheen", {{kMachine, m30}, {kDrive, 11}, {kBias, -20}, {kTone, 30}, {kBump, 25},
                                    {kMix, 70}});
        program("VOX Warm Vocal", {{kMachine, m7}, {kDrive, 10}, {kBias, 15}, {kWow, 4}, {kFlutter, 4}, {kBump, 35}});
        program("VOX Old Radio", {{kMachine, mVhs}, {kDrive, 20}, {kBias, -20}, {kHiss, 6}, {kTone, 30},
                                  {kBump, 10}});
        program("VOX Chop Grit", {{kMachine, mCas}, {kDrive, 21}, {kBias, -30}, {kFlutter, 12}, {kTone, 10},
                                  {kBump, 40}});
        program("VOX Tape Double", {{kDrive, 10}, {kWow, 35}, {kFlutter, 20}, {kBump, 40}, {kMix, 50}});
        program("VOX Breath Tame", {{kMachine, m30}, {kDrive, 14}, {kBias, 55}, {kTone, -15}, {kBump, 30}});
        // LOFI: cassette and VHS character
        program("LOFI Cassette Dream", {{kMachine, mCas}, {kDrive, 8}, {kBias, 20}, {kWow, 35}, {kFlutter, 25},
                                        {kHiss, 25}, {kAge, 15}, {kTone, -15}, {kBump, 55}});
        program("LOFI VHS Ghost", {{kMachine, mVhs}, {kDrive, 9}, {kBias, 25}, {kWow, 45}, {kFlutter, 30},
                                   {kHiss, 35}, {kAge, 25}, {kTone, -25}, {kBump, 60}});
        program("LOFI Pocket Player", {{kMachine, mCas}, {kDrive, 12}, {kBias, -10}, {kWow, 25}, {kFlutter, 40},
                                       {kHiss, 20}, {kAge, 10}, {kTone, -5}, {kBump, 45}});
        program("LOFI Mixtape", {{kMachine, mCas}, {kDrive, 11}, {kWow, 10}, {kFlutter, 15}, {kHiss, 45}, {kAge, 30},
                                 {kTone, -25}, {kBump, 65}});
        program("LOFI Boombox", {{kMachine, mCas}, {kDrive, 18}, {kBias, -25}, {kWow, 10}, {kFlutter, 18},
                                 {kHiss, 15}, {kAge, 5}, {kTone, 10}, {kBump, 90}});
        program("LOFI Answer Machine", {{kMachine, mCas}, {kDrive, 20}, {kBias, -40}, {kWow, 20}, {kFlutter, 50},
                                        {kHiss, 40}, {kAge, 40}, {kTone, 30}, {kBump, 0}});
        program("LOFI VHS Rental", {{kMachine, mVhs}, {kDrive, 12}, {kWow, 30}, {kFlutter, 20}, {kHiss, 25},
                                    {kAge, 30}, {kTone, -10}, {kBump, 55}});
        program("LOFI Late Night TV", {{kMachine, mVhs}, {kDrive, 14}, {kBias, 15}, {kWow, 20}, {kFlutter, 15},
                                       {kHiss, 45}, {kAge, 15}, {kTone, -30}, {kBump, 45}});
        program("LOFI Chillhop Tape", {{kMachine, mCas}, {kDrive, 11}, {kBias, 30}, {kWow, 30}, {kFlutter, 15},
                                       {kHiss, 22}, {kAge, 8}, {kTone, -35}, {kBump, 70}});
        program("LOFI Tape Sampler", {{kMachine, m30}, {kDrive, 14}, {kBias, -5}, {kWow, 5}, {kFlutter, 10},
                                      {kHiss, 12}, {kTone, -10}, {kBump, 70}});
        program("LOFI Home Taper", {{kMachine, m7}, {kDrive, 13}, {kBias, 5}, {kWow, 18}, {kFlutter, 22}, {kHiss, 18},
                                    {kAge, 12}, {kTone, -10}, {kBump, 65}});
        program("LOFI Camcorder", {{kMachine, mVhs}, {kDrive, 16}, {kBias, -15}, {kWow, 15}, {kFlutter, 25},
                                   {kHiss, 30}, {kAge, 20}, {kTone, 5}, {kBump, 35}});
        program("LOFI Sun Faded", {{kMachine, mCas}, {kDrive, 7}, {kBias, 45}, {kWow, 20}, {kFlutter, 10},
                                   {kHiss, 15}, {kAge, 35}, {kTone, -45}});
        program("LOFI Clean Cassette", {{kMachine, mCas}, {kDrive, 6}, {kWow, 5}, {kFlutter, 8}, {kHiss, 8}});
        // WARP: wow and flutter as the effect
        program("WARP Wobbly Memory", {{kMachine, mCas}, {kDrive, 6}, {kBias, 10}, {kWow, 80}, {kFlutter, 40},
                                       {kHiss, 20}, {kAge, 35}, {kTone, -20}});
        program("WARP Seasick", {{kMachine, mVhs}, {kDrive, 8}, {kBias, 10}, {kWow, 90}, {kFlutter, 10}, {kHiss, 10},
                                 {kTone, -15}});
        program("WARP Flutter Box", {{kMachine, mCas}, {kDrive, 10}, {kFlutter, 100}, {kHiss, 10}});
        program("WARP Slow Drift", {{kDrive, 7}, {kWow, 70}, {kTone, -5}, {kBump, 55}});
        program("WARP Vibrato Tape", {{kMachine, m7}, {kDrive, 9}, {kBias, 10}, {kWow, 20}, {kFlutter, 80}});
        program("WARP Melted", {{kMachine, mVhs}, {kDrive, 12}, {kBias, 30}, {kWow, 100}, {kFlutter, 60}, {kHiss, 20},
                                {kAge, 30}, {kTone, -30}});
        program("WARP Chorus Tape", {{kMachine, m7}, {kDrive, 9}, {kWow, 55}, {kFlutter, 55}, {kTone, 5},
                                     {kMix, 45}});
        program("WARP Stretched", {{kMachine, mCas}, {kDrive, 10}, {kBias, 20}, {kWow, 100}, {kFlutter, 20},
                                   {kHiss, 12}, {kAge, 15}, {kTone, -10}});
        program("WARP Pitch Sway", {{kMachine, m30}, {kDrive, 6}, {kWow, 100}, {kFlutter, 30}, {kTone, 10}});
        program("WARP Wonky Keys", {{kMachine, m7}, {kDrive, 11}, {kBias, 20}, {kWow, 65}, {kFlutter, 25},
                                    {kHiss, 10}, {kTone, -15}, {kBump, 60}});
        // WORN: old and damaged tape
        program("WORN Broken Deck", {{kMachine, mCas}, {kDrive, 12}, {kBias, -40}, {kWow, 60}, {kFlutter, 70},
                                     {kHiss, 40}, {kAge, 85}, {kTone, -10}, {kBump, 40}});
        program("WORN Attic Reel", {{kDrive, 10}, {kBias, 20}, {kWow, 20}, {kFlutter, 15}, {kHiss, 25}, {kAge, 60},
                                    {kTone, -15}});
        program("WORN Dropouts", {{kMachine, m7}, {kDrive, 8}, {kWow, 10}, {kFlutter, 10}, {kHiss, 10}, {kAge, 80}});
        program("WORN Chewed Tape", {{kMachine, mCas}, {kDrive, 16}, {kBias, -25}, {kWow, 45}, {kFlutter, 45},
                                     {kHiss, 30}, {kAge, 100}, {kTone, -20}, {kBump, 45}});
        program("WORN Hiss Bath", {{kDrive, 9}, {kWow, 8}, {kFlutter, 8}, {kHiss, 100}, {kAge, 10}});
        program("WORN Basement Find", {{kMachine, m7}, {kDrive, 14}, {kBias, 30}, {kWow, 25}, {kFlutter, 20},
                                       {kHiss, 45}, {kAge, 55}, {kTone, -35}, {kBump, 70}});
        program("WORN Archive Dub", {{kMachine, m30}, {kDrive, 11}, {kBias, 10}, {kWow, 10}, {kFlutter, 12},
                                     {kHiss, 35}, {kAge, 45}, {kTone, -10}, {kBump, 40}});
        program("WORN Last Copy", {{kMachine, mVhs}, {kDrive, 18}, {kBias, -30}, {kWow, 40}, {kFlutter, 35},
                                   {kHiss, 50}, {kAge, 70}, {kTone, -40}, {kBump, 30}});
        program("WORN Crinkled", {{kMachine, mCas}, {kDrive, 13}, {kWow, 15}, {kFlutter, 30}, {kHiss, 20}, {kAge, 90},
                                  {kTone, 5}, {kBump, 55}});
    }

    // What the Dice may roll and over what range (shared/peacock/dice.h). Motion is what moves
    // the pitch: Wow (with the drift it scales) and Flutter. Sound is the rest of the tape.
    // Never rolled: Output, Mix, Auto Gain, the Viz parameters and the dice's own two.
    // Drive starts at 2 dB, where the tape starts rounding peaks off: below that, a dark Tone
    // and a big Head Bump only add level to a kick. 200 rolls on tests/check.py's input land
    // within -2.0..+2.4 dB of Init's level, the hottest peak 1.6 dB over the input's.
    // Bias and Tone have no rest value: on a Nudge, a rest in mid-range wakes at the range's end.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.pick(kMachine, kDiceSound, {ferro::k30Ips, ferro::k15Ips, ferro::k15Ips, ferro::k7Ips, ferro::k7Ips,
                                      ferro::kCassette, ferro::kCassette, ferro::kVhs});
        d.lin(kDrive, kDiceSound, 2.0f, 18.0f);
        d.lin(kBias, kDiceSound, -50.0f, 50.0f);
        d.lin(kTone, kDiceSound, -35.0f, 30.0f);
        d.lin(kBump, kDiceSound, 25.0f, 75.0f);
        d.lin(kHiss, kDiceSound, 4.0f, 35.0f).rest(0.0f, 0.55f);
        d.lin(kAge, kDiceSound, 5.0f, 50.0f).rest(0.0f, 0.6f);
        d.lin(kWow, kDiceMotion, 3.0f, 60.0f).rest(0.0f, 0.35f);
        d.lin(kFlutter, kDiceMotion, 0.0f, 45.0f);
    }

    // A press of Dice (audio thread). With Auto Gain off, Drive is the level as much as the
    // colour, so a roll leaves it where it was.
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clamp(getInt(kDiceMode), 0, (int)peacock::kNumDiceModes - 1);
        const float drive = getNormalised(kDrive);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        if (!getBool(kAutoGain)) setNormalised(kDrive, drive);
    }

    // ---- control rate -----------------------------------------------------------------

    // Advances smoothers, the machine glide and age events by one sub-block of n samples and
    // sets every per-sample ramp so it lands on the new values at the end of the sub-block.
    void updateControls(int n, bool snap)
    {
        const MachineModel& target = kMachines[clamp(getInt(kMachine), 0, ferro::kNumMachines - 1)];
        if (ferro::distance(model_, target) > 1.0e-5f) ferro::glide(model_, target, snap ? 1.0f : machineGlide_ * (float)n / (float)kSub);
        else model_ = target;

        const float drive = drive_.follow(get(kDrive), n);
        const float bias = bias_.follow(get(kBias) * 0.01f, n);
        const float bumpAmt = bumpAmt_.follow(get(kBump) * 0.01f, n);
        const float mix = mix_.follow(get(kMix) * 0.01f, n);
        const float outDb = out_.follow(get(kOut), n);
        const float tone = tone_.follow(get(kTone) * 0.01f, n);
        const float hiss = hiss_.follow(get(kHiss) * 0.01f, n);
        const float age = age_.follow(get(kAge) * 0.01f, n);
        const float agDb = autoGain_.follow(getBool(kAutoGain) ? 1.0f : 0.0f, n) * autoGainDb(drive, bias, model_);

        // Saturation. Bias b < 0 (under-biased) lowers the knee and shortens the lag: grittier,
        // brighter. b > 0 raises the knee and lengthens the lag: softer, darker. |b| shifts the
        // curve off centre, which adds even harmonics.
        const float knee = std::exp2(0.5f * bias);
        const float headroom = dbToGain(model_.headroomDb);
        const float driveGain = dbToGain(drive);
        const float inGain = driveGain * kCurveCal / (headroom * knee);
        const float offset = 0.25f * bias;
        const float lagHz = 18000.0f * std::exp2(-1.2f * bias);
        satIn_.to(inGain, n);
        satOffset_.to(offset, n);
        satDc_.to(ferro::TapeCurve::f(offset), n);
        satOut_.to(knee * headroom / kCurveCal, n);
        satLag_.to(std::exp(-2.0f * kPi * lagHz / (2.0f * sr_)), n);   // kd: 1 - (one-pole coefficient at lagHz, 2x rate)

        // EQ: recompute coefficients only while something that shapes them is moving.
        const float eqKey[kEqKey] = {model_.emphHz, model_.emphDb, model_.hfLossHz, model_.hfLossQ, model_.bumpHz,
                                     model_.bumpDb, model_.bumpQ, model_.dipDb, bias, bumpAmt};
        if (!eqValid_ || std::memcmp(eqKey, eqKey_, sizeof(eqKey)) != 0)
        {
            std::memcpy(eqKey_, eqKey, sizeof(eqKey));
            eqValid_ = true;
            eqRamping_ = !snap;
            const double sr = (double)sr_;
            ferro::FirstOrder e;
            e.setShelf(sr, model_.emphHz, model_.emphHz * dbToGain(model_.emphDb));
            const float bumpScale = 2.0f * bumpAmt;
            const BiquadCoeffs bump = BiquadCoeffs::peak(sr, model_.bumpHz, model_.bumpQ, model_.bumpDb * bumpScale);
            const BiquadCoeffs dip = BiquadCoeffs::peak(sr, model_.bumpHz * 2.0f, 1.2f, model_.dipDb * bumpScale);
            const BiquadCoeffs lp = BiquadCoeffs::lowpass(sr, ferro::lowpassCornerFor(model_.hfLossHz, model_.hfLossQ) * std::exp2(-0.4f * bias),
                                                            model_.hfLossQ);
            ferro::FirstOrder d;
            d.setInverseOf(e);
            for (Channel& c : ch_)
            {
                if (snap)
                {
                    c.rec.emph.set(e); c.play.deemph.set(d);
                    c.play.bump.set(bump); c.play.dip.set(dip); c.play.hfLoss.set(lp);
                }
                else
                {
                    c.rec.emph.rampTo(e, n); c.play.deemph.rampTo(d, n);
                    c.play.bump.rampTo(bump, n); c.play.dip.rampTo(dip, n); c.play.hfLoss.rampTo(lp, n);
                }
            }
        }
        else if (eqRamping_)   // landed: steady state runs without the ramp
        {
            eqRamping_ = false;
            for (Channel& c : ch_)
            {
                c.rec.emph.land(); c.play.deemph.land();
                c.play.bump.land(); c.play.dip.land(); c.play.hfLoss.land();
            }
        }

        // Wow and flutter, as delay excursions in samples: a pitch deviation of C cents at rate
        // f needs a delay swing of (C / 1731) * sr / (2 pi f). The swings are computed from the
        // target machine and the raw knobs, then glide (GlideSmoother) together with the base
        // delay that makes room for them, so knob moves and machine changes bend the pitch
        // smoothly instead of stepping it.
        const float centsToSamples = sr_ / (1731.234f * 2.0f * kPi);
        wowRateJitter_ = wowRate_.step();
        const float jitter = 1.0f + 0.12f * wowRateJitter_;
        wowOsc_.setFrequency(model_.wowHz * jitter, sr_);
        flutterOsc_.setFrequency(model_.flutterHz, sr_);
        wowOsc_.renormalise();
        flutterOsc_.renormalise();
        const float wowKnob = get(kWow) * 0.01f, flutterKnob = get(kFlutter) * 0.01f, ageKnob = get(kAge) * 0.01f;
        const float wowTo = wowKnob * target.wowCents * centsToSamples / (target.wowHz * jitter);
        const float flutterTo = flutterKnob * target.flutterCents * centsToSamples / target.flutterHz;
        const float driftTo = (wowKnob * target.driftCents + 6.0f * ageKnob) * centsToSamples / 0.3f;
        if (snap) { wowAmpS_.snap(wowTo); flutterAmpS_.snap(flutterTo); driftAmpS_.snap(driftTo); }
        const float wowAmp = wowAmpS_.follow(wowTo, n);
        const float flutterAmp = flutterAmpS_.follow(flutterTo, n);
        const float driftAmp = driftAmpS_.follow(driftTo, n);
        const float decorrAmp = 0.15f * (wowAmp + driftAmp) + 0.5f * flutterAmp;
        wowAmp_.to(wowAmp, n);
        flutterAmp_.to(flutterAmp, n);
        drift_.step();
        driftPos_.to(driftAmp * drift_.s2, n);
        baseDelay_.to(3.0f + wowAmp + flutterAmp + driftAmp + decorrAmp, n);
        for (int ch = 0; ch < kChannels; ++ch) decorr_[ch].to(decorrAmp * ch_[ch].decorr.step(), n);

        // Age: shared events, per-channel depth.
        events_.step(age, n, sr_);
        const bool wasActive = ageActive_;
        ageActive_ = age > 0.0f || !events_.idle();
        if (!ageActive_ && (wasActive || snap))
        {
            for (Channel& c : ch_) c.age.setIdentity();
            crinkleTail_ = 0;
        }
        if (ageActive_)
        {
            for (int ch = 0; ch < kChannels; ++ch)
            {
                Channel& c = ch_[ch];
                const float d = events_.depth(ch);
                const float poleHz = 9000.0f * std::exp2(-2.0f * age) * (1.0f - 0.6f * d);
                const float cutDb = 16.0f * age + 22.0f * d;
                ferro::FirstOrder s;
                s.setShelf((double)sr_, poleHz / dbToGain(-cutDb), poleHz);
                c.age.shelf.rampTo(s, n);
                c.age.gain.to((1.0f - 0.72f * d) * (1.0f + 0.07f * age * events_.wanderValue), n);
            }
            // The crinkle band pass runs during a burst and ~45 ms after it, to ring out.
            if (events_.crinkle > 0.0f) crinkleTail_ = 64;
            else if (crinkleTail_ > 0 && --crinkleTail_ == 0) for (Channel& c : ch_) c.age.crinkleBp.reset();
        }

        // Hiss, tone, levels.
        hissGain_.to(hiss > 0.0f ? kHissRef * dbToGain(model_.hissDb) * hiss * std::sqrt(hiss) : 0.0f, n);
        hissTilt_ = model_.hissTilt;
        hissBuzz_ = model_.hissBuzz;
        toneLow_.to(dbToGain(-5.0f * tone), n);
        toneHigh_.to(dbToGain(5.0f * tone), n);
        wetGain_.to(dbToGain(agDb), n);
        mixRamp_.to(mix, n);
        outGain_.to(dbToGain(outDb), n);
        const bool wantDry = mix < 1.0f || mixRamp_.value < 1.0f;
        if (wantDry && !dryActive_) dryPrime_ = true;
        dryActive_ = wantDry;

        if (snap)
        {
            for (Ramp* r : {&satIn_, &satOffset_, &satDc_, &satOut_, &satLag_, &wowAmp_, &flutterAmp_, &driftPos_,
                            &baseDelay_, &decorr_[0], &decorr_[1], &hissGain_, &toneLow_, &toneHigh_, &wetGain_,
                            &mixRamp_, &outGain_})
                r->snap(r->value + r->step * (float)n);
            for (Channel& c : ch_)
            {
                AgeStage& a = c.age;
                a.gain.snap(a.gain.value + a.gain.step * (float)n);
                a.shelf.land();
            }
        }
    }

    // Shared per-sample modulation for this sub-block: the wow/flutter delay for each channel.
    void renderModulation(int n)
    {
        // Right channel's flutter runs slightly ahead: a small inter-channel time wobble.
        constexpr float kFlutterSkewCos = 0.98877f, kFlutterSkewSin = 0.14944f;   // 0.15 rad
        for (int i = 0; i < n; ++i)
        {
            wowOsc_.step();
            flutterOsc_.step();
            const float base = baseDelay_.next() + driftPos_.next() + wowAmp_.next() * wowOsc_.s;
            const float fa = flutterAmp_.next();
            delay_[0][i] = base + fa * flutterOsc_.s + decorr_[0].next();
            delay_[1][i] = base + fa * (flutterOsc_.s * kFlutterSkewCos + flutterOsc_.c * kFlutterSkewSin) + decorr_[1].next();
            dryDelay_[i] = baseDelay_.value + kWetDelay;
        }
    }

    // ---- audio rate --------------------------------------------------------------------

    // Record (pre-emphasis, 2x oversampled curve), then playback EQ and wow/flutter. kRamp:
    // the EQ coefficients are ramping this sub-block (a machine, bias or bump change).
    template <bool kRamp> FERRO_INLINE void recordAndPlayback(float* x0, float* x1, int n)
    {
        // Record: pre-emphasis, then the 2x oversampled curve.
        {
            Ramp gIn = satIn_, off = satOffset_, dcOff = satDc_, gOut = satOut_, lagK = satLag_;
            Record r0 = ch_[0].rec, r1 = ch_[1].rec;
            float peak = satPeak_;
            for (int i = 0; i < n; ++i)
            {
                const float g = gIn.next(), o = off.next(), kd = lagK.next(), dc = dcOff.next(), go = gOut.next();
                x0[i] = (r0.process<kRamp>(x0[i], g, o, kd, peak) - dc) * go;
                x1[i] = (r1.process<kRamp>(x1[i], g, o, kd, peak) - dc) * go;
            }
            ch_[0].rec = r0;
            ch_[1].rec = r1;
            satPeak_ = peak;
        }

        // Playback EQ, then wow and flutter (the delay is written and read every sample).
        {
            Playback p0 = ch_[0].play, p1 = ch_[1].play;
            ferro::HermiteDelay& w0 = ch_[0].wow;
            ferro::HermiteDelay& w1 = ch_[1].wow;
            for (int i = 0; i < n; ++i)
            {
                w0.write(p0.process<kRamp>(x0[i]));
                w1.write(p1.process<kRamp>(x1[i]));
                x0[i] = w0.read(delay_[0][i]);
                x1[i] = w1.read(delay_[1][i]);
            }
            ch_[0].play = p0;
            ch_[1].play = p1;
        }
    }

    // Both channels run through each stage in the same loop: their recursive filters are
    // independent, so the CPU overlaps them instead of waiting on one chain.
    void processStereo(float (*x)[kSub], int n)
    {
        float dryIn[kChannels][kSub];
        std::memcpy(dryIn, x, sizeof(dryIn));
        float* x0 = x[0];
        float* x1 = x[1];

        if (eqRamping_) recordAndPlayback<true>(x0, x1, n);
        else recordAndPlayback<false>(x0, x1, n);

        // Age: HF-first dropouts and static HF loss (ramped shelf), level dips, crinkle.
        if (ageActive_)
        {
            const float crinkleAmp = 0.03f * events_.crinkle;
            const bool crinkleOn = crinkleTail_ > 0;
            AgeStage a0 = ch_[0].age, a1 = ch_[1].age;
            for (int i = 0; i < n; ++i)
            {
                x0[i] = a0.process(x0[i], crinkleAmp, crinkleOn);
                x1[i] = a1.process(x1[i], crinkleAmp, crinkleOn);
            }
            ch_[0].age = a0;
            ch_[1].age = a1;
        }

        // Hiss: pink noise, tilted per machine; VHS adds a 59.94 Hz head-switching buzz.
        if (hissGain_.value > 0.0f || hissGain_.step != 0.0f)
        {
            Ramp hg = hissGain_;
            float phase = buzzPhase_;
            const float phaseInc = 59.94f / sr_;
            Channel& c0 = ch_[0];
            Channel& c1 = ch_[1];
            for (int i = 0; i < n; ++i)
            {
                phase += phaseInc;
                if (phase >= 1.0f) phase -= 1.0f;
                const float pulse = phase < 0.08f ? 1.0f - phase * 12.5f : 0.0f;
                const float buzz = 1.0f + hissBuzz_ * (6.0f * pulse * pulse - 0.15f);
                const float gain = hg.next() * buzz;
                const float p0 = c0.pink.process(), p1 = c1.pink.process();
                c0.hissLp += hissLpCoeff_ * (p0 - c0.hissLp);
                c1.hissLp += hissLpCoeff_ * (p1 - c1.hissLp);
                x0[i] += gain * (p0 + hissTilt_ * (p0 - c0.hissLp));
                x1[i] += gain * (p1 + hissTilt_ * (p1 - c1.hissLp));
            }
            buzzPhase_ = phase;
        }

        // Tone tilt around 900 Hz and auto gain.
        {
            Ramp tl = toneLow_, th = toneHigh_, wg = wetGain_;
            float lp0 = ch_[0].toneLp, lp1 = ch_[1].toneLp;
            for (int i = 0; i < n; ++i)
            {
                const float gl = tl.next(), gh = th.next(), gw = wg.next();
                lp0 += toneCoeff_ * (x0[i] - lp0);
                lp1 += toneCoeff_ * (x1[i] - lp1);
                x0[i] = (gl * lp0 + gh * (x0[i] - lp0)) * gw;
                x1[i] = (gl * lp1 + gh * (x1[i] - lp1)) * gw;
            }
            ch_[0].toneLp = lp0;
            ch_[1].toneLp = lp1;
        }

        // Dry mix (delayed and allpassed to line up with the wet path) and the output gain.
        {
            Ramp mx = mixRamp_, og = outGain_;
            for (int ch = 0; ch < kChannels; ++ch)
                for (int i = 0; i < n; ++i) ch_[ch].dry.write(dryIn[ch][i]);
            if (dryActive_)
            {
                // The dry path wakes up: run its allpass over the last kDryPrime samples of
                // history first, so it starts in the state it would have had all along (the
                // slowest pole, 0.934, decays to -76 dB in 128 samples). Without this the
                // cold allpass leaves a small tick (measured -78 dBFS above 12 kHz).
                if (dryPrime_)
                {
                    dryPrime_ = false;
                    const float d0 = dryDelay_[0] + (float)(n - 1);
                    for (Channel& c : ch_)
                    {
                        c.dryAp.reset();
                        for (int k = kDryPrime; k > 0; --k) c.dryAp.process(c.dry.read(d0 + (float)k));
                    }
                }
                for (int i = 0; i < n; ++i)
                {
                    const float m = mx.next(), g = og.next();
                    const float d = dryDelay_[i] + (float)(n - 1 - i);
                    const float dry0 = ch_[0].dryAp.process(ch_[0].dry.read(d));
                    const float dry1 = ch_[1].dryAp.process(ch_[1].dry.read(d));
                    x0[i] = (dry0 + (x0[i] - dry0) * m) * g;
                    x1[i] = (dry1 + (x1[i] - dry1) * m) * g;
                }
            }
            else
            {
                for (int i = 0; i < n; ++i)
                {
                    const float g = og.next();
                    x0[i] *= g;
                    x1[i] *= g;
                }
            }
        }

        for (Ramp* r : {&satIn_, &satOffset_, &satDc_, &satOut_, &satLag_, &hissGain_, &toneLow_, &toneHigh_,
                        &wetGain_, &mixRamp_, &outGain_})
            r->value += r->step * (float)n;
    }

    // ---- state -------------------------------------------------------------------------

    Channel ch_[kChannels];
    MachineModel model_ = kMachines[ferro::k15Ips];
    float sr_ = 44100.0f, controlRate_ = 44100.0f / kSub;
    bool fresh_ = true;

    ControlSmoother drive_, bias_, bumpAmt_, mix_, tone_, hiss_, age_, autoGain_;
    GlideSmoother wowAmpS_, flutterAmpS_, driftAmpS_, out_;
    float machineGlide_ = 1.0f;

    Ramp satIn_, satOffset_, satDc_, satOut_, satLag_;
    static constexpr int kEqKey = 10;
    float eqKey_[kEqKey] = {};
    bool eqValid_ = false, eqRamping_ = false;

    ferro::QuadOsc wowOsc_, flutterOsc_;
    ferro::SmoothRandom wowRate_, drift_;
    float wowRateJitter_ = 0.0f;
    Ramp wowAmp_, flutterAmp_, driftPos_, baseDelay_, decorr_[kChannels];
    float delay_[kChannels][kSub] = {};
    float dryDelay_[kSub] = {};

    AgeEvents events_;
    bool ageActive_ = false;
    int crinkleTail_ = 0;

    Ramp hissGain_;
    float hissTilt_ = 0.0f, hissBuzz_ = 0.0f, buzzPhase_ = 0.0f;
    Ramp toneLow_, toneHigh_, wetGain_, mixRamp_, outGain_;
    float toneCoeff_ = 0.1f, hissLpCoeff_ = 0.3f;
    bool dryActive_ = false, dryPrime_ = false;

    float vuMs_ = 0.0f, vuCoeff_ = 0.01f, satPeak_ = 0.0f;
    peacock::VizValue vu_, sat_;

    peacock::Dice dice_;
    uint32_t frames_ = 0;   // samples processed: varies each roll
};

MPC_PLUGIN_ENTRY(Ferro)
