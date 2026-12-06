// Pulse - tremolo and trance gate for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// A 32-step rhythm pattern that shapes the track's volume, or a low-pass gate, with swing,
// ducking, a dynamics follower and four stereo modes.
//
// Signal flow (per sample, per channel):
//
//   input -> envelope follower (shared, feeds Dynamics)
//         -> step clock: pos (fractional steps) -> step index + phase inside the step
//         -> step shape e(phi) (Gate: an open window; Duck: a recovery curve)
//         -> g = step gain, through a 1 ms one-pole
//         -> VCA (x * g)  <--Filter-->  low-pass gate (12 dB SVF, cutoff follows g)
//         -> Output
//
// Timing. One step lasts one Rate division. While the transport plays, the step position is
// read from ctx.transport ppq every block, so the pattern is locked to the bar whatever the
// block size; stopped, it free-runs at the host tempo from where it was (as Iris does).
// The pattern step is the absolute step counter mod Length. Swing delays every second step
// (odd absolute steps) by Swing x 1/3 of a step and shortens it to match, so a pair of steps
// lasts (1 + s) + (1 - s) = 2 steps and Swing 100 % is a 2:1 triplet shuffle.
//
// Step shape, with phi the phase inside the step (0..1), G = Gate Len, L = Step k / 100:
//
//   Gate: an open window of length G with raised-cosine edges of width w = (1 - Shape) x G / 2.
//         Shape 0 with Gate Len 100 makes w = 0.5, so the window is one smooth bump per step
//         (a classic tremolo); Shape 100 makes w = 0, so the window is a hard rectangle and the
//         1 ms one-pole on g alone shapes its ramps. At Gate Len 100 the rectangle covers the
//         whole step, so two open steps join with no dip at all.
//         g = 1 - Depth x (1 - L x e).
//   Duck: every step starts with a dip of L x Depth that recovers over G. Shape crossfades the
//         recovery from a raised cosine (0) to a fast exponential pump (100).
//         g = 1 - Depth x L x (1 - e).
//
// Both shapes come from 128-entry tables (a raised cosine and the exponential), so the inner
// loop holds no transcendental function. g passes a 1 ms one-pole and the 32 step levels are
// smoothed over 5 ms, so no edit, program change or state load can click.
//
// Dynamics. One follower on max(|L|, |R|), 5 ms attack and 120 ms release, maps -48..-6 dBFS
// to u 0..1. Positive Dynamics scales the depth by lerp(1, u, Dynamics) (quiet passages pass,
// loud ones are chopped); negative by lerp(1, 1 - u, |Dynamics|) (loud transients open the
// gate). The map and the filter cutoff are refreshed every 16 samples.
//
// Stereo. Mono: both channels run the same pattern. Spread: the right channel's position is
// half a step behind. Ping-Pong: a step's level reaches only one channel (even steps left, odd
// steps right); the other channel sees level 0, which shuts it in Gate mode and leaves it open
// in Duck mode. Auto-Pan: the right channel's shape is 1 - e, so it opens as the left closes.
//
// Pattern and Write. Write is momentary: the plugin sets it back to Off, writes the 32 Step
// values from the Pattern table and reports each one to the host (at most 12 reports per 1/30 s
// tick, so a write never floods it), the way Plume reports its browser. Changing Pattern alone
// does nothing, so a state load or a program change never overwrites edited steps. Random
// draws a new pattern on every Write (step 1 is always 100). Programs carry all 32 steps.
//
// Dice (shared/peacock/dice.h). Sound is how a step sounds: Depth, Shape, Gate Len, Mode,
// Stereo, Dynamics, Filter. Motion is the rhythm: Rate, Length, Swing and Pattern, and a roll
// that moves Pattern writes it into the steps through the Write path, so a rolled rhythm is a
// table pattern or a Random draw (step 1 open), never 32 independent levels. Nudge keeps the
// rhythm and moves each open step's level by up to 12 %. Output, Write and the Viz values are
// never rolled. Write and Dice share one report queue (dice.h's publish). After a roll the
// patch's level against the dry input, worked out from the gain law below, is held at -10 dB
// or more: a sparse rhythm under a deep gate gets a lighter Depth, or in Motion mode (which
// may not touch Depth) the rhythm is rolled again.
//
// Parameters (order and ids are permanent):
//    0 out     Output      -24..12 dB         master level (the host nudges it on load: harmless)
//    1 depth   Depth       0..100 %           how far a closed step pulls the level down
//    2 rate    Rate        1/32..1/4          length of one step
//    3 len     Length      1..32 steps        steps before the pattern repeats
//    4 swing   Swing       0..100 %           delays every second step, 100 % = 2:1 shuffle
//    5 shape   Shape       0..100 %           0 smooth tremolo, 100 hard gate
//    6 gate    Gate Len    10..100 %          open (Gate) or recovery (Duck) time, % of a step
//    7 mode    Mode        Gate/Duck          gate the steps, or dip on every step
//    8 stereo  Stereo      Mono..Auto-Pan     how the two channels differ
//    9 dyn     Dynamics    -100..100 %        input level scales the depth (- inverts)
//   10 filt    Filter      0..100 %           crossfade from the VCA to a low-pass gate
//   11 pat     Pattern     Trance..Random     the table Write copies into the steps
//   12 write   Write       Off/On             momentary: fill the 32 steps from Pattern
//   13..44 st1..st32       0..100 %           the step levels
//   45 vstep  Viz Step     0..1               (pattern step + 0.5) / 32
//   46 vgain  Viz Gain     0..1               the left channel's gain g
//   47 vlvl   Viz Level    0..1               output peak
//   48 dice   Dice         Off/On             momentary: roll a patch
//   49 dmode  Dice Mode    All..Nudge         what a roll touches

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/noise.h"
#include "dsp/smoother.h"
#include "dsp/svf.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <utility>

using namespace mpc::dsp;

namespace {

constexpr int kNumSteps = 32;

enum ParamIndex
{
    kOut = 0, kDepth, kRate, kLen, kSwing, kShape, kGate, kMode, kStereo, kDyn, kFilt, kPat, kWrite,
    kStep1, kVizStep = kStep1 + kNumSteps, kVizGain, kVizLvl,
    kDice, kDiceMode,             // the Dice button (momentary) and what it rolls
    kNumParams,
    kNumSoundParams = kVizStep    // what a program carries
};
static_assert(kVizStep == 45 && kDice == 48 && kNumParams == 50, "DESIGN.md order");

// Rate choices in beats (1 beat = 1/4 at 4/4).
const float kRateBeats[] = {0.125f, 1.0f / 6.0f, 0.25f, 1.0f / 3.0f, 0.5f, 2.0f / 3.0f, 1.0f};
constexpr int kNumRates = (int)(sizeof(kRateBeats) / sizeof(kRateBeats[0]));
enum { kRate32nd = 0, kRate16thT, kRate16th, kRate8thT, kRate8th, kRate4thT, kRate4th };

enum Mode { kModeGate = 0, kModeDuck };
enum Stereo { kStereoMono = 0, kStereoSpread, kStereoPingPong, kStereoAutoPan };

// Pattern table. Row kPatRandom is drawn on every Write instead of being read.
enum PatternIndex
{
    kPatTrance = 0, kPatOffbeat, kPatDotted, kPatGallop, kPatStutter, kPatEuclid5, kPatEuclid7,
    kPatRampUp, kPatRampDn, kPatAccents, kPatHalfTime, kPatFull, kPatRandom, kNumPatterns
};

const unsigned char kPatterns[kNumPatterns][kNumSteps] = {
    // Trance: 16ths, every second step open, the downbeats accented.
    {100, 0, 80, 0, 100, 0, 80, 0, 100, 0, 80, 0, 100, 0, 80, 0,
     100, 0, 80, 0, 100, 0, 80, 0, 100, 0, 80, 0, 100, 0, 80, 0},
    // Offbeat: the third 16th of every beat (the house offbeat).
    {0, 0, 100, 0, 0, 0, 100, 0, 0, 0, 100, 0, 0, 0, 100, 0,
     0, 0, 100, 0, 0, 0, 100, 0, 0, 0, 100, 0, 0, 0, 100, 0},
    // Dotted: every third step, so a 1/16 rate gives a dotted-8th pulse that moves across the bar.
    {100, 0, 0, 100, 0, 0, 100, 0, 0, 100, 0, 0, 100, 0, 0, 100,
     0, 0, 100, 0, 0, 100, 0, 0, 100, 0, 0, 100, 0, 0, 100, 0},
    // Gallop: long, rest, two shorts.
    {100, 0, 70, 70, 100, 0, 70, 70, 100, 0, 70, 70, 100, 0, 70, 70,
     100, 0, 70, 70, 100, 0, 70, 70, 100, 0, 70, 70, 100, 0, 70, 70},
    // Stutter: bursts of two and three.
    {100, 100, 0, 100, 0, 100, 100, 0, 100, 100, 0, 100, 0, 100, 100, 0,
     100, 100, 0, 100, 0, 100, 100, 0, 100, 100, 0, 100, 0, 100, 100, 0},
    // Euclid 5 in 16: onsets 0 3 6 10 13.
    {100, 0, 0, 90, 0, 0, 100, 0, 0, 0, 90, 0, 0, 100, 0, 0,
     100, 0, 0, 90, 0, 0, 100, 0, 0, 0, 90, 0, 0, 100, 0, 0},
    // Euclid 7 in 16: onsets 0 2 5 7 9 12 14.
    {100, 0, 85, 0, 0, 100, 0, 85, 0, 85, 0, 0, 100, 0, 85, 0,
     100, 0, 85, 0, 0, 100, 0, 85, 0, 85, 0, 0, 100, 0, 85, 0},
    // Ramp Up: 15 % to 100 % over 16 steps, twice.
    {15, 21, 26, 32, 38, 43, 49, 55, 60, 66, 72, 77, 83, 89, 94, 100,
     15, 21, 26, 32, 38, 43, 49, 55, 60, 66, 72, 77, 83, 89, 94, 100},
    // Ramp Dn.
    {100, 94, 89, 83, 77, 72, 66, 60, 55, 49, 43, 38, 32, 26, 21, 15,
     100, 94, 89, 83, 77, 72, 66, 60, 55, 49, 43, 38, 32, 26, 21, 15},
    // Accents: every step opens, the beat hardest.
    {100, 45, 70, 45, 100, 45, 70, 45, 100, 45, 70, 45, 100, 45, 70, 45,
     100, 45, 70, 45, 100, 45, 70, 45, 100, 45, 70, 45, 100, 45, 70, 45},
    // Half Time: one open step every eight.
    {100, 0, 0, 0, 0, 0, 0, 0, 100, 0, 0, 0, 0, 0, 0, 0,
     100, 0, 0, 0, 0, 0, 0, 0, 100, 0, 0, 0, 0, 0, 0, 0},
    // Full: every step open, so Gate Len and Shape alone make the tremolo.
    {100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100,
     100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100},
    // Random: written by takeWrite().
    {100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
     0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
};

constexpr float kDiceFloor = 0.1f;        // a roll's mean-square gain against the dry input: -10 dB
constexpr int kDiceTries = 8;             // draws to find a new rhythm (in Motion, one above the floor)

constexpr int kShapeTable = 128;          // entries in the raised-cosine and exponential tables
constexpr float kDuckCurve = 5.0f;        // exponent of the Duck recovery at Shape 100
constexpr float kFiltLowHz = 80.0f;       // low-pass gate cutoff with the step closed
constexpr float kFiltOctaves = 7.8138f;   // up to 18 kHz fully open: log2(18000 / 80)
constexpr float kFiltRes = 0.449f;        // SVF resonance for Q 0.9 (k = 2 - 1.98 res = 1/Q)
constexpr float kDynFloorDb = -48.0f, kDynTopDb = -6.0f;

inline int clampIndex(int i, int n) { return i < 0 ? 0 : (i >= n ? n - 1 : i); }

} // namespace

class Pulse : public mpc::Plugin
{
public:
    Pulse() : mpc::Plugin(makeInfo())
    {
        using mpc::boolParam;
        using mpc::choiceParam;
        using mpc::floatParam;
        using mpc::intParam;
        // The defaults are Init: an even 1/16 chop, every step open, at a moderate depth and a
        // soft edge, with every extra (swing, dynamics, filter, stereo) off.
        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(floatParam("depth", "Depth", 0.0f, 100.0f, 75.0f, "%", 0));
        addParam(choiceParam("rate", "Rate", {"1/32", "1/16T", "1/16", "1/8T", "1/8", "1/4T", "1/4"}, kRate16th));
        addParam(intParam("len", "Length", 1, kNumSteps, 16, "steps"));
        addParam(floatParam("swing", "Swing", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("shape", "Shape", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("gate", "Gate Len", 10.0f, 100.0f, 50.0f, "%", 0));
        addParam(choiceParam("mode", "Mode", {"Gate", "Duck"}, kModeGate));
        addParam(choiceParam("stereo", "Stereo", {"Mono", "Spread", "Ping-Pong", "Auto-Pan"}, kStereoMono));
        addParam(floatParam("dyn", "Dynamics", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("filt", "Filter", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("pat", "Pattern", {"Trance", "Offbeat", "Dotted", "Gallop", "Stutter", "Euclid 5",
                                                "Euclid 7", "Ramp Up", "Ramp Dn", "Accents", "Half Time", "Full",
                                                "Random"}, kPatFull));
        addParam(boolParam("write", "Write", false));
        for (int k = 0; k < kNumSteps; ++k)
        {
            const std::string id = "st" + std::to_string(k + 1);
            const std::string name = "Step " + std::to_string(k + 1);
            addParam(floatParam(id.c_str(), name.c_str(), 0.0f, 100.0f, (float)kPatterns[kPatFull][k], "%", 0));
        }
        addParam(peacock::vizParam("vstep", "Viz Step"));
        addParam(peacock::vizParam("vgain", "Viz Gain"));
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Pulse: parameter count mismatch");

        for (int i = 0; i <= kShapeTable; ++i)
        {
            const float t = (float)i / (float)kShapeTable;
            rc_[i] = 0.5f - 0.5f * std::cos(kPi * t);
            ex_[i] = (1.0f - std::exp(-kDuckCurve * t)) / (1.0f - std::exp(-kDuckCurve));
        }
        rc_[kShapeTable + 1] = ex_[kShapeTable + 1] = 1.0f;

        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = sampleRate;
        depth_.setTime(20.0f, sampleRate);
        gain_.setTime(20.0f, sampleRate);
        filtMix_.setTime(30.0f, sampleRate);
        gateSm_.setTime(20.0f, sampleRate);
        swingSm_.setTime(20.0f, sampleRate);
        dynSm_.setTime(20.0f, sampleRate);
        gCoeff_ = onePoleCoeff(1.0f, sampleRate);
        attA_ = onePoleCoeff(5.0f, sampleRate);
        relA_ = onePoleCoeff(120.0f, sampleRate);
        for (int c = 0; c < 2; ++c) svf_[c].setSampleRate(sampleRate);
        vizStep_.prepare(sampleRate, 0.0f);     // a position: follow it directly
        vizGain_.prepare(sampleRate, 0.0f);
        vizLevel_.prepare(sampleRate, 300.0f);
        snapState();
    }

    // Resume, program change or state load. The DSP state is cleared in process(): reset() may
    // run on another thread, and the step levels and filters belong to the audio thread.
    void reset() override
    {
        resetRequested_.store(true, std::memory_order_release);
        vizStep_.reset();
        vizGain_.reset();
        vizLevel_.reset();
        if (getNormalised(kWrite) >= 0.5f) setNormalised(kWrite, 0.0f);   // a recalled On is not a press
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);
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
        takeWrite();
        frames_ += (uint32_t)n;
        if (resetRequested_.exchange(false, std::memory_order_acq_rel)) snapState();

        // ----- per block: parameters -----------------------------------------------------------
        const float beats = kRateBeats[clampIndex(getInt(kRate), kNumRates)];
        const double samplesPerStep = (double)beatsToSamples(beats, ctx.transport.bpm, sr_);
        const double inc = 1.0 / (samplesPerStep > 1.0 ? samplesPerStep : 1.0);
        if (ctx.transport.playing && ctx.transport.ppqValid)
            pos_ = ctx.transport.ppqPos / (double)beats;   // locked to the bar, whatever the block size

        readShape();
        // Gate Len, Swing and Dynamics glide over 20 ms. Read raw once a block, a quick turn
        // moved the window's edge (or the depth) past the playing position at once, and only
        // the 1 ms one-pole on g was left to soften it: a click. Settled, they are the raw values.
        gateSm_.setTarget(gateLen_);
        swingSm_.setTarget(swing_);
        const bool shapeGliding = gateSm_.isSmoothing() || swingSm_.isSmoothing();
        const int stereo = clampIndex(getInt(kStereo), 4);
        const float dyn = get(kDyn) * 0.01f;
        dynSm_.setTarget(dyn);
        const bool dynGliding = dynSm_.isSmoothing();
        depth_.setTarget(get(kDepth) * 0.01f);
        gain_.setTarget(dbToGain(get(kOut)));
        const float filtTarget = get(kFilt) * 0.01f;
        filtMix_.setTarget(filtTarget);
        const bool useFilter = filtTarget > 1.0e-4f || filtMix_.value() > 1.0e-4f;
        if (useFilter && !filterRan_)
            for (int c = 0; c < 2; ++c) svf_[c].reset();   // starts from silence, faded in by Filter
        filterRan_ = useFilter;

        // Step levels follow the parameters over 5 ms, so an edit or a Write never clicks.
        const float levelA = 1.0f - std::exp(-(float)n / (0.005f * (float)sr_));
        for (int k = 0; k < kNumSteps; ++k)
            level_[k] += levelA * (get(kStep1 + k) * 0.01f - level_[k]);

        float peak = 0.0f;
        int vizIdx = 0;
        float vizGain = 1.0f;

        // ----- per sample ----------------------------------------------------------------------
        for (int i = 0; i < n; ++i)
        {
            const float dryL = inL[i], dryR = inR[i];   // read before writing (in place)

            const float mag = std::fmax(std::fabs(dryL), std::fabs(dryR));
            env_ += (mag > env_ ? attA_ : relA_) * (mag - env_);
            const float dynNow = dynGliding ? dynSm_.process() : dyn;
            if ((i & 15) == 0) dynScale_ = dynamicsScale(dynNow);
            if (shapeGliding)
            {
                gateLen_ = gateSm_.process();
                swing_ = swingSm_.process();
                edge_ = (1.0f - shape_) * gateLen_ * 0.5f;
            }

            const float depth = depth_.process() * dynScale_;
            const float filt = filtMix_.process();
            const float gain = gain_.process();

            float tgtL, tgtR;
            const int idxL = targets(pos_, stereo, depth, level_, tgtL, tgtR);
            gL_ += gCoeff_ * (tgtL - gL_);
            gR_ += gCoeff_ * (tgtR - gR_);
            // Land on the target instead of approaching it forever: a gate that closes to 0
            // would otherwise leave a denormal tail in g and in everything it multiplies.
            if (std::fabs(tgtL - gL_) < 1.0e-7f) gL_ = tgtL;
            if (std::fabs(tgtR - gR_) < 1.0e-7f) gR_ = tgtR;

            float wetL = dryL * gL_, wetR = dryR * gR_;
            if (useFilter)
            {
                if ((i & 15) == 0)
                {
                    svf_[0].set(cutoffFor(gL_), kFiltRes);
                    svf_[1].set(cutoffFor(gR_), kFiltRes);
                }
                const float lpL = svf_[0].process(dryL, SVF::Mode::Lowpass);
                const float lpR = svf_[1].process(dryR, SVF::Mode::Lowpass);
                wetL += (lpL - wetL) * filt;
                wetR += (lpR - wetR) * filt;
            }

            outL[i] = wetL * gain;
            outR[i] = wetR * gain;
            const float a = std::fmax(std::fabs(outL[i]), std::fabs(outR[i]));
            if (a > peak) peak = a;

            pos_ += inc;
            vizIdx = idxL;
            vizGain = gL_;
        }

        // ----- per block: screen ---------------------------------------------------------------
        vizStep_.update(*this, kVizStep, ((float)vizIdx + 0.5f) / (float)kNumSteps, n);
        vizGain_.update(*this, kVizGain, vizGain, n);
        vizLevel_.update(*this, kVizLvl, peacock::levelToUnit(peak), n);
        dice_.publish(n, (float)sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Pulse";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'p', 'L', 's');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.tailSamples = 0;   // unknown: the low-pass gate rings for a few ms
        return info;
    }

    using Overrides = std::initializer_list<std::pair<int, float>>;

    // One program: Init's values with `overrides` on top and the 32 steps from `rhythm`, one
    // character a step ('.' shut, '1'..'9' 10..90 %, 'x' 100 %) repeated to fill 32, so a
    // 16-step rhythm is written once. Every program carries every sound parameter, so none can
    // inherit a value from the program before it. The vector stops before the Viz parameters,
    // which the plugin writes, and before Dice and Dice Mode, so a program change leaves the
    // player's Dice Mode where they put it.
    void program(const char* name, Overrides overrides, const char* rhythm)
    {
        std::vector<float> v = defaults(overrides);
        const int n = (int)std::strlen(rhythm);
        for (int k = 0; k < kNumSteps; ++k)
        {
            const char c = n > 0 ? rhythm[k % n] : '?';
            const bool ok = c == '.' || c == 'x' || (c >= '1' && c <= '9');
            if (!ok) mpc::log("Pulse: program %s has a bad rhythm character", name);
            v[(size_t)(kStep1 + k)] = c == 'x' ? 100.0f : (c >= '1' && c <= '9' ? 10.0f * (float)(c - '0') : 0.0f);
        }
        addProgram(name, std::move(v));
    }

    // One program whose steps are a table pattern, which Pattern then names.
    void program(const char* name, Overrides overrides, PatternIndex pattern)
    {
        std::vector<float> v = defaults(overrides);
        v[kPat] = (float)pattern;
        for (int k = 0; k < kNumSteps; ++k) v[(size_t)(kStep1 + k)] = (float)kPatterns[pattern][k];
        addProgram(name, std::move(v));
    }

    std::vector<float> defaults(Overrides overrides) const
    {
        std::vector<float> v((size_t)kNumSoundParams);
        for (int i = 0; i < kNumSoundParams; ++i) v[(size_t)i] = param(i).def;
        for (const auto& o : overrides)
            if (o.first >= 0 && o.first < kNumSoundParams) v[(size_t)o.first] = o.second;
        return v;
    }

    void addPrograms();

    // Raised cosine (and the Duck exponential) from the tables: 0 at or below 0, 1 at or above 1.
    inline float rc(const float* tab, float t) const
    {
        if (t <= 0.0f) return 0.0f;
        if (t >= 1.0f) return 1.0f;
        const float f = t * (float)kShapeTable;
        const int i = (int)f;
        return tab[i] + (tab[i + 1] - tab[i]) * (f - (float)i);
    }

    // The pattern step at step position `pos` and the step's shape value there.
    inline void stepShape(double pos, int& idx, float& e) const
    {
        const double pair = std::floor(pos * 0.5);
        const double u = pos - 2.0 * pair;
        long long k = (long long)(2.0 * pair);
        float phi;
        if (u < 1.0 + (double)swing_)
        {
            phi = (float)(u / (1.0 + (double)swing_));
        }
        else
        {
            ++k;
            phi = (float)((u - 1.0 - (double)swing_) / (1.0 - (double)swing_));
        }
        idx = (int)(((k % len_) + len_) % len_);
        if (mode_ == kModeDuck)
        {
            const float t = phi / gateLen_;
            e = shape_ <= 0.0f ? rc(rc_, t)
                               : (shape_ >= 1.0f ? rc(ex_, t)
                                                 : rc(rc_, t) + (rc(ex_, t) - rc(rc_, t)) * shape_);
        }
        else if (edge_ <= 1.0e-6f)
        {
            e = phi < gateLen_ ? 1.0f : 0.0f;
        }
        else
        {
            const float rise = rc(rc_, phi / edge_);
            const float fall = rc(rc_, (gateLen_ - phi) / edge_);
            e = rise < fall ? rise : fall;
        }
    }

    inline float stepGain(float depth, float level, float e) const
    {
        return mode_ == kModeDuck ? 1.0f - depth * level * (1.0f - e)
                                  : 1.0f - depth * (1.0f - level * e);
    }

    // Both channels' target gains at step position `pos` from the step levels `level` (0..1);
    // the stereo modes live here. Returns the left channel's pattern step.
    inline int targets(double pos, int stereo, float depth, const float* level, float& tgtL, float& tgtR) const
    {
        int idxL = 0, idxR = 0;
        float eL = 0.0f, eR = 0.0f;
        stepShape(pos, idxL, eL);
        if (stereo == kStereoSpread)
            stepShape(pos - 0.5, idxR, eR);
        else
        {
            idxR = idxL;
            eR = stereo == kStereoAutoPan ? 1.0f - eL : eL;
        }
        float levL = level[idxL], levR = level[idxR];
        if (stereo == kStereoPingPong)
        {
            if (idxL & 1) levL = 0.0f;
            if (!(idxR & 1)) levR = 0.0f;
        }
        tgtL = stepGain(depth, levL, eL);
        tgtR = stepGain(depth, levR, eR);
        return idxL;
    }

    // The pattern geometry and step shape, read once a block.
    void readShape()
    {
        len_ = clamp(getInt(kLen), 1, kNumSteps);
        swing_ = get(kSwing) * (0.01f / 3.0f);
        shape_ = get(kShape) * 0.01f;
        gateLen_ = get(kGate) * 0.01f;
        edge_ = (1.0f - shape_) * gateLen_ * 0.5f;
        mode_ = getInt(kMode) == kModeDuck ? kModeDuck : kModeGate;
    }

    inline float cutoffFor(float g) const
    {
        return kFiltLowHz * std::exp2(clamp(g, 0.0f, 1.0f) * kFiltOctaves);
    }

    // The follower's level mapped to 0..1 over -48..-6 dBFS, then into a depth multiplier.
    float dynamicsScale(float dyn) const
    {
        if (dyn == 0.0f) return 1.0f;
        const float db = 20.0f * std::log10(env_ + 1.0e-7f);
        const float u = clamp((db - kDynFloorDb) / (kDynTopDb - kDynFloorDb), 0.0f, 1.0f);
        return dyn > 0.0f ? 1.0f - dyn * (1.0f - u) : 1.0f + dyn * u;
    }

    // Audio thread: a press of Write fills the 32 steps from Pattern and queues the reports.
    void takeWrite()
    {
        if (getNormalised(kWrite) < 0.5f) return;
        setNormalised(kWrite, 0.0f);
        dice_.mark(kWrite);
        writeSteps(getInt(kPat));
    }

    // The 32 steps from a table pattern, or a fresh draw for Random (step 1 always opens),
    // each queued for the host: dice_.publish() reports at most 12 per 1/30 s, so the screen
    // follows a Write (33 values) within about 100 ms without a burst of automation.
    void writeSteps(int pattern)
    {
        const int pat = clampIndex(pattern, kNumPatterns);
        for (int k = 0; k < kNumSteps; ++k)
        {
            float v;
            if (pat != kPatRandom)
                v = (float)kPatterns[pat][k];
            else if (k == 0)
                v = 100.0f;
            else
                v = rng_.nextFloat() < 0.45f ? 0.0f : 35.0f + 65.0f * rng_.nextFloat();
            set(kStep1 + k, v);
            dice_.mark(kStep1 + k);
        }
    }

    // ------------------------------------------------------------------------------- dice

    // What the Dice may roll and over what range (shared/peacock/dice.h). Gate Len stops at 85 %
    // so a Gate roll always shuts part of every step; Depth starts at 55 % so it always chops.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.lin(kDepth, kDiceSound, 55, 100);
        d.lin(kShape, kDiceSound, 0, 100);
        d.lin(kGate, kDiceSound, 25, 85);
        d.pick(kMode, kDiceSound, {kModeGate, kModeGate, kModeGate, kModeDuck});
        d.pick(kStereo, kDiceSound, {kStereoMono, kStereoMono, kStereoMono, kStereoSpread, kStereoPingPong,
                                     kStereoAutoPan});
        // Dynamics 0 to -60 (loud hits open the gate) and Filter from 10 %, both resting at 0
        // more often than not. Nudge wakes a rest at the nearest point of the range, so Filter's
        // range starts near 0 to keep that first step small.
        d.lin(kDyn, kDiceSound, 0, -60).rest(0, 0.65f);
        d.lin(kFilt, kDiceSound, 10, 100).rest(0, 0.6f);

        d.pick(kRate, kDiceMotion, {kRate32nd, kRate16thT, kRate16th, kRate16th, kRate16th, kRate8thT, kRate8th,
                                    kRate8th, kRate4th});
        d.pick(kLen, kDiceMotion, {16, 16, 16, 32, 8});
        d.lin(kSwing, kDiceMotion, 0, 60).rest(0, 0.55f);
        d.pick(kPat, kDiceMotion, {kPatTrance, kPatOffbeat, kPatDotted, kPatGallop, kPatStutter, kPatEuclid5,
                                   kPatEuclid7, kPatRampUp, kPatRampDn, kPatAccents, kPatHalfTime, kPatFull,
                                   kPatRandom, kPatRandom, kPatRandom});
    }

    // A press of Dice (audio thread). A roll that moves the rhythm writes Pattern into the steps,
    // and draws again until the steps differ from the ones it found (every press is a new
    // rhythm) and, in Motion mode, until the level is at the floor or above: Motion may not
    // touch Depth. Nudge keeps the rhythm and moves each open step's level by up to 12 %. Then
    // the other modes lighten Depth for a sparse rhythm under the floor.
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clamp(getInt(kDiceMode), 0, (int)peacock::kNumDiceModes - 1);
        const int pattern = getInt(kPat);
        float before[kNumSteps];
        for (int k = 0; k < kNumSteps; ++k) before[k] = get(kStep1 + k);
        auto get = [this](int i) { return this->get(i); };
        auto set = [this](int i, float v) { this->set(i, v); };
        for (int t = 0; t < kDiceTries; ++t)
        {
            dice_.roll(mode, frames_ + (uint32_t)t, get, set);
            if (mode == peacock::kDiceSoundOnly) break;
            if (mode == peacock::kDiceNudge)
            {
                set(kPat, (float)pattern);
                for (int k = 1; k < kNumSteps; ++k)
                    if (before[k] > 0.0f)
                    {
                        set(kStep1 + k, clamp(before[k] + 24.0f * (dice_.random01() - 0.5f), 10.0f, 100.0f));
                        dice_.mark(kStep1 + k);
                    }
                break;
            }
            writeSteps(getInt(kPat));
            bool same = true;
            for (int k = 0; k < kNumSteps; ++k) same = same && get(kStep1 + k) == before[k];
            if (!same && (mode == peacock::kDiceAll || moments().power(get(kDepth) * 0.01f) >= kDiceFloor)) break;
        }
        if (mode == peacock::kDiceMotionOnly) return;
        const GainMoments g = moments();
        const float depth = get(kDepth) * 0.01f;
        if (g.power(depth) >= kDiceFloor) return;
        set(kDepth, 100.0f * clamp(g.depthAt(kDiceFloor), 0.0f, depth));
        dice_.mark(kDepth);
    }

    // The gain is g = 1 - Depth x a, with a (0..1) set by the pattern, the step shape and the
    // stereo mode alone. With m1 and m2 the means of a and a^2, the patch's mean-square gain
    // against the dry input is 1 - 2 Depth m1 + Depth^2 m2 (Dynamics at rest: it only ever
    // lightens the depth).
    struct GainMoments
    {
        float m1 = 0.0f, m2 = 0.0f;
        float power(float depth) const { return 1.0f - 2.0f * depth * m1 + depth * depth * m2; }
        // The deepest Depth at `floor`: the power falls from 1 at Depth 0, so the lower root.
        float depthAt(float floor) const
        {
            return m2 > 0.0f ? (m1 - std::sqrt(std::fmax(m1 * m1 - m2 * (1.0f - floor), 0.0f))) / m2 : 1.0f;
        }
    };

    // The moments over two pattern cycles of both channels, 8 points a step, through the gain
    // law process() runs, from the current parameters.
    GainMoments moments()
    {
        readShape();
        float level[kNumSteps];
        for (int k = 0; k < kNumSteps; ++k) level[k] = get(kStep1 + k) * 0.01f;
        const int stereo = clampIndex(getInt(kStereo), 4);
        const int n = 2 * len_ * 8;
        double s1 = 0.0, s2 = 0.0;
        for (int i = 0; i < n; ++i)
        {
            float l, r;
            targets(((double)i + 0.5) / 8.0, stereo, 1.0f, level, l, r);
            s1 += (double)(2.0f - l - r);
            s2 += (double)((1.0f - l) * (1.0f - l) + (1.0f - r) * (1.0f - r));
        }
        GainMoments g;
        g.m1 = (float)(s1 / (2.0 * n));
        g.m2 = (float)(s2 / (2.0 * n));
        return g;
    }

    // Audio thread: start from the current parameters with no glide and no filter memory.
    void snapState()
    {
        depth_.snap(get(kDepth) * 0.01f);
        gain_.snap(dbToGain(get(kOut)));
        filtMix_.snap(get(kFilt) * 0.01f);
        for (int k = 0; k < kNumSteps; ++k) level_[k] = get(kStep1 + k) * 0.01f;
        for (int c = 0; c < 2; ++c) svf_[c].reset();
        filterRan_ = false;
        env_ = 0.0f;
        dynScale_ = 1.0f;
        pos_ = 0.0;
        readShape();
        gateSm_.snap(gateLen_);
        swingSm_.snap(swing_);
        dynSm_.snap(get(kDyn) * 0.01f);
        int idx = 0;
        float e = 0.0f;
        stepShape(pos_, idx, e);
        gL_ = gR_ = stepGain(depth_.value(), level_[idx], e);
    }

    double sr_ = 44100.0, pos_ = 0.0;

    // Per block, read once: the pattern geometry and shape.
    int len_ = 16, mode_ = kModeGate;
    float swing_ = 0.0f, shape_ = 0.8f, gateLen_ = 0.6f, edge_ = 0.06f;

    Smoother depth_, gain_, filtMix_;
    Smoother gateSm_, swingSm_, dynSm_;     // Gate Len, Swing and Dynamics on their way to the knob
    SVF svf_[2];
    bool filterRan_ = false;

    float level_[kNumSteps] = {};
    float gL_ = 1.0f, gR_ = 1.0f, gCoeff_ = 0.022f;
    float env_ = 0.0f, attA_ = 0.0f, relA_ = 0.0f, dynScale_ = 1.0f;
    float rc_[kShapeTable + 2] = {}, ex_[kShapeTable + 2] = {};

    std::atomic<bool> resetRequested_{false};
    peacock::Dice dice_;          // the Dice rules, and the report queue Write shares
    uint32_t frames_ = 0;         // seeds each roll
    Xorshift32 rng_{0x51ED270Bu};

    peacock::VizValue vizStep_, vizGain_, vizLevel_;
};

// The factory bank. Init first (the host selects program 0 on load), then one block per
// category; each row names only what differs from Init. A rhythm string is one character a step
// ('.' shut, '1'..'9' 10..90 %, 'x' 100 %), repeated to fill the 32 steps.
void Pulse::addPrograms()
{
    const float duck = kModeDuck, spread = kStereoSpread, pingPong = kStereoPingPong, autoPan = kStereoAutoPan;

    program("Init", {}, kPatFull);

    // Gates: the steps open and shut the sound.
    program("GATE Trance Gate", {{kDepth, 100}, {kShape, 80}, {kGate, 60}}, kPatTrance);
    program("GATE Hard 16ths", {{kDepth, 100}, {kShape, 95}, {kGate, 50}}, kPatFull);
    program("GATE Chop 8ths", {{kDepth, 100}, {kRate, kRate8th}, {kShape, 100}, {kGate, 55}}, kPatFull);
    program("GATE Quarter Chop", {{kDepth, 100}, {kRate, kRate4th}, {kShape, 90}, {kGate, 70}}, kPatFull);
    program("GATE Machine Gun", {{kDepth, 95}, {kRate, kRate32nd}, {kLen, 32}, {kShape, 100}, {kGate, 50}}, kPatFull);
    program("GATE Offbeat Stabs", {{kDepth, 100}, {kShape, 85}, {kGate, 75}}, kPatOffbeat);
    program("GATE Dotted Pulse", {{kDepth, 95}, {kShape, 80}, {kGate, 80}}, kPatDotted);
    program("GATE Gallop", {{kDepth, 100}, {kShape, 90}, {kGate, 55}}, kPatGallop);
    program("GATE Euclid Five", {{kDepth, 100}, {kShape, 80}, {kGate, 70}}, kPatEuclid5);
    program("GATE Euclid Seven", {{kDepth, 100}, {kShape, 85}, {kGate, 60}}, kPatEuclid7);
    program("GATE Accent Chop", {{kDepth, 100}, {kShape, 90}, {kGate, 55}}, kPatAccents);
    program("GATE Half Time Stab", {{kDepth, 90}, {kShape, 70}, {kGate, 100}}, kPatHalfTime);
    program("GATE Triplet Chop", {{kDepth, 100}, {kRate, kRate16thT}, {kLen, 12}, {kShape, 90}, {kGate, 60}},
            "x.7x.7x.7x7x");
    program("GATE Broken Beat", {{kDepth, 100}, {kShape, 90}, {kGate, 65}}, "x.x..x.x.x..x.x.");

    // Tremolos: smooth bumps, Shape low and Gate Len long.
    program("TREM Soft Tremolo", {{kDepth, 60}, {kRate, kRate8th}, {kShape, 0}, {kGate, 100}}, kPatFull);
    program("TREM Gentle Quarters", {{kDepth, 40}, {kRate, kRate4th}, {kShape, 0}, {kGate, 100}}, kPatFull);
    program("TREM Amp Tremolo", {{kDepth, 55}, {kRate, kRate8thT}, {kShape, 0}, {kGate, 100}}, kPatFull);
    program("TREM Fast Flutter", {{kDepth, 45}, {kRate, kRate32nd}, {kShape, 0}, {kGate, 100}}, kPatFull);
    program("TREM Deep Throb", {{kDepth, 90}, {kRate, kRate8th}, {kShape, 10}, {kGate, 90}}, kPatFull);
    program("TREM Swung Sway", {{kDepth, 55}, {kRate, kRate8th}, {kSwing, 60}, {kShape, 0}, {kGate, 100}}, kPatFull);
    program("TREM Accent Waves", {{kDepth, 70}, {kShape, 0}, {kGate, 100}}, kPatAccents);
    program("TREM Four Bar Swell", {{kDepth, 65}, {kRate, kRate4th}, {kShape, 0}, {kGate, 100}}, kPatRampUp);
    program("TREM Triplet Wobble", {{kDepth, 70}, {kRate, kRate4thT}, {kShape, 20}, {kGate, 100}}, kPatFull);
    program("TREM Dotted Ripple", {{kDepth, 60}, {kShape, 0}, {kGate, 100}}, kPatDotted);
    program("TREM Level Rider", {{kDepth, 75}, {kRate, kRate8th}, {kShape, 0}, {kGate, 100}, {kDyn, 60}}, kPatFull);
    program("TREM Lilting 16ths", {{kDepth, 35}, {kShape, 15}, {kGate, 90}}, "x7");

    // Pumps: Duck mode, a dip on every open step that recovers over Gate Len.
    program("PUMP Sidechain Pump", {{kDepth, 85}, {kRate, kRate4th}, {kLen, 4}, {kShape, 70}, {kGate, 80},
                                    {kMode, duck}}, kPatFull);
    program("PUMP Hard Floor", {{kDepth, 100}, {kRate, kRate4th}, {kShape, 100}, {kGate, 60}, {kMode, duck}}, kPatFull);
    program("PUMP Gentle Breath", {{kDepth, 50}, {kRate, kRate4th}, {kShape, 40}, {kGate, 95}, {kMode, duck}},
            kPatFull);
    program("PUMP Eighth Pump", {{kDepth, 80}, {kRate, kRate8th}, {kShape, 80}, {kGate, 85}, {kMode, duck}}, kPatFull);
    program("PUMP Half Note", {{kDepth, 85}, {kRate, kRate4th}, {kShape, 60}, {kGate, 100}, {kMode, duck}}, "x.");
    program("PUMP Triplet Pump", {{kDepth, 75}, {kRate, kRate4thT}, {kShape, 70}, {kGate, 90}, {kMode, duck}},
            kPatFull);
    program("PUMP Swing Pump", {{kDepth, 70}, {kRate, kRate8th}, {kSwing, 55}, {kShape, 70}, {kGate, 80},
                                {kMode, duck}}, kPatFull);
    program("PUMP Dark Pump", {{kDepth, 90}, {kRate, kRate4th}, {kShape, 80}, {kGate, 80}, {kMode, duck},
                               {kFilt, 70}}, kPatFull);
    program("PUMP Wide Pump", {{kDepth, 80}, {kRate, kRate4th}, {kShape, 75}, {kGate, 85}, {kMode, duck},
                               {kStereo, spread}}, kPatFull);
    program("PUMP Snap Duck", {{kDepth, 100}, {kShape, 100}, {kGate, 100}, {kMode, duck}}, "x...");
    program("PUMP Accent Bounce", {{kDepth, 85}, {kRate, kRate8th}, {kShape, 60}, {kGate, 90}, {kMode, duck}}, "x5");
    program("PUMP Offbeat Duck", {{kDepth, 80}, {kRate, kRate8th}, {kShape, 80}, {kGate, 95}, {kMode, duck}}, ".x");

    // Stereo: the pattern moves between the channels.
    program("PAN Ping-Pong Chop", {{kDepth, 100}, {kShape, 90}, {kGate, 55}, {kStereo, pingPong}}, kPatFull);
    program("PAN Auto-Pan Waves", {{kDepth, 80}, {kRate, kRate8th}, {kShape, 0}, {kGate, 100}, {kStereo, autoPan}},
            kPatFull);
    program("PAN Slow Drift", {{kDepth, 60}, {kRate, kRate4th}, {kShape, 0}, {kGate, 100}, {kStereo, autoPan}},
            kPatFull);
    program("PAN Hard Switch", {{kDepth, 100}, {kRate, kRate8th}, {kShape, 100}, {kGate, 50}, {kStereo, autoPan}},
            kPatFull);
    program("PAN Spread Gate", {{kDepth, 100}, {kShape, 85}, {kGate, 50}, {kStereo, spread}}, kPatTrance);
    program("PAN Spread Tremolo", {{kDepth, 70}, {kRate, kRate8th}, {kShape, 0}, {kGate, 100}, {kStereo, spread}},
            kPatFull);
    program("PAN Ping-Pong 8ths", {{kDepth, 100}, {kRate, kRate8th}, {kShape, 70}, {kGate, 80}, {kStereo, pingPong}},
            kPatFull);
    program("PAN Triplet Bounce", {{kDepth, 100}, {kRate, kRate16thT}, {kShape, 80}, {kGate, 70},
                                   {kStereo, pingPong}}, kPatFull);
    program("PAN Swung Ping-Pong", {{kDepth, 100}, {kSwing, 55}, {kShape, 85}, {kGate, 60}, {kStereo, pingPong}},
            kPatFull);

    // Filter gates: closed steps go dark instead of silent.
    program("FILT Filter Gate", {{kDepth, 100}, {kShape, 75}, {kGate, 65}, {kFilt, 100}}, kPatTrance);
    program("FILT Wah Tremolo", {{kDepth, 80}, {kRate, kRate8th}, {kShape, 0}, {kGate, 100}, {kFilt, 100}}, kPatFull);
    program("FILT Dark 16ths", {{kDepth, 100}, {kShape, 60}, {kFilt, 100}}, kPatFull);
    program("FILT Filter Offbeat", {{kDepth, 100}, {kShape, 70}, {kGate, 75}, {kFilt, 100}}, kPatOffbeat);
    program("FILT Muffled Pump", {{kDepth, 90}, {kRate, kRate8th}, {kShape, 70}, {kGate, 90}, {kMode, duck},
                                  {kFilt, 100}}, kPatFull);
    program("FILT Wah Accents", {{kDepth, 100}, {kShape, 30}, {kGate, 90}, {kFilt, 100}}, kPatAccents);
    program("FILT Euclid Filter", {{kDepth, 100}, {kShape, 60}, {kGate, 70}, {kFilt, 85}}, kPatEuclid7);
    program("FILT Opening Bar", {{kDepth, 100}, {kGate, 85}, {kFilt, 100}}, kPatRampUp);
    program("FILT Filter Pan", {{kDepth, 85}, {kRate, kRate8th}, {kShape, 0}, {kGate, 100}, {kStereo, autoPan},
                                {kFilt, 100}}, kPatFull);
    program("FILT Triplet Filter", {{kDepth, 100}, {kRate, kRate8thT}, {kShape, 40}, {kGate, 70}, {kFilt, 100}},
            kPatFull);

    // Grooves: swing, clave figures, odd lengths against the bar.
    program("GROOVE Swing Shuffle", {{kDepth, 90}, {kSwing, 60}, {kShape, 85}, {kFilt, 35}}, kPatGallop);
    program("GROOVE Hard Shuffle", {{kDepth, 100}, {kSwing, 100}, {kShape, 90}, {kGate, 60}}, kPatFull);
    program("GROOVE Lazy Swing", {{kDepth, 85}, {kSwing, 45}, {kShape, 75}, {kGate, 65}}, kPatTrance);
    program("GROOVE Tresillo", {{kDepth, 100}, {kShape, 85}, {kGate, 80}}, "x..x..x.");
    program("GROOVE Son Clave", {{kDepth, 100}, {kShape, 85}, {kGate, 75}}, "x..x..x...x.x...");
    program("GROOVE Bossa Pulse", {{kDepth, 90}, {kShape, 70}, {kGate, 80}}, "x..x..x...x..x..");
    program("GROOVE Five Step Cycle", {{kDepth, 100}, {kLen, 5}, {kShape, 85}, {kGate, 65}}, "x.6x.");
    program("GROOVE Seven Step Cycle", {{kDepth, 100}, {kLen, 7}, {kShape, 80}, {kGate, 60}}, "x.5x.x.");
    program("GROOVE Swung Eighths", {{kDepth, 95}, {kRate, kRate8th}, {kSwing, 66}, {kShape, 75}, {kGate, 60}},
            kPatFull);
    program("GROOVE Ghost Notes", {{kDepth, 100}, {kShape, 80}, {kGate, 60}}, "x.3.x38.x.3.x.83");
    program("GROOVE Funk 16ths", {{kDepth, 100}, {kSwing, 25}, {kShape, 90}}, "x.6xx.6.x6.x.6x6");
    program("GROOVE Nine of Sixteen", {{kDepth, 100}, {kShape, 85}, {kGate, 55}}, "x.xx.x.x.xx.x.x.");

    // Effects: stutters, rises and fades, gates the input's level drives.
    program("FX Stutter 32", {{kDepth, 100}, {kRate, kRate32nd}, {kLen, 32}, {kShape, 100}, {kGate, 45},
                              {kStereo, spread}}, kPatStutter);
    program("FX Dynamic Chop", {{kDepth, 100}, {kShape, 85}, {kGate, 55}, {kDyn, -70}}, kPatOffbeat);
    program("FX Two Bar Riser", {{kDepth, 100}, {kRate, kRate8th}, {kShape, 90}, {kGate, 60}}, kPatRampUp);
    program("FX Fade Away", {{kDepth, 100}, {kShape, 90}}, kPatRampDn);
    program("FX Glitch Edit", {{kDepth, 100}, {kRate, kRate32nd}, {kShape, 100}, {kGate, 70}}, "xx.x...xxxx.x..x");
    program("FX Morse Code", {{kDepth, 100}, {kRate, kRate32nd}, {kLen, 32}, {kShape, 100}, {kGate, 80}},
            "x.x.xxx.x...xxx.x.x...xxx.xxx...");
    program("FX Transient Gate", {{kDepth, 100}, {kShape, 90}, {kGate, 30}, {kDyn, -100}}, kPatFull);
    program("FX Loud Chop", {{kDepth, 100}, {kShape, 85}, {kDyn, 80}}, kPatTrance);
    program("FX Bar Mute", {{kDepth, 90}, {kLen, 32}, {kShape, 100}, {kGate, 100}}, "xxxxxxxxxxxxxxxx................");
    program("FX Stutter Fill", {{kDepth, 100}, {kRate, kRate32nd}, {kLen, 8}, {kShape, 100}, {kGate, 55}}, "xxxx.x.x");
    program("FX Slice Shuffle", {{kDepth, 100}, {kRate, kRate16thT}, {kLen, 12}, {kShape, 95}, {kGate, 70},
                                 {kStereo, pingPong}}, "x.xx.x..xx.x");
    program("FX Broken Radio", {{kDepth, 100}, {kRate, kRate32nd}, {kShape, 100}, {kGate, 60}, {kStereo, spread},
                                {kFilt, 60}}, "x6.x9.4xx.7..x8.");
}

MPC_PLUGIN_ENTRY(Pulse)
