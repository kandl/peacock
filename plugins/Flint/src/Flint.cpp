// Flint - drum synthesizer for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Eight synthesised voices on MIDI notes 36..43 (every other note wraps onto the same eight):
// Kick, Snare, Clap, Closed Hat, Open Hat, Low Tom, High Tom, Perc. Each voice plays one of four
// models (flint_models.h: analog, FM and physical ones, noise sculpting), and every strike is a
// recipe (Hit) rendered by one engine (flint_dsp.h).
//
// Signal flow:
//
//   note on -> voice (note - 36) mod 8 -> its knobs, read now: Model, Tune, Decay, Tone, Shape
//     + Drift (a slow random walk per voice: the kit going out of tune over seconds)
//     + Vary  (a new random draw per strike: tune, decay, tone, shape, level)
//     + velocity (level, and a little Tone)
//     -> the model writes a Hit -> a fresh Slot plays it; the voice's last strike fades in 4 ms
//   each voice: its slots summed -> Level, Pan (smoothed) -> its output pair (Routing)
//   each output pair: DC blocker (5 Hz) -> Tone (tilt) -> Drive (tanh, make-up) -> Output
//     -> safety clip (ceiling -1 dBFS)
//
// Drums are one-shots: note offs are ignored. Closed Hat chokes Open Hat (8 ms) while Hat Choke
// is on. Model, Tune, Decay, Tone and Shape take effect at the next strike (a strike never
// changes while it sounds, so these knobs cannot click); Level, Pan, Routing, Drive, Tone and
// Output glide.
//
// Outputs: 8 (four stereo pairs). Routing All Main puts every voice on 1-2. Split: Kick, Snare
// and Clap on 1-2, the hats on 3-4, the toms on 5-6, Perc on 7-8 (a pair the host does not give
// falls back to 1-2).

#include "mpc_plugin.h"
#include "dsp/math.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"

#include "flint_dsp.h"
#include "flint_models.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <vector>

using namespace flint;

namespace {

// Each voice's block of eight parameters.
enum VoiceParam { kModel = 0, kTune, kDecay, kTone, kShape, kVary, kLevel, kPan, kPerVoice };

enum Params
{
    kOutput = 0,
    kVoice0 = 1,                                   // 8 voices x kPerVoice
    kDrift = kVoice0 + kNumVoices * kPerVoice,     // 65
    kDrive,
    kBusTone,
    kVelSens,
    kChoke,
    kViz0,                                         // 70..77: each voice's strike, falling
    kRouting = kViz0 + kNumVoices,                 // 78
    kDice,
    kDiceMode,
    kNumParams
};
static_assert(kDrift == 65 && kViz0 == 70 && kRouting == 78 && kNumParams == 81, "DESIGN.md order");

inline int vp(int voice, int which) { return kVoice0 + voice * kPerVoice + which; }

constexpr int kFirstNote = 36;
constexpr int kBuses = 4;
constexpr int kSlots = 2;
constexpr float kHandoffMs = 4.0f;     // a voice's last strike, when the next one comes
constexpr float kChokeMs = 8.0f;       // the open hat, when the closed hat strikes
constexpr float kKillMs = 8.0f;        // program change, state load, All Notes Off
constexpr float kVoiceGain = 0.5f;     // a strike's peak at Level 100 % is about this (README)

const char* const kVoiceName[kNumVoices] = {"Kick", "Snare", "Clap", "C.Hat", "O.Hat", "L.Tom", "H.Tom", "Perc"};
const char* const kVoiceId[kNumVoices] = {"bd", "sd", "cp", "ch", "oh", "lt", "ht", "pc"};
const char* const kShapeName[kNumVoices] = {"Punch", "Snap", "Spread", "Metal", "Metal", "Bend", "Bend", "Ring"};
// Split: Kick, Snare, Clap on 1-2; hats 3-4; toms 5-6; Perc 7-8.
const int kSplitBus[kNumVoices] = {0, 0, 0, 1, 1, 2, 2, 3};

// One voice's defaults: the Init kit.
struct PadDefault { int model; float tune, decay, tone, shape, vary, level, pan; };
const PadDefault kDefaults[kNumVoices] = {
    {0, 0.0f, 450.0f, 30.0f, 50.0f, 0.0f, 80.0f, 0.0f},     // Kick
    {0, 0.0f, 220.0f, 50.0f, 55.0f, 0.0f, 72.0f, 0.0f},     // Snare
    {0, 0.0f, 280.0f, 50.0f, 45.0f, 0.0f, 65.0f, 8.0f},     // Clap
    {0, 0.0f, 55.0f, 55.0f, 60.0f, 0.0f, 55.0f, -18.0f},    // C.Hat
    {0, 0.0f, 420.0f, 55.0f, 60.0f, 0.0f, 50.0f, -18.0f},   // O.Hat
    {0, 0.0f, 480.0f, 30.0f, 35.0f, 0.0f, 68.0f, -28.0f},   // Lo Tom
    {0, 0.0f, 400.0f, 30.0f, 35.0f, 0.0f, 68.0f, 22.0f},    // Hi Tom
    {0, 0.0f, 200.0f, 55.0f, 35.0f, 0.0f, 60.0f, 35.0f},    // Perc
};

// sin(x) for x in [0, pi/2]: equal-power pan gains, once per block.
inline float sinQuarter(float x)
{
    const float x2 = x * x;
    return x * (1.0f + x2 * (-1.0f / 6.0f + x2 * (1.0f / 120.0f + x2 * (-1.0f / 5040.0f))));
}

// Unity below the knee, then a tanh shoulder that cannot reach the ceiling. The ceiling is the
// set's peak rule, -1.0 dBFS, held by the shape of the clip rather than by each kit's level: the
// sparse kits (a pin drop is nearly an impulse, 21 dB crest) ride it, and the bank keeps the one
// loudness it was levelled to. fastTanh is bounded by 1, so this is bounded by kCeiling.
constexpr float kClipKnee = 0.8f;    // -1.94 dBFS
constexpr float kCeiling = 0.891f;   // -1.0 dBFS

inline float safetyClip(float x)
{
    const float a = std::fabs(x);
    if (a <= kClipKnee) return x;
    const float room = kCeiling - kClipKnee;
    const float y = kClipKnee + room * mpc::dsp::fastTanh((a - kClipKnee) / room);
    return x < 0.0f ? -y : y;
}

// A slow random walk in -1..1: a new target every 0.6..1.8 s, followed through two one-poles.
struct Walk
{
    float target = 0.0f, y1 = 0.0f, y2 = 0.0f;
    int left = 0;
    void step(int n, float a, float sr, Rng& rng)
    {
        left -= n;
        if (left <= 0)
        {
            target = rng.next();
            left = (int)((0.6f + 1.2f * rng.uni()) * sr);
        }
        y1 += a * (target - y1);
        y2 += a * (y1 - y2);
    }
};

// One output pair's state, per channel: the DC blocker and the tilt's low pass.
struct Bus
{
    float dcX[2] = {}, dcY[2] = {}, lp[2] = {};
};

} // namespace

class Flint : public mpc::Plugin
{
public:
    Flint() : mpc::Plugin(makeInfo())
    {
        using mpc::boolParam;
        using mpc::choiceParam;
        using mpc::floatParam;
        using mpc::logParam;

        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        for (int d = 0; d < kNumVoices; ++d)
        {
            const std::string id = kVoiceId[d], nm = kVoiceName[d];
            const PadDefault& p = kDefaults[d];
            const char* const* models = modelNames(d);
            addParam(choiceParam((id + "_model").c_str(), (nm + " Model").c_str(),
                                 {models[0], models[1], models[2], models[3]}, p.model));
            addParam(floatParam((id + "_tune").c_str(), (nm + " Tune").c_str(), -24.0f, 24.0f, p.tune, "st", 1));
            addParam(logParam((id + "_decay").c_str(), (nm + " Decay").c_str(), 10.0f, 5000.0f, p.decay, "ms", 0));
            addParam(floatParam((id + "_tone").c_str(), (nm + " Tone").c_str(), 0.0f, 100.0f, p.tone, "%", 0));
            addParam(floatParam((id + "_shape").c_str(), (nm + " " + kShapeName[d]).c_str(), 0.0f, 100.0f, p.shape, "%", 0));
            addParam(floatParam((id + "_vary").c_str(), (nm + " Vary").c_str(), 0.0f, 100.0f, p.vary, "%", 0));
            addParam(floatParam((id + "_level").c_str(), (nm + " Level").c_str(), 0.0f, 100.0f, p.level, "%", 0));
            addParam(floatParam((id + "_pan").c_str(), (nm + " Pan").c_str(), -100.0f, 100.0f, p.pan, "%", 0));
        }
        addParam(floatParam("drift", "Drift", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("drive", "Drive", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("tone", "Tone", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("vel", "Vel Sens", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(boolParam("choke", "Hat Choke", true));
        for (int d = 0; d < kNumVoices; ++d)
            addParam(peacock::vizParam((std::string("v") + kVoiceId[d]).c_str(), (std::string("Viz ") + kVoiceName[d]).c_str()));
        addParam(choiceParam("routing", "Routing", {"All Main", "Split"}, 0));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Flint: parameter count mismatch (%d vs %d)", numParams(), (int)kNumParams);

        addPrograms();
        setupDice();
        for (int d = 0; d < kNumVoices; ++d)
            for (int s = 0; s < kSlots; ++s) slots_[d][s].rng.s = 0x9E3779B9u * (uint32_t)(2 * d + s + 1) + 0x7F4A7C15u;
        rng_.s = 0x51ED270Bu;
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = (float)sampleRate;
        for (int d = 0; d < kNumVoices; ++d)
        {
            for (Slot& s : slots_[d]) s.active = false;
            cur_[d] = 0;
            viz_[d].prepare(sampleRate, 250.0f);
        }
        walkA_ = 1.0f - std::exp(-128.0f / (0.3f * sr_));
        readPanel(0);
        snapPanel();
        for (Bus& b : bus_) b = Bus();
    }

    // Program change or state load: sounding strikes fade out over 8 ms; the panel glides.
    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
        for (int d = 0; d < kNumVoices; ++d)
        {
            for (Slot& s : slots_[d]) s.giveWay(kKillMs);
            viz_[d].reset();
        }
    }

    void process(mpc::ProcessContext& ctx) override
    {
        takeDice();
        const int nf = ctx.numFrames;
        frames_ += (uint32_t)nf;
        numBuses_ = std::max(1, std::min(kBuses, ctx.numOutputs / 2));   // the pairs the host gives
        readPanel(nf);
        const float walkA = 1.0f - std::exp(-(float)nf / (0.3f * sr_));
        for (int d = 0; d < kNumVoices; ++d)
        {
            walk_[d][0].step(nf, walkA, sr_, rng_);
            walk_[d][1].step(nf, walkA, sr_, rng_);
            peak_[d] = 0.0f;
        }

        // Where each voice goes this block: per pair, a gain ramped from the last block's end.
        for (int d = 0; d < kNumVoices; ++d)
        {
            float l, r;
            panGains(pan_[d], l, r);
            for (int b = 0; b < kBuses; ++b)
            {
                g0L_[d][b] = g1L_[d][b];
                g0R_[d][b] = g1R_[d][b];
                const float w = b < numBuses_ ? busW_[d][b] : 0.0f;
                g1L_[d][b] = w * level_[d] * l;
                g1R_[d][b] = w * level_[d] * r;
            }
        }

        int pos = 0;
        for (int e = 0; e < ctx.numMidiEvents; ++e)
        {
            const mpc::MidiEvent& ev = ctx.midi[e];
            const int at = std::min(std::max(ev.sampleOffset, 0), nf);
            if (at > pos) { render(ctx, pos, at); pos = at; }
            handleMidi(ev);
        }
        render(ctx, pos, nf);

        busStage(ctx);

        for (int d = 0; d < kNumVoices; ++d)
            viz_[d].update(*this, kViz0 + d, peacock::levelToUnit(peak_[d], -48.0f), nf);
        dice_.publish(nf, sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        return peacock::valueWithUnit(param(index), plainValue, out);
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Flint";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'f', 'L', 'n');
        info.version = 1000;
        info.isInstrument = true;
        info.numInputs = 0;
        info.numOutputs = 8;
        return info;
    }

    // ------------------------------------------------------------------------------- panel

    // Read once per block: what glides (levels, pans, routing, the bus) and its smoothing.
    void readPanel(int nf)
    {
        const float a = nf > 0 ? 1.0f - std::exp(-(float)nf / (0.012f * sr_)) : 1.0f;
        routing_ = getInt(kRouting);
        const float busStep = nf > 0 ? (float)nf / (0.02f * sr_) : 1.0f;
        for (int d = 0; d < kNumVoices; ++d)
        {
            const float lv = get(vp(d, kLevel)) * 0.01f;
            levelT_[d] = lv * lv * 0.4f + lv * 0.6f;   // a little more travel at the bottom
            panT_[d] = get(vp(d, kPan)) * 0.01f;
            level_[d] += a * (levelT_[d] - level_[d]);
            pan_[d] += a * (panT_[d] - pan_[d]);
            const int target = busOf(d);
            for (int b = 0; b < kBuses; ++b)
            {
                const float want = b == target ? 1.0f : 0.0f;
                const float w = busW_[d][b];
                busW_[d][b] = want > w ? std::min(want, w + busStep) : std::max(want, w - busStep);
            }
        }
        driftT_ = get(kDrift) * 0.01f;
        velSens_ = get(kVelSens) * 0.01f;
        choke_ = getBool(kChoke);
        driveT_ = get(kDrive) * 0.01f;
        toneT_ = get(kBusTone) * 0.01f;
        outT_ = mpc::dsp::dbToGain(get(kOutput));
    }

    // The pair voice d plays on: its Split pair if the host gives that pair, else 1-2.
    int busOf(int d) const { return routing_ == 1 && kSplitBus[d] < numBuses_ ? kSplitBus[d] : 0; }

    void snapPanel()
    {
        for (int d = 0; d < kNumVoices; ++d)
        {
            level_[d] = levelT_[d];
            pan_[d] = panT_[d];
            const int target = busOf(d);
            float l, r;
            panGains(pan_[d], l, r);
            for (int b = 0; b < kBuses; ++b)
            {
                busW_[d][b] = b == target ? 1.0f : 0.0f;
                g1L_[d][b] = busW_[d][b] * level_[d] * l;
                g1R_[d][b] = busW_[d][b] * level_[d] * r;
            }
        }
        drive_ = driveT_;
        tone_ = toneT_;
        out_ = outT_;
    }

    static void panGains(float pan, float& l, float& r)
    {
        const float t = (clampf(pan, -1.0f, 1.0f) + 1.0f) * 0.39269908f;   // 0..pi/2
        l = sinQuarter(1.57079633f - t);
        r = sinQuarter(t);
    }

    // ------------------------------------------------------------------------------- strikes

    void handleMidi(const mpc::MidiEvent& ev)
    {
        if (ev.isNoteOn())
        {
            const int d = (((ev.note() - kFirstNote) % kNumVoices) + kNumVoices) % kNumVoices;
            strike(d, (float)ev.velocity() / 127.0f);
        }
        else if (ev.isAllNotesOff())
        {
            for (int d = 0; d < kNumVoices; ++d)
                for (Slot& s : slots_[d]) s.giveWay(kKillMs);
        }
        // Note offs are ignored: drums are one-shots.
    }

    void strike(int d, float vel)
    {
        const int model = std::min(std::max(getInt(vp(d, kModel)), 0), kNumModels - 1);
        Knobs k;
        k.tune = get(vp(d, kTune));
        k.decay = get(vp(d, kDecay)) * 0.001f;
        k.tone = get(vp(d, kTone)) * 0.01f;
        k.shape = get(vp(d, kShape)) * 0.01f;
        const float vary = get(vp(d, kVary)) * 0.01f;

        // Drift: where this voice's slow walks are now. At 100 %: +-50 cents, decay x/ 2^0.25,
        // tone +-8 points.
        const float dr = driftT_, w0 = walk_[d][0].y2, w1 = walk_[d][1].y2;
        k.tune += dr * 0.5f * w0;
        k.decay *= std::exp2(dr * 0.25f * w1);
        k.tone += dr * 0.08f * w1;

        // Vary: a fresh draw per strike. At 100 %: +-60 cents, decay x/ 2^0.4, tone +-12 and
        // shape +-10 points, level +-3 dB.
        float levelVar = 1.0f;
        if (vary > 0.0f)
        {
            k.tune += vary * 0.6f * rng_.next();
            k.decay *= std::exp2(vary * 0.4f * rng_.next());
            k.tone += vary * 0.12f * rng_.next();
            k.shape += vary * 0.10f * rng_.next();
            levelVar = std::exp2(vary * 0.5f * rng_.next());
        }

        // Velocity: the level, and a little brighter the harder the hit (neutral at 100).
        const float vs = velSens_;
        const float velGain = 1.0f - vs * (1.0f - vel);
        k.tone += vs * 0.25f * (vel - 0.787f);
        k.tone = clampf(k.tone, 0.0f, 1.0f);
        k.shape = clampf(k.shape, 0.0f, 1.0f);
        k.decay = clampf(k.decay, 0.005f, 8.0f);

        Hit h;
        makeHit(d, model, k, h);
        h.gain *= kVoiceGain * velGain * levelVar;

        if (d == kCHat && choke_)
            for (Slot& s : slots_[kOHat]) s.giveWay(kChokeMs);
        Slot& old = slots_[d][cur_[d]];
        if (old.active) old.giveWay(kHandoffMs);
        cur_[d] ^= 1;
        slots_[d][cur_[d]].start(h, sr_, frames_ + 977u * (uint32_t)d);
    }

    // Renders [from, to) of every sounding voice into its output pair.
    void render(mpc::ProcessContext& ctx, int from, int to)
    {
        const float invN = 1.0f / (float)std::max(ctx.numFrames, 1);
        for (int d = 0; d < kNumVoices; ++d)
        {
            if (!slots_[d][0].active && !slots_[d][1].active) continue;
            for (int i0 = from; i0 < to; i0 += kScratch)
            {
                const int m = std::min(kScratch, to - i0);
                float mono[kScratch];
                std::fill(mono, mono + m, 0.0f);
                float pk = 0.0f;
                for (Slot& s : slots_[d])
                    if (s.active) pk = std::max(pk, s.render(mono, m));
                peak_[d] = std::max(peak_[d], pk * level_[d]);
                for (int b = 0; b < numBuses_; ++b)
                {
                    const float l0 = g0L_[d][b], l1 = g1L_[d][b], r0 = g0R_[d][b], r1 = g1R_[d][b];
                    if (l0 == 0.0f && l1 == 0.0f && r0 == 0.0f && r1 == 0.0f) continue;
                    float* L = ctx.outputs[2 * b];
                    float* R = ctx.outputs[2 * b + 1];
                    if (l0 == l1 && r0 == r1)
                    {
                        for (int i = 0; i < m; ++i)
                        {
                            L[i0 + i] += mono[i] * l1;
                            R[i0 + i] += mono[i] * r1;
                        }
                        continue;
                    }
                    // A level, pan or routing move: the gains glide across the block.
                    const float dl = (l1 - l0) * invN, drr = (r1 - r0) * invN;
                    for (int i = 0; i < m; ++i)
                    {
                        const float u = (float)(i0 + i);
                        L[i0 + i] += mono[i] * (l0 + dl * u);
                        R[i0 + i] += mono[i] * (r0 + drr * u);
                    }
                }
                if (!slots_[d][0].active && !slots_[d][1].active) break;
            }
        }
    }

    // Each output pair: a DC blocker (a one-pole high pass at 5 Hz: a long, low sine's first
    // half-cycle leaves an offset), Tone (a tilt around 650 Hz, +-6 dB at the ends), Drive (tanh with a
    // make-up that keeps a signal of 0.25 at its level, crossfaded in from 0 so the knob's
    // start does not step), Output, then the safety clip (transparent below -1.94 dBFS).
    void busStage(mpc::ProcessContext& ctx)
    {
        const int nf = ctx.numFrames;
        const float a = 1.0f - std::exp(-(float)nf / (0.02f * sr_));
        const float d0 = drive_, t0 = tone_, o0 = out_;
        drive_ += a * (driveT_ - drive_);
        tone_ += a * (toneT_ - tone_);
        out_ += a * (outT_ - out_);
        if (std::fabs(drive_ - driveT_) < 1.0e-4f) drive_ = driveT_;
        if (std::fabs(tone_ - toneT_) < 1.0e-4f) tone_ = toneT_;
        if (std::fabs(out_ - outT_) < 1.0e-5f * outT_) out_ = outT_;
        const float invN = 1.0f / (float)std::max(nf, 1);
        const float lpA = 1.0f - std::exp(-kTwoPi * 650.0f / sr_), dcR = 1.0f - kTwoPi * 5.0f / sr_;
        const bool tilt = std::fabs(t0) > 1.0e-4f || std::fabs(tone_) > 1.0e-4f;
        const bool drive = d0 > 1.0e-4f || drive_ > 1.0e-4f;
        // The tilt's and the drive's settings at the block's two ends, interpolated across it.
        const float lo0 = std::exp2(-t0), lo1 = std::exp2(-tone_), hi0 = std::exp2(t0), hi1 = std::exp2(tone_);
        const float pre0 = 1.0f + 8.0f * d0 * d0, pre1 = 1.0f + 8.0f * drive_ * drive_;
        const float mk0 = 0.25f / mpc::dsp::fastTanh(0.25f * pre0), mk1 = 0.25f / mpc::dsp::fastTanh(0.25f * pre1);
        const float w0 = std::min(1.0f, d0 * 10.0f), w1 = std::min(1.0f, drive_ * 10.0f);
        for (int b = 0; b < numBuses_; ++b)
        {
            if (b > 0 && routing_ == 0 && !anyOnBus(b)) continue;
            float* ch[2] = {ctx.outputs[2 * b], ctx.outputs[2 * b + 1]};
            Bus& bs = bus_[b];
            float peak = 0.0f;
            for (int c = 0; c < 2; ++c)
            {
                float* x = ch[c];
                float s = bs.lp[c], dx = bs.dcX[c], dy = bs.dcY[c];
                for (int i = 0; i < nf; ++i)
                {
                    const float u = (float)i * invN;
                    dy = x[i] - dx + dcR * dy;
                    dx = x[i];
                    float y = dy;
                    if (tilt)
                    {
                        s += lpA * (y - s);
                        y = s * (lo0 + (lo1 - lo0) * u) + (y - s) * (hi0 + (hi1 - hi0) * u);
                    }
                    if (drive)
                    {
                        const float pre = pre0 + (pre1 - pre0) * u;
                        const float sat = mpc::dsp::fastTanh(pre * y) * (mk0 + (mk1 - mk0) * u);
                        y += (w0 + (w1 - w0) * u) * (sat - y);
                    }
                    y *= o0 + (out_ - o0) * u;
                    x[i] = y;
                    peak = std::max(peak, std::fabs(y));
                }
                bs.lp[c] = std::fabs(s) < 1.0e-20f ? 0.0f : s;
                bs.dcX[c] = dx;
                bs.dcY[c] = std::fabs(dy) < 1.0e-20f ? 0.0f : dy;
            }
            if (peak > 0.8f)
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < nf; ++i) ch[c][i] = safetyClip(ch[c][i]);
        }
    }

    bool anyOnBus(int b) const
    {
        for (int d = 0; d < kNumVoices; ++d)
            if (busW_[d][b] > 0.0f || g0L_[d][b] != 0.0f || g0R_[d][b] != 0.0f) return true;
        return false;
    }

    // ------------------------------------------------------------------------------- dice

    // What the Dice may roll (shared/peacock/dice.h). Never Output, the voices' Levels (trims),
    // Vel Sens, Hat Choke, Routing, the Viz values or the dice's own two.
    void setupDice()
    {
        using namespace peacock;
        Dice& dc = dice_;
        dc.reserve(kNumParams);
        // A kick stays a kick: each voice's tune and decay stay in its own territory.
        static const float tuneLo[kNumVoices] = {-7, -7, -9, -12, -12, -9, -9, -12};
        static const float tuneHi[kNumVoices] = {7, 9, 9, 12, 12, 9, 9, 12};
        static const float decLo[kNumVoices] = {150, 90, 120, 25, 220, 180, 150, 50};
        static const float decHi[kNumVoices] = {1400, 500, 900, 160, 1400, 1200, 900, 900};
        static const float panHi[kNumVoices] = {0, 0, 25, 35, 0, 40, 40, 50};
        for (int d = 0; d < kNumVoices; ++d)
        {
            dc.pick(vp(d, kModel), kDiceSound, {0, 1, 2, 3});
            dc.lin(vp(d, kTune), kDiceSound, tuneLo[d], tuneHi[d]);
            dc.log(vp(d, kDecay), kDiceSound, decLo[d], decHi[d]);
            dc.lin(vp(d, kTone), kDiceSound, 15, 85);
            dc.lin(vp(d, kShape), kDiceSound, 10, 90);
            if (panHi[d] > 0.0f) dc.lin(vp(d, kPan), kDiceSound, -panHi[d], panHi[d]);
            dc.lin(vp(d, kVary), kDiceMotion, 5, 60).rest(0, 0.15f);
        }
        dc.lin(kDrift, kDiceMotion, 5, 60).rest(0, 0.2f);
        dc.lin(kDrive, kDiceSound, 5, 50).rest(0, 0.4f);
        dc.lin(kBusTone, kDiceSound, -40, 40).rest(0, 0.3f);
    }

    // A press of Dice (audio thread): roll, then keep the kit a kit. The open hat rings longer
    // than the closed one and sits where it does; the low tom stays below the high tom.
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = std::min(std::max(getInt(kDiceMode), 0), (int)peacock::kNumDiceModes - 1);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        if (mode == peacock::kDiceMotionOnly) return;
        auto fix = [this](int i, float v) {
            if (std::fabs(get(i) - v) > 1.0e-4f * (1.0f + std::fabs(v))) { set(i, v); dice_.mark(i); }
        };
        const float ch = get(vp(kCHat, kDecay)), oh = get(vp(kOHat, kDecay));
        if (oh < 2.0f * ch) fix(vp(kOHat, kDecay), std::min(5000.0f, 2.0f * ch));
        fix(vp(kOHat, kPan), get(vp(kCHat, kPan)));
        // The toms' base pitches are a fifth apart and the Log model sounds a fifth up, so the
        // low tom stays at least three semitones under the high one whatever their models.
        const float fifth = 7.02f;
        const float lift = fifth * (float)((getInt(vp(kHiTom, kModel)) == 3) - (getInt(vp(kLoTom, kModel)) == 3));
        const float lt = get(vp(kLoTom, kTune)), ht = get(vp(kHiTom, kTune)), top = ht + fifth - 3.0f + lift;
        if (lt > top) fix(vp(kLoTom, kTune), std::max(-24.0f, top));
    }

    // ------------------------------------------------------------------------------- programs

    void addPrograms();

public:
    // A kit: every voice's eight values and the kit's globals. The row is built by parameter
    // index from these named fields, so a kit cannot land a value on the wrong parameter.
    struct Pad { int model; float tune, decay, tone, shape, vary, level, pan; };
    struct Kit
    {
        const char* name;
        Pad pad[kNumVoices];
        float output = 0.0f, drift = 0.0f, drive = 0.0f, tone = 0.0f, vel = 50.0f;
        int choke = 1;
    };

private:
    // Programs set parameters 0..69 (the SDK applies a prefix), so they leave the Viz values,
    // Routing, Dice and Dice Mode alone: a kit change never moves the mixer routing.
    void program(const Kit& k)
    {
        std::vector<float> row((size_t)kViz0);
        row[kOutput] = k.output;
        for (int d = 0; d < kNumVoices; ++d)
        {
            const Pad& p = k.pad[d];
            row[(size_t)vp(d, kModel)] = (float)p.model;
            row[(size_t)vp(d, kTune)] = p.tune;
            row[(size_t)vp(d, kDecay)] = p.decay;
            row[(size_t)vp(d, kTone)] = p.tone;
            row[(size_t)vp(d, kShape)] = p.shape;
            row[(size_t)vp(d, kVary)] = p.vary;
            row[(size_t)vp(d, kLevel)] = p.level;
            row[(size_t)vp(d, kPan)] = p.pan;
        }
        row[kDrift] = k.drift;
        row[kDrive] = k.drive;
        row[kBusTone] = k.tone;
        row[kVelSens] = k.vel;
        row[kChoke] = (float)k.choke;
        addProgram(k.name, std::move(row));
    }

    Kit initKit() const
    {
        Kit k{"Init", {}};
        for (int d = 0; d < kNumVoices; ++d)
        {
            const PadDefault& p = kDefaults[d];
            k.pad[d] = {p.model, p.tune, p.decay, p.tone, p.shape, p.vary, p.level, p.pan};
        }
        return k;
    }

    // ------------------------------------------------------------------------------- state

    float sr_ = 44100.0f;
    Slot slots_[kNumVoices][kSlots];
    int cur_[kNumVoices] = {};
    Walk walk_[kNumVoices][2];
    float walkA_ = 0.01f;
    Rng rng_;
    uint32_t frames_ = 0;

    float level_[kNumVoices] = {}, levelT_[kNumVoices] = {}, pan_[kNumVoices] = {}, panT_[kNumVoices] = {};
    float busW_[kNumVoices][kBuses] = {};
    float g0L_[kNumVoices][kBuses] = {}, g0R_[kNumVoices][kBuses] = {};
    float g1L_[kNumVoices][kBuses] = {}, g1R_[kNumVoices][kBuses] = {};
    int routing_ = 0, numBuses_ = kBuses;
    float driftT_ = 0.0f, velSens_ = 0.5f;
    bool choke_ = true;
    float drive_ = 0.0f, driveT_ = 0.0f, tone_ = 0.0f, toneT_ = 0.0f, out_ = 1.0f, outT_ = 1.0f;
    Bus bus_[kBuses];

    float peak_[kNumVoices] = {};
    peacock::VizValue viz_[kNumVoices];
    peacock::Dice dice_;
};

#include "flint_kits.h"

MPC_PLUGIN_ENTRY(Flint)
