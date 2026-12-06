// Tide - a filter effect that moves, for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Two resonant filters from the shared analog core (the synths' own Ladder, SVF, Scream, plus a
// tuned comb), driven, routed in series, in parallel or one per side, and moved by three sources:
// an LFO, an envelope follower and a slow random drift, spread across the stereo field.
//
// Signal flow (per sample; lanes [A left, A right, B left, B right], tide_dsp.h):
//
//   x         the input pair
//   A lanes   filter A on x                                  (Drive into its nonlinearity)
//   B lanes   filter B on x (Parallel, Stereo) or on A's output (Serial), one sample later
//   wet       Serial: B.  Parallel: (A + B) x 0.707.  Stereo: A on the left, B on the right
//             An Off filter is a wire, and the routing then makes the other filter the whole
//             effect: Parallel with B Off is A alone, Stereo with B Off is A on both sides.
//   out       (dry + (clip(wet) - dry) x Mix) x Output, dry one sample late to match
//
// Latency: one sample. B runs a sample behind A so that the Serial chain fits the same vector
// call; dry and wet are delayed alike, and the plugin reports 1 sample.
//
// Modulation runs at control rate, every 16 samples, and every value it makes moves to its new
// target in a straight line across those 16 samples, so nothing steps:
//
//   log2 cutoff  = log2(Cutoff) -+ Spread / 2 oct (left -, right +)
//                  + LFO x LFO>Cut  + follower x Env>Cut  + drift x Drift>Cut   (octaves)
//   resonance    = Resonance + LFO x LFO>Res + follower x Env>Res + drift x Drift>Res
//
// LFO: one phase in cycles. Lanes read it at offsets: filter B LFO Phase later, the right side
// Spread x 180 degrees later than the left. With Sync on and the transport playing the phase is
// the song position over the division, so the LFO is locked to the bar whatever the block size;
// stopped, it free-runs at the host tempo from where it was. A jump in phase (a relocation, a
// Sync or Division change, a new shape) becomes a 30 ms glide; the output passes two 3 ms poles
// at control rate, which rounds the square's and S&H's steps into short sweeps instead of clicks.
//
// Follower: a peak follower on max(|L|, |R|) of the input with Attack and Release. Its level in
// dB maps to 0..1 over a 36 dB window whose top sits at -48 x Sensitivity dBFS: at 50 % a
// signal at -24 dBFS opens it fully. Positive depths open the filter with the input, negative
// close it (a ducking filter).
//
// Drift: the core's Drift on four lanes, one seed each, at Drift Rate. Spread decides how far
// the left and right lanes wander apart: at 0 both sides of a filter wander as one.
//
// Every parameter is smoothed: cutoffs in octaves (25 ms), resonance, morph, drive and depths
// (20 ms), Spread and LFO Phase (50 ms), Mix and Output (20 ms). Types crossfade over 20 ms and
// Routing over 30 ms (tide::Bank and the routing weights below).
//
// Parameters (order and ids are permanent):
//    0 out     Output       -24..12 dB      master level (the host nudges it on load: harmless)
//    1 mix     Mix          0..100 %        dry/wet
//    2 route   Routing      Serial/Parallel/Stereo
//    3 drive   Drive        0..100 %        input gain x1..x16 into both filters' nonlinearity
//    4 spread  Spread       0..100 %        left/right: cutoffs 1 octave and LFO 180 degrees apart at 100
//    5 typea   Type A       Off, LP 24, LP 12, SVF, Scream, Comb
//    6 cuta    Cutoff A     20..20000 Hz    (the comb's pitch)
//    7 resa    Resonance A  0..100 %
//    8 morpha  Morph A      0..100 %        low-pass end to high side (tide_dsp.h)
//    9..12     Type B, Cutoff B, Resonance B, Morph B
//   13 lsync   LFO Sync     Off/On
//   14 lrate   LFO Rate     0.01..20 Hz
//   15 ldiv    LFO Div      1/16..16/1
//   16 lshape  LFO Shape    Sine, Triangle, Saw Up, Saw Dn, Square, S&H, Drift
//   17 lphase  LFO Phase    0..180 deg      filter B's LFO behind A's
//   18..20     LFO>Cut A, LFO>Cut B (-6..6 oct), LFO>Res (-100..100 %)
//   21 fatk    Attack       0.5..200 ms     the follower
//   22 frel    Release      10..3000 ms
//   23 fsens   Sensitivity  0..100 %
//   24..26     Env>Cut A, Env>Cut B (-6..6 oct), Env>Res (-100..100 %)
//   27 drate   Drift Rate   0.02..5 Hz
//   28..30     Drift>Cut A, Drift>Cut B (-6..6 oct), Drift>Res (-100..100 %)
//   31 vcuta   Viz Cut A    0..1            A's cutoff (log, 20 Hz..20 kHz), 0 when A is Off
//   32 vcutb   Viz Cut B
//   33 vfol    Viz Follow   0..1            the follower's level, fall 300 ms
//   34 vlfo    Viz LFO      0..1            the LFO's phase
//   35 dice    Dice         Off/On          momentary: roll a patch
//   36 dmode   Dice Mode    All..Nudge      what a roll touches

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/smoother.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"

#include "tide_dsp.h"

#include <atomic>
#include <cmath>
#include <initializer_list>
#include <utility>

using namespace mpc::dsp;
using peacock::analog::f4;

namespace {

enum ParamIndex
{
    kOut = 0, kMix, kRoute, kDrive, kSpread,
    kTypeA, kCutA, kResA, kMorphA,
    kTypeB, kCutB, kResB, kMorphB,
    kLfoSync, kLfoRate, kLfoDiv, kLfoShape, kLfoPhase, kLfoCutA, kLfoCutB, kLfoRes,
    kAttack, kRelease, kSens, kEnvCutA, kEnvCutB, kEnvRes,
    kDriftRate, kDriftCutA, kDriftCutB, kDriftRes,
    kVizCutA, kVizCutB, kVizFollow, kVizLfo,
    kDice, kDiceMode,
    kNumParams,
    kNumSoundParams = kVizCutA    // what a program carries
};
static_assert(kVizCutA == 31 && kDice == 35 && kNumParams == 37, "DESIGN.md order");

enum Routing { kSerial = 0, kParallel, kStereo, kNumRoutings };

// LFO divisions, in beats (quarter notes). Longer than the SDK's table: a tide turns over bars.
// Whole notes are written 1/1, 2/1 and so on, as the SDK's 17-step list and the shipped plugins do.
struct Div { const char* name; float beats; };
const Div kDivs[] = {
    {"1/16", 0.25f}, {"1/8T", 1.0f / 3.0f}, {"1/8", 0.5f}, {"1/4T", 2.0f / 3.0f}, {"1/8D", 0.75f},
    {"1/4", 1.0f}, {"1/2T", 4.0f / 3.0f}, {"1/4D", 1.5f}, {"1/2", 2.0f}, {"1/2D", 3.0f},
    {"1/1", 4.0f}, {"2/1", 8.0f}, {"4/1", 16.0f}, {"8/1", 32.0f}, {"16/1", 64.0f}};
constexpr int kNumDivs = (int)(sizeof(kDivs) / sizeof(kDivs[0]));
enum
{
    kDiv16 = 0, kDiv8T, kDiv8, kDiv4T, kDiv8D, kDiv4, kDiv2T, kDiv4D, kDiv2, kDiv2D, kDivBar, kDiv2Bars,
    kDiv4Bars, kDiv8Bars, kDiv16Bars
};

constexpr int kCtrl = 16;                      // samples per control tick
constexpr float kMaxHz = 19800.0f;
constexpr float kLog2Min = 4.0f;               // log2(16)
constexpr float kVizLo = 4.321928f, kVizSpan = 9.965784f;   // log2(20), log2(1000): 20 Hz..20 kHz
constexpr float kSpreadOct = 0.5f;             // each side's cutoff offset at Spread 100 %
constexpr float kSpreadTurns = 0.5f;           // the right side's LFO lag at Spread 100 %
constexpr float kParallelGain = 0.7071f;
constexpr float kFollowWindowDb = 36.0f;

std::vector<std::string> divNames()
{
    std::vector<std::string> v;
    for (const Div& d : kDivs) v.push_back(d.name);
    return v;
}

inline int clampIndex(int i, int n) { return i < 0 ? 0 : (i >= n ? n - 1 : i); }

inline float onePoleCoef(float ms, double sr, int n) { return 1.0f - std::exp(-(float)n / (ms * 0.001f * (float)sr)); }

} // namespace

class Tide : public mpc::Plugin
{
public:
    Tide() : mpc::Plugin(makeInfo())
    {
        using mpc::floatParam;
        using mpc::logParam;
        using mpc::boolParam;
        using mpc::choiceParam;
        const std::vector<std::string> types = {"Off", "LP 24", "LP 12", "SVF", "Scream", "Comb"};
        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(floatParam("mix", "Mix", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(choiceParam("route", "Routing", {"Serial", "Parallel", "Stereo"}, kSerial));
        addParam(floatParam("drive", "Drive", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("spread", "Spread", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("typea", "Type A", types, tide::kLp24));
        addParam(logParam("cuta", "Cutoff A", 20.0f, 20000.0f, 1200.0f, "Hz", 0));
        addParam(floatParam("resa", "Resonance A", 0.0f, 100.0f, 25.0f, "%", 0));
        addParam(floatParam("morpha", "Morph A", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("typeb", "Type B", types, tide::kOff));
        addParam(logParam("cutb", "Cutoff B", 20.0f, 20000.0f, 2400.0f, "Hz", 0));
        addParam(floatParam("resb", "Resonance B", 0.0f, 100.0f, 25.0f, "%", 0));
        addParam(floatParam("morphb", "Morph B", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(boolParam("lsync", "LFO Sync", false));
        addParam(logParam("lrate", "LFO Rate", 0.01f, 20.0f, 0.15f, "Hz", 2));
        addParam(choiceParam("ldiv", "LFO Div", divNames(), kDivBar));
        addParam(choiceParam("lshape", "LFO Shape", {"Sine", "Triangle", "Saw Up", "Saw Dn", "Square", "S&H", "Drift"},
                             tide::kSine));
        addParam(floatParam("lphase", "LFO Phase", 0.0f, 180.0f, 90.0f, "deg", 0));
        addParam(floatParam("lcuta", "LFO>Cut A", -6.0f, 6.0f, 1.0f, "oct", 1));
        addParam(floatParam("lcutb", "LFO>Cut B", -6.0f, 6.0f, 1.0f, "oct", 1));
        addParam(floatParam("lres", "LFO>Res", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("fatk", "Attack", 0.5f, 200.0f, 10.0f, "ms", 1));
        addParam(logParam("frel", "Release", 10.0f, 3000.0f, 300.0f, "ms", 0));
        addParam(floatParam("fsens", "Sensitivity", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("fcuta", "Env>Cut A", -6.0f, 6.0f, 0.0f, "oct", 1));
        addParam(floatParam("fcutb", "Env>Cut B", -6.0f, 6.0f, 0.0f, "oct", 1));
        addParam(floatParam("fres", "Env>Res", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("drate", "Drift Rate", 0.02f, 5.0f, 0.2f, "Hz", 2));
        addParam(floatParam("dcuta", "Drift>Cut A", -6.0f, 6.0f, 0.0f, "oct", 1));
        addParam(floatParam("dcutb", "Drift>Cut B", -6.0f, 6.0f, 0.0f, "oct", 1));
        addParam(floatParam("dres", "Drift>Res", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(peacock::vizParam("vcuta", "Viz Cut A"));
        addParam(peacock::vizParam("vcutb", "Viz Cut B"));
        addParam(peacock::vizParam("vfol", "Viz Follow"));
        addParam(peacock::vizParam("vlfo", "Viz LFO"));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Tide: parameter count mismatch");

        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = sampleRate;
        bank_.prepare((float)sampleRate);
        bank_.snap(typeA(), typeB());
        for (int k = 0; k < 4; ++k) drift_.seed(k, 0x7D1Eu + 977u * (uint32_t)k);

        mix_.setTime(20.0f, sampleRate);  mix_.snap(get(kMix) * 0.01f);
        gain_.setTime(20.0f, sampleRate); gain_.snap(dbToGain(get(kOut)));

        // Each of the two poles at half the glide: cutoffs 25 ms, the spread and the follower's
        // window 50 ms, the rest 20 ms.
        const float kCut = onePoleCoef(12.5f, sampleRate, kCtrl), k20 = onePoleCoef(10.0f, sampleRate, kCtrl),
                    k50 = onePoleCoef(25.0f, sampleRate, kCtrl);
        for (int i = 0; i < Controls::kCount; ++i) kc_.v()[i] = k20;
        kc_.logCut[0] = kc_.logCut[1] = kCut;
        kc_.spread = kc_.phase = kc_.sens = k50;
        kGlide_ = 1.0f - onePoleCoef(30.0f, sampleRate, kCtrl);
        // The LFO's edges (Saw, Square, S&H) through two 3 ms poles: about 10 ms from step to
        // settled, a sweep rather than a tick even with resonance in the swing.
        kSlew_ = onePoleCoef(3.0f, sampleRate, kCtrl);
        routeStep_ = (float)kCtrl / (0.03f * (float)sampleRate);
        maxLog_ = std::log2(std::fmin(kMaxHz, 0.45f * (float)sampleRate));
        drift_.setRate(get(kDriftRate), (float)sampleRate / (float)kCtrl);
        driftRateSet_ = get(kDriftRate);
        snapControls();
        lfoPhase_ = 0.0;
        lfoInc_ = 0.0;
        lfoOffset_ = f4{};
        lfoTarget_ = lfoMid_ = lfoOut_ = lfoLanes(lastShape_, 0.0);
        env_ = 0.0f;
        prevX_[0] = prevX_[1] = 0.0f;
        prevOut_ = f4{};
        ctrlLeft_ = 0;
        controlTick(0.0, false);         // the first segment starts where it ends: no ramp from 0
        snapRamps();
        bank_.settleTrims(kCtrl);

        vizCutA_.prepare(sampleRate, 0.0f);
        vizCutB_.prepare(sampleRate, 0.0f);
        vizFollow_.prepare(sampleRate, 300.0f);
        vizLfo_.prepare(sampleRate, 0.0f);
    }

    // Resume, program change, state load. Every value glides to its new target from where it
    // is, and the filters keep their state, so nothing here needs a clear.
    void reset() override
    {
        vizCutA_.reset();
        vizCutB_.reset();
        vizFollow_.reset();
        vizLfo_.reset();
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

        // ----- per block: parameters and timing --------------------------------------------------
        mix_.setTarget(get(kMix) * 0.01f);
        gain_.setTarget(dbToGain(get(kOut)));
        atkCoef_ = 1.0f - std::exp(-1.0f / (get(kAttack) * 0.001f * (float)sr_));
        relCoef_ = 1.0f - std::exp(-1.0f / (get(kRelease) * 0.001f * (float)sr_));
        const float driftRate = get(kDriftRate);
        if (driftRate != driftRateSet_)
        {
            drift_.setRate(driftRate, (float)sr_ / (float)kCtrl);
            driftRateSet_ = driftRate;
        }

        readTargets();
        const bool sync = getBool(kLfoSync);
        const float beats = kDivs[clampIndex(getInt(kLfoDiv), kNumDivs)].beats;
        lfoInc_ = sync ? (double)safeBpm(ctx.transport.bpm) / (60.0 * (double)beats * sr_)
                       : (double)get(kLfoRate) / sr_;
        const bool locked = sync && ctx.transport.playing && ctx.transport.ppqValid;
        const double blockPhase = locked ? ctx.transport.ppqPos / (double)beats : 0.0;

        // ----- per sample, in control segments ------------------------------------------------------
        int i = 0;
        while (i < n)
        {
            if (ctrlLeft_ == 0)
            {
                controlTick(locked ? blockPhase + (double)(i + kCtrl) * lfoInc_ : 0.0, locked);
                ctrlLeft_ = kCtrl;
            }
            const int end = i + (ctrlLeft_ < n - i ? ctrlLeft_ : n - i);
            ctrlLeft_ -= end - i;
            for (; i < end; ++i)
            {
                const float xL = inL[i], xR = inR[i];   // read before writing (in place)
                const float mag = std::fmax(std::fabs(xL), std::fabs(xR));
                env_ += (mag > env_ ? atkCoef_ : relCoef_) * (mag - env_);

                // B's input: the input one sample ago, or A's output one sample ago (Serial).
                const f4 rt = route_.next();          // {serial, -, -, -}
                const float s = rt[0];
                const f4 in = {xL, xR, prevX_[0] + s * (prevOut_[0] - prevX_[0]),
                               prevX_[1] + s * (prevOut_[1] - prevX_[1])};
                const f4 hz = peacock::analog::fastExp2(logCut_.next());
                const f4 y = bank_.process(in, hz, res_.next(), drive_.next(), morph_.next());

                // The wet pair at the previous sample: A's lanes from then, B's from now.
                const f4 both = __builtin_shufflevector(prevOut_, y, 0, 1, 6, 7);
                const f4 p = coef_.next() * both;
                const float wetL = tide::outClip(p[0] + p[2]), wetR = tide::outClip(p[1] + p[3]);

                const float mix = mix_.process(), gain = gain_.process();
                outL[i] = (prevX_[0] + (wetL - prevX_[0]) * mix) * gain;
                outR[i] = (prevX_[1] + (wetR - prevX_[1]) * mix) * gain;
                prevX_[0] = xL;
                prevX_[1] = xR;
                prevOut_ = y;
            }
        }
        if (!locked) lfoPhase_ = std::fmod(lfoPhase_, 65536.0);   // free-running: keep it small

        // ----- per block: visualiser -------------------------------------------------------------------
        const f4 lc = logCut_.cur;
        const f4 present = 1.0f - bank_.offWeight();
        vizCutA_.update(*this, kVizCutA, present[0] * unit(0.5f * (lc[0] + lc[1])), n);
        vizCutB_.update(*this, kVizCutB, present[2] * unit(0.5f * (lc[2] + lc[3])), n);
        vizFollow_.update(*this, kVizFollow, follow_, n);
        vizLfo_.update(*this, kVizLfo, (float)(lfoPhase_ - std::floor(lfoPhase_)), n);
        dice_.publish(n, (float)sr_, [this](int k) { notifyHostParameterChanged(k); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Tide";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 't', 'D', 'e');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.latencySamples = 1;   // filter B runs a sample behind A (see the header)
        info.tailSamples = 0;      // unknown: a resonant comb or ladder can ring
        return info;
    }

    int typeA() const { return clampIndex(getInt(kTypeA), tide::kNumTypes); }
    int typeB() const { return clampIndex(getInt(kTypeB), tide::kNumTypes); }
    static float unit(float log2Hz)
    {
        const float u = (log2Hz - kVizLo) / kVizSpan;
        return u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
    }

    // The smoothed control values, in the units the modulation adds in.
    struct Controls
    {
        float logCut[2], res[2], morph[2], drive, spread, phase, sens;
        float lfo[3], env[3], drift[3];        // depths to Cut A, Cut B (octaves), Res (0..1)

        static constexpr int kCount = 19;
        float* v() { return logCut; }
        const float* v() const { return logCut; }
    };
    static_assert(sizeof(Controls) == Controls::kCount * sizeof(float), "Controls is a flat row of floats");

    Controls targets() const
    {
        Controls t;
        t.logCut[0] = std::log2(get(kCutA));
        t.logCut[1] = std::log2(get(kCutB));
        t.res[0] = get(kResA) * 0.01f;
        t.res[1] = get(kResB) * 0.01f;
        t.morph[0] = get(kMorphA) * 0.01f;
        t.morph[1] = get(kMorphB) * 0.01f;
        t.drive = get(kDrive) * 0.01f;
        t.spread = get(kSpread) * 0.01f;
        t.phase = get(kLfoPhase) * (1.0f / 360.0f);
        t.sens = get(kSens) * 0.01f;
        t.lfo[0] = get(kLfoCutA); t.lfo[1] = get(kLfoCutB); t.lfo[2] = get(kLfoRes) * 0.01f;
        t.env[0] = get(kEnvCutA); t.env[1] = get(kEnvCutB); t.env[2] = get(kEnvRes) * 0.01f;
        t.drift[0] = get(kDriftCutA); t.drift[1] = get(kDriftCutB); t.drift[2] = get(kDriftRes) * 0.01f;
        return t;
    }

    // Once per block: what the control ticks glide to.
    void readTargets()
    {
        t_ = targets();
        shape_ = clampIndex(getInt(kLfoShape), tide::kNumShapes);
        routeI_ = clampIndex(getInt(kRoute), kNumRoutings);
        typeA_ = typeA();
        typeB_ = typeB();
    }

    void snapControls()
    {
        readTargets();
        c_ = m_ = t_;
        for (int k = 0; k < kNumRoutings; ++k) routeW_[k] = k == routeI_ ? 1.0f : 0.0f;
        lastShape_ = shape_;
    }

    void snapRamps()
    {
        logCut_.snap(logCut_.cur + logCut_.inc * (float)kCtrl);
        res_.snap(res_.cur + res_.inc * (float)kCtrl);
        morph_.snap(morph_.cur + morph_.inc * (float)kCtrl);
        drive_.snap(drive_.cur + drive_.inc * (float)kCtrl);
        coef_.snap(coef_.cur + coef_.inc * (float)kCtrl);
        route_.snap(route_.cur + route_.inc * (float)kCtrl);
        lfoMid_ = lfoOut_ = lfoTarget_;
    }

    // One control tick: everything the next 16 samples glide to. `lockedPhase` is the LFO's
    // phase at the end of the segment when the transport drives it.
    void controlTick(double lockedPhase, bool locked)
    {
        // Smooth the parameters at control rate through two one-poles in a row: a glide that
        // starts at full speed puts a kink in the output wherever two settings sound far apart
        // (a ringing low-pass walked toward its band-pass), and two poles start from rest.
        {
            const float* t = t_.v();
            const float* k = kc_.v();
            float* m = m_.v();
            float* c = c_.v();
            for (int i = 0; i < Controls::kCount; ++i)
            {
                m[i] += k[i] * (t[i] - m[i]);
                c[i] += k[i] * (m[i] - c[i]);
            }
        }

        // LFO. Free or stopped, the phase runs on; locked, it is the song position. Any other
        // jump (a relocation, Sync, Division, Shape) is caught by comparing with where the phase
        // would have been, and glides away over 30 ms.
        const double expected = lfoPhase_ + (double)kCtrl * lfoInc_;
        const double phase = locked ? lockedPhase : expected;
        const int shape = shape_;
        const bool jumped = std::fabs(phase - expected) > 1.0e-4 || shape != lastShape_;
        lfoPhase_ = phase;
        lastShape_ = shape;
        const f4 lanes = lfoLanes(shape, phase);
        if (jumped) lfoOffset_ = (lfoTarget_ - lanes);           // keep the sum where it was
        lfoTarget_ = lanes + lfoOffset_;
        lfoOffset_ *= kGlide_;
        lfoMid_ += kSlew_ * (lfoTarget_ - lfoMid_);
        lfoOut_ += kSlew_ * (lfoMid_ - lfoOut_);

        // Follower: dB over a 36 dB window whose top falls with Sensitivity.
        const float top = -48.0f * c_.sens;
        const float lvl = 20.0f * std::log10(env_ + 1.0e-9f);
        float u = (lvl - (top - kFollowWindowDb)) * (1.0f / kFollowWindowDb);
        follow_ = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);

        // Drift: Spread sets how far each filter's two sides wander apart.
        const f4 dr = drift_.next();
        const float mA = 0.5f * (dr[0] + dr[1]), mB = 0.5f * (dr[2] + dr[3]);
        const float sp = c_.spread;
        const f4 drift = {mA + sp * (dr[0] - mA), mA + sp * (dr[1] - mA), mB + sp * (dr[2] - mB),
                          mB + sp * (dr[3] - mB)};

        // Per lane targets.
        const float so = c_.spread * kSpreadOct;
        const f4 base = {c_.logCut[0] - so, c_.logCut[0] + so, c_.logCut[1] - so, c_.logCut[1] + so};
        const f4 dL = {c_.lfo[0], c_.lfo[0], c_.lfo[1], c_.lfo[1]};
        const f4 dE = {c_.env[0], c_.env[0], c_.env[1], c_.env[1]};
        const f4 dD = {c_.drift[0], c_.drift[0], c_.drift[1], c_.drift[1]};
        const f4 logc = tide::clampv(base + lfoOut_ * dL + follow_ * dE + drift * dD, kLog2Min, maxLog_);
        const f4 res0 = {c_.res[0], c_.res[0], c_.res[1], c_.res[1]};
        const f4 res = tide::clampv(res0 + lfoOut_ * c_.lfo[2] + follow_ * c_.env[2] + drift * c_.drift[2], 0.0f, 1.0f);
        const f4 morph = {c_.morph[0], c_.morph[0], c_.morph[1], c_.morph[1]};
        constexpr float inv = 1.0f / (float)kCtrl;
        logCut_.to(logc, inv);
        res_.to(res, inv);
        morph_.to(morph, inv);
        drive_.to(splat4(c_.drive), inv);
        bank_.tick(typeA_, typeB_, c_.drive, kCtrl);

        // Routing weights glide over 30 ms; with how present each filter is they give the four
        // lane gains of the wet pair (see the header).
        const float step = routeStep_;
        for (int k = 0; k < kNumRoutings; ++k)
        {
            const float want = k == routeI_ ? 1.0f : 0.0f, d = want - routeW_[k];
            routeW_[k] += d > step ? step : (d < -step ? -step : d);
        }
        const f4 off = bank_.offWeight();
        const float a = 1.0f - off[0], b = 1.0f - off[2];
        const float both = kParallelGain * a * b, none = 0.5f * (1.0f - a) * (1.0f - b);
        const float pA = a * (1.0f - b) + both + none, pB = b * (1.0f - a) + both + none;
        const float rs = routeW_[kSerial], rp = routeW_[kParallel], rt = routeW_[kStereo];
        const f4 coef = {rp * pA + rt * a, rp * pA + rt * (1.0f - b), rs + rp * pB + rt * (1.0f - a), rs + rp * pB + rt * b};
        coef_.to(coef, inv);
        route_.to(f4{rs, 0.0f, 0.0f, 0.0f}, inv);
    }

    static f4 splat4(float v) { return f4{v, v, v, v}; }

    // The LFO on each lane: A left leads, the right side is Spread x 180 degrees behind, and
    // filter B lags A by LFO Phase on both sides.
    f4 lfoLanes(int shape, double phase) const
    {
        const double side = (double)(c_.spread * kSpreadTurns), bLag = (double)c_.phase;
        return f4{tide::lfoShape(shape, phase), tide::lfoShape(shape, phase - side),
                  tide::lfoShape(shape, phase - bLag), tide::lfoShape(shape, phase - bLag - side)};
    }

    // One program: Init's values with `overrides` on top, so a row names only what differs and
    // always carries every sound parameter. The vector stops before the Viz parameters, which the
    // plugin writes, and before Dice and Dice Mode, so a program change leaves Dice Mode alone.
    void program(const char* name, std::initializer_list<std::pair<int, float>> overrides)
    {
        std::vector<float> v((size_t)kNumSoundParams);
        for (int i = 0; i < kNumSoundParams; ++i) v[(size_t)i] = param(i).def;
        for (const auto& o : overrides)
            if (o.first >= 0 && o.first < kNumSoundParams) v[(size_t)o.first] = o.second;
        addProgram(name, std::move(v));
    }

    void addPrograms();
    void setupDice();
    void takeDice();
    void fixRoll(int mode);
    void setDiced(int param, float v)
    {
        set(param, v);
        dice_.mark(param);
    }

    double sr_ = 44100.0;
    tide::Bank bank_;
    peacock::analog::Drift<f4> drift_;
    tide::Ramp4 logCut_, res_, morph_, drive_, coef_, route_;
    Smoother mix_, gain_;

    Controls c_{}, m_{}, t_{}, kc_{};        // smoothed, first pole, targets, per-control coefficient
    int shape_ = 0, routeI_ = 0, typeA_ = 1, typeB_ = 0;
    float kGlide_ = 0.0f, kSlew_ = 0.0f, routeStep_ = 0.0f, maxLog_ = 14.0f;
    float routeW_[kNumRoutings] = {1.0f, 0.0f, 0.0f};
    double lfoPhase_ = 0.0, lfoInc_ = 0.0;
    f4 lfoTarget_{}, lfoMid_{}, lfoOut_{}, lfoOffset_{};
    int lastShape_ = 0;
    float env_ = 0.0f, follow_ = 0.0f, atkCoef_ = 0.01f, relCoef_ = 0.001f, driftRateSet_ = -1.0f;
    float prevX_[2] = {0.0f, 0.0f};
    f4 prevOut_{};
    int ctrlLeft_ = 0;

    peacock::Dice dice_;
    uint32_t frames_ = 0;         // seeds each roll
    peacock::VizValue vizCutA_, vizCutB_, vizFollow_, vizLfo_;
};

// ---------------------------------------------------------------------------------------- Dice

void Tide::setupDice()
{
    using namespace peacock;
    Dice& d = dice_;
    d.reserve(kNumParams);
    // Sound: what the two filters are.
    d.pick(kRoute, kDiceSound, {kSerial, kSerial, kParallel, kStereo, kStereo});
    d.lin(kDrive, kDiceSound, 0, 45).rest(0, 0.4f);
    d.lin(kSpread, kDiceSound, 0, 80).rest(0, 0.3f);
    d.pick(kTypeA, kDiceSound, {tide::kLp24, tide::kLp24, tide::kLp24, tide::kLp12, tide::kLp12, tide::kSvf,
                                tide::kSvf, tide::kScream, tide::kComb});
    d.log(kCutA, kDiceSound, 180, 4000);
    d.lin(kResA, kDiceSound, 5, 72);
    d.lin(kMorphA, kDiceSound, 0, 100).rest(0, 0.5f);
    d.pick(kTypeB, kDiceSound, {tide::kOff, tide::kOff, tide::kOff, tide::kLp24, tide::kLp12, tide::kSvf, tide::kSvf,
                                tide::kScream, tide::kComb});
    d.log(kCutB, kDiceSound, 250, 6000);
    d.lin(kResB, kDiceSound, 5, 72);
    d.lin(kMorphB, kDiceSound, 0, 100).rest(0, 0.5f);
    // Motion: what moves them.
    d.pick(kLfoSync, kDiceMotion, {0, 1, 1});
    d.log(kLfoRate, kDiceMotion, 0.03f, 3.0f);
    d.pick(kLfoDiv, kDiceMotion, {kDiv8, kDiv4, kDiv2, kDivBar, kDivBar, kDiv2Bars, kDiv2Bars, kDiv4Bars, kDiv8Bars});
    d.pick(kLfoShape, kDiceMotion, {tide::kSine, tide::kSine, tide::kSine, tide::kTri, tide::kSawUp, tide::kSawDown,
                                    tide::kSquare, tide::kSampleHold, tide::kDriftShape, tide::kDriftShape});
    d.pick(kLfoPhase, kDiceMotion, {0, 45, 90, 90, 120, 180});
    d.lin(kLfoCutA, kDiceMotion, -2.5f, 2.5f);
    d.lin(kLfoCutB, kDiceMotion, -2.5f, 2.5f);
    d.lin(kLfoRes, kDiceMotion, -25, 25).rest(0, 0.6f);
    d.log(kAttack, kDiceMotion, 2, 60);
    d.log(kRelease, kDiceMotion, 60, 1500);
    d.lin(kSens, kDiceMotion, 30, 80);
    d.lin(kEnvCutA, kDiceMotion, -3, 4).rest(0, 0.5f);
    d.lin(kEnvCutB, kDiceMotion, -3, 4).rest(0, 0.5f);
    d.lin(kEnvRes, kDiceMotion, -30, 30).rest(0, 0.7f);
    d.log(kDriftRate, kDiceMotion, 0.05f, 1.0f);
    d.lin(kDriftCutA, kDiceMotion, -1.5f, 1.5f).rest(0, 0.4f);
    d.lin(kDriftCutB, kDiceMotion, -1.5f, 1.5f).rest(0, 0.4f);
    d.lin(kDriftRes, kDiceMotion, -20, 20).rest(0, 0.7f);
}

// A press of Dice (audio thread).
void Tide::takeDice()
{
    if (getNormalised(kDice) < 0.5f) return;
    setNormalised(kDice, 0.0f);
    dice_.mark(kDice);
    const int mode = clampIndex(getInt(kDiceMode), (int)peacock::kNumDiceModes);
    dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
    fixRoll(mode);
}

// What no roll may leave behind. It changes only what the mode rolled: a Sound roll fixes the
// sound, a Motion roll the depths.
void Tide::fixRoll(int mode)
{
    const bool sound = mode != peacock::kDiceMotionOnly, motion = mode != peacock::kDiceSoundOnly;
    const int types[2] = {typeA(), typeB()};
    const int resP[2] = {kResA, kResB};

    // Which side of its cutoff a filter passes: -1 below, +1 above, 0 a band round it, 2
    // everything (a comb, the SVF's notch).
    auto side = [this](int type, int morphParam) {
        const float m = get(morphParam) * 0.01f;
        if (type == tide::kComb) return 2;
        if (type == tide::kScream) return m < 0.5f ? -1 : 0;
        if (m < 0.3f) return -1;
        if (m > 0.7f) return 1;
        return type == tide::kSvf ? 2 : 0;
    };
    const int sides[2] = {side(types[0], kMorphA), side(types[1], kMorphB)};

    // A high-pass over 600 Hz, or one its modulation lifts past 1.5 kHz, or a band over 2.5 kHz,
    // empties a mix rather than thinning it: those stay for the programs. A band under 150 Hz is
    // a hum.
    if (sound)
        for (int f = 0; f < 2; ++f)
        {
            if (types[f] == tide::kOff) continue;
            const int p = f == 0 ? kCutA : kCutB;
            const float c = get(p);
            const float up = std::fabs(get(f == 0 ? kLfoCutA : kLfoCutB)) +
                             std::fmax(get(f == 0 ? kEnvCutA : kEnvCutB), 0.0f) +
                             0.5f * std::fabs(get(f == 0 ? kDriftCutA : kDriftCutB));
            float want = c;
            if (sides[f] == 1) want = std::fmax(std::fmin(std::fmin(c, 600.0f), 1500.0f * std::exp2(-up)), 80.0f);
            if (sides[f] == 0) want = std::fmin(std::fmax(c, 150.0f), 2500.0f);
            if (want != c) setDiced(p, want);
        }

    // In Serial, B hears only what A passes: a low-pass into a high-pass above it (or the other
    // way round) leaves next to nothing. Keep at least an octave between the two passbands' edges
    // by moving B's cutoff.
    if (sound && getInt(kRoute) == kSerial && types[0] != tide::kOff && types[1] != tide::kOff)
    {
        const int sa = sides[0], sb = sides[1];
        const float a = get(kCutA);
        float b = get(kCutB);
        if (sa == -1 && sb == 1) b = std::fmin(b, a * 0.5f);          // a band from b up to a
        if (sa == 1 && sb == -1) b = std::fmax(b, a * 2.0f);          // from a up to b
        if (sa == -1 && sb == 0) b = std::fmin(b, a);                 // B's band under A's edge
        if (sa == 1 && sb == 0) b = std::fmax(b, a);
        if (sa == 0 && sb == -1) b = std::fmax(b, a);
        if (sa == 0 && sb == 1) b = std::fmin(b, a);
        if (sa == 0 && sb == 0) b = std::fmin(std::fmax(b, a * 0.5f), a * 2.0f);
        b = std::fmin(std::fmax(b, 40.0f), 16000.0f);
        if (b != get(kCutB)) setDiced(kCutB, b);
    }

    // Resonance plus everything that can add to it stays under the howl (kDiceMaxRes): a roll may
    // touch self-oscillation on a peak of its modulation but never sits in it. A Motion roll
    // scales the three depths to Res down together; a Sound roll lowers the resonance.
    constexpr float kDiceMaxRes = 92.0f;
    const float lfo = std::fabs(get(kLfoRes)), env = std::fmax(get(kEnvRes), 0.0f), drift = std::fabs(get(kDriftRes));
    const float mods = lfo + env + drift;
    float scale = 1.0f;
    for (int f = 0; f < 2; ++f)
    {
        if (types[f] == tide::kOff) continue;
        const float res = get(resP[f]);
        if (res + mods <= kDiceMaxRes) continue;
        if (motion && mods > 0.0f)
            scale = std::fmin(scale, std::fmax(kDiceMaxRes - res, 0.0f) / mods);
        else if (sound)
            setDiced(resP[f], std::fmax(kDiceMaxRes - mods, 5.0f));
    }
    if (scale < 1.0f)
        for (int p : {kLfoRes, kEnvRes, kDriftRes})
            setDiced(p, get(p) * scale);
}

// ---------------------------------------------------------------------------------------- bank

// Init's LFO runs 1 octave into both cutoffs, so a program that wants it still sets both depths
// to 0. Type B is Off in Init: a program that uses B names its type.
void Tide::addPrograms()
{
    constexpr float OFF = tide::kOff, LP24 = tide::kLp24, LP12 = tide::kLp12, SVF = tide::kSvf,
                    SCREAM = tide::kScream, COMB = tide::kComb;
    constexpr float SERIAL = kSerial, PARALLEL = kParallel, STEREO = kStereo;
    constexpr float TRI = tide::kTri, SAWUP = tide::kSawUp, SAWDN = tide::kSawDown,
                    SQUARE = tide::kSquare, SH = tide::kSampleHold, DRIFT = tide::kDriftShape;
    (void)OFF; (void)SERIAL;

    program("Init", {});

    // SWEEP: the LFO moving one filter, slow to quick, free and on the bar.
    program("SWEEP Slow Tide", {{kCutA, 500}, {kResA, 45}, {kLfoSync, 1}, {kLfoDiv, kDiv4Bars}, {kLfoCutA, 2.5f}});
    program("SWEEP Bar Breather", {{kCutA, 900}, {kResA, 55}, {kLfoSync, 1}, {kLfoDiv, kDivBar}, {kLfoShape, TRI},
                                   {kLfoCutA, 2.0f}});
    program("SWEEP Eighth Wobble", {{kTypeA, LP12}, {kCutA, 650}, {kResA, 60}, {kDrive, 25}, {kLfoSync, 1},
                                    {kLfoDiv, kDiv8}, {kLfoCutA, 1.5f}});
    program("SWEEP Half Note Wah", {{kCutA, 900}, {kResA, 62}, {kMorphA, 50}, {kLfoSync, 1}, {kLfoDiv, kDiv2},
                                    {kLfoCutA, 2.0f}, {kOut, -3.5f}});
    program("SWEEP Rising Ramp", {{kCutA, 380}, {kResA, 50}, {kLfoSync, 1}, {kLfoDiv, kDiv2Bars}, {kLfoShape, SAWUP},
                                  {kLfoCutA, 3.0f}});
    program("SWEEP Falling Ramp", {{kTypeA, LP12}, {kCutA, 1500}, {kResA, 42}, {kLfoSync, 1}, {kLfoDiv, kDivBar},
                                   {kLfoShape, SAWDN}, {kLfoCutA, 2.5f}});
    program("SWEEP Slow Notch", {{kTypeA, SVF}, {kCutA, 1000}, {kResA, 50}, {kMorphA, 30}, {kLfoRate, 0.08f},
                                  {kLfoCutA, 2.0f}});
    program("SWEEP Dotted Pump", {{kCutA, 800}, {kResA, 52}, {kLfoSync, 1}, {kLfoDiv, kDiv8D}, {kLfoCutA, 1.8f}});
    program("SWEEP Highpass Lift", {{kCutA, 160}, {kResA, 40}, {kMorphA, 100}, {kLfoSync, 1}, {kLfoDiv, kDiv4Bars},
                                    {kLfoShape, TRI}, {kLfoCutA, 2.5f}, {kOut, -7.5f}});

    // PING: resonance struck by the follower, and combs that ring.
    program("PING Glass Comb", {{kTypeA, COMB}, {kCutA, 440}, {kResA, 75}, {kLfoCutA, 0}, {kMix, 70}, {kOut, 4.5f}});
    program("PING Wooden Comb", {{kTypeA, COMB}, {kCutA, 220}, {kResA, 80}, {kMorphA, 80}, {kLfoCutA, 0}, {kMix, 65}, {kOut, 5}});
    program("PING Ladder Pluck", {{kCutA, 300}, {kResA, 74}, {kLfoCutA, 0}, {kAttack, 1}, {kRelease, 120},
                                  {kSens, 60}, {kEnvCutA, 3.5f}});
    program("PING Acid Snap", {{kCutA, 240}, {kResA, 82}, {kDrive, 35}, {kLfoCutA, 0}, {kAttack, 0.5f}, {kRelease, 80},
                               {kSens, 65}, {kEnvCutA, 4.0f}});
    program("PING Bandpass Tick", {{kCutA, 1000}, {kResA, 68}, {kMorphA, 50}, {kLfoCutA, 0}, {kAttack, 1},
                                   {kRelease, 60}, {kEnvCutA, 2.0f}, {kOut, 5.5f}});
    program("PING Comb Chord", {{kRoute, PARALLEL}, {kTypeA, COMB}, {kCutA, 220}, {kResA, 70}, {kTypeB, COMB},
                                {kCutB, 330}, {kResB, 70}, {kSpread, 30}, {kLfoCutA, 0}, {kLfoCutB, 0}, {kMix, 60}});
    program("PING Tuned Pair", {{kRoute, STEREO}, {kTypeA, COMB}, {kCutA, 196}, {kResA, 75}, {kTypeB, COMB},
                                {kCutB, 294}, {kResB, 75}, {kMorphB, 40}, {kLfoCutA, 0}, {kLfoCutB, 0}, {kMix, 70}});
    program("PING Soft Blip", {{kTypeA, SVF}, {kCutA, 400}, {kResA, 70}, {kLfoCutA, 0}, {kAttack, 1}, {kRelease, 90},
                               {kEnvCutA, 3.0f}});
    program("PING Metal Rain", {{kTypeA, COMB}, {kCutA, 880}, {kResA, 68}, {kLfoSync, 1}, {kLfoDiv, kDiv16},
                                {kLfoShape, SH}, {kLfoCutA, 1.0f}, {kMix, 55}});

    // BREATH: the follower opening the filter slowly, the way air fills a phrase.
    program("BREATH Opening Pad", {{kCutA, 350}, {kResA, 30}, {kLfoCutA, 0.3f}, {kAttack, 60}, {kRelease, 900},
                                   {kSens, 55}, {kEnvCutA, 3.0f}});
    program("BREATH Soft Exhale", {{kTypeA, LP12}, {kCutA, 500}, {kResA, 20}, {kLfoCutA, 0}, {kAttack, 120},
                                   {kRelease, 1500}, {kEnvCutA, 2.5f}, {kDriftCutA, 0.5f}});
    program("BREATH Warm Swell", {{kTypeA, SVF}, {kCutA, 300}, {kResA, 35}, {kDrive, 15}, {kLfoCutA, 0}, {kAttack, 40},
                                  {kRelease, 600}, {kEnvCutA, 3.0f}});
    program("BREATH Air Through", {{kTypeA, SVF}, {kCutA, 120}, {kResA, 30}, {kMorphA, 100}, {kLfoCutA, 0},
                                   {kAttack, 30}, {kRelease, 800}, {kEnvCutA, 2.0f}, {kOut, 5}});
    program("BREATH Lungs", {{kRoute, PARALLEL}, {kCutA, 400}, {kResA, 30}, {kTypeB, LP24}, {kCutB, 1200}, {kResB, 40},
                             {kMorphB, 50}, {kLfoCutA, 0}, {kLfoCutB, 0}, {kAttack, 50}, {kRelease, 700},
                             {kEnvCutA, 2.5f}, {kEnvCutB, 1.5f}});
    program("BREATH Slow Bloom", {{kCutA, 200}, {kResA, 45}, {kLfoCutA, 0}, {kAttack, 150}, {kRelease, 2500},
                                  {kSens, 65}, {kEnvCutA, 4.0f}});
    program("BREATH Sigh", {{kCutA, 450}, {kResA, 35}, {kMorphA, 25}, {kLfoCutA, 0}, {kAttack, 80}, {kRelease, 1100},
                            {kEnvCutA, 2.0f}, {kEnvRes, 30}, {kOut, 8}});
    program("BREATH Dust Lung", {{kTypeA, LP12}, {kCutA, 600}, {kResA, 25}, {kDrive, 20}, {kLfoCutA, 0},
                                 {kAttack, 40}, {kRelease, 700}, {kEnvCutA, 2.0f}, {kDriftRate, 0.3f},
                                 {kDriftCutA, 0.6f}});
    program("BREATH Ghost Vowel", {{kCutA, 700}, {kResA, 60}, {kMorphA, 50}, {kLfoRate, 0.1f}, {kLfoCutA, 0.8f},
                                   {kAttack, 30}, {kRelease, 700}, {kEnvCutA, 1.5f}, {kOut, 5}});

    // DUCK: the follower closing the filter, so the hits carve the sound out of themselves.
    program("DUCK Kick Hollow", {{kCutA, 3000}, {kResA, 30}, {kLfoCutA, 0}, {kAttack, 2}, {kRelease, 250},
                                 {kSens, 60}, {kEnvCutA, -3.5f}});
    program("DUCK Pump Shadow", {{kTypeA, LP12}, {kCutA, 5000}, {kResA, 20}, {kLfoCutA, 0}, {kAttack, 5},
                                 {kRelease, 400}, {kEnvCutA, -4.0f}, {kOut, -3}});
    program("DUCK Dark Dip", {{kTypeA, SVF}, {kCutA, 2000}, {kResA, 40}, {kLfoCutA, 0}, {kAttack, 3}, {kRelease, 180},
                              {kEnvCutA, -3.0f}});
    program("DUCK Bass Lift", {{kCutA, 60}, {kResA, 35}, {kMorphA, 100}, {kLfoCutA, 0}, {kAttack, 2}, {kRelease, 300},
                               {kEnvCutA, 3.0f}, {kOut, -2}});
    program("DUCK Resonant Gasp", {{kCutA, 2500}, {kResA, 65}, {kLfoCutA, 0}, {kAttack, 2}, {kRelease, 220},
                                   {kEnvCutA, -3.0f}, {kEnvRes, -40}});
    program("DUCK Stereo Sway", {{kRoute, STEREO}, {kCutA, 2500}, {kTypeB, LP24}, {kCutB, 2500}, {kSpread, 40},
                                 {kLfoCutA, 0}, {kLfoCutB, 0}, {kAttack, 3}, {kRelease, 350}, {kEnvCutA, -3.0f},
                                 {kEnvCutB, -1.0f}});
    program("DUCK Swallow", {{kRoute, PARALLEL}, {kCutA, 4000}, {kTypeB, LP24}, {kCutB, 900}, {kResB, 55},
                             {kMorphB, 50}, {kLfoCutA, 0}, {kLfoCutB, 0}, {kAttack, 2}, {kRelease, 260},
                             {kEnvCutA, -3.5f}, {kEnvCutB, -1.5f}});
    program("DUCK Tape Choke", {{kTypeA, LP12}, {kCutA, 4000}, {kResA, 30}, {kDrive, 40}, {kLfoCutA, 0}, {kAttack, 1},
                                {kRelease, 120}, {kEnvCutA, -4.0f}});
    program("DUCK Underwater", {{kCutA, 900}, {kResA, 35}, {kLfoCutA, 0}, {kAttack, 8}, {kRelease, 600},
                                {kEnvCutA, -2.5f}, {kDriftRate, 0.15f}, {kDriftCutA, 0.5f}});

    // STEREO: the two filters on the two sides, or one filter spread across them.
    program("STEREO Twin Tides", {{kRoute, STEREO}, {kCutA, 900}, {kResA, 40}, {kTypeB, LP24}, {kCutB, 900},
                                  {kResB, 40}, {kLfoRate, 0.2f}, {kLfoPhase, 180}, {kLfoCutA, 2.0f},
                                  {kLfoCutB, 2.0f}});
    program("STEREO Wide Sweep", {{kCutA, 800}, {kResA, 45}, {kSpread, 100}, {kLfoRate, 0.12f}, {kLfoCutA, 2.0f}});
    program("STEREO Ping Pong Wah", {{kRoute, STEREO}, {kCutA, 1000}, {kResA, 60}, {kMorphA, 50}, {kTypeB, LP24},
                                     {kCutB, 1000}, {kResB, 60}, {kMorphB, 50}, {kLfoSync, 1}, {kLfoDiv, kDiv4},
                                     {kLfoPhase, 180}, {kLfoCutA, 1.5f}, {kLfoCutB, 1.5f}});
    program("STEREO Split Colours", {{kRoute, STEREO}, {kTypeA, SVF}, {kCutA, 700}, {kResA, 40}, {kTypeB, SCREAM},
                                     {kCutB, 1500}, {kResB, 45}, {kMorphB, 100}, {kLfoRate, 0.07f}, {kLfoCutA, 1.0f},
                                     {kLfoCutB, -1.0f}});
    program("STEREO Orbiting", {{kRoute, STEREO}, {kTypeA, LP12}, {kCutA, 1100}, {kResA, 45}, {kTypeB, LP12},
                                {kCutB, 1100}, {kResB, 45}, {kSpread, 50}, {kLfoRate, 0.5f}, {kLfoCutA, 1.5f},
                                {kLfoCutB, 1.5f}});
    program("STEREO Mirror Comb", {{kRoute, STEREO}, {kTypeA, COMB}, {kCutA, 300}, {kResA, 55}, {kTypeB, COMB},
                                   {kCutB, 450}, {kResB, 55}, {kLfoRate, 0.1f}, {kLfoPhase, 180}, {kLfoCutA, 0.5f},
                                   {kLfoCutB, 0.5f}, {kMix, 75}, {kOut, 4}});
    program("STEREO Drift Apart", {{kCutA, 1000}, {kResA, 40}, {kSpread, 80}, {kLfoCutA, 0}, {kDriftRate, 0.15f},
                                   {kDriftCutA, 1.2f}});
    program("STEREO Triplet Swing", {{kRoute, STEREO}, {kCutA, 800}, {kResA, 50}, {kTypeB, LP24}, {kCutB, 1300},
                                     {kResB, 50}, {kLfoSync, 1}, {kLfoDiv, kDiv4T}, {kLfoPhase, 120},
                                     {kLfoCutA, 1.5f}, {kLfoCutB, 1.5f}});
    program("STEREO Wide Notch", {{kTypeA, SVF}, {kCutA, 900}, {kResA, 45}, {kMorphA, 50}, {kSpread, 70},
                                  {kLfoRate, 0.25f}, {kLfoCutA, 1.5f}});

    // DRIFT: the wander, S&H and the Drift shape: filters that do not hold still.
    program("DRIFT Worn Tape", {{kTypeA, LP12}, {kCutA, 2500}, {kResA, 20}, {kDrive, 25}, {kLfoCutA, 0},
                                {kDriftRate, 0.6f}, {kDriftCutA, 0.8f}});
    program("DRIFT Lost Signal", {{kCutA, 1200}, {kResA, 50}, {kLfoCutA, 0}, {kDriftRate, 1.2f}, {kDriftCutA, 1.5f},
                                  {kDriftRes, 25}});
    program("DRIFT Old Radio", {{kCutA, 1200}, {kResA, 40}, {kMorphA, 50}, {kDrive, 40}, {kLfoCutA, 0},
                                {kDriftRate, 0.4f}, {kDriftCutA, 0.8f}});
    program("DRIFT Sample And Hold", {{kCutA, 800}, {kResA, 60}, {kLfoSync, 1}, {kLfoDiv, kDiv16}, {kLfoShape, SH},
                                      {kLfoCutA, 2.0f}});
    program("DRIFT Wandering Comb", {{kTypeA, COMB}, {kCutA, 300}, {kResA, 60}, {kMorphA, 30}, {kLfoCutA, 0},
                                     {kDriftRate, 0.2f}, {kDriftCutA, 0.5f}, {kMix, 70}, {kOut, 4.5f}});
    program("DRIFT Random Steps", {{kTypeA, LP12}, {kCutA, 900}, {kResA, 55}, {kLfoSync, 1}, {kLfoDiv, kDiv8},
                                   {kLfoShape, SH}, {kLfoCutA, 1.5f}, {kLfoRes, 20}});
    program("DRIFT Fog", {{kCutA, 500}, {kResA, 30}, {kLfoRate, 0.3f}, {kLfoShape, DRIFT}, {kLfoCutA, 1.5f},
                          {kDriftCutA, 0.6f}});
    program("DRIFT Unsteady Hand", {{kRoute, STEREO}, {kCutA, 1400}, {kResA, 35}, {kTypeB, SVF}, {kCutB, 1400},
                                    {kResB, 35}, {kSpread, 60}, {kLfoCutA, 0}, {kLfoCutB, 0}, {kDriftRate, 0.8f},
                                    {kDriftCutA, 0.7f}, {kDriftCutB, 0.9f}});
    program("DRIFT Faulty Circuit", {{kTypeA, SCREAM}, {kCutA, 900}, {kResA, 55}, {kLfoCutA, 0}, {kDriftRate, 3.0f},
                                     {kDriftCutA, 1.0f}, {kDriftRes, 30}});

    // SCREAM: the diode filter, driven, swept and struck.
    program("SCREAM Growl", {{kTypeA, SCREAM}, {kCutA, 600}, {kResA, 60}, {kDrive, 40}, {kLfoCutA, 0}});
    program("SCREAM Howl Sweep", {{kTypeA, SCREAM}, {kCutA, 500}, {kResA, 75}, {kLfoRate, 0.2f}, {kLfoCutA, 2.0f}});
    program("SCREAM Band Bite", {{kTypeA, SCREAM}, {kCutA, 1200}, {kResA, 65}, {kMorphA, 100}, {kDrive, 30},
                                 {kLfoCutA, 0}, {kOut, 8}});
    program("SCREAM Acid Shriek", {{kTypeA, SCREAM}, {kCutA, 400}, {kResA, 80}, {kLfoCutA, 0}, {kAttack, 1},
                                   {kRelease, 150}, {kSens, 60}, {kEnvCutA, 3.5f}});
    program("SCREAM Snarl Duck", {{kTypeA, SCREAM}, {kCutA, 2500}, {kResA, 55}, {kLfoCutA, 0}, {kAttack, 2},
                                  {kRelease, 200}, {kEnvCutA, -3.0f}});
    program("SCREAM Two Throats", {{kRoute, PARALLEL}, {kTypeA, SCREAM}, {kCutA, 700}, {kResA, 60}, {kTypeB, SCREAM},
                                   {kCutB, 1800}, {kResB, 60}, {kLfoRate, 0.15f}, {kLfoPhase, 180}, {kOut, -3.5f}});
    program("SCREAM Serial Rage", {{kCutA, 3000}, {kResA, 30}, {kTypeB, SCREAM}, {kCutB, 800}, {kResB, 70},
                                   {kDrive, 50}, {kLfoCutA, 0}, {kLfoCutB, 1.5f}, {kLfoSync, 1}, {kLfoDiv, kDivBar}});
    program("SCREAM Stereo Snarl", {{kRoute, STEREO}, {kTypeA, SCREAM}, {kCutA, 900}, {kResA, 62}, {kTypeB, SCREAM},
                                    {kCutB, 900}, {kResB, 62}, {kLfoSync, 1}, {kLfoDiv, kDiv8}, {kLfoPhase, 180},
                                    {kLfoCutA, 1.2f}, {kLfoCutB, 1.2f}});
    program("SCREAM Choked", {{kTypeA, SCREAM}, {kCutA, 900}, {kResA, 70}, {kMorphA, 60}, {kLfoCutA, 0},
                              {kDriftRate, 0.5f}, {kDriftCutA, 0.7f}, {kDriftRes, 15}, {kOut, 5}});

    // FX: the filters as an effect of their own.
    program("FX Telephone", {{kCutA, 400}, {kResA, 30}, {kMorphA, 100}, {kTypeB, LP24}, {kCutB, 3000}, {kResB, 30},
                             {kDrive, 30}, {kLfoCutA, 0}, {kLfoCutB, 0}, {kOut, 4.5f}});
    program("FX Jet Comb", {{kTypeA, COMB}, {kCutA, 100}, {kResA, 60}, {kLfoRate, 0.08f}, {kLfoShape, TRI},
                            {kLfoCutA, 3.0f}, {kMix, 70}});
    program("FX Formant Talk", {{kRoute, PARALLEL}, {kCutA, 700}, {kResA, 70}, {kMorphA, 50}, {kTypeB, LP24},
                                {kCutB, 1200}, {kResB, 70}, {kMorphB, 50}, {kLfoSync, 1}, {kLfoDiv, kDiv8},
                                {kLfoShape, SH}, {kLfoCutA, 1.0f}, {kLfoCutB, 0.8f}});
    program("FX Notch Phaser", {{kTypeA, SVF}, {kCutA, 1000}, {kResA, 60}, {kMorphA, 50}, {kLfoRate, 0.3f},
                                {kLfoCutA, 2.0f}});
    program("FX Gated Squares", {{kCutA, 300}, {kResA, 50}, {kLfoSync, 1}, {kLfoDiv, kDiv16}, {kLfoShape, SQUARE},
                                 {kLfoCutA, 3.0f}});
    program("FX Singing Ladder", {{kCutA, 440}, {kResA, 100}, {kLfoCutA, 0}, {kMix, 50}});
    program("FX Thin Air", {{kTypeA, SVF}, {kCutA, 1500}, {kResA, 30}, {kMorphA, 100}, {kLfoRate, 0.05f},
                            {kLfoCutA, 0.5f}, {kOut, 5}});
    program("FX Broken Speaker", {{kTypeA, SCREAM}, {kCutA, 1500}, {kResA, 40}, {kMorphA, 100}, {kTypeB, LP12},
                                  {kCutB, 2500}, {kResB, 20}, {kDrive, 80}, {kLfoCutA, 0}, {kLfoCutB, 0}, {kOut, 5.5f}});
    program("FX Sub Underwater", {{kCutA, 250}, {kResA, 40}, {kTypeB, SVF}, {kCutB, 600}, {kMorphB, 50},
                                  {kLfoRate, 0.3f}, {kLfoCutA, 0.5f}, {kLfoCutB, 1.0f}});
}

MPC_PLUGIN_ENTRY(Tide)
