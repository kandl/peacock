// Shard - tempo-locked break edits for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// The edits a producer makes by hand on a drum break, played live on the beat: on every grid
// step the plugin may replace the step with an edit of the audio that just played. Ratchets of
// the step's own hit, the step before played again or backwards, a slice from further back, a
// tape stop or spin-up, a slice dissolving into a grain cloud, or a slice frozen into a loop.
//
// Signal flow (per sample, stereo):
//
//   input -> history ring (written unless Freeze holds it; shard_dsp.h)
//         -> at each grid boundary: chance (Mutation) of an edit, its kind and slice (Plan)
//         -> the edit's voice: repeats of the slice with Pitch, Drift, Gate, Decay, a Filter
//            sweep and Tone; crossfaded (Edge) from the voice before
//         -> + the smear cloud's grains
//   out = (dry + (wet - dry) x Mix) x Output
//
// Between edits the voice is "dry": wet = dry, so Mix only matters while an edit plays.
//
// Timing (unchanged from 0.1.1). The grid comes from the host's beat position, never from a
// free clock. The MPC Live II reports a slightly quantised position (about 10 samples of jitter
// at 140 bpm), so the plugin carries its own sample-accurate clock through jitter of up to
// 1/960 beat plus two samples and only re-anchors on a larger jump (a seek or a loop wrap),
// which also discards the history. In 0.1.0 every block looked like a seek and nothing
// played. Stopped, the plugin passes the input.
//
// What a step can become (Plan kinds, decided from the seed and the step's position, so the
// same song position always gets the same edit):
//
//   Repeat   Repeats copies of a slice one Grid step / Repeats long. With 2 or more repeats
//            the slice is the step's own start, captured as it plays: the first repeat is
//            the live audio and the rest repeat it (a ratchet of the hit on the grid line).
//            With 1 repeat, reversed, or smeared it is the slice just before the boundary.
//            Scatter reaches back up to four beats, in whole slices. Pitch steps each repeat
//            (or glides, Pitch Mode), Drift loosens their timing and tuning, Gate shortens
//            them, Decay fades them, Filter sweeps across them.
//   Stop     a tape stop of the step (chance Stop; one in four of those is a spin-up from
//            rest instead), on the step's own audio.
//   Smear    a Repeat whose slice dissolves into a grain cloud over the first half of the step.
//   Frozen   Freeze: at the next boundary the slice playing (or the one just before) loops
//            until Freeze is turned off; the history stops being written while it holds.
//
// Parameters (order and ids are permanent; 0..10 are 0.1.1's and keep their kinds and ranges):
//    0 output   Output      -24..0 dB         master level (the host nudges it on load)
//    1 mutation Mutation    0..100 %          chance a step is edited
//    2 repeats  Repeats     1..8              repeats in one step
//    3 reverse  Reverse     0..100 %          chance an edit plays backwards
//    4 mix      Mix         0..100 %          dry/wet while an edit plays
//    5 grid     Grid        1/4, 1/8, 1/16, 1/32   the step
//    6 scatter  Scatter     0..100 %          how far back (up to 4 beats) a slice may come from
//    7 freeze   Freeze      Off/On            hold the slice as a loop, from the next boundary
//    8 tone     Tone        500..18000 Hz     low-pass on the edits (18 kHz: open)
//    9 edge     Edge        0.5..10 ms        seam and crossfade time
//   10 seed     Seed        1..9999           which steps are edited, and how
//   11 pitch    Pitch       -12..12 st        pitch step per repeat
//   12 pmode    Pitch Mode  Step, Glide       steps per repeat, or a continuous glide (tape)
//   13 decay    Decay       0..100 %          repeats fade: -30 dB over the step at 100 %
//   14 gate     Gate        10..100 %         how much of its slot a repeat sounds
//   15 stop     Stop        0..100 %          chance an edit is a tape stop or spin-up
//   16 filter   Filter      -100..100 %       low-pass closes (-) or high-pass opens (+) over the step
//   17 drift    Drift       0..100 %          repeats off the grid and out of tune
//   18 smear    Smear       0..100 %          chance an edit dissolves into grains
//   19 vgrid    Viz Grid    0..1              the step in the bar, at the current Grid
//   20 vslice   Viz Slice   0..1              where the slice came from (beats back)
//   21 vevent   Viz Event   0..1              the edit playing
//   22 vlvl     Viz Level   0..1              output peak
//   23 dice     Dice        Off/On            press: roll a new patch (springs back)
//   24 dmode    Dice Mode   All/Sound/Motion/Nudge
//
// Dice (shared/peacock/dice.h): Sound is the edits' character (Repeats, Grid, Pitch, Pitch
// Mode, Decay, Gate, Filter, Drift, Tone, Edge), Motion the chances (Mutation, Reverse, Stop,
// Smear, Scatter) and the Seed, which deals the pattern. Output, Mix and Freeze are never rolled.

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/noise.h"
#include "dsp/smoother.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/grain.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"

#include "shard_dsp.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

using shard::Kind;
using shard::Plan;
using shard::Stereo;

namespace {

enum Params
{
    kOutput = 0, kMutation, kRepeats, kReverse, kMix, kGrid, kScatter, kFreeze, kTone, kEdge, kSeed,
    kPitch, kPitchMode, kDecay, kGate, kStop, kFilter, kDrift, kSmear,
    kVizGrid, kVizSlice, kVizEvent, kVizLevel, kDice, kDiceMode, kNumParams
};
static_assert(kSeed == 10 && kSmear == 18 && kVizGrid == 19 && kDice == 23 && kNumParams == 25, "DESIGN order");

enum { kGrid4 = 0, kGrid8, kGrid16, kGrid32 };
enum { kStep = 0, kGlide };

constexpr int kCellOffset[4] = {0, 4, 12, 28};   // Viz Grid frames: 4 + 8 + 16 + 32 cells
constexpr int kGridFrames = 60;
constexpr int kSliceFrames = 34;                 // Viz Slice: none, then 0..4 beats back in eighths
constexpr int kEventFrames = 21;                 // Viz Event: none, repeat x1..8, reverse x1..8, stop, spin, smear, freeze

constexpr int kAnchorPad = 64;                   // silent frames written before a new take (> the half-band's 47 taps)
constexpr float kSpinShare = 0.25f;              // of the Stop edits, the share that spin up instead
constexpr double kHistorySeconds = 11.0;

constexpr float kDiceNudgeStep = 0.2f;           // a Nudge fix moves a knob by at most this much of its travel

float stepCode(const Plan& p)
{
    switch (p.kind)
    {
        case Kind::Dry: return 0.0f;
        case Kind::Repeat: return (float)((p.reverse ? 8 : 0) + p.repeats);
        case Kind::Stop: return 17.0f;
        case Kind::Spin: return 18.0f;
        case Kind::Smear: return 19.0f;
        case Kind::Frozen: return 20.0f;
    }
    return 0.0f;
}

} // namespace

class Shard final : public mpc::Plugin
{
public:
    Shard() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        addParam(floatParam("output", "Output", -24, 0, 0, "dB", 1));
        addParam(floatParam("mutation", "Mutation", 0, 100, 35, "%", 0));
        addParam(intParam("repeats", "Repeats", 1, 8, 2));
        addParam(floatParam("reverse", "Reverse", 0, 100, 20, "%", 0));
        addParam(floatParam("mix", "Mix", 0, 100, 100, "%", 0));
        addParam(choiceParam("grid", "Grid", {"1/4", "1/8", "1/16", "1/32"}, kGrid8));
        addParam(floatParam("scatter", "Scatter", 0, 100, 0, "%", 0));
        addParam(boolParam("freeze", "Freeze", false));
        addParam(logParam("tone", "Tone", 500, 18000, 18000, "Hz", 0));
        addParam(floatParam("edge", "Edge", 0.5f, 10, 2, "ms", 1));
        addParam(intParam("seed", "Seed", 1, 9999, 42));
        addParam(floatParam("pitch", "Pitch", -12, 12, 0, "st", 1));
        addParam(choiceParam("pmode", "Pitch Mode", {"Step", "Glide"}, kStep));
        addParam(floatParam("decay", "Decay", 0, 100, 0, "%", 0));
        addParam(floatParam("gate", "Gate", 10, 100, 100, "%", 0));
        addParam(floatParam("stop", "Stop", 0, 100, 0, "%", 0));
        addParam(floatParam("filter", "Filter", -100, 100, 0, "%", 0));
        addParam(floatParam("drift", "Drift", 0, 100, 0, "%", 0));
        addParam(floatParam("smear", "Smear", 0, 100, 0, "%", 0));
        addParam(peacock::vizParam("vgrid", "Viz Grid"));
        addParam(peacock::vizParam("vslice", "Viz Slice"));
        addParam(peacock::vizParam("vevent", "Viz Event"));
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Shard: parameter count mismatch");
        addPrograms();
        setupDice();
        windows_.build();
    }

    void prepare(double sampleRate, int) override
    {
        sr_ = std::isfinite(sampleRate) ? mpc::clamp(sampleRate, 8000.0, 192000.0) : 44100.0;
        history_.prepare(sr_, kHistorySeconds);
        cloud_.prepare(&windows_);
        gain_.setTime(10, sr_);
        mix_.setTime(10, sr_);
        tone_.setTime(10, sr_);
        vizGrid_.prepare(sr_, 0.0f);
        vizSlice_.prepare(sr_, 0.0f);
        vizEvent_.prepare(sr_, 0.0f);
        vizLevel_.prepare(sr_, 300.0f);
        clear();
    }

    // Resume, state load and program change all land here. A program change keeps the edit that
    // is playing (the next boundary decides with the new settings), so browsing never clicks;
    // anything else forgets the history behind a short crossfade, as 0.1.1 did at once.
    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
        if (currentProgram() != resetProgram_)
        {
            resetProgram_ = currentProgram();
            return;
        }
        clearRequested_.store(true, std::memory_order_release);
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        return peacock::valueWithUnit(param(index), plainValue, out);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        takeDice();
        frames_ += (uint32_t)ctx.numFrames;
        // The MPC repaints a control only when told it moved: after a program change, report
        // every parameter (0.1.1 patched the SDK for this; here it goes through the Dice queue).
        if (currentProgram() != shownProgram_)
        {
            shownProgram_ = currentProgram();
            for (int i = 0; i < kVizGrid; ++i) dice_.mark(i);
        }
        const int n = ctx.numFrames;
        if (n <= 0) return;
        const Settings s = readSettings();
        gain_.setTarget(mpc::dsp::dbToGain(get(kOutput)));
        mix_.setTarget(get(kMix) * 0.01f);
        tone_.setTarget(toneCoefficient(get(kTone)));
        if (clearRequested_.exchange(false, std::memory_order_acq_rel))
        {
            running_ = false;   // re-anchors below: the history refills, Freeze lets go
            lastStep_ = noStep;
            gain_.snap(mpc::dsp::dbToGain(get(kOutput)));   // a loaded state starts at its values
            mix_.snap(get(kMix) * 0.01f);
            tone_.snap(toneCoefficient(get(kTone)));
        }

        const auto& t = ctx.transport;
        const bool run = t.valid && t.playing && t.tempoValid && t.ppqValid && std::isfinite(t.bpm) && t.bpm >= 30 &&
                         t.bpm <= 300 && std::isfinite(t.ppqPos) && std::abs(t.ppqPos) < 1.0e12;
        const double bpm = run ? mpc::clamp(t.bpm, 30.0, 300.0) : 120.0;
        const double beatPerSample = bpm / (60.0 * sr_);
        const double gridBeats = 1.0 / (double)(1 << s.grid);
        const double gridSamples = gridBeats / beatPerSample;
        // Live II reports a slightly quantized PPQ clock (observed ~10 sample errors at 140 BPM).
        // Carry a sample-accurate clock through that jitter; otherwise every block looks like a
        // seek and the history never fills. Allow one 1/960-beat tick plus two samples of
        // numeric error. Genuine larger jumps and loop wraps re-anchor and discard old audio.
        const double tolerance = 1.0 / 960.0 + 2.0 * beatPerSample;
        const bool seek = run && running_ && std::abs(t.ppqPos - expectedPpq_) > tolerance;
        const double ppq = run && running_ && !seek ? expectedPpq_ : t.ppqPos;
        if (run != running_ || seek)
        {
            newTake();   // refill on Play, Stop, seek or transport loop
            frozen_ = false;
            pending_ = false;
            transitionTo(Plan{}, s.edge, 0);
            lastStep_ = noStep;
        }
        running_ = run;

        // Beat arithmetic per block and per decision, not per sample. Each step is decided one
        // Edge before its grid line, so the crossfade into the edit ends on the line.
        int decideAt = n;
        int64_t next = 0, nextLine = 0;
        if (run)
        {
            const int64_t step = (int64_t)std::floor(ppq / gridBeats + 1.0e-9);
            // Just anchored: decide now only on the step's own grid line, else wait for the next.
            if (lastStep_ == noStep) lastStep_ = ppq - (double)step * gridBeats <= tolerance ? step - 1 : step;
            else if (s.grid != lastGrid_) lastStep_ = step;   // a new Grid starts on its next line
            next = lastStep_ + 1;
            nextLine = boundaryFrame(next, gridBeats, ppq, beatPerSample);
            decideAt = (int)mpc::clamp<int64_t>(nextLine - s.edge, 0, n);
        }
        lastGrid_ = s.grid;

        float peak = 0.0f;
        const int64_t mask = history_.capacity() - 1;
        for (int i = 0; i < n; ++i)
        {
            // Read both channels before writing either (in-place host buffers).
            const float dryL = input(ctx, 0, i);
            const float dryR = ctx.numInputs > 1 ? input(ctx, 1, i) : dryL;
            if (i >= decideAt)
            {
                // The history stood still while frozen: a slice across that gap would jump, so
                // what comes after a Freeze is a new take.
                if (frozen_ && !s.freeze) newTake();
                const int ahead = (int)std::max<int64_t>(0, nextLine - i);   // frames to the grid line
                selectSlice(next, written_ + ahead, ahead, gridSamples, beatPerSample, s);
                lastStep_ = next++;
                nextLine = boundaryFrame(next, gridBeats, ppq, beatPerSample);
                decideAt = (int)mpc::clamp<int64_t>(nextLine - s.edge, i + 1, n);
            }
            if (pending_)
            {
                // A reversed slice or a spin-up cannot start early: it starts on the line.
                if (pendingIn_ == 0)
                {
                    pending_ = false;
                    transitionTo(pendingPlan_, pendingEdge_, 0);
                }
                else --pendingIn_;
            }
            // Written before the voices read, so a ratchet's first repeat is the live frame. A
            // frozen loop stops the writing once the crossfade into it is over.
            if (current_.p.kind != Kind::Frozen || transitionLeft_ > 0 || pending_)
            {
                history_.write(written_, dryL, dryR);
                ++written_;
            }
            const float coeff = tone_.process();
            Stereo wet = voiceOut(current_, dryL, dryR, coeff, s.gate, &cloud_, mask);
            if (transitionLeft_ > 0)
            {
                const Stereo old = voiceOut(previous_, dryL, dryR, coeff, s.gate, nullptr, mask);
                const float blend = shard::smooth(1.0f - (float)transitionLeft_ / (float)transitionLength_);
                wet.l = old.l + (wet.l - old.l) * blend;
                wet.r = old.r + (wet.r - old.r) * blend;
                if (--transitionLeft_ == 0) previous_.clear();
            }
            if (!cloud_.idle())
            {
                const Stereo c = cloud_.render(history_, mask);
                cloudLp_[0] += coeff * (c.l - cloudLp_[0]);
                cloudLp_[1] += coeff * (c.r - cloudLp_[1]);
                wet.l += cloudLp_[0];
                wet.r += cloudLp_[1];
            }
            const float mix = mix_.process(), gain = gain_.process();
            const float outL = (dryL + (wet.l - dryL) * mix) * gain;
            const float outR = (dryR + (wet.r - dryR) * mix) * gain;
            if (ctx.numOutputs > 0 && ctx.outputs && ctx.outputs[0]) ctx.outputs[0][i] = outL;
            if (ctx.numOutputs > 1 && ctx.outputs && ctx.outputs[1]) ctx.outputs[1][i] = outR;
            peak = std::max(peak, std::max(std::fabs(outL), std::fabs(outR)));
        }
        if (run) expectedPpq_ = ppq + n * beatPerSample;
        updateViz(run, ppq, beatPerSample, s.grid, peak, n);
        dice_.publish(n, (float)sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    struct Settings
    {
        float mutation, reverse, scatter, stop, smear;   // chances, 0..1
        int repeats, grid, edge;                         // edge in frames
        uint32_t seed;
        bool freeze, glide;
        float pitch, decay, gate, filter, drift;
    };
    static constexpr int64_t noStep = std::numeric_limits<int64_t>::min();

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "Shard";
        i.vendor = "Peacock";
        i.uniqueId = MPC_FOURCC('P', 'Z', '5', 'h');   // == "uid" in plugin.json; the saved projects know it
        i.version = 1000;                               // 1.0.0
        i.isInstrument = false;
        i.numInputs = i.numOutputs = 2;
        i.tailSamples = 0;   // Freeze may hold audio while the transport plays
        return i;
    }

    Settings readSettings() const
    {
        return {get(kMutation) * 0.01f, get(kReverse) * 0.01f, get(kScatter) * 0.01f, get(kStop) * 0.01f,
                get(kSmear) * 0.01f, mpc::clamp(getInt(kRepeats), 1, shard::kMaxRepeats), mpc::clamp(getInt(kGrid), 0, 3),
                std::max(1, (int)(sr_ * get(kEdge) * 0.001)), (uint32_t)getInt(kSeed), getBool(kFreeze),
                getInt(kPitchMode) == kGlide, get(kPitch), get(kDecay) * 0.01f, get(kGate) * 0.01f,
                get(kFilter) * 0.01f, get(kDrift) * 0.01f};
    }

    float toneCoefficient(float hz) const
    {
        return hz >= 17999.0f ? 1.0f : 1.0f - std::exp(-6.28318530718f * hz / (float)sr_);
    }

    static float input(const mpc::ProcessContext& ctx, int ch, int i)
    {
        return ctx.inputs && ch < ctx.numInputs && ctx.inputs[ch] ? ctx.inputs[ch][i] : 0.0f;
    }

    // The frame (from this block's start; negative if passed) of step `step`'s grid line.
    static int64_t boundaryFrame(int64_t step, double grid, double ppq, double increment)
    {
        const double n = std::ceil(((double)step * grid - ppq) / increment - 1.0e-6);
        return n >= 1.0e9 ? (int64_t)1e9 : (n <= -1.0e9 ? (int64_t)-1e9 : (int64_t)n);
    }

    Stereo voiceOut(shard::Voice& v, float dryL, float dryR, float coeff, float gate, shard::Cloud* cloud,
                    int64_t mask)
    {
        if (!v.active()) return {dryL, dryR};
        return v.render(history_, coeff, gate, cloud, mask, (float)sr_);
    }

    // Starts a new take in the history: edits read only what is written from here on. A few
    // silent frames go in first, so the interpolators and decimators see silence, not the old
    // take, before the new one.
    void newTake()
    {
        for (int i = 0; i < kAnchorPad; ++i) history_.write(written_++, 0.0f, 0.0f);
        historyStart_ = written_;
    }

    // Crossfades from the edit playing to `plan` over `frames`, the new one starting at t0
    // (<= 0: its pre-roll before the grid line).
    void transitionTo(const Plan& plan, int frames, int t0)
    {
        cloud_.release(frames);   // a smear's grains leave with the edit that spawned them
        previous_ = current_;
        current_.begin(plan, sr_, t0);
        transitionLength_ = std::max(1, frames);
        transitionLeft_ = transitionLength_;
    }

    // Starts `plan` now if it can play before its grid line (`ahead` frames away), else on it.
    void schedule(Plan& plan, int ahead, int edge)
    {
        if (ahead == 0 || !plan.active() || plan.canPreroll())
        {
            transitionTo(plan, edge, -plan.pre);
            return;
        }
        pendingPlan_ = plan;
        pendingIn_ = ahead;
        pendingEdge_ = edge;
        pending_ = true;
    }

    void clear()
    {
        written_ = historyStart_ = 0;
        current_.clear();
        previous_.clear();
        cloud_.clear();
        transitionLeft_ = 0;
        frozen_ = running_ = pending_ = false;
        lastStep_ = noStep;
        lastGrid_ = -1;
        expectedPpq_ = 0;
        cloudLp_[0] = cloudLp_[1] = 0.0f;
        gain_.snap(mpc::dsp::dbToGain(get(kOutput)));
        mix_.snap(get(kMix) * 0.01f);
        tone_.snap(toneCoefficient(get(kTone)));
        vizGrid_.reset();
        vizSlice_.reset();
        vizEvent_.reset();
        vizLevel_.reset();
    }

    // Slices back that Scatter reaches: up to four beats, in whole slices, uniformly.
    int64_t scatterBack(float u, float scatter, int len, double beatPerSample) const
    {
        const double maxBack = 4.0 / beatPerSample * (double)scatter;
        const int64_t slices = (int64_t)(maxBack / (double)len);
        int64_t m = (int64_t)(u * (float)(slices + 1));
        return (m > slices ? slices : m) * (int64_t)len;
    }

    // The edit for step `step`, whose grid line is the absolute frame b, `ahead` frames from now.
    void selectSlice(int64_t step, int64_t b, int ahead, double gridSamples, double beatPerSample, const Settings& s)
    {
        if (frozen_ && s.freeze) return;   // the loop holds through the boundary
        frozen_ = false;
        const uint64_t position = (uint64_t)step;
        uint32_t hash = (uint32_t)position ^ (uint32_t)(position >> 32) ^ (s.seed * 0x9e3779b9u);
        hash ^= hash >> 16; hash *= 0x7feb352du;
        hash ^= hash >> 15; hash *= 0x846ca68bu; hash ^= hash >> 16;
        mpc::dsp::Xorshift32 random(hash);
        // 0.1.1's three draws first, in its order, so a saved project edits the same steps and
        // reverses the same ones it did; the new kinds draw after them.
        const bool mutate = s.freeze || random.nextFloat() < s.mutation;
        const float uScatter = random.nextFloat(), uReverse = random.nextFloat();
        const float uStop = random.nextFloat(), uSpin = random.nextFloat(), uSmear = random.nextFloat();

        const int total = std::max(8, (int)std::llround(gridSamples));
        const int len = std::max(8, (int)std::llround(gridSamples / s.repeats));
        Plan p;
        p.boundary = b;
        p.total = total;
        p.len = len;
        p.fade = std::max(1, std::min(s.edge, len / 4));
        p.edge = s.edge;
        p.seed = hash ^ 0x2c1b3c6du;
        p.drift = s.drift;

        if (s.freeze)
        {
            // Hold the slice the current edit plays, or else the one just before this boundary.
            const Plan& cur = current_.p;
            p.kind = Kind::Frozen;
            if (cur.kind == Kind::Repeat || cur.kind == Kind::Smear || cur.kind == Kind::Frozen)
            {
                p.src = cur.src;
                p.len = cur.len;
                p.reverse = cur.reverse;
                p.fade = cur.fade;
            }
            else
            {
                p.reverse = uReverse < s.reverse;
                p.src = b - len - scatterBack(uScatter, s.scatter, len, beatPerSample);
            }
            p.pre = p.canPreroll() ? ahead : 0;
            if (fit(p)) frozen_ = true;
            else p = Plan{};
            schedule(p, ahead, s.edge);
            return;
        }
        if (!mutate)
        {
            p = Plan{};
            schedule(p, ahead, s.edge);
            return;
        }

        const int64_t back = scatterBack(uScatter, s.scatter, len, beatPerSample);
        mpc::dsp::Xorshift32 loose(hash ^ 0x68e31da4u);   // Drift's own draws: turning it up reshuffles nothing else
        if (uStop < s.stop)
        {
            p.kind = uSpin < kSpinShare ? Kind::Spin : Kind::Stop;
            p.sweepFrames = (float)total * (1.0f - 0.3f * s.drift * loose.nextFloat());
            p.decay = s.decay;
            p.filter = s.filter;
            p.src = b - 2 - back;   // the step's own audio, two frames behind the writer
        }
        else
        {
            p.kind = uSmear < s.smear ? Kind::Smear : Kind::Repeat;
            p.reverse = uReverse < s.reverse;
            p.repeats = s.repeats;
            p.pitch = s.pitch;
            p.glide = s.glide;
            p.decay = s.decay;
            p.filter = s.filter;
            p.gate = s.gate;
            // Drift: repeats after the first land up to 15 ms (a quarter slot) off the grid and up
            // to 40 cents out of tune.
            const float jitter = s.drift * std::min(0.25f * (float)len, 0.015f * (float)sr_);
            for (int k = 0; k < p.repeats; ++k)
            {
                const float u = loose.nextBipolar(), v = loose.nextBipolar();
                p.start[k] = k * len + (k > 0 ? (int)std::lround(jitter * u) : 0);
                p.detune[k] = k > 0 ? shard::semitoneRatio(0.4f * s.drift * v) : 1.0f;
            }
            // A ratchet captures the step's own start; one repeat, a reversed or a smeared slice
            // takes the slice just before the boundary.
            const bool live = p.kind == Kind::Repeat && !p.reverse && p.repeats > 1;
            p.src = (live ? b : b - len) - back;
        }
        p.pre = p.canPreroll() ? ahead : 0;
        if (!fit(p)) p = Plan{};
        schedule(p, ahead, s.edge);
    }

    // Moves the slice back until no read reaches unwritten audio (a pitched-up repeat may need
    // a whole slice; a tape stop of the live audio only a few frames), then checks the history
    // still holds it for the whole step. False: the edit cannot play (just after Play, say).
    bool fit(Plan& p) const
    {
        const double lead = p.lead();
        if (lead > 0.0)
            p.src -= lead <= 8.0 ? 8 : (int64_t)std::ceil(lead / (double)p.len) * p.len;
        const double oldestKept = (double)(p.boundary + p.total + 2 * p.edge + 256) - (double)history_.capacity();
        // Everything it reads, its crossfades included, must be of this take (the two frames
        // the interpolator touches before a whole-frame read may be the silence before it).
        const double lo = p.earliest();
        return lo + 2.0 >= (double)historyStart_ && lo - 8.0 >= oldestKept;
    }

    void updateViz(bool run, double ppq, double beatPerSample, int grid, float peak, int n)
    {
        if (run)
        {
            const int cells = 4 << grid;
            const double bar = ppq - 4.0 * std::floor(ppq / 4.0);
            const int cell = mpc::clamp((int)(bar * (double)cells / 4.0), 0, cells - 1);
            vizGrid_.update(*this, kVizGrid, ((float)(kCellOffset[grid] + cell) + 0.5f) / (float)kGridFrames, n);
        }
        const Plan& p = current_.p;
        float slice = 0.0f;
        if (p.active())
        {
            const double beats = (double)(p.boundary - p.src) * beatPerSample;
            slice = (float)(1 + mpc::clamp((int)std::lround(beats * 8.0), 0, 32));
        }
        vizSlice_.update(*this, kVizSlice, (slice + 0.5f) / (float)kSliceFrames, n);
        vizEvent_.update(*this, kVizEvent, (stepCode(p) + 0.5f) / (float)kEventFrames, n);
        vizLevel_.update(*this, kVizLevel, peacock::levelToUnit(peak), n);
    }

    // ----------------------------------------------------------------------------- programs

    // Keyed overrides of the defaults: a row names only what differs from Init and cannot be the
    // wrong length. Programs stop before the Viz values. 1..5 are 0.1.1's programs, at their
    // old numbers (a saved project recalls its program by number) and with their old values.
    void addPrograms()
    {
        auto program = [this](const char* name, std::initializer_list<std::pair<int, float>> overrides) {
            std::vector<float> values((size_t)numParams());
            for (int i = 0; i < numParams(); ++i) values[(size_t)i] = param(i).def;
            for (const auto& o : overrides) values[(size_t)o.first] = o.second;
            values.resize(kVizGrid);
            addProgram(name, std::move(values));
        };
        program("Init", {});
        program("FILLS Ghost Fills", {{kMutation, 18}, {kReverse, 0}, {kMix, 70}, {kTone, 12000}, {kSeed, 17}});
        program("ROLL Ratchet", {{kMutation, 100}, {kRepeats, 4}, {kReverse, 0}, {kGrid, kGrid4}, {kEdge, 1}});
        program("REVERSE Reverse Cut", {{kMutation, 100}, {kRepeats, 1}, {kReverse, 100}, {kEdge, 3}});
        program("SCATTER Shuffle", {{kMutation, 75}, {kReverse, 30}, {kScatter, 85}, {kTone, 14000}, {kSeed, 73}});
        program("GLITCH Broken Radio", {{kMutation, 90}, {kRepeats, 6}, {kReverse, 65}, {kGrid, kGrid4}, {kScatter, 100},
                                        {kTone, 2800}, {kSeed, 119}});

        // The factory bank, after the six above (which keep 0.1.1's program numbers). No program
        // loads frozen, and none uses an Edge under 1 ms (a hard cut is the player's choice).
        program("FILLS Light Touch", {{kMutation, 15}, {kGrid, kGrid16}, {kReverse, 10}, {kSeed, 211}});
        program("FILLS Hat Stutter", {{kMutation, 22}, {kRepeats, 3}, {kGrid, kGrid16}, {kReverse, 0}, {kGate, 60},
                                      {kSeed, 1203}});
        program("FILLS Ghost Notes", {{kMutation, 25}, {kGrid, kGrid32}, {kDecay, 40}, {kMix, 80}, {kSeed, 333}});
        program("FILLS Soft Echo", {{kMutation, 30}, {kRepeats, 4}, {kReverse, 0}, {kDecay, 60}, {kTone, 9000},
                                    {kSeed, 58}});
        program("FILLS Quick Flip", {{kMutation, 20}, {kRepeats, 1}, {kReverse, 60}, {kSeed, 404}});
        program("FILLS Snare Drag", {{kMutation, 25}, {kRepeats, 3}, {kGrid, kGrid16}, {kPitch, -1}, {kDecay, 30},
                                     {kSeed, 77}});
        program("FILLS Sparse Rolls", {{kMutation, 12}, {kRepeats, 4}, {kGrid, kGrid16}, {kReverse, 0}, {kSeed, 902}});
        program("FILLS Dusty Fills", {{kMutation, 28}, {kTone, 6000}, {kDrift, 30}, {kSeed, 515}});

        program("ROLL Snare Roll", {{kMutation, 70}, {kRepeats, 4}, {kReverse, 0}, {kDecay, 20}, {kSeed, 101}});
        program("ROLL Rising Roll", {{kMutation, 60}, {kRepeats, 4}, {kGrid, kGrid4}, {kReverse, 0}, {kPitch, 2},
                                     {kOutput, -1.5f}, {kSeed, 23}});
        program("ROLL Falling Roll", {{kMutation, 60}, {kRepeats, 6}, {kGrid, kGrid4}, {kReverse, 0}, {kPitch, -1.5f},
                                      {kDecay, 25}, {kSeed, 64}});
        program("ROLL Machine Gun", {{kMutation, 80}, {kRepeats, 8}, {kGrid, kGrid4}, {kReverse, 0}, {kGate, 55},
                                     {kEdge, 1}, {kOutput, -2.5f}, {kSeed, 808}});
        program("ROLL Triplet Stutter", {{kMutation, 65}, {kRepeats, 3}, {kGrid, kGrid4}, {kReverse, 0}, {kOutput, -1.5f},
                                         {kSeed, 333}});
        program("ROLL Fading Ratchet", {{kMutation, 75}, {kRepeats, 8}, {kGrid, kGrid4}, {kReverse, 0}, {kDecay, 60},
                                        {kSeed, 4321}});
        program("ROLL Gated Roll", {{kMutation, 70}, {kRepeats, 4}, {kReverse, 10}, {kGate, 35}, {kSeed, 90}});
        program("ROLL Sweep Roll", {{kMutation, 60}, {kRepeats, 6}, {kGrid, kGrid4}, {kReverse, 0}, {kFilter, 60},
                                    {kOutput, -1.5f}, {kSeed, 250}});

        program("REVERSE Backmask", {{kMutation, 60}, {kRepeats, 1}, {kReverse, 100}, {kEdge, 4}, {kSeed, 12}});
        program("REVERSE Half Flip", {{kMutation, 50}, {kReverse, 50}, {kSeed, 97}});
        program("REVERSE Swell Beats", {{kMutation, 70}, {kRepeats, 1}, {kGrid, kGrid4}, {kReverse, 100}, {kEdge, 6},
                                        {kSeed, 640}});
        program("REVERSE Rewind Roll", {{kMutation, 70}, {kRepeats, 4}, {kGrid, kGrid4}, {kReverse, 100}, {kDecay, 15},
                                        {kSeed, 7}});
        program("REVERSE Suck Back", {{kMutation, 55}, {kRepeats, 1}, {kGrid, kGrid4}, {kReverse, 100}, {kFilter, -50},
                                      {kSeed, 1111}});
        program("REVERSE Octave Flip", {{kMutation, 50}, {kGrid, kGrid16}, {kReverse, 80}, {kPitch, 12}, {kSeed, 2024}});
        program("REVERSE Dark Rewind", {{kMutation, 60}, {kReverse, 90}, {kTone, 4000}, {kSeed, 555}});
        program("REVERSE Stutter Back", {{kMutation, 65}, {kRepeats, 3}, {kGrid, kGrid16}, {kReverse, 85}, {kGate, 85},
                                         {kSeed, 321}});

        program("PITCH Octave Up", {{kMutation, 45}, {kReverse, 0}, {kPitch, 12}, {kSeed, 120}});
        program("PITCH Octave Down", {{kMutation, 45}, {kReverse, 0}, {kPitch, -12}, {kOutput, -1}, {kSeed, 121}});
        program("PITCH Fifth Stairs", {{kMutation, 55}, {kRepeats, 4}, {kGrid, kGrid4}, {kReverse, 0}, {kPitch, 7},
                                       {kDecay, 30}, {kSeed, 75}});
        program("PITCH Tom Drop", {{kMutation, 50}, {kRepeats, 4}, {kGrid, kGrid4}, {kReverse, 0}, {kPitch, -3},
                                   {kOutput, -2.5f}, {kSeed, 333}});
        program("PITCH Glide Up", {{kMutation, 50}, {kRepeats, 4}, {kGrid, kGrid4}, {kReverse, 0}, {kPitch, 2},
                                   {kPitchMode, kGlide}, {kSeed, 43}});
        program("PITCH Glide Down", {{kMutation, 50}, {kReverse, 0}, {kPitch, -5}, {kPitchMode, kGlide}, {kSeed, 941}});
        program("PITCH Semitone Rise", {{kMutation, 60}, {kRepeats, 8}, {kGrid, kGrid4}, {kReverse, 0}, {kPitch, 1},
                                        {kGate, 70}, {kOutput, -2}, {kSeed, 18}});
        program("PITCH Detuned Rolls", {{kMutation, 55}, {kRepeats, 4}, {kReverse, 0}, {kDrift, 70}, {kOutput, -1},
                                        {kSeed, 7777}});

        program("TAPE Stop Ends", {{kMutation, 35}, {kGrid, kGrid4}, {kStop, 60}, {kSeed, 4242}});
        program("TAPE Brake", {{kMutation, 50}, {kStop, 100}, {kSeed, 31}});
        program("TAPE Stop and Start", {{kMutation, 45}, {kGrid, kGrid4}, {kReverse, 40}, {kStop, 80}, {kSeed, 1001}});
        program("TAPE Warped Loop", {{kMutation, 50}, {kPitch, -0.3f}, {kTone, 8000}, {kDrift, 60}, {kSeed, 88}});
        program("TAPE Slow Down", {{kMutation, 45}, {kReverse, 0}, {kPitch, -3}, {kPitchMode, kGlide}, {kStop, 30},
                                   {kSeed, 234}});
        program("TAPE Dusty Brake", {{kMutation, 55}, {kGrid, kGrid4}, {kTone, 5000}, {kStop, 70}, {kDrift, 40},
                                     {kSeed, 612}});
        program("TAPE Wow Repeats", {{kMutation, 45}, {kRepeats, 4}, {kReverse, 0}, {kDecay, 25}, {kDrift, 90},
                                     {kSeed, 99}});
        program("TAPE Power Cut", {{kMutation, 40}, {kGrid, kGrid4}, {kStop, 100}, {kFilter, -70}, {kSeed, 13}});

        program("SCATTER Beat Swap", {{kMutation, 80}, {kRepeats, 1}, {kReverse, 0}, {kScatter, 60}, {kSeed, 8}});
        program("SCATTER Far Memory", {{kMutation, 70}, {kRepeats, 1}, {kReverse, 10}, {kGrid, kGrid4}, {kScatter, 100},
                                       {kSeed, 4096}});
        program("SCATTER Shuffle 16ths", {{kMutation, 70}, {kRepeats, 1}, {kReverse, 0}, {kGrid, kGrid16},
                                          {kScatter, 40}, {kSeed, 161}});
        program("SCATTER Cut Up", {{kMutation, 85}, {kReverse, 30}, {kGrid, kGrid16}, {kScatter, 80}, {kGate, 75},
                                   {kSeed, 2718}});
        program("SCATTER Loose Shuffle", {{kMutation, 60}, {kRepeats, 1}, {kScatter, 70}, {kDrift, 40}, {kSeed, 3141}});
        program("SCATTER Faded Recall", {{kMutation, 55}, {kRepeats, 3}, {kScatter, 50}, {kTone, 7000}, {kDecay, 50},
                                         {kSeed, 1618}});
        program("SCATTER Backward Mix", {{kMutation, 75}, {kRepeats, 1}, {kReverse, 60}, {kScatter, 90}, {kSeed, 4444}});
        program("SCATTER Rolling Dice", {{kMutation, 65}, {kRepeats, 4}, {kReverse, 0}, {kScatter, 75}, {kSeed, 6}});

        program("SMEAR Grain Wash", {{kMutation, 50}, {kReverse, 0}, {kSmear, 100}, {kSeed, 51}});
        program("SMEAR Haze Fills", {{kMutation, 30}, {kTone, 9000}, {kSmear, 70}, {kSeed, 707}});
        program("SMEAR Ghost Cloud", {{kMutation, 55}, {kMix, 85}, {kDrift, 60}, {kSmear, 80}, {kSeed, 909}});
        program("SMEAR Quarter Blur", {{kMutation, 45}, {kGrid, kGrid4}, {kSmear, 100}, {kSeed, 1212}});
        program("SMEAR Reverse Haze", {{kMutation, 50}, {kReverse, 70}, {kSmear, 70}, {kSeed, 1313}});
        program("SMEAR Octave Blur", {{kMutation, 45}, {kPitch, 12}, {kSmear, 60}, {kSeed, 1414}});
        program("SMEAR Dark Cloud", {{kMutation, 50}, {kTone, 3500}, {kFilter, -40}, {kSmear, 90}, {kSeed, 1515}});
        program("SMEAR Sparkle Rolls", {{kMutation, 60}, {kRepeats, 4}, {kReverse, 0}, {kGrid, kGrid4}, {kSmear, 40},
                                        {kOutput, -1.5f}, {kSeed, 1616}});

        program("GLITCH Bit Stutter", {{kMutation, 85}, {kRepeats, 8}, {kGrid, kGrid16}, {kEdge, 1}, {kFilter, 25},
                                       {kOutput, -1.5f}, {kSeed, 1}});
        program("GLITCH Buffer Error", {{kMutation, 90}, {kRepeats, 6}, {kGrid, kGrid32}, {kScatter, 50}, {kSeed, 404}});
        program("GLITCH Chirps", {{kMutation, 70}, {kRepeats, 8}, {kGrid, kGrid4}, {kReverse, 0}, {kPitch, 5},
                                  {kGate, 40}, {kSeed, 2}});
        program("GLITCH Skipping Disc", {{kMutation, 75}, {kRepeats, 3}, {kGrid, kGrid16}, {kReverse, 0},
                                         {kScatter, 30}, {kEdge, 1}, {kSeed, 3}});
        program("GLITCH Data Bend", {{kMutation, 80}, {kRepeats, 5}, {kReverse, 40}, {kPitch, -7}, {kOutput, -1.5f},
                                     {kSeed, 4}});
        program("GLITCH Thin Wire", {{kMutation, 80}, {kRepeats, 4}, {kGrid, kGrid16}, {kFilter, 70}, {kGate, 60},
                                     {kSeed, 5}});
        program("GLITCH Micro Loops", {{kMutation, 90}, {kRepeats, 8}, {kGrid, kGrid32}, {kReverse, 30}, {kDrift, 30},
                                       {kFilter, 30}, {kSeed, 6}});
        program("GLITCH Robot Voice", {{kMutation, 70}, {kRepeats, 8}, {kGate, 60}, {kStop, 20}, {kSeed, 9}});

        program("FREEZE Beat Hold", {{kMutation, 20}, {kRepeats, 1}, {kGrid, kGrid4}, {kReverse, 0}, {kSeed, 21}});
        program("FREEZE Half Beat Loop", {{kMutation, 25}, {kRepeats, 1}, {kReverse, 0}, {kSeed, 22}});
        program("FREEZE Stutter Hold", {{kMutation, 30}, {kGrid, kGrid16}, {kSeed, 23}});
        program("FREEZE Buzz Hold", {{kMutation, 30}, {kRepeats, 4}, {kGrid, kGrid32}, {kGate, 80}, {kSeed, 24}});
        program("FREEZE Reverse Hold", {{kMutation, 30}, {kRepeats, 1}, {kReverse, 100}, {kSeed, 25}});
        program("FREEZE Dark Hold", {{kMutation, 25}, {kRepeats, 1}, {kGrid, kGrid4}, {kTone, 3000}, {kSeed, 26}});
        program("FREEZE Drifting Hold", {{kMutation, 30}, {kGrid, kGrid4}, {kDrift, 50}, {kSeed, 27}});
        program("FREEZE Gated Hold", {{kMutation, 25}, {kRepeats, 1}, {kGate, 50}, {kSeed, 28}});
    }

    // --------------------------------------------------------------------------------- dice

    // What a roll may touch and over what range. Sound is how an edit sounds, Motion how often
    // edits come and where they take their slices from, plus the Seed that deals them.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.pick(kRepeats, kDiceSound, {1, 2, 2, 2, 3, 4, 4, 6, 8});
        d.pick(kGrid, kDiceSound, {kGrid4, kGrid8, kGrid8, kGrid16, kGrid16, kGrid32});
        d.pick(kPitch, kDiceSound, {0, 0, 0, 0, 0, -0.3f, 0.3f, -1, 1, -2, 2, 3, -5, 5, 7, -12, 12});
        d.pick(kPitchMode, kDiceSound, {kStep, kStep, kGlide});
        d.lin(kDecay, kDiceSound, 10, 70).rest(0, 0.45f);
        d.lin(kGate, kDiceSound, 35, 95).rest(100, 0.45f);
        d.lin(kFilter, kDiceSound, -80, 60).rest(0, 0.5f);
        d.lin(kDrift, kDiceSound, 5, 60).rest(0, 0.4f);
        d.log(kTone, kDiceSound, 2500, 18000).rest(18000, 0.5f);
        d.lin(kEdge, kDiceSound, 1, 5);

        d.lin(kMutation, kDiceMotion, 20, 85);
        d.lin(kReverse, kDiceMotion, 5, 60).rest(0, 0.3f);
        d.lin(kStop, kDiceMotion, 5, 35).rest(0, 0.55f);
        d.lin(kSmear, kDiceMotion, 5, 45).rest(0, 0.55f);
        d.lin(kScatter, kDiceMotion, 10, 80).rest(0, 0.4f);
        d.lin(kSeed, kDiceMotion, 1, 9999);
    }

    // A press of Dice (audio thread): roll, then try again (up to three times) when the draw
    // changed nothing you can hear or, in Nudge, moved a knob further than a small step. Nudge
    // keeps the Seed: a new seed is a new pattern, not a variation of this one.
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = mpc::clamp(getInt(kDiceMode), 0, (int)peacock::kNumDiceModes - 1);
        float before[kNumParams];
        for (int i = 0; i < kNumParams; ++i) before[i] = getNormalised(i);
        for (int attempt = 0;; ++attempt)
        {
            dice_.roll(mode, frames_ + 7919u * (uint32_t)attempt, [this](int i) { return get(i); },
                       [this](int i, float v) { set(i, v); });
            if (mode == peacock::kDiceNudge) setNormalised(kSeed, before[kSeed]);
            if (attempt == 3) return;
            bool changed = false, small = true;
            for (int i = 0; i < kVizGrid; ++i)
            {
                const float step = std::fabs(getNormalised(i) - before[i]);
                changed = changed || step > 1.0e-6f;
                small = small && (param(i).kind != mpc::Param::Kind::Float || step <= kDiceNudgeStep + 1.0e-6f);
            }
            if (changed && (small || mode != peacock::kDiceNudge)) return;
            for (int i = 0; i < kVizGrid; ++i) setNormalised(i, before[i]);
        }
    }

    double sr_ = 44100.0, expectedPpq_ = 0.0;
    shard::History history_;
    shard::Voice current_, previous_;
    shard::Cloud cloud_;
    peacock::WindowTables windows_;
    int64_t written_ = 0, historyStart_ = 0, lastStep_ = noStep;
    int transitionLeft_ = 0, transitionLength_ = 1, lastGrid_ = -1;
    bool frozen_ = false, running_ = false;
    Plan pendingPlan_;                     // decided, waiting for its grid line (no pre-roll)
    int pendingIn_ = 0, pendingEdge_ = 1;
    bool pending_ = false;
    float cloudLp_[2] = {0.0f, 0.0f};
    mpc::dsp::Smoother gain_, mix_, tone_;
    std::atomic<bool> clearRequested_{false};
    int resetProgram_ = 0, shownProgram_ = 0;

    peacock::VizValue vizGrid_, vizSlice_, vizEvent_, vizLevel_;
    peacock::Dice dice_;
    uint32_t frames_ = 0;
};

MPC_PLUGIN_ENTRY(Shard)
