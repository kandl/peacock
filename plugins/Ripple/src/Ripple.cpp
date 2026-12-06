// Ripple - spectral delay for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Ripple splits the sound into 24 bands and lets each one echo at its own time, so a single hit
// falls apart: into a falling or rising streak of pitches (Tilt), a scatter of sparks (Scatter),
// or an arpeggio of its own partials on the beat (Steps). Every band's delay wanders on its own
// (Drift), so the pattern breathes and never quite repeats; each repeat can climb or sink in pitch
// (Climb), dull or thin (Damping), smear into a wash (Smear), and Freeze holds what goes round.
//
// Signal flow (per channel; ripple_dsp.h says how):
//
//   u = in + Feedback x clip(w)  ->  delay line, read at Time minus the STFT's latency
//     -> STFT (1024 points, hop 256) -> band b read o_b later (Shape x Spread x Time + Drift)
//     -> Climb (phase-locked pitch move) -> Damping (per-bin gain) -> Smear (random phase)
//     -> inverse STFT -> w (the wet, and what goes round)
//   out = (dry + (Low Cut, High Cut (w) - dry) x Mix) x Output
//
// Band b's n-th repeat lands at n (Time + o_b): a band with no offset repeats exactly on Time,
// so a synced echo sits on the grid to the sample. No latency is reported: the STFT's 29 ms come
// out of Time, which is why Time starts at 30 ms.
//
// Parameters (order and ids are permanent):
//    0 out     Output      -24..12 dB      master level (the host nudges it on load: harmless)
//    1 mix     Mix         0..100 %        dry/wet; the dry is never touched
//    2 sync    Sync        Off/On          Time from Division and the host tempo
//    3 time    Time        30..2000 ms     the base delay, free
//    4 div     Division    1/64..2/1       the base delay, synced
//    5 shape   Shape       Tilt..Steps     how each band's delay departs from the base
//    6 spread  Spread      -100..100 %     how far, as a share of the base delay; + the lows come
//                                          later (a falling streak), - the highs (a rising one)
//    7 steps   Steps       2..16           Steps: how many stripes the spectrum is cut into
//    8 seed    Seed        1..99           Scatter: which pattern of sparks
//    9 fb      Feedback    0..100 %        how much goes round (100 % = loop gain 0.95)
//   10 damp    Damping     -100..100 %     + the highs fade faster on every pass, - the lows
//   11 freeze  Freeze      Off/On          hold the pattern going round (waits for an echo)
//   12 climb   Climb       -12..12 st      each repeat moved in pitch, the partials kept harmonic
//   13 smear   Smear       0..100 %        each repeat's phases scattered: crisp echoes to a wash
//   14 drift   Drift       0..100 %        how far each band's delay wanders on its own
//   15 drate   Drift Rate  0.02..5 Hz      how fast it wanders
//   16 width   Width       0..100 %        the right channel's pattern moves to its own: the
//                                          tilt mirrored, the steps reversed, another seed, its
//                                          own drift and smear (0: a mono input stays mono)
//   17 lowcut  Low Cut     20..1000 Hz     on the wet
//   18 hicut   High Cut    500..20000 Hz   on the wet
//   19 vlvl    Viz Level   0..1            wet peak
//   20 vfrz    Viz Freeze  0..1            how frozen the loop is
//   21-44 ve1..ve24 Viz Echo 1..24         band k: where its echo sits (16 places) and how bright
//                                          it is now (4 steps), as frame / 63
//   45 dice    Dice        Off/On          momentary: roll a patch
//   46 dmode   Dice Mode   All..Nudge      what a roll touches

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"

#include "ripple_dsp.h"

#include <atomic>
#include <cmath>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

using namespace mpc::dsp;

namespace {

enum ParamIndex
{
    kOut = 0, kMix, kSync, kTime, kDiv, kShape, kSpread, kSteps, kSeed, kFeedback, kDamp, kFreeze, kClimb,
    kSmear, kDrift, kDriftRate, kWidth, kLowCut, kHighCut,
    kVizLevel, kVizFreeze, kVizEcho1,
    kDice = kVizEcho1 + ripple::kBands, kDiceMode,
    kNumParams,
    kNumSoundParams = kVizLevel   // what a program carries
};
static_assert(kVizLevel == 19 && kDice == 45 && kNumParams == 47, "DESIGN.md order");

// Indices in dsp/tempo.h's division table.
enum
{
    kDiv32 = 2, kDiv16T = 3, kDiv16 = 4, kDiv8T = 5, kDiv16D = 6, kDiv8 = 7, kDiv4T = 8, kDiv8D = 9, kDiv4 = 10,
    kDiv2T = 11, kDiv4D = 12, kDiv2 = 13, kDiv2D = 14, kDiv1 = 15, kDiv2Bars = 16
};

constexpr float kMaxLoopGain = 0.95f;

// The screen: 16 places along a band's line times 4 brightness steps.
constexpr int kVizPlaces = 16, kVizSteps = 4;
constexpr int kVizFrames = kVizPlaces * kVizSteps;

} // namespace

class Ripple : public mpc::Plugin
{
public:
    Ripple() : mpc::Plugin(makeInfo())
    {
        using mpc::floatParam;
        using mpc::logParam;
        using mpc::intParam;
        using mpc::boolParam;
        using mpc::choiceParam;
        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(floatParam("mix", "Mix", 0.0f, 100.0f, 35.0f, "%", 0));
        addParam(boolParam("sync", "Sync", true));
        addParam(logParam("time", "Time", 30.0f, 2000.0f, 250.0f, "ms", 0));
        addParam(choiceParam("div", "Division", divisionNames(), kDiv8));
        addParam(choiceParam("shape", "Shape", {"Tilt", "Scatter", "Steps"}, ripple::kTilt));
        addParam(floatParam("spread", "Spread", -100.0f, 100.0f, 40.0f, "%", 0));
        addParam(intParam("steps", "Steps", 2, 16, 4));
        addParam(intParam("seed", "Seed", 1, 99, 1));
        addParam(floatParam("fb", "Feedback", 0.0f, 100.0f, 45.0f, "%", 0));
        addParam(floatParam("damp", "Damping", -100.0f, 100.0f, 20.0f, "%", 0));
        addParam(boolParam("freeze", "Freeze", false));
        addParam(floatParam("climb", "Climb", -12.0f, 12.0f, 0.0f, "st", 2));
        addParam(floatParam("smear", "Smear", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("drift", "Drift", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("drate", "Drift Rate", 0.02f, 5.0f, 0.2f, "Hz", 2));
        addParam(floatParam("width", "Width", 0.0f, 100.0f, 30.0f, "%", 0));
        addParam(logParam("lowcut", "Low Cut", 20.0f, 1000.0f, 40.0f, "Hz", 0));
        addParam(logParam("hicut", "High Cut", 500.0f, 20000.0f, 20000.0f, "Hz", 0));
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(peacock::vizParam("vfrz", "Viz Freeze"));
        for (int b = 0; b < ripple::kBands; ++b)
        {
            const std::string id = "ve" + std::to_string(b + 1), name = "Viz Echo " + std::to_string(b + 1);
            addParam(peacock::vizParam(id.c_str(), name.c_str()));
        }
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Ripple: parameter count mismatch");

        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = sampleRate;
        engine_.set(settings(120.0));
        engine_.prepare(sampleRate);
        vizLevel_.prepare(sampleRate, 300.0f);
        vizFreeze_.prepare(sampleRate, 0.0f);
        for (int b = 0; b < ripple::kBands; ++b) { bandShown_[b] = -1.0f; bandHeld_[b] = 0.0f; bright_[b] = 0.0f; }
        bandTick_ = (int)(sr_ / 30.0);
    }

    // Resume, program change, state load: the wet fades out, the loop empties and the wet fades
    // back in (the dry plays on), so a program change never clicks.
    void reset() override
    {
        clearRequested_.store(true, std::memory_order_release);
        vizLevel_.reset();
        vizFreeze_.reset();
        bandTick_ = (int)(sr_ / 30.0);
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
    }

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
        if (clearRequested_.exchange(false, std::memory_order_acq_rel)) engine_.requestClear();

        const double bpm = ctx.transport.bpm > 1.0 ? ctx.transport.bpm : 120.0;
        engine_.set(settings(bpm));
        engine_.process(inL, inR, outL, outR, n);

        vizLevel_.update(*this, kVizLevel, peacock::levelToUnit(engine_.takeWetPeak()), n);
        vizFreeze_.update(*this, kVizFreeze, engine_.freezeAmount(), n);
        publishBands(n);
        dice_.publish(n, (float)sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Ripple";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'r', 'P', 'p');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.latencySamples = 0;   // the STFT's latency is inside the base delay
        info.tailSamples = 0;      // unknown: Feedback up to 0.95, Freeze forever
        return info;
    }

    ripple::Settings settings(double bpm) const
    {
        ripple::Settings s;
        const float ms = getBool(kSync) ? 1000.0f * beatsToSeconds(divisionBeats(getInt(kDiv)), bpm) : get(kTime);
        s.timeSamples = ms * 0.001f * (float)sr_;
        s.shape = clamp(getInt(kShape), 0, ripple::kNumShapes - 1);
        s.spread = get(kSpread) * 0.01f;
        s.steps = clamp(getInt(kSteps), 2, 16);
        s.seed = clamp(getInt(kSeed), 1, 99);
        s.feedback = get(kFeedback) * 0.01f * kMaxLoopGain;
        s.damp = get(kDamp) * 0.01f;
        s.freeze = getBool(kFreeze);
        s.climbSt = get(kClimb);
        s.smear = get(kSmear) * 0.01f;
        s.drift = get(kDrift) * 0.01f;
        s.driftHz = get(kDriftRate);
        s.width = get(kWidth) * 0.01f;
        s.lowCutHz = get(kLowCut);
        s.highCutHz = get(kHighCut);
        s.mix = get(kMix) * 0.01f;
        // 0 dB is not on the normalised grid (it reads back as 1e-6 dB): within a hundredth of a
        // dB it is exactly unity, so Mix 0 is the input bit for bit.
        s.gain = std::fabs(get(kOut)) < 0.01f ? 1.0f : dbToGain(get(kOut));
        return s;
    }

    // Band k's frame: where its echo sits along its line (its offset over the base delay, 16
    // places) and how bright it is (the band's energy in the wet, -60..-6 dB in 4 steps, rising at
    // once and falling over about 250 ms). The most changed are reported first, at most 8 per
    // 1/30 s.
    void publishBands(int n)
    {
        bandTick_ -= n;
        if (bandTick_ > 0) return;
        bandTick_ = (int)(sr_ / 30.0);
        const float base = engine_.baseDelay();
        const float scale = 16.0f / ((float)ripple::kN * (float)ripple::kN);
        for (int b = 0; b < ripple::kBands; ++b)
        {
            const float p = engine_.bandEnergy(b) * scale;
            const float db = p > 1.0e-12f ? 10.0f * std::log10(p) : -120.0f;
            float u = (db + 60.0f) / 54.0f;
            u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
            const float fallen = bright_[b] - 0.12f;
            bright_[b] = u > fallen ? u : (fallen > 0.0f ? fallen : 0.0f);
            int step = (int)(bright_[b] * (float)kVizSteps);
            step = step > kVizSteps - 1 ? kVizSteps - 1 : step;
            float x = engine_.bandOffset(b) / (base > 1.0f ? base : 1.0f);
            x = x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
            const int place = (int)std::lround(x * (float)(kVizPlaces - 1));
            bandHeld_[b] = (float)(place * kVizSteps + step) / (float)(kVizFrames - 1);
        }
        for (int r = 0; r < kBandReports; ++r)
        {
            int best = -1;
            float most = 0.5f / (float)(kVizFrames - 1);
            for (int b = 0; b < ripple::kBands; ++b)
            {
                const float d = std::fabs(bandHeld_[b] - bandShown_[b]);
                if (d > most) { most = d; best = b; }
            }
            if (best < 0) break;
            bandShown_[best] = bandHeld_[best];
            setNormalised(kVizEcho1 + best, bandHeld_[best]);
            notifyHostParameterChanged(kVizEcho1 + best);
        }
    }

    // One program: Init's values with `overrides` on top. The vector stops before the Viz
    // parameters and before Dice and Dice Mode, so a program change keeps the player's Dice Mode.
    void program(const char* name, std::initializer_list<std::pair<int, float>> overrides)
    {
        std::vector<float> v((size_t)kNumSoundParams);
        for (int i = 0; i < kNumSoundParams; ++i) v[(size_t)i] = param(i).def;
        for (const auto& o : overrides)
            if (o.first >= 0 && o.first < kNumSoundParams) v[(size_t)o.first] = o.second;
        addProgram(name, std::move(v));
    }

    void addPrograms();

    // Dice: Sound rolls what the pattern is (Shape, Spread, Steps, Seed) and what each pass does
    // (Feedback, Damping, Climb, Smear); Motion rolls the time base, the drift and the width. Output,
    // Mix, Freeze and the wet's cuts are never rolled.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.pick(kShape, kDiceSound, {ripple::kTilt, ripple::kTilt, ripple::kScatter, ripple::kScatter, ripple::kSteps,
                                    ripple::kSteps});
        d.lin(kSpread, kDiceSound, -90.0f, 90.0f);
        d.pick(kSteps, kDiceSound, {2, 3, 4, 4, 6, 8, 8, 12, 16});
        d.lin(kSeed, kDiceSound, 1.0f, 99.0f);
        d.lin(kFeedback, kDiceSound, 20.0f, 70.0f);
        d.lin(kDamp, kDiceSound, -40.0f, 70.0f).rest(0.0f, 0.2f);
        d.pick(kClimb, kDiceSound, {0, 0, 0, 0, 0, 0, 0, 12, 12, -12, 7, -5, 5, 0.25f, -0.25f});
        d.lin(kSmear, kDiceSound, 0.0f, 70.0f).rest(0.0f, 0.5f);
        d.pick(kSync, kDiceMotion, {1, 1, 1, 0});
        d.pick(kDiv, kDiceMotion, {kDiv16, kDiv8T, kDiv8, kDiv8, kDiv8D, kDiv4, kDiv4, kDiv4D, kDiv2});
        d.log(kTime, kDiceMotion, 120.0f, 900.0f);
        d.lin(kDrift, kDiceMotion, 0.0f, 70.0f).rest(0.0f, 0.2f);
        d.log(kDriftRate, kDiceMotion, 0.05f, 2.0f);
        d.lin(kWidth, kDiceMotion, 0.0f, 100.0f);
    }

    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clamp(getInt(kDiceMode), 0, (int)peacock::kNumDiceModes - 1);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        // A climbing loop with a lot going round piles up into a howl: a roll of the sound that
        // climbs keeps Feedback at 60 % or less (a Nudge stays a small step from where it was).
        const bool rollsSound = mode == peacock::kDiceAll || mode == peacock::kDiceSoundOnly;
        if (rollsSound && std::fabs(get(kClimb)) > 0.01f && get(kFeedback) > 60.0f)
        {
            set(kFeedback, 60.0f);
            dice_.mark(kFeedback);
        }
    }

    static constexpr int kBandReports = 8;

    double sr_ = 44100.0;
    ripple::Engine engine_;
    std::atomic<bool> clearRequested_{false};
    peacock::Dice dice_;
    uint32_t frames_ = 0;
    int bandTick_ = 0;
    float bandHeld_[ripple::kBands] = {}, bandShown_[ripple::kBands] = {}, bright_[ripple::kBands] = {};
    peacock::VizValue vizLevel_, vizFreeze_;
};

// The factory bank: Init, then category blocks. Each row is Init's values with the listed
// overrides; Output levels the bank on a drum loop over a pad (tests/check.py "programs").
void Ripple::addPrograms()
{
    const float sc = ripple::kScatter, st = ripple::kSteps;

    program("Init", {});

    // Tilt: one hit falls (or rises) through its own spectrum.
    program("CHIRP Falling Eighth", {{kSpread, 60}, {kFeedback, 40}, {kDrift, 10}});
    program("CHIRP Rising Sixteenth", {{kDiv, kDiv16}, {kSpread, -55}, {kFeedback, 50}, {kWidth, 50}});
    program("CHIRP Long Fall", {{kDiv, kDiv4}, {kSpread, 90}, {kFeedback, 55}, {kDamp, 30}, {kMix, 40}});
    program("CHIRP Dotted Swoop", {{kDiv, kDiv8D}, {kSpread, 75}, {kWidth, 60}});
    program("CHIRP Mirror Pair", {{kSpread, 70}, {kWidth, 100}});
    program("CHIRP Short Zip", {{kSync, 0}, {kTime, 60}, {kSpread, 100}, {kFeedback, 30}, {kMix, 30}});
    program("CHIRP Dark Dive", {{kSpread, 85}, {kDamp, 60}, {kFeedback, 60}, {kHighCut, 6000}});
    program("CHIRP Bright Lift", {{kSpread, -80}, {kDamp, -40}, {kLowCut, 200}, {kFeedback, 50}});

    // Scatter: the bands land in a seeded order, a spray of sparks.
    program("SCATTER Sparks", {{kShape, sc}, {kSpread, 70}, {kSeed, 7}, {kFeedback, 40}});
    program("SCATTER Glass Rain", {{kShape, sc}, {kDiv, kDiv16}, {kSpread, 100}, {kSeed, 23}, {kFeedback, 55},
                                   {kDamp, -20}, {kLowCut, 300}});
    program("SCATTER Dust Motes", {{kShape, sc}, {kSpread, 50}, {kSeed, 42}, {kSmear, 20}, {kDrift, 30},
                                   {kFeedback, 50}});
    program("SCATTER Wide Spray", {{kShape, sc}, {kSpread, 90}, {kSeed, 3}, {kWidth, 100}});
    program("SCATTER Quarter Sprinkle", {{kShape, sc}, {kDiv, kDiv4}, {kSpread, 60}, {kSeed, 61}, {kFeedback, 35},
                                         {kMix, 40}});
    program("SCATTER Broken Glass", {{kShape, sc}, {kSync, 0}, {kTime, 140}, {kSpread, 100}, {kSeed, 88},
                                     {kFeedback, 60}, {kDamp, -50}});
    program("SCATTER Soft Shards", {{kShape, sc}, {kSeed, 15}, {kDamp, 50}, {kSmear, 30}, {kFeedback, 50}});
    program("SCATTER Triplet Seeds", {{kShape, sc}, {kDiv, kDiv8T}, {kSpread, 80}, {kSeed, 9}, {kWidth, 70}});

    // Steps: the spectrum cut into stripes, each a step of the grid later (Spread 100 %).
    program("STEPS Four Stairs", {{kShape, st}, {kSpread, 100}, {kFeedback, 35}});
    program("STEPS Triplet Ladder", {{kShape, st}, {kSteps, 3}, {kDiv, kDiv4}, {kSpread, 100}, {kFeedback, 40}});
    program("STEPS Eight Down", {{kShape, st}, {kSteps, 8}, {kDiv, kDiv4}, {kSpread, 100}, {kFeedback, 40},
                                 {kWidth, 0}});
    program("STEPS Rising Arp", {{kShape, st}, {kSteps, 6}, {kDiv, kDiv4}, {kSpread, -100}});
    program("STEPS Two Halves", {{kShape, st}, {kSteps, 2}, {kSpread, 100}, {kFeedback, 55}, {kWidth, 60}});
    program("STEPS Sixteen Rain", {{kShape, st}, {kSteps, 16}, {kDiv, kDiv2}, {kSpread, 100}, {kFeedback, 40},
                                   {kDamp, 30}});
    program("STEPS Bar Arpeggio", {{kShape, st}, {kSteps, 8}, {kDiv, kDiv1}, {kSpread, -100}, {kFeedback, 30},
                                   {kMix, 40}});
    program("STEPS Mirrored Stairs", {{kShape, st}, {kDiv, kDiv4}, {kSpread, 100}, {kWidth, 100}});

    // Climb: every repeat moved in pitch, the partials kept harmonic.
    program("CLIMB Octave Shimmer", {{kClimb, 12}, {kFeedback, 50}, {kDiv, kDiv4}, {kSpread, 30}, {kDamp, 30},
                                     {kSmear, 15}});
    program("CLIMB Fifth Spiral", {{kClimb, 7}, {kFeedback, 55}, {kDiv, kDiv8D}, {kSpread, 50}});
    program("CLIMB Sinking Stair", {{kClimb, -5}, {kFeedback, 55}, {kShape, st}, {kSpread, 100}, {kDiv, kDiv4}});
    program("CLIMB Down Octave", {{kClimb, -12}, {kFeedback, 50}, {kDiv, kDiv4}, {kSpread, -40}});
    program("CLIMB Detuned Spiral", {{kClimb, 0.25f}, {kFeedback, 70}, {kDrift, 40}});
    program("CLIMB Sagging Loop", {{kClimb, -0.25f}, {kFeedback, 75}, {kDrift, 30}, {kWidth, 60}, {kDamp, 30}});
    program("CLIMB Fourth Sparkle", {{kClimb, 5}, {kShape, sc}, {kSpread, 70}, {kSeed, 12}, {kFeedback, 50}});
    program("CLIMB Cathedral Lift", {{kClimb, 12}, {kFeedback, 60}, {kDiv, kDiv2}, {kSmear, 40}, {kDamp, 40},
                                     {kMix, 40}});

    // Smear: each pass scatters the phases, from soft echoes to a wash.
    program("SMEAR Soft Wash", {{kSmear, 50}, {kFeedback, 55}, {kDiv, kDiv4}, {kSpread, 30}});
    program("SMEAR Fog Bank", {{kSmear, 80}, {kFeedback, 65}, {kDiv, kDiv2}, {kDamp, 50}, {kDrift, 30}});
    program("SMEAR Grain Halo", {{kSmear, 35}, {kShape, sc}, {kSpread, 60}, {kSeed, 31}, {kFeedback, 50}});
    program("SMEAR Tape Ghost", {{kSmear, 25}, {kFeedback, 60}, {kDamp, 60}, {kDrift, 50}, {kDriftRate, 0.6f},
                                 {kHighCut, 5000}});
    program("SMEAR Blurred Chirp", {{kSmear, 40}, {kSpread, 80}, {kFeedback, 50}});
    program("SMEAR Bright Mist", {{kSmear, 60}, {kDamp, -40}, {kLowCut, 300}, {kFeedback, 55}, {kWidth, 80}});
    program("SMEAR Slow Melt", {{kSmear, 70}, {kSync, 0}, {kTime, 900}, {kFeedback, 60}, {kDrift, 40},
                                {kDriftRate, 0.05f}});
    program("SMEAR Underwater", {{kSmear, 50}, {kDamp, 80}, {kHighCut, 2500}, {kFeedback, 60}, {kDiv, kDiv4}});

    // Freeze: "Ready" programs are set up to be frozen (press Freeze); "Waiting" ones load frozen
    // and hold the first thing that comes round.
    program("FREEZE Ready Wash", {{kFeedback, 70}, {kSmear, 40}, {kDiv, kDiv2}, {kSpread, 50}, {kMix, 45}});
    program("FREEZE Ready Shimmer", {{kFeedback, 60}, {kClimb, 12}, {kSmear, 30}, {kDiv, kDiv4}, {kMix, 40}});
    program("FREEZE Waiting Chord", {{kFreeze, 1}, {kDiv, kDiv2}, {kSpread, 60}, {kDrift, 30}, {kMix, 40}});
    program("FREEZE Waiting Sparks", {{kFreeze, 1}, {kShape, sc}, {kSeed, 5}, {kSpread, 90}, {kDiv, kDiv4},
                                      {kMix, 40}});
    program("FREEZE Ready Steps", {{kShape, st}, {kSteps, 8}, {kSpread, 100}, {kDiv, kDiv1}, {kFeedback, 65}});
    program("FREEZE Ready Drift", {{kDrift, 60}, {kDriftRate, 0.1f}, {kFeedback, 70}, {kSmear, 20}, {kDiv, kDiv4}});
    program("FREEZE Ready Dark", {{kDamp, 50}, {kFeedback, 70}, {kSmear, 50}, {kHighCut, 4000}, {kDiv, kDiv2}});
    program("FREEZE Waiting Bloom", {{kFreeze, 1}, {kSpread, 80}, {kDrift, 50}, {kWidth, 100}, {kDiv, kDiv2}});

    // Drum: short, synced, the low end kept out of the loop.
    program("DRUM Hat Sparkle", {{kDiv, kDiv16}, {kShape, sc}, {kSpread, 50}, {kSeed, 17}, {kFeedback, 35},
                                 {kLowCut, 2000}, {kMix, 30}});
    program("DRUM Snare Chirp", {{kSpread, 70}, {kFeedback, 30}, {kLowCut, 300}, {kMix, 30}});
    program("DRUM Kick Fall", {{kDiv, kDiv4}, {kSpread, 60}, {kFeedback, 25}, {kHighCut, 3000}, {kMix, 30}});
    program("DRUM Break Steps", {{kShape, st}, {kSpread, 100}, {kFeedback, 35}, {kLowCut, 150}, {kMix, 30}});
    program("DRUM Glitch Spray", {{kShape, sc}, {kDiv, kDiv16T}, {kSpread, 100}, {kSeed, 77}});
    program("DRUM Dub Tilt", {{kDiv, kDiv4D}, {kSpread, 50}, {kFeedback, 60}, {kDamp, 60}, {kLowCut, 200},
                              {kMix, 30}});
    program("DRUM Tight Rise", {{kDiv, kDiv16}, {kSpread, -60}, {kFeedback, 30}, {kWidth, 60}, {kMix, 25}});
    program("DRUM Room Shards", {{kShape, sc}, {kSync, 0}, {kTime, 90}, {kSpread, 100}, {kSeed, 50},
                                 {kFeedback, 40}, {kSmear, 20}, {kMix, 25}});

    // Drift: every band's delay wandering on its own.
    program("DRIFT Breathing Fall", {{kDrift, 50}, {kDriftRate, 0.15f}, {kSpread, 50}, {kFeedback, 50}});
    program("DRIFT Seasick Bands", {{kDrift, 80}, {kDriftRate, 0.6f}, {kSpread, 20}, {kFeedback, 55}, {kWidth, 70}});
    program("DRIFT Warped Tape", {{kDrift, 60}, {kDriftRate, 0.3f}, {kDamp, 50}, {kHighCut, 7000}, {kFeedback, 60},
                                  {kSmear, 15}});
    program("DRIFT Slow Tide", {{kDrift, 70}, {kDriftRate, 0.04f}, {kDiv, kDiv4}, {kFeedback, 60}, {kSpread, 30}});
    program("DRIFT Quivering", {{kDrift, 35}, {kDriftRate, 3}});
    program("DRIFT Loose Steps", {{kShape, st}, {kSteps, 6}, {kSpread, 100}, {kDrift, 50}, {kDriftRate, 0.25f},
                                  {kDiv, kDiv4}});
    program("DRIFT Wandering Sparks", {{kShape, sc}, {kSeed, 33}, {kSpread, 70}, {kDrift, 60}, {kDriftRate, 0.5f},
                                       {kFeedback, 50}});
    program("DRIFT Detuned Haze", {{kDrift, 50}, {kClimb, 0.25f}, {kSmear, 30}, {kFeedback, 65}, {kDiv, kDiv4}});

    // FX: the far ends.
    program("FX Spectral Rewind", {{kClimb, -12}, {kShape, st}, {kSteps, 16}, {kSpread, -100}, {kDiv, kDiv2},
                                   {kFeedback, 55}});
    program("FX Laser Comb", {{kSync, 0}, {kTime, 30}, {kSpread, 100}, {kFeedback, 80}, {kDamp, -30}, {kMix, 30}});
    program("FX Robot Chatter", {{kShape, st}, {kSteps, 2}, {kSpread, 100}, {kSync, 0}, {kTime, 45},
                                 {kFeedback, 70}, {kMix, 30}});
    program("FX Ascending Ghost", {{kClimb, 7}, {kFeedback, 65}, {kSmear, 60}, {kDiv, kDiv4}, {kDamp, 30}});
    program("FX Bit Rain", {{kShape, sc}, {kDiv, kDiv32}, {kSpread, 100}, {kSeed, 64}, {kFeedback, 50},
                            {kLowCut, 1000}});
    program("FX Inside Out", {{kSpread, -100}, {kWidth, 100}, {kClimb, -5}, {kFeedback, 50}, {kDiv, kDiv8D}});
    program("FX Endless Fall", {{kClimb, -1}, {kFeedback, 70}, {kSpread, 100}, {kDiv, kDiv4}, {kDamp, 40}});
    program("FX Thin Air", {{kDamp, -100}, {kLowCut, 600}, {kSmear, 50}, {kFeedback, 60}, {kWidth, 100},
                            {kMix, 40}});
}

MPC_PLUGIN_ENTRY(Ripple)
