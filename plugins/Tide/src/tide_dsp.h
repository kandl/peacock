// tide_dsp.h - Tide's filter bank, comb, LFO shapes and output clipper.
//
// SPDX-License-Identifier: MIT
//
// Lanes. Everything per sample runs on one f4 whose lanes are [A left, A right, B left, B right]:
// both filters on both channels in one call to each filter model of the shared analog core
// (shared/peacock/analog.h), for about the cost of one. Filter B's lanes run one sample behind
// A's, so in Serial routing B can take A's output inside the same vector call (Tide.cpp).
//
//   Bank       the five filter types as weights over models: a type change moves the weights
//              in a straight line over 20 ms, so a switch is a crossfade; a model runs only while
//              some lane weighs it, and starts from silence when it is woken, its input faded
//              in over 3 ms
//   Comb4      the tuned comb: a feedback comb with a damping low-pass and a 10 Hz high-pass in
//              its loop, the delay corrected for both so it rings at the cutoff
//   lfoShape   the seven LFO shapes on a phase in cycles; S&H and Drift draw from a hash of the
//              cycle number, so a synced LFO plays the same random line at the same bar
//   outClip    the wet output's soft clip: transparent to 0.8, a tanh knee up to 0.98
//
// Morph walks each type from its low-pass end to its high side, so the fourth knob of a filter
// always does something (each leg a smoothstep, so the knob rests on the pure taps):
//   LP 24, LP 12   the ladder's own taps: low-pass (0) -> band-pass (0.5) -> high-pass 24 (1)
//   SVF            the core's SVF morph: low-pass (0) -> notch (0.5) -> high-pass (1)
//   Scream         low-pass (0) -> band-pass (1): the low-pass through a one-pole high-pass at
//                  the cutoff, so the scream keeps its peak and loses its bass
//   Comb           the ring's colour: bright and metallic (0) -> dark and woody (1), the loop's
//                  damping corner falling from 256 x to 2 x the comb's pitch
//
// Level against resonance. Every end of every walk carries a gain that depends on its resonance
// alone (EndGain below), so the loudness stays within a few dB from resonance 0 to 100 % while
// the peak keeps its character; the ladder also restores part of the bass its feedback takes
// away (kLadderComp). tests/check.py, "resonance_level_window", holds it to the README's figures.

#ifndef TIDE_DSP_H
#define TIDE_DSP_H

#include "../../../shared/peacock/analog.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace tide {

using peacock::analog::f4;
using peacock::analog::clampv;
using peacock::analog::splat;
using peacock::analog::vmin;
using peacock::analog::vmax;
using peacock::analog::vabs;

enum Type { kOff = 0, kLp24, kLp12, kSvf, kScream, kComb, kNumTypes };

// One f4 that moves in a straight line to a target over a set number of samples.
struct Ramp4
{
    f4 cur{}, inc{};
    void snap(f4 v) { cur = v; inc = f4{}; }
    void to(f4 target, float invSamples) { inc = (target - cur) * invSamples; }
    PEACOCK_ANALOG_INLINE f4 next() { cur += inc; return cur; }
};

// atan(x) for x in [0, 1], 0.0015 rad at worst: enough to tune a comb within a cent or two.
inline f4 atan01(f4 x)
{
    return x * (0.7853981634f - (x - 1.0f) * (0.2447f + 0.0663f * x));
}

// 0 -> 1 with zero slope at both ends.
PEACOCK_ANALOG_INLINE f4 smooth01(f4 x)
{
    x = clampv(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

// From a (morph 0) through b (0.5) to c (1), each leg a smoothstep: the knob rests on the pure
// taps, and a glide across 0.5 has no corner (a corner there is a click on a ringing filter).
// Linear in a, b and c, so a weighted sum of several types' walks is the walk of their sums.
PEACOCK_ANALOG_INLINE f4 walk(f4 a, f4 b, f4 c, f4 m)
{
    return a + (b - a) * smooth01(2.0f * m) + (c - b) * smooth01(2.0f * m - 1.0f);
}

// The wet output's clip: identity to 0.8, then a tanh knee that never passes 0.98.
inline float outClip(float x)
{
    constexpr float kKnee = 0.8f, kCeil = 0.98f;
    const float a = std::fabs(x);
    if (a <= kKnee) return x;
    const float y = kKnee + (kCeil - kKnee) * peacock::analog::fastTanh((a - kKnee) * (1.0f / (kCeil - kKnee)));
    return x < 0.0f ? -y : y;
}

// ---------------------------------------------------------------------------------- comb

// A feedback comb tuned to `hz`: w = hp(lp(y[n - D])), y = in + fb x knee(w), out = (y + w) / 2.
// The feed-forward half keeps it a comb at resonance 0 (notches between the harmonics, a
// flanger when the LFO moves it); feedback sharpens the peaks into a ringing pitch. The loop's
// low-pass (the colour) and its 10 Hz high-pass shift the phase at the pitch, so D is corrected
// by them, so the ring stays in tune at every colour (tests/check.py, "comb").
class Comb4
{
public:
    static constexpr float kLevel = 2.0f;     // the feedback's soft clip, in signal units
    static constexpr float kHpHz = 10.0f;      // keeps the loop's DC and sub-bass from piling up

    void prepare(float sampleRate)
    {
        sr_ = sampleRate;
        invSr_ = 1.0f / sampleRate;
        int size = 1024;
        while ((float)size < sampleRate / 15.0f + 8.0f) size <<= 1;   // 16 Hz is the lowest pitch
        mask_ = size - 1;
        maxD_ = (float)(size - 4);
        buf_.assign((size_t)size * 4, 0.0f);
        hp_.prepare(sampleRate);
        hp_.setCutoff(splat<f4>(kHpHz));
        const float gHp = peacock::analog::onePoleG(kHpHz * invSr_);
        gHp_ = splat<f4>(gHp / (1.0f - gHp));
        reset();
    }

    void reset()
    {
        std::fill(buf_.begin(), buf_.end(), 0.0f);
        pos_ = 0;
        lpS_ = f4{};
        hp_.reset();
    }

    PEACOCK_ANALOG_INLINE f4 process(f4 x, f4 hz, f4 res, f4 drive, f4 morph)
    {
        using namespace peacock::analog;
        hz = clampv(hz, 16.0f, 0.45f * sr_);
        // The colour: the damping corner sits 2^(1 + 7 (1 - morph)) times above the pitch, from
        // 256 x (bright, every harmonic rings) to 2 x (dark, the fundamental and a few above it).
        morph = clampv(morph, 0.0f, 1.0f);
        const f4 ratio = fastExp2(8.0f - 7.0f * morph);
        const f4 G = onePoleG(vmin(hz * ratio, splat<f4>(0.45f * sr_)) * invSr_);
        // Tuning. The loop's filters move the fundamental by their phase there: the bilinear
        // low-pass delays it by atan(g_f / g_c), the high-pass advances it by atan(g_hp / g_f),
        // with g = tan(pi f / fs) = G / (1 - G) for each corner; as fractions of a cycle, off the
        // period. The low-pass's correction is what keeps a dark comb, which is heard by its
        // fundamental, in tune. A bright comb is heard by the spacing of its harmonics, which
        // the high-pass leaves alone, so its correction fades in with the colour (morph).
        const f4 Gf = onePoleG(hz * invSr_);
        const f4 gf = Gf * rcpFast(1.0f - Gf), gc = G * rcpFast(1.0f - G);
        const f4 lag = atan01(vmin(gf * rcpFast(gc), splat<f4>(1.0f)));
        const f4 lead = atan01(vmin(gHp_ * rcpFast(gf), splat<f4>(1.0f)));
        const f4 period = sr_ * rcp(hz);
        const f4 d = clampv(period * (1.0f - (lag - lead * clampv(morph, 0.0f, 1.0f)) * 0.15915494f), 2.0f, maxD_);

        f4 v;
        const float* b = buf_.data();
        for (int k = 0; k < 4; ++k)
        {
            const float fp = (float)(pos_ + mask_ + 1) - d[k];
            const int i = (int)fp;
            const float fr = fp - (float)i;
            const float a0 = b[(size_t)((i & mask_) * 4 + k)], a1 = b[(size_t)(((i + 1) & mask_) * 4 + k)];
            v[k] = a0 + (a1 - a0) * fr;
        }
        const f4 vv = G * (v - lpS_);
        const f4 lp = vv + lpS_;
        lpS_ = lp + vv;
        // The feed-forward tap is the filtered one too, so the notches sit where the peaks ring.
        const f4 loop = hp_.process(lp);
        const f4 r = clampv(res, 0.0f, 1.0f);
        const f4 fb = (0.985f * r) * (2.0f - r);
        drive = clampv(drive, 0.0f, 1.0f);
        const f4 y = x * driveGain(drive) + fb * knee(loop, kLevel);
        std::memcpy(&buf_[(size_t)pos_ * 4], &y, sizeof y);
        pos_ = (pos_ + 1) & mask_;
        return driveMakeup(drive) * (0.5f * (y + loop));
    }

private:
    std::vector<float> buf_;
    int mask_ = 1023, pos_ = 0;
    float sr_ = 44100.0f, invSr_ = 1.0f / 44100.0f, maxD_ = 1020.0f;
    f4 lpS_{}, gHp_{};
    peacock::analog::HighPass<f4> hp_;
};

// ---------------------------------------------------------------------------------- bank

// The gain of one end of a walk against resonance r, in octaves of level (6.02 dB each):
// base + a r + b r^2 + c smoothstep(lo, hi, r). The smoothstep is the howl: past 0.87 the
// ladder sings and past 0.91 the Scream screams, each at a level of its own whatever the
// input. a, b, c, lo and hi were fitted on a drum loop and on drums over a saw pad, at 250 Hz,
// 600 Hz, 1.5 kHz and 3.5 kHz, 19 resonances from 0 to 100 %: the smallest worst case below
// the howl, plus half the worst case above it, where no gain of resonance alone can follow the
// input (README, "Level against resonance"). base is the makeup of the ends that shed most of
// a mix's energy, set by ear: +6 dB for the band-pass and high-pass ends, +4 dB for SVF's
// gentler high-pass.
struct EndGain
{
    float base, a, b, c, lo, hi;
    PEACOCK_ANALOG_INLINE f4 operator()(f4 r) const
    {
        const f4 h = clampv((r - lo) * (1.0f / (hi - lo)), 0.0f, 1.0f);
        return peacock::analog::fastExp2(base + r * (a + r * b) + (c * h) * h * (3.0f - 2.0f * h));
    }
};

//                                 base      a         b         c        lo     hi
constexpr EndGain kGainLp24     {  0.00f,  -0.9205f,   0.2283f,  -0.1782f,  0.85f,  0.94f };
constexpr EndGain kGainLp12     {  0.00f,  -0.4916f,  -0.7661f,  -0.3236f,  0.86f,  0.93f };
constexpr EndGain kGainLadderBp {  1.00f,   2.1434f,  -4.7871f,  -2.4566f,  0.84f,  0.90f };
constexpr EndGain kGainLadderHp {  1.00f,   4.4848f,  -6.6506f,  -0.8068f,  0.86f,  0.91f };
constexpr EndGain kGainSvfLp    {  0.00f,  -1.5142f,   0.7730f,  -0.0423f,  0.85f,  0.99f };
constexpr EndGain kGainSvfNotch {  0.00f,  -0.6020f,   0.3100f,  -0.0141f,  0.83f,  0.99f };
constexpr EndGain kGainSvfHp    {  0.66f,  -2.0007f,   0.7317f,  -0.2349f,  0.80f,  0.98f };
constexpr EndGain kGainScreamLp {  0.00f,   0.0000f,  -1.0168f,  -0.4124f,  0.89f,  0.96f };
constexpr EndGain kGainScreamBp {  1.00f,   1.4961f,  -3.5240f,  -2.6099f,  0.89f,  0.94f };
constexpr EndGain kGainComb     {  0.00f,  -3.2590f,   1.6709f,  -0.0281f,  0.84f,  0.98f };

class Bank
{
public:
    static constexpr float kLadderComp = 0.75f;   // how much bass the ladder's resonance gives back
    static constexpr float kFadeMs = 20.0f;      // a type change

    void prepare(float sampleRate)
    {
        sr_ = sampleRate;
        ladder_.prepare(sampleRate);
        svf_.prepare(sampleRate);
        scream_.prepare(sampleRate);
        screamHp_.prepare(sampleRate);
        dc_.prepare(sampleRate);
        dc_.setCutoff(splat<f4>(2.0f));
        comb_.prepare(sampleRate);
        stepPerSample_ = 1.0f / (kFadeMs * 0.001f * sampleRate);
    }

    // Jump to these types with no fade (prepare, and nothing else).
    void snap(int typeA, int typeB)
    {
        for (int t = 0; t < kNumTypes; ++t) w_[t].snap(oneHot(t, typeA, typeB));
        for (int m = 0; m < kNumModels; ++m) on_[m] = false;
        wake();
    }

    // Once per control tick of `n` samples: move the weights toward the selected types, wake the
    // models that are needed and put the rest to sleep, and glide each model's Drive trim to
    // where `drive` (0..1) puts it.
    void tick(int typeA, int typeB, float drive, int n)
    {
        const float step = stepPerSample_ * (float)n, inv = 1.0f / (float)n;
        for (int t = 0; t < kNumTypes; ++t)
        {
            const f4 target = oneHot(t, typeA, typeB);
            const f4 now = w_[t].cur;
            w_[t].to(now + clampv(target - now, -step, step), inv);
        }
        for (int m = 0; m < kNumModels; ++m)
            trimInc_[m] = (driveTrim(m, drive) - trim_[m]) * inv;
        wake();
    }

    // Put the Drive trims where the last tick was taking them (prepare, after its first tick).
    void settleTrims(int n)
    {
        for (int m = 0; m < kNumModels; ++m)
        {
            trim_[m] += trimInc_[m] * (float)n;
            trimInc_[m] = 0.0f;
        }
    }

    // Weight of Off per lane: 1 - this is how present each filter is.
    f4 offWeight() const { return w_[kOff].cur; }

    // One sample, all four lanes. x is each lane's input; hz, res, drive and morph per lane.
    PEACOCK_ANALOG_INLINE f4 process(f4 x, f4 hz, f4 res, f4 drive, f4 morph)
    {
        f4 w[kNumTypes];
        for (int t = 0; t < kNumTypes; ++t) w[t] = w_[t].next();
        for (int m = 0; m < kNumModels; ++m) trim_[m] += trimInc_[m];
        f4 out{};
        if (on_[kLadder])
        {
            // The compensation restores the low-pass end's bass; past the band-pass it would
            // only push the resonant peak into the tanh, so it fades out across the first half
            // of the walk.
            ladder_.setCompensation(kLadderComp * (1.0f - smooth01(2.0f * morph)));
            const auto l = ladder_.process(fadeIn(kLadder, x), hz, res, drive);
            const f4 wl = w[kLp24] + w[kLp12];
            const f4 lp = (w[kLp24] * kGainLp24(res)) * l.lp24 + (w[kLp12] * kGainLp12(res)) * l.lp12;
            out += trim_[kLadder] * walk(lp, (wl * kGainLadderBp(res)) * l.bp, (wl * kGainLadderHp(res)) * l.hp, morph);
        }
        if (on_[kSvfModel])
        {
            const auto s = svf_.process(fadeIn(kSvfModel, x), hz, res, drive);
            out += (w[kSvf] * trim_[kSvfModel]) * walk(kGainSvfLp(res) * s.lp, kGainSvfNotch(res) * (s.lp + s.hp),
                                                      kGainSvfHp(res) * s.hp, morph);
        }
        if (on_[kScreamModel])
        {
            const f4 lp = scream_.process(fadeIn(kScreamModel, x), hz, res, drive).lp;
            screamHp_.setCutoff(hz);
            const f4 bp = kGainScreamBp(res) * screamHp_.process(lp);
            const f4 l = kGainScreamLp(res) * lp;
            out += (w[kScream] * trim_[kScreamModel]) * (l + (bp - l) * smooth01(morph));
        }
        if (on_[kCombModel])
            out += (w[kComb] * (kGainComb(res) * trim_[kCombModel])) * comb_.process(fadeIn(kCombModel, x), hz, res, drive, morph);
        // The models' sum through a 2 Hz high-pass: the Scream's diode bias leaves a little DC,
        // and so does any driven stage fed a lopsided wave (a driven ladder after the Scream in
        // Serial). Off's share of the input goes round it, so an Off filter stays a wire.
        return w[kOff] * x + dc_.process(out);
    }

private:
    enum Model { kLadder = 0, kSvfModel, kScreamModel, kCombModel, kNumModels };

    static f4 oneHot(int t, int typeA, int typeB)
    {
        const float a = t == typeA ? 1.0f : 0.0f, b = t == typeB ? 1.0f : 0.0f;
        return f4{a, a, b, b};
    }

    // A model woken from silence takes its input in over 3 ms: started on a signal mid-waveform,
    // a filter from zeroed states sees a step, and the comb would keep that step in its delay
    // line and send it round the loop as a burst of top end.
    static constexpr int kFadeInSamples = 128;
    PEACOCK_ANALOG_INLINE f4 fadeIn(int m, f4 x)
    {
        if (fade_[m] == 0) return x;
        --fade_[m];
        return x * (1.0f - (float)fade_[m] * (1.0f / (float)kFadeInSamples));
    }

    // Drive's level: each model gains d (a + b d + c d^2) dB with Drive d (0..1), the mean over
    // its ends, three cutoffs and two resonances on drums over a pad (README, "Drive"), and
    // takes it back off, so Drive changes the colour and not the loudness.
    static float driveTrim(int m, float d)
    {
        static constexpr float kRise[kNumModels][3] = {{22.504f, -28.997f, 13.407f}, {22.245f, -24.889f, 11.453f},
                                                       {23.617f, -36.823f, 17.595f}, {21.226f, -27.012f, 14.733f}};
        const float* k = kRise[m];
        const float db = d * (k[0] + d * (k[1] + d * k[2]));
        return std::exp2(-db * (1.0f / 6.0206f));
    }

    static bool weighs(const Ramp4& r)
    {
        const f4 end = r.cur + 16.0f * r.inc;          // a control tick's worth ahead
        return peacock::analog::any(vmax(r.cur, end) > 1.0e-6f);
    }

    // A model runs while some lane weighs one of its types now or by the end of this tick. One
    // that wakes starts from silence: its weight starts at 0, so nothing it held can click.
    void wake()
    {
        const bool need[kNumModels] = {weighs(w_[kLp24]) || weighs(w_[kLp12]), weighs(w_[kSvf]),
                                       weighs(w_[kScream]), weighs(w_[kComb])};
        for (int m = 0; m < kNumModels; ++m)
        {
            if (need[m] && !on_[m])
            {
                if (m == kLadder) ladder_.reset();
                if (m == kSvfModel) svf_.reset();
                if (m == kScreamModel) { scream_.reset(); screamHp_.reset(); }
                if (m == kCombModel) comb_.reset();
                fade_[m] = kFadeInSamples;
            }
            on_[m] = need[m];
        }
    }

    float sr_ = 44100.0f, stepPerSample_ = 1.0f / 882.0f;
    Ramp4 w_[kNumTypes];
    bool on_[kNumModels] = {};
    int fade_[kNumModels] = {};
    float trim_[kNumModels] = {1.0f, 1.0f, 1.0f, 1.0f}, trimInc_[kNumModels] = {};
    peacock::analog::Ladder<f4> ladder_;
    peacock::analog::Svf<f4> svf_;
    peacock::analog::Scream<f4> scream_;
    peacock::analog::HighPass<f4> screamHp_, dc_;
    Comb4 comb_;
};

// ---------------------------------------------------------------------------------- LFO

enum Shape { kSine = 0, kTri, kSawUp, kSawDown, kSquare, kSampleHold, kDriftShape, kNumShapes };

// -1..1 for cycle number i: the same number always gives the same value.
inline float cycleRandom(int64_t i)
{
    uint32_t h = (uint32_t)(uint64_t)i * 0x9E3779B1u + 0x632BE5ABu;
    h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
    return (float)(int32_t)h * (1.0f / 2147483648.0f);
}

// One LFO value at `phase` cycles (any real number). Every shape starts its cycle at 0 or at its
// own step, so a synced LFO lines its cycle up with the bar.
inline float lfoShape(int shape, double phase)
{
    const double c = std::floor(phase);
    const float f = (float)(phase - c);
    const int64_t i = (int64_t)c;
    switch (shape)
    {
    default:
    case kSine: return peacock::analog::sinTurns(f);
    case kTri: return f < 0.25f ? 4.0f * f : (f < 0.75f ? 2.0f - 4.0f * f : 4.0f * f - 4.0f);
    case kSawUp: return 2.0f * f - 1.0f;
    case kSawDown: return 1.0f - 2.0f * f;
    case kSquare: return f < 0.5f ? 1.0f : -1.0f;
    case kSampleHold: return cycleRandom(i);
    case kDriftShape:
    {
        // A new random height every cycle, reached along a half cosine: a slow, smooth wander
        // with the LFO's period.
        const float a = cycleRandom(i), b = cycleRandom(i + 1);
        const float s = 0.5f - 0.5f * peacock::analog::sinTurns(f * 0.5f + 0.25f);
        return a + (b - a) * s;
    }
    }
}

} // namespace tide

#endif
