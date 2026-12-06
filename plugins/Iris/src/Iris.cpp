// Iris - live granular effect for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Signal flow:
//
//   input (stereo) -> capture ring (8 s stereo, written unless Freeze)
//   grain cloud: scheduler (Density, +-30 % random spacing; or one grain per Sync division)
//     -> each grain reads behind the write head at Delay +- Spray, pitch = Pitch + Pitch Rnd
//        (+ Shift Int with probability Shift Amt), reversed with probability Reverse, panned by
//        Spread, shaped by Window, normalised by the expected overlap
//     -> Tone tilt (cut-only: - takes highs away, + takes lows away) -> wet safety clip
//     -> Feedback: fastTanh(Feedback x wet), DC blocked, added to the input written to the ring
//   dry/wet equal-power Mix -> Output gain -> safety soft clip above -0.9 dBFS -> out
//
// Data shapes (each piece of state has one owner):
//   Ring[3]          the capture buffer at full, 1/2 and 1/4 rate: interleaved stereo floats,
//                    N >> level frames plus guard frames ([-1] and [N, N+2]) so a 4-point read
//                    never tests for the wrap. Level 0 is written by the write loop; levels 1
//                    and 2 by HalfBand decimators fed from the level above, written delay-
//                    compensated so frame j of level l holds time j << l. Pitched-up grains
//                    read a lower level (no aliasing, like Plume's source levels). Allocated
//                    in prepare().
//   head_            next frame index written at level 0. validFrames_ counts the frames that
//                    hold audio since prepare() (capped at N).
//   freezeGain_      0..1, how much of input + feedback is written (the rest keeps the old
//                    content); ramps over 20 ms. With Freeze on, once it reaches 0 the head
//                    stops (headStopped_) and the ring is a loop.
//   grains_          GrainPool<IrisGrain, 32>, the active cloud. IrisGrain = peacock::Grain
//                    plus the ring level it reads.
//   sched_           countdown to the next grain (Free, and Sync while the transport is
//                    stopped); lastGrid_ the last grid line spawned while it plays.
//
// Never reading unwritten samples: at spawn a grain's age (frames behind the moving write
// head) is clamped to [minAge + (inc - 1) x length, maxAge - (1 - inc) x length], with inc the
// signed read speed, so for its whole life a pitched-up grain cannot overtake the head and a
// slow or reversed one cannot fall off the old end. minAge covers the chunk (grains render
// before the chunk is written), the decimators' delay and the interpolator's look-ahead. If no
// age fits (just after a restart, or Pitch +24 with long grains) the grain is skipped.
//
// Rendering runs in chunks of at most 64 samples: spawn, render every grain over the chunk
// (grain-outer loop), then per sample tilt, feedback, ring write and mix.
//
// Dice (shared/peacock/dice.h): a press rolls the grain engine (Sound: Delay, Size, Density,
// Pitch, Shift Int, Feedback, Sync, Tone, Window) and/or the per-grain scatter (Motion: Spray,
// Pitch Rnd, Shift Amt, Reverse, Spread) inside musical ranges, then takeDice() keeps the
// cloud from going sparse and pitched feedback from screaming. Output, Mix and Freeze are
// never rolled. Programs stop before the Dice controls, so browsing keeps the Dice Mode.

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/smoother.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/grain.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/units.h"

#include <cmath>
#include <cstring>
#include <vector>

using namespace mpc::dsp;

namespace {

enum Params
{
    kOutput = 0, kMix, kDelay, kSize, kDensity, kSpray, kPitch, kPitchRnd, kShiftInt, kShiftAmt,
    kReverse, kSpread, kFeedback, kFreeze, kSync, kTone, kWindow, kVizGrains, kVizLevel,
    kDice, kDiceMode,             // the Dice button (momentary) and what it rolls
    kNumParams
};
static_assert(kVizLevel == 18 && kDice == 19 && kNumParams == 21, "DESIGN.md order");

constexpr int kMaxGrains = 32;
constexpr int kChunk = 64;
constexpr int kLevels = 3;
constexpr float kJitter = 0.3f;          // +-30 % random grain spacing in Free
constexpr float kRingSeconds = 8.0f;
constexpr float kFreezeMs = 20.0f;
constexpr float kMinFreezeSeconds = 0.5f; // Freeze waits until the ring holds this much audio
constexpr float kFeedbackMax = 0.95f;     // Feedback 100 % = 0.95 loop gain into the soft clip
constexpr float kToneHz = 700.0f;         // tilt pivot
constexpr float kToneCutDb = 15.0f;       // Tone +-100 % cuts this much on one side
const float kShiftSemis[6] = {12.0f, 7.0f, -12.0f, 24.0f, 19.0f, 5.0f};
const float kSyncBeats[6] = {0.0f, 0.125f, 0.25f, 1.0f / 3.0f, 0.5f, 1.0f};   // Free, 1/32 .. 1/4
constexpr float kDiceMinOverlap = 0.5f;        // a roll leaves at least this many grains sounding at once
constexpr float kDicePitchedFeedback = 45.0f;  // ... and at most this much Feedback (%) re-pitched per pass
constexpr float kDiceNudgeStep = 0.2f;         // a Nudge fix moves a knob by at most this much of its travel

// Interleaved stereo ring with guard frames: data()[2f], data()[2f + 1] for f in -1 .. frames + 2.
struct Ring
{
    std::vector<float> store;
    int frames = 0;

    void allocate(int n)
    {
        if (n != frames) { frames = n; store.assign((size_t)(n + 4) * 2, 0.0f); }
        else std::fill(store.begin(), store.end(), 0.0f);
    }
    float* data() { return store.data() + 2; }
    const float* data() const { return store.data() + 2; }
    void write(int f, float l, float r)
    {
        float* d = data();
        d[2 * f] = l;
        d[2 * f + 1] = r;
        if (f < 3) { d[2 * (frames + f)] = l; d[2 * (frames + f) + 1] = r; }
        if (f == frames - 1) { store[0] = l; store[1] = r; }
    }
};

// Streaming 47-tap half-band lowpass for interleaved stereo (Kaiser, beta 6: flat to 9 kHz,
// -62 dB from 13 kHz at 44.1 kHz). push() one frame per input frame; centre() returns the
// filtered frame kDelay frames before the newest. Only every other centre is used (decimation).
struct HalfBand
{
    static constexpr int kPairs = 12, kDelay = 23, kHist = 64;
    float coef[kPairs] = {};
    float hist[2 * 2 * kHist] = {};   // stereo frames, stored twice so a read never wraps
    int pos = 0;

    void design()
    {
        auto bessel0 = [](double x) {
            double sum = 1.0, term = 1.0;
            for (int k = 1; k < 30; ++k) { term *= (x / (2.0 * k)) * (x / (2.0 * k)); sum += term; }
            return sum;
        };
        const double beta = 6.0, pi = 3.14159265358979323846, n1 = 2.0 * kDelay;
        double sum = 0.0;
        double h[kPairs];
        for (int k = 0; k < kPairs; ++k)
        {
            const int m = 2 * k + 1;
            const double r = (double)(m + kDelay) / n1 * 2.0 - 1.0;
            h[k] = std::sin(pi * m / 2.0) / (pi * m) * bessel0(beta * std::sqrt(1.0 - r * r)) / bessel0(beta);
            sum += h[k];
        }
        for (int k = 0; k < kPairs; ++k) coef[k] = (float)(h[k] * 0.25 / sum);   // DC gain exactly 1
    }
    void clear() { std::memset(hist, 0, sizeof(hist)); pos = 0; }
    void push(float l, float r)
    {
        hist[2 * pos] = hist[2 * (pos + kHist)] = l;
        hist[2 * pos + 1] = hist[2 * (pos + kHist) + 1] = r;
        pos = (pos + 1) & (kHist - 1);
    }
    void centre(float& l, float& r) const
    {
        const int newest = (pos - 1) & (kHist - 1);
        const float* c = hist + 2 * (newest - kDelay + kHist);   // all 47 frames inside the copy
        float al = 0.5f * c[0], ar = 0.5f * c[1];
        for (int k = 0; k < kPairs; ++k)
        {
            const int m = 2 * (2 * k + 1);
            al += coef[k] * (c[-m] + c[m]);
            ar += coef[k] * (c[-m + 1] + c[m + 1]);
        }
        l = al;
        r = ar;
    }
};

struct IrisGrain : peacock::Grain
{
    const float* data = nullptr;   // ring level, frame 0
    int length = 0;                // frames in that level
};

inline float safetyClip(float x, float knee)
{
    const float a = std::fabs(x);
    if (a <= knee) return x;
    const float room = 1.0f - knee;
    const float y = knee + room * fastTanh((a - knee) / room);
    return x < 0.0f ? -y : y;
}

} // namespace

class Iris : public mpc::Plugin
{
public:
    Iris() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        addParam(floatParam("out",    "Output",    -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(floatParam("mix",    "Mix",       0.0f, 100.0f, 50.0f, "%", 0));
        addParam(logParam  ("delay",  "Delay",     10.0f, 4000.0f, 250.0f, "ms", 0));
        addParam(logParam  ("size",   "Size",      10.0f, 1000.0f, 90.0f, "ms", 0));
        addParam(logParam  ("dens",   "Density",   1.0f, 120.0f, 18.0f, "Hz", 1));
        addParam(floatParam("spray",  "Spray",     0.0f, 2000.0f, 120.0f, "ms", 0, 0.4f));
        addParam(intParam  ("pitch",  "Pitch",     -24, 24, 0, "st"));
        addParam(floatParam("jit",    "Pitch Rnd", 0.0f, 1200.0f, 0.0f, "ct", 0, 0.35f));
        addParam(choiceParam("shint", "Shift Int", {"+12", "+7", "-12", "+24", "+19", "+5"}, 0));
        addParam(floatParam("shamt",  "Shift Amt", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("rev",    "Reverse",   0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("spread", "Spread",    0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("fb",     "Feedback",  0.0f, 100.0f, 0.0f, "%", 0));
        addParam(boolParam ("freeze", "Freeze",    false));
        addParam(choiceParam("sync",  "Sync",      {"Free", "1/32", "1/16", "1/8T", "1/8", "1/4"}, 0));
        addParam(floatParam("tone",   "Tone",      -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("win",   "Window",    peacock::windowNames(), 0));
        addParam(peacock::vizParam("vgrain", "Viz Grains"));
        addParam(peacock::vizParam("vlvl",   "Viz Level"));
        addParam(boolParam ("dice",   "Dice",      false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Iris: parameter count mismatch (%d vs %d)", numParams(), (int)kNumParams);

        addPrograms();
        setupDice();
        windows_.build();
        for (HalfBand& h : halfBand_) h.design();
    }

    // A real restart (load, sample-rate or block-size change): the ring and the cloud are cleared.
    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = (float)sampleRate;
        n_ = ((int)std::ceil(kRingSeconds * sr_) + 3) & ~3;   // divisible by 4: levels 1 and 2 stay aligned
        for (int l = 0; l < kLevels; ++l) ring_[l].allocate(n_ >> l);
        for (HalfBand& h : halfBand_) h.clear();
        head_ = 0;
        validFrames_ = 0;
        headStopped_ = false;
        freezeGain_ = 1.0f;
        freezeStep_ = 1.0f / (kFreezeMs * 0.001f * sr_);
        minFreezeFrames_ = (int)(kMinFreezeSeconds * sr_);
        grains_.clear();
        sched_.reset(0x2545F491u);
        gridValid_ = false;

        toneA_ = 1.0f - std::exp(-2.0f * kPi * kToneHz / sr_);
        lowL_ = lowR_ = 0.0f;
        dcCoef_ = std::exp(-2.0f * kPi * 10.0f / sr_);
        dcX_[0] = dcX_[1] = dcY_[0] = dcY_[1] = 0.0f;
        for (Smoother* s : {&outGain_, &dryGain_, &wetGain_, &lowGain_, &highGain_, &fbGain_}) s->setTime(20.0f, sampleRate);
        readSettings(nullptr);
        outGain_.snap(outGain_.target());
        dryGain_.snap(dryGain_.target());
        wetGain_.snap(wetGain_.target());
        lowGain_.snap(lowGain_.target());
        highGain_.snap(highGain_.target());
        fbGain_.snap(fbGain_.target());
        vizGrains_.prepare(sampleRate, 200.0f);
        vizLevel_.prepare(sampleRate, 300.0f);
    }

    // Program change or state load (and after prepare): the ring and the sounding grains carry
    // on, so a program change never cuts the cloud; new grains follow the new settings.
    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
        vizGrains_.reset();
        vizLevel_.reset();
    }

    void process(mpc::ProcessContext& ctx) override
    {
        takeDice(ctx);
        frames_ += (uint32_t)ctx.numFrames;
        readSettings(&ctx);
        const float* inL = ctx.numInputs > 0 ? ctx.inputs[0] : nullptr;
        const float* inR = ctx.numInputs > 1 ? ctx.inputs[1] : inL;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;
        float wetPeak = 0.0f;

        for (int s0 = 0; s0 < ctx.numFrames; s0 += kChunk)
        {
            const int n = std::min(kChunk, ctx.numFrames - s0);
            // Read the chunk's input before any output of it is written (in-place buffers).
            float xL[kChunk], xR[kChunk], wL[kChunk], wR[kChunk];
            for (int i = 0; i < n; ++i)
            {
                xL[i] = inL ? inL[s0 + i] : 0.0f;
                xR[i] = inR ? inR[s0 + i] : 0.0f;
            }
            std::memset(wL, 0, sizeof(float) * (size_t)n);
            std::memset(wR, 0, sizeof(float) * (size_t)n);

            spawnGrains(ctx, s0, n);
            renderGrains(wL, wR, n);

            for (int i = 0; i < n; ++i)
            {
                // Tone: one-pole split at 700 Hz, each side scaled (cut-only, so never louder).
                const float lg = lowGain_.process(), hg = highGain_.process();
                lowL_ += toneA_ * (wL[i] - lowL_);
                lowR_ += toneA_ * (wR[i] - lowR_);
                const float yL = safetyClip(lowL_ * lg + (wL[i] - lowL_) * hg, 0.8f);
                const float yR = safetyClip(lowR_ * lg + (wR[i] - lowR_) * hg, 0.8f);
                wetPeak = std::fmax(wetPeak, std::fmax(std::fabs(yL), std::fabs(yR)));

                // Feedback: soft clipped, then DC blocked (10 Hz) so nothing builds up in the loop.
                const float fb = fbGain_.process();
                const float fL = fastTanh(fb * yL), fR = fastTanh(fb * yR);
                dcY_[0] = fL - dcX_[0] + dcCoef_ * dcY_[0];
                dcY_[1] = fR - dcX_[1] + dcCoef_ * dcY_[1];
                dcX_[0] = fL;
                dcX_[1] = fR;
                if (!headStopped_) writeFrame(xL[i] + dcY_[0], xR[i] + dcY_[1]);
                else if (!s_.freeze) headStopped_ = false;   // Freeze off: writing fades back in from here

                const float og = outGain_.process(), dg = dryGain_.process() * og, wg = wetGain_.process() * og;
                const float l = safetyClip(dg * xL[i] + wg * yL, 0.9f);
                const float r = safetyClip(dg * xR[i] + wg * yR, 0.9f);
                outL[s0 + i] = l;
                if (outR) outR[s0 + i] = r;
            }
        }
        // Filter states decaying in silence: cut them off below -400 dB (no denormals reach the ring).
        for (float* z : {&lowL_, &lowR_, &dcY_[0], &dcY_[1]})
            if (std::fabs(*z) < 1.0e-20f) *z = 0.0f;

        vizGrains_.update(*this, kVizGrains, (float)grains_.count / 24.0f, ctx.numFrames);
        vizLevel_.update(*this, kVizLevel, peacock::levelToUnit(wetPeak), ctx.numFrames);
        dice_.publish(ctx.numFrames, sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        if (index != kShiftInt) return peacock::valueWithUnit(param(index), plainValue, out);
        out = param(index).display(plainValue) + " st";
        return true;
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Iris";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'g', 'q', 'e');
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.tailSamples = 0;   // unknown: Feedback and Freeze can sound for as long as they like
        return info;
    }

    // Per-block parameter snapshot (grain settings are read at spawn time).
    struct Settings
    {
        float delaySamples = 0.0f, sizeSamples = 0.0f, density = 18.0f, spraySamples = 0.0f;
        float pitch = 0.0f, pitchRndCt = 0.0f, shiftAmt = 0.0f, reverse = 0.0f, spread = 0.7f;
        int shiftInt = 0, sync = 0, window = 0;
        bool freeze = false;
        double bpm = 120.0;
        float grainGain = 1.0f;   // level of each new grain (grainGain())
    } s_;

    void readSettings(const mpc::ProcessContext* ctx)
    {
        const float msToSamples = 0.001f * sr_;
        s_.delaySamples = get(kDelay) * msToSamples;
        s_.sizeSamples = get(kSize) * msToSamples;
        s_.density = get(kDensity);
        s_.spraySamples = get(kSpray) * msToSamples;
        s_.pitch = (float)getInt(kPitch);
        s_.pitchRndCt = get(kPitchRnd);
        s_.shiftInt = clamp(getInt(kShiftInt), 0, 5);
        s_.shiftAmt = get(kShiftAmt) * 0.01f;
        s_.reverse = get(kReverse) * 0.01f;
        s_.spread = get(kSpread) * 0.01f;
        s_.sync = clamp(getInt(kSync), 0, 5);
        s_.window = clamp(getInt(kWindow), 0, peacock::kNumWindowShapes - 1);
        s_.freeze = getBool(kFreeze);
        s_.bpm = ctx ? (double)safeBpm(ctx->transport.bpm) : 120.0;
        s_.grainGain = grainGain();

        // Equal-power mix: both at -3 dB in the middle.
        const float mix = get(kMix) * 0.01f;
        outGain_.setTarget(dbToGain(get(kOutput)));
        dryGain_.setTarget(std::cos(mix * 0.5f * kPi));
        wetGain_.setTarget(std::sin(mix * 0.5f * kPi));
        const float tone = get(kTone) * 0.01f;
        lowGain_.setTarget(tone > 0.0f ? dbToGain(-kToneCutDb * tone) : 1.0f);
        highGain_.setTarget(tone < 0.0f ? dbToGain(kToneCutDb * tone) : 1.0f);
        fbGain_.setTarget(get(kFeedback) * 0.01f * kFeedbackMax);
    }

    // Writes one frame at the head (crossfaded with the old content while Freeze fades), feeds
    // the decimators, moves the head. Stops the head once a Freeze fade has finished.
    void writeFrame(float l, float r)
    {
        const bool freezing = s_.freeze && validFrames_ >= minFreezeFrames_;
        freezeGain_ = freezing ? std::fmax(0.0f, freezeGain_ - freezeStep_) : std::fmin(1.0f, freezeGain_ + freezeStep_);
        if (freezeGain_ < 1.0f)
        {
            const float* old = ring_[0].data() + 2 * head_;
            l = old[0] + freezeGain_ * (l - old[0]);
            r = old[1] + freezeGain_ * (r - old[1]);
        }
        ring_[0].write(head_, l, r);
        halfBand_[0].push(l, r);
        int c = head_ - HalfBand::kDelay;   // the time the level-1 filter's centre tap sits on
        if (c < 0) c += n_;
        if ((c & 1) == 0)
        {
            float l1, r1;
            halfBand_[0].centre(l1, r1);
            const int j = c >> 1;
            ring_[1].write(j, l1, r1);
            halfBand_[1].push(l1, r1);
            int c2 = j - HalfBand::kDelay;
            if (c2 < 0) c2 += n_ >> 1;
            if ((c2 & 1) == 0)
            {
                float l2, r2;
                halfBand_[1].centre(l2, r2);
                ring_[2].write(c2 >> 1, l2, r2);
            }
        }
        if (++head_ == n_) head_ = 0;
        if (validFrames_ < n_) ++validFrames_;
        if (freezing && freezeGain_ <= 0.0f) headStopped_ = true;
    }

    void spawnGrains(const mpc::ProcessContext& ctx, int s0, int n)
    {
        auto spawnAt = [this](int offset) { spawnOne(offset); };
        if (s_.sync == 0)
        {
            sched_.run(n, sr_ / s_.density, kJitter, spawnAt);
            gridValid_ = false;
            return;
        }
        const double beats = kSyncBeats[s_.sync];
        const double samplesPerBeat = 60.0 * (double)sr_ / s_.bpm;
        if (ctx.transport.playing && ctx.transport.ppqValid)
        {
            // Locked to the song position: one grain on every grid line.
            const double ppq0 = ctx.transport.ppqPos + (double)s0 / samplesPerBeat;
            const double g0 = ppq0 / beats;
            if (gridValid_ && (double)lastGrid_ > g0 + 1.0) gridValid_ = false;   // the song jumped back
            int64_t k = (int64_t)std::ceil(g0 - 1.0e-9);
            if (gridValid_ && k <= lastGrid_) k = lastGrid_ + 1;
            for (;; ++k)
            {
                const double offset = ((double)k * beats - ppq0) * samplesPerBeat;
                if (offset >= (double)n) break;
                spawnAt(offset > 0.0 ? (int)offset : 0);
                lastGrid_ = k;
                gridValid_ = true;
            }
            sched_.countdown = 0.0f;   // when the transport stops, the free-running grid starts at once
        }
        else
        {
            // Stopped: free-running at the host tempo.
            sched_.run(n, (float)(beats * samplesPerBeat), 0.0f, spawnAt);
            gridValid_ = false;
        }
    }

    void spawnOne(int offset)
    {
        if (grains_.count >= kMaxGrains) return;
        Xorshift32& rng = sched_.rng;

        float semis = s_.pitch + s_.pitchRndCt * 0.01f * rng.nextBipolar();
        if (rng.nextFloat() < s_.shiftAmt) semis += kShiftSemis[s_.shiftInt];
        float inc = clamp(std::exp2(semis * (1.0f / 12.0f)), 1.0f / 16.0f, 4.0f);
        if (rng.nextFloat() < s_.reverse) inc = -inc;
        const float pan = s_.spread * rng.nextBipolar();
        const double length = (double)s_.sizeSamples;
        double age = (double)s_.delaySamples + (double)(s_.spraySamples * rng.nextBipolar());

        // Frozen, the ring is a loop of the frames that hold audio and grains may read anywhere in
        // it. Until the ring has filled once (the first 8 s after a restart) those are frames
        // [0, head) and the grain wraps there instead of running into silence.
        const int loopFrames = headStopped_ ? validFrames_ : n_;
        double pos;
        if (headStopped_)
        {
            const double loop = (double)loopFrames;
            age -= std::floor(age / loop) * loop;
            pos = (double)head_ - age;
        }
        else
        {
            const double minAge = (double)(kChunk + 96);   // chunk + decimator delay (69) + look-ahead
            const double maxAge = (double)(std::min(validFrames_, n_ - kChunk) - 32);
            const double lo = minAge + std::fmax(0.0, ((double)inc - 1.0) * length);
            const double hi = maxAge - std::fmax(0.0, (1.0 - (double)inc) * length);
            if (hi < lo) return;
            age = age < lo ? lo : (age > hi ? hi : age);
            pos = (double)(head_ + offset) - age;
        }
        pos -= std::floor(pos / (double)loopFrames) * (double)loopFrames;

        // Pitched-up grains read a lower-rate level so nothing folds back above Nyquist.
        float step = std::fabs(inc);
        int level = 0;
        while (step > 1.3f && level < kLevels - 1) { step *= 0.5f; ++level; }
        if (inc < 0.0f) step = -step;

        IrisGrain* g = grains_.spawn();
        g->start(std::ldexp(pos, -level), step, s_.sizeSamples, windows_.shape(s_.window), pan, s_.grainGain, offset);
        g->data = ring_[level].data();
        g->length = loopFrames >> level;
        g->wrap((int64_t)g->length << 32);
    }

    // Grains per second, for the overlap normalisation.
    float grainRate() const
    {
        if (s_.sync == 0) return s_.density;
        return (float)(s_.bpm / 60.0 / (double)kSyncBeats[s_.sync]);
    }

    // Level of each grain. Grains that read different audio add in power (overlapGain); with no
    // Spray, no pitch change, no Pitch Rnd, Shift or Reverse every grain reads the same audio
    // (its age stays the same) and they add in amplitude, up to 11 dB louder at Size 1000 ms.
    // In between, blend by how far apart in time successive grains read (20 ms decorrelates).
    float grainGain() const
    {
        const float rate = grainRate();
        const float overlap = rate * s_.sizeSamples / sr_;
        const float incoherent = peacock::overlapGain(overlap, (float)kMaxGrains, windows_.meanSquare[s_.window]);
        const float coherent = peacock::coherentGain(overlap, (float)kMaxGrains, windows_.mean[s_.window]);
        const float intervalMs = 1000.0f / rate;
        const float drift = std::fabs(1.0f - std::exp2(s_.pitch * (1.0f / 12.0f))) * intervalMs;   // ms apart
        const float sprayMs = s_.spraySamples * 1000.0f / sr_;
        const float coh = (1.0f - std::fmin(1.0f, (sprayMs + drift) / 20.0f)) * (1.0f - std::fmin(1.0f, s_.pitchRndCt / 25.0f)) *
                          (1.0f - s_.shiftAmt) * (1.0f - s_.reverse);
        return incoherent + coh * (coherent - incoherent);
    }

    void renderGrains(float* wL, float* wR, int n)
    {
        for (int gi = grains_.count - 1; gi >= 0; --gi)
        {
            IrisGrain g = grains_.items[gi];   // local copy: stores into wL/wR cannot alias it
            const int64_t lenFix = (int64_t)g.length << 32;
            const float* d = g.data;
            const float* w = g.window;
            int i = g.delay;
            int todo = std::min(n - i, g.left);
            g.delay = 0;
            g.left -= todo;
            while (todo > 0)
            {
                g.wrap(lenFix);
                const int seg = std::min(todo, g.stepsInRange(lenFix));
                int64_t p = g.pos;
                uint32_t ph = g.phase;
                for (const int end = i + seg; i < end; ++i)
                {
                    const int i0 = (int)(p >> 32);
                    const float t = (float)(uint32_t)p * 2.3283064e-10f;
                    float l, r;
                    peacock::hermiteStereo(d + 2 * (i0 - 1), t, l, r);
                    const float win = peacock::Grain::windowAt(w, ph);
                    wL[i] += l * (win * g.gainL);
                    wR[i] += r * (win * g.gainR);
                    p += g.inc;
                    ph += g.phaseInc;
                }
                g.pos = p;
                g.phase = ph;
                todo -= seg;
            }
            if (g.left <= 0) grains_.remove(gi);
            else grains_.items[gi] = g;
        }
    }

    // Programs: keyed overrides of the defaults, so a row lists only what differs from Init and
    // cannot be the wrong length. A program covers every parameter before the Dice controls:
    // browsing keeps the Dice Mode. Init is the defaults; the old programs keep their values.
    void addPrograms()
    {
        auto program = [this](const char* name, std::initializer_list<std::pair<int, float>> overrides) {
            std::vector<float> values((size_t)numParams());
            for (int i = 0; i < numParams(); ++i) values[(size_t)i] = param(i).def;
            for (const auto& o : overrides) values[(size_t)o.first] = o.second;
            values.resize(kDice);
            addProgram(name, std::move(values));
        };
        enum { kSh12 = 0, kSh7, kShDown12, kSh24, kSh19, kSh5 };      // Shift Int
        enum { kFree = 0, k32, k16, k8T, k8, k4 };                    // Sync
        enum { kSmooth = 0, kSoft, kPerc, kGate };                    // Window

        program("Init", {});

        program("CLOUD Cloud", {{kSpread, 70}, {kFeedback, 20}});
        program("CLOUD Soft Focus", {{kMix, 45}, {kDelay, 120}, {kSize, 200}, {kDensity, 20}, {kSpray, 60}, {kSpread, 60},
                                     {kFeedback, 10}, {kTone, -30}, {kWindow, kSoft}});
        program("CLOUD Mist", {{kMix, 45}, {kDelay, 500}, {kSize, 300}, {kDensity, 12}, {kSpray, 450}, {kPitchRnd, 8},
                               {kSpread, 90}, {kFeedback, 30}, {kTone, -40}});
        program("CLOUD Thin Air", {{kDelay, 300}, {kSize, 60}, {kDensity, 40}, {kSpray, 200}, {kPitchRnd, 5}, {kSpread, 100},
                                   {kFeedback, 15}, {kTone, 50}});
        program("CLOUD Velvet", {{kDelay, 350}, {kSize, 400}, {kDensity, 10}, {kSpray, 250}, {kSpread, 60}, {kFeedback, 25},
                                 {kTone, -55}, {kWindow, kSoft}});
        program("CLOUD Wide Halo", {{kMix, 55}, {kDelay, 200}, {kSize, 150}, {kDensity, 30}, {kSpray, 300}, {kPitchRnd, 12},
                                    {kSpread, 100}, {kFeedback, 35}, {kTone, -10}});
        program("CLOUD Dense Fog", {{kDelay, 900}, {kSize, 250}, {kDensity, 90}, {kSpray, 800}, {kPitchRnd, 10}, {kSpread, 80},
                                    {kFeedback, 40}, {kTone, -35}});
        program("CLOUD Light Drizzle", {{kMix, 55}, {kDelay, 600}, {kSize, 70}, {kDensity, 10}, {kSpray, 600}, {kSpread, 90},
                                        {kFeedback, 10}, {kWindow, kPerc}});
        program("CLOUD Smear", {{kDelay, 60}, {kSize, 180}, {kDensity, 25}, {kSpray, 40}, {kPitchRnd, 15}, {kSpread, 40},
                                {kFeedback, 20}, {kWindow, kSoft}});
        program("CLOUD Chorus Cloud", {{kMix, 45}, {kDelay, 30}, {kSize, 60}, {kDensity, 40}, {kSpray, 15}, {kPitchRnd, 18},
                                       {kSpread, 80}});

        program("ECHO Grain Echo", {{kDelay, 375}, {kSize, 120}, {kDensity, 25}, {kSpray, 0}, {kSpread, 30}, {kFeedback, 45},
                                    {kTone, -20}});
        program("ECHO Tape Ghost", {{kDelay, 450}, {kSize, 200}, {kDensity, 15}, {kSpray, 20}, {kPitchRnd, 6}, {kFeedback, 50},
                                    {kTone, -45}, {kWindow, kSoft}});
        program("ECHO Slapback Grain", {{kMix, 40}, {kDelay, 110}, {kSize, 60}, {kDensity, 35}, {kSpray, 5}, {kSpread, 20},
                                        {kFeedback, 10}, {kTone, 10}});
        program("ECHO Dub Haze", {{kMix, 45}, {kDelay, 750}, {kSize, 300}, {kDensity, 12}, {kSpray, 60}, {kSpread, 60},
                                  {kFeedback, 65}, {kTone, -60}, {kWindow, kSoft}});
        program("ECHO Long Return", {{kDelay, 1500}, {kSize, 250}, {kDensity, 16}, {kSpray, 100}, {kFeedback, 55}, {kTone, -25}});
        program("ECHO Stereo Scatter", {{kSize, 80}, {kDensity, 30}, {kSpray, 30}, {kSpread, 100}, {kFeedback, 40}, {kTone, -15}});
        program("ECHO Broken Tape", {{kDelay, 400}, {kSize, 45}, {kDensity, 30}, {kSpray, 40}, {kPitchRnd, 25}, {kFeedback, 40},
                                     {kTone, -35}, {kWindow, kGate}});
        program("ECHO Rubber Echo", {{kDelay, 300}, {kSize, 150}, {kSpray, 10}, {kPitchRnd, 40}, {kFeedback, 45}, {kTone, -20},
                                     {kWindow, kSoft}});
        program("ECHO Faded Memory", {{kDelay, 2500}, {kSize, 400}, {kDensity, 10}, {kSpray, 500}, {kSpread, 70}, {kFeedback, 35},
                                      {kTone, -70}, {kWindow, kSoft}});
        program("ECHO Bright Repeats", {{kDelay, 200}, {kSize, 100}, {kDensity, 20}, {kSpray, 0}, {kSpread, 40}, {kFeedback, 55},
                                        {kTone, 40}});

        program("PITCH Octave Haze", {{kMix, 45}, {kDelay, 400}, {kSize, 220}, {kDensity, 22}, {kSpray, 300}, {kPitchRnd, 6},
                                      {kShiftInt, kSh12}, {kShiftAmt, 45}, {kSpread, 90}, {kFeedback, 45}, {kTone, -25},
                                      {kWindow, kSoft}});
        program("PITCH Octave Up", {{kMix, 45}, {kDelay, 300}, {kSize, 150}, {kDensity, 25}, {kSpray, 100}, {kPitch, 12},
                                    {kSpread, 70}, {kFeedback, 15}, {kTone, 10}});
        program("PITCH Sub Octave", {{kDelay, 200}, {kSize, 200}, {kDensity, 20}, {kSpray, 60}, {kPitch, -12}, {kSpread, 40},
                                     {kFeedback, 10}, {kTone, -20}, {kWindow, kSoft}});
        program("PITCH Fifth Choir", {{kSize, 250}, {kDensity, 24}, {kSpray, 200}, {kPitch, 7}, {kPitchRnd, 8},
                                      {kShiftInt, kShDown12}, {kShiftAmt, 40}, {kSpread, 90}, {kFeedback, 20}, {kTone, -15},
                                      {kWindow, kSoft}});
        program("PITCH Shimmer Rise", {{kDelay, 500}, {kSize, 300}, {kSpray, 350}, {kShiftAmt, 50}, {kSpread, 100},
                                       {kFeedback, 60}, {kTone, -10}});
        program("PITCH Sparkle", {{kMix, 35}, {kDelay, 600}, {kSize, 60}, {kDensity, 30}, {kSpray, 300}, {kPitch, 24},
                                  {kSpread, 100}, {kFeedback, 10}, {kTone, 20}});
        program("PITCH Low Fifth", {{kDelay, 350}, {kSize, 120}, {kDensity, 30}, {kSpray, 80}, {kPitch, -5}, {kShiftInt, kSh12},
                                    {kShiftAmt, 30}, {kSpread, 60}, {kFeedback, 15}, {kTone, -30}, {kWindow, kPerc}});
        program("PITCH Detune Swarm", {{kDelay, 150}, {kSize, 180}, {kDensity, 45}, {kSpray, 150}, {kPitchRnd, 60},
                                       {kSpread, 100}, {kFeedback, 20}});
        program("PITCH Deep Drop", {{kMix, 45}, {kDelay, 400}, {kSize, 400}, {kDensity, 12}, {kSpray, 200}, {kPitch, -24},
                                    {kFeedback, 15}, {kTone, -30}, {kWindow, kSoft}});
        program("PITCH Major Third", {{kDelay, 300}, {kSize, 200}, {kDensity, 20}, {kSpray, 180}, {kPitch, 4}, {kShiftInt, kSh12},
                                      {kShiftAmt, 30}, {kSpread, 80}, {kFeedback, 25}, {kTone, -10}, {kWindow, kSoft}});

        program("SYNC Stutter 1/16", {{kMix, 60}, {kDelay, 125}, {kSize, 110}, {kSpray, 0}, {kSpread, 30}, {kFeedback, 10},
                                      {kSync, k16}, {kWindow, kGate}});
        program("SYNC Gate 1/8", {{kMix, 60}, {kSize, 200}, {kSpray, 0}, {kSpread, 20}, {kSync, k8}, {kWindow, kGate}});
        program("SYNC Triplet Skip", {{kMix, 55}, {kDelay, 333}, {kSize, 120}, {kSpray, 0}, {kSpread, 70}, {kFeedback, 25},
                                      {kSync, k8T}, {kWindow, kPerc}});
        program("SYNC Quarter Chops", {{kMix, 60}, {kDelay, 500}, {kSize, 400}, {kSpray, 0}, {kSpread, 0}, {kFeedback, 20},
                                       {kSync, k4}, {kWindow, kGate}});
        program("SYNC 1/32 Roll", {{kMix, 55}, {kDelay, 62}, {kSize, 60}, {kSpray, 0}, {kSpread, 10}, {kSync, k32},
                                   {kWindow, kGate}});
        program("SYNC Octave Steps", {{kSize, 100}, {kSpray, 60}, {kPitch, 12}, {kSpread, 60}, {kFeedback, 20}, {kSync, k16},
                                      {kWindow, kPerc}});
        program("SYNC Reverse 1/8", {{kDelay, 500}, {kSize, 240}, {kSpray, 0}, {kReverse, 100}, {kSpread, 40}, {kFeedback, 20},
                                     {kSync, k8}, {kWindow, kSoft}});
        program("SYNC Scatter 1/16", {{kMix, 55}, {kDelay, 500}, {kSize, 90}, {kSpray, 400}, {kSpread, 100}, {kFeedback, 15},
                                      {kSync, k16}, {kWindow, kPerc}});
        program("SYNC Fifth Pulse", {{kDelay, 300}, {kSize, 150}, {kSpray, 40}, {kShiftInt, kSh7}, {kShiftAmt, 60}, {kSpread, 80},
                                     {kFeedback, 30}, {kSync, k8T}, {kWindow, kSoft}});
        program("SYNC Dub Chop", {{kDelay, 750}, {kSize, 400}, {kSpray, 0}, {kFeedback, 55}, {kSync, k4}, {kTone, -40},
                                  {kWindow, kSoft}});

        program("REVERSE Reverse Swarm", {{kMix, 55}, {kDelay, 600}, {kSize, 300}, {kDensity, 14}, {kSpray, 500}, {kPitchRnd, 10},
                                          {kReverse, 100}, {kSpread, 100}, {kFeedback, 30}, {kTone, -15}, {kWindow, kSoft}});
        program("REVERSE Backwards Echo", {{kDelay, 400}, {kSize, 400}, {kDensity, 10}, {kSpray, 0}, {kReverse, 100},
                                           {kSpread, 40}, {kFeedback, 40}, {kTone, -20}, {kWindow, kSoft}});
        program("REVERSE Half Reverse", {{kDelay, 300}, {kSize, 200}, {kDensity, 20}, {kSpray, 200}, {kReverse, 50}, {kSpread, 70},
                                         {kFeedback, 20}});
        program("REVERSE Reverse Octave", {{kDelay, 700}, {kSize, 250}, {kDensity, 16}, {kSpray, 300}, {kPitch, 12},
                                           {kReverse, 100}, {kSpread, 90}, {kFeedback, 25}, {kTone, -10}, {kWindow, kSoft}});
        program("REVERSE Inhale", {{kDelay, 900}, {kSize, 700}, {kDensity, 6}, {kSpray, 100}, {kReverse, 100}, {kFeedback, 20},
                                   {kTone, -30}});
        program("REVERSE Mirror Shards", {{kDelay, 400}, {kSize, 50}, {kDensity, 40}, {kSpray, 600}, {kReverse, 70},
                                          {kSpread, 100}, {kFeedback, 15}, {kTone, 15}, {kWindow, kGate}});
        program("REVERSE Sub Reverse", {{kDelay, 500}, {kSize, 350}, {kDensity, 12}, {kSpray, 150}, {kPitch, -12},
                                        {kReverse, 100}, {kFeedback, 20}, {kTone, -35}, {kWindow, kSoft}});
        program("REVERSE Ghost Reverse", {{kMix, 35}, {kDelay, 1200}, {kSize, 300}, {kDensity, 20}, {kSpray, 800},
                                          {kPitchRnd, 20}, {kReverse, 100}, {kSpread, 100}, {kFeedback, 45}, {kTone, -60}});
        program("REVERSE Reverse Fifths", {{kDelay, 450}, {kSize, 220}, {kSpray, 250}, {kShiftInt, kSh7}, {kShiftAmt, 50},
                                           {kReverse, 80}, {kSpread, 80}, {kFeedback, 30}});
        program("REVERSE Tape Rewind", {{kSize, 150}, {kDensity, 30}, {kSpray, 50}, {kPitchRnd, 35}, {kReverse, 100},
                                        {kSpread, 30}, {kFeedback, 35}, {kTone, -25}, {kWindow, kSoft}});

        program("GLITCH Glitch Rain", {{kMix, 50}, {kDelay, 180}, {kSize, 35}, {kDensity, 60}, {kSpray, 900}, {kShiftInt, kSh12},
                                       {kShiftAmt, 35}, {kReverse, 35}, {kSpread, 100}, {kFeedback, 15}, {kTone, 10},
                                       {kWindow, kGate}});
        program("GLITCH Pitch Dust", {{kMix, 50}, {kDelay, 300}, {kSize, 70}, {kDensity, 55}, {kSpray, 400}, {kPitch, -12},
                                      {kPitchRnd, 25}, {kShiftInt, kSh7}, {kShiftAmt, 20}, {kReverse, 20}, {kSpread, 100},
                                      {kFeedback, 25}, {kTone, 5}, {kWindow, kPerc}});
        program("GLITCH Bit Shards", {{kDelay, 800}, {kSize, 15}, {kDensity, 80}, {kSpray, 1500}, {kPitchRnd, 200},
                                      {kSpread, 100}, {kTone, 30}, {kWindow, kGate}});
        program("GLITCH Stutter Storm", {{kDelay, 400}, {kSize, 40}, {kSpray, 600}, {kShiftAmt, 25}, {kReverse, 30},
                                         {kSpread, 100}, {kFeedback, 10}, {kSync, k32}, {kWindow, kGate}});
        program("GLITCH Crackle", {{kMix, 55}, {kDelay, 600}, {kSize, 10}, {kDensity, 45}, {kSpray, 1200}, {kSpread, 100},
                                   {kTone, 20}, {kWindow, kPerc}});
        program("GLITCH Random Octaves", {{kDelay, 500}, {kSize, 60}, {kDensity, 35}, {kSpray, 700}, {kShiftInt, kSh24},
                                          {kShiftAmt, 30}, {kReverse, 20}, {kSpread, 100}, {kFeedback, 20}, {kWindow, kPerc}});
        program("GLITCH Hiccup", {{kDelay, 300}, {kSize, 70}, {kSpray, 250}, {kReverse, 50}, {kSpread, 60}, {kFeedback, 30},
                                  {kSync, k16}, {kWindow, kGate}});
        program("GLITCH Chirps", {{kMix, 55}, {kDelay, 1000}, {kSize, 25}, {kDensity, 35}, {kSpray, 1000}, {kPitch, 12}, {kShiftInt, kSh19},
                                  {kShiftAmt, 40}, {kReverse, 50}, {kSpread, 100}, {kTone, 20}, {kWindow, kPerc}});
        program("GLITCH Skipping Disc", {{kDelay, 150}, {kSize, 80}, {kSpray, 120}, {kSpread, 20}, {kFeedback, 40}, {kSync, k8T},
                                         {kTone, 10}, {kWindow, kGate}});
        program("GLITCH Broken Radio", {{kDelay, 350}, {kSize, 30}, {kDensity, 45}, {kSpray, 500}, {kPitchRnd, 120},
                                        {kSpread, 70}, {kFeedback, 35}, {kTone, 70}, {kWindow, kGate}});
        program("GLITCH Pitch Jumble", {{kDelay, 300}, {kSize, 45}, {kDensity, 30}, {kSpray, 400}, {kPitchRnd, 700},
                                        {kSpread, 100}, {kFeedback, 10}, {kWindow, kPerc}});

        program("WASH Endless Wash", {{kDelay, 2000}, {kSize, 600}, {kDensity, 15}, {kSpray, 1500}, {kPitchRnd, 12},
                                      {kSpread, 100}, {kFeedback, 70}, {kTone, -40}});
        program("WASH Cathedral Grain", {{kDelay, 1200}, {kSize, 450}, {kDensity, 25}, {kSpray, 1000}, {kShiftAmt, 15},
                                         {kSpread, 100}, {kFeedback, 75}, {kTone, -30}, {kWindow, kSoft}});
        program("WASH Dark Matter", {{kDelay, 1500}, {kSize, 700}, {kDensity, 12}, {kSpray, 900}, {kPitch, -12}, {kSpread, 90},
                                     {kFeedback, 65}, {kTone, -70}, {kWindow, kSoft}});
        program("WASH Silver Lining", {{kDelay, 1000}, {kSize, 350}, {kDensity, 30}, {kSpray, 1200}, {kPitchRnd, 5},
                                       {kShiftAmt, 35}, {kSpread, 100}, {kFeedback, 60}, {kTone, 40}});
        program("WASH Slow Tide", {{kDelay, 3000}, {kSize, 900}, {kDensity, 5}, {kSpray, 2000}, {kSpread, 80}, {kFeedback, 60},
                                   {kTone, -45}});
        program("WASH Choir Wash", {{kDelay, 1500}, {kSize, 500}, {kDensity, 20}, {kSpray, 1400}, {kPitchRnd, 15},
                                    {kShiftInt, kSh7}, {kShiftAmt, 30}, {kSpread, 100}, {kFeedback, 70}, {kTone, -35},
                                    {kWindow, kSoft}});
        program("WASH Warm Bath", {{kMix, 55}, {kDelay, 700}, {kSize, 300}, {kDensity, 30}, {kSpray, 600}, {kSpread, 70},
                                   {kFeedback, 55}, {kTone, -60}, {kWindow, kSoft}});
        program("WASH Drift Field", {{kDelay, 2500}, {kSize, 500}, {kSpray, 1800}, {kPitchRnd, 80}, {kSpread, 100},
                                     {kFeedback, 65}, {kTone, -25}});
        program("WASH Undertow", {{kDelay, 1800}, {kSize, 600}, {kDensity, 14}, {kSpray, 1000}, {kPitch, -12}, {kShiftAmt, 40},
                                  {kReverse, 40}, {kSpread, 80}, {kFeedback, 60}, {kTone, -50}, {kWindow, kSoft}});
        program("WASH Glass Horizon", {{kMix, 40}, {kDelay, 2000}, {kSize, 400}, {kDensity, 22}, {kSpray, 1500}, {kPitch, 12},
                                       {kPitchRnd, 6}, {kSpread, 100}, {kFeedback, 55}, {kTone, 30}});

        // Made to be frozen; each loads unfrozen (a frozen load would hold silence): play into
        // it, then press Freeze.
        program("FREEZE Frozen Bloom", {{kMix, 50}, {kDelay, 800}, {kSize, 500}, {kDensity, 10}, {kSpray, 1500},
                                        {kPitchRnd, 15}, {kShiftInt, kSh7}, {kShiftAmt, 25}, {kSpread, 100}, {kFeedback, 45},
                                        {kTone, -20}});
        program("FREEZE Ice Pad", {{kMix, 60}, {kDelay, 2000}, {kSize, 800}, {kDensity, 16}, {kSpray, 2000}, {kPitchRnd, 6},
                                   {kSpread, 100}, {kFeedback, 20}, {kTone, -30}});
        program("FREEZE Frozen Octaves", {{kDelay, 2000}, {kSize, 600}, {kDensity, 18}, {kSpray, 2000}, {kShiftAmt, 50},
                                          {kSpread, 100}, {kFeedback, 10}, {kTone, -15}, {kWindow, kSoft}});
        program("FREEZE Held Breath", {{kDelay, 500}, {kSize, 250}, {kDensity, 40}, {kSpray, 400}, {kPitchRnd, 4}, {kSpread, 80},
                                       {kTone, -10}, {kWindow, kSoft}});
        program("FREEZE Still Life", {{kDelay, 1500}, {kSize, 1000}, {kDensity, 8}, {kSpray, 1000}, {kSpread, 60}, {kTone, -40}});
        program("FREEZE Crystal Hold", {{kMix, 45}, {kDelay, 2500}, {kSize, 300}, {kDensity, 30}, {kSpray, 1500}, {kPitch, 12},
                                        {kPitchRnd, 5}, {kSpread, 100}, {kTone, 20}});
        program("FREEZE Frozen Rhythm", {{kDelay, 2000}, {kSize, 120}, {kSpray, 1500}, {kSpread, 100}, {kSync, k16},
                                         {kWindow, kPerc}});
        program("FREEZE Deep Freeze", {{kDelay, 2000}, {kSize, 700}, {kDensity, 12}, {kSpray, 2000}, {kPitch, -12},
                                       {kSpread, 80}, {kFeedback, 15}, {kTone, -50}, {kWindow, kSoft}});
        program("FREEZE Reverse Hold", {{kDelay, 2000}, {kSize, 500}, {kDensity, 14}, {kSpray, 1800}, {kReverse, 100},
                                        {kSpread, 100}, {kFeedback, 10}, {kTone, -20}, {kWindow, kSoft}});
        program("FREEZE Snow Globe", {{kMix, 45}, {kDelay, 2500}, {kSize, 40}, {kDensity, 70}, {kSpray, 2000}, {kPitchRnd, 20},
                                      {kShiftInt, kSh24}, {kShiftAmt, 20}, {kSpread, 100}, {kTone, 15}, {kWindow, kPerc}});
    }

    // ------------------------------------------------------------------------------- dice

    // What the Dice may roll and over what range (shared/peacock/dice.h). Sound is the grain
    // engine, Motion the per-grain scatter. Never Output, Mix, Freeze, the Viz values or the
    // dice's own controls. Nudge wakes a rested knob next to its rest value, or at the bottom of
    // the range when the rest sits below it, so Shift Amt and Reverse start at 10 %, a small
    // step from 0. Spray never rests at 0: unscattered grains on a grid repeat in phase through
    // Feedback, up to 9 dB louder.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.log(kDelay, kDiceSound, 40, 1500);
        d.log(kSize, kDiceSound, 25, 500);
        d.log(kDensity, kDiceSound, 4, 60);
        d.pick(kPitch, kDiceSound, {0, 0, 0, 0, 0, 0, 12, 12, -12, -12, 7, -5, 5, -7});
        d.pick(kShiftInt, kDiceSound, {0, 0, 1, 1, 2, 3, 4, 5});
        d.lin(kFeedback, kDiceSound, 5, 60).rest(0, 0.35f);
        d.pick(kSync, kDiceSound, {0, 0, 0, 0, 0, 0, 1, 2, 2, 3, 4, 5});
        d.lin(kTone, kDiceSound, -50, 30).rest(0, 0.35f);
        d.pick(kWindow, kDiceSound, {0, 0, 1, 1, 2, 3});

        d.log(kSpray, kDiceMotion, 10, 900);
        d.log(kPitchRnd, kDiceMotion, 3, 80).rest(0, 0.55f);
        d.lin(kShiftAmt, kDiceMotion, 10, 60).rest(0, 0.6f);
        d.lin(kReverse, kDiceMotion, 10, 100).rest(0, 0.65f);
        d.lin(kSpread, kDiceMotion, 20, 100);
    }

    // A press of Dice (audio thread): roll, then keep the cloud a cloud. Each fix moves only a
    // parameter of the group the mode rolled. Nudge is a variation of what was there: dice.h
    // steps each knob by a tenth of its range at most; when a redrawn choice needs a bigger fix
    // (Sync to 1/4 under short grains moves Size further than kDiceNudgeStep of its travel), the
    // draw is tried again, as is a draw that changed nothing.
    void takeDice(const mpc::ProcessContext& ctx)
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clamp(getInt(kDiceMode), 0, (int)peacock::kNumDiceModes - 1);
        float before[kNumParams];
        for (int i = 0; i < kNumParams; ++i) before[i] = getNormalised(i);
        for (int attempt = 0;; ++attempt)
        {
            dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
            fixRoll(mode, ctx);
            if (attempt == 3) return;
            bool changed = false, small = true;
            for (int i = 0; i < kNumParams; ++i)
            {
                const float step = std::fabs(getNormalised(i) - before[i]);
                changed = changed || (i != kDice && step > 1.0e-6f);
                small = small && (param(i).kind != mpc::Param::Kind::Float || step <= kDiceNudgeStep + 1.0e-6f);
            }
            if (changed && (small || mode != peacock::kDiceNudge)) return;
            for (int i = 0; i < kNumParams; ++i)
                if (i != kDice) setNormalised(i, before[i]);
        }
    }

    // What no roll may leave behind (mode is what was rolled).
    void fixRoll(int mode, const mpc::ProcessContext& ctx)
    {
        const bool sound = mode != peacock::kDiceMotionOnly;
        // Sparse grains are gaps, not a texture: at least half a grain sounds at any moment.
        if (sound)
        {
            const int sync = clamp(getInt(kSync), 0, 5);
            const float rate = sync == 0 ? get(kDensity) : (float)(safeBpm(ctx.transport.bpm) / 60.0 / (double)kSyncBeats[sync]);
            const float minSizeMs = 1000.0f * kDiceMinOverlap / rate;
            if (get(kSize) < minSizeMs)
            {
                set(kSize, std::fmin(minSizeMs, 1000.0f));
                dice_.mark(kSize);
            }
        }
        // Pitched feedback moves an interval further on every pass: keep the pitched share of
        // the loop gain low enough that it fades within a few passes instead of screaming.
        const float pitched = getInt(kPitch) != 0 ? 1.0f : get(kShiftAmt) * 0.01f;
        if (pitched * get(kFeedback) > kDicePitchedFeedback)
        {
            if (sound)
            {
                set(kFeedback, kDicePitchedFeedback / pitched);
                dice_.mark(kFeedback);
            }
            else if (getInt(kPitch) == 0)
            {
                set(kShiftAmt, 100.0f * kDicePitchedFeedback / get(kFeedback));
                dice_.mark(kShiftAmt);
            }
        }
    }

    peacock::WindowTables windows_;
    Ring ring_[kLevels];
    HalfBand halfBand_[kLevels - 1];
    int n_ = 0;                  // level-0 ring frames
    int head_ = 0;
    int validFrames_ = 0;
    bool headStopped_ = false;
    float freezeGain_ = 1.0f, freezeStep_ = 0.001f;
    int minFreezeFrames_ = 22050;
    peacock::GrainPool<IrisGrain, kMaxGrains> grains_;
    peacock::Scheduler sched_;
    int64_t lastGrid_ = 0;
    bool gridValid_ = false;

    float toneA_ = 0.1f, lowL_ = 0.0f, lowR_ = 0.0f;
    float dcCoef_ = 0.9986f, dcX_[2] = {0, 0}, dcY_[2] = {0, 0};   // feedback DC blocker
    Smoother outGain_, dryGain_, wetGain_, lowGain_, highGain_, fbGain_;
    float sr_ = 44100.0f;
    peacock::VizValue vizGrains_, vizLevel_;
    peacock::Dice dice_;
    uint32_t frames_ = 0;   // samples processed: each Dice press draws from a different seed
};

MPC_PLUGIN_ENTRY(Iris)
