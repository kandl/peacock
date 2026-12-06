// dust_dsp.h - the DSP building blocks of Dust, the Peacock lo-fi sampler.
//
// SPDX-License-Identifier: MIT
//
// Blocks in this file, in signal order:
//   RampedBiquad    a biquad whose coefficients ramp per sample to a new set across one
//                   control sub-block, so a Rate or Lowpass move never steps the output.
//   Cascade<N>      N ramped biquads in series, with the Butterworth Q tables for the
//                   8th-order anti-alias filter and the 4-pole reconstruction filter.
//   converterClip   the converter's input stage: linear to 0.9, then a smooth knee that
//                   approaches full scale and never passes it.
//   MuLaw           mu = 255 companding, used around the quantiser by the Mu-Law curve.
//   Quantiser       the converter proper: a mid-tread quantiser with a step of 2 / 2^Bits
//                   (fractional bits allowed), optionally companded, clamped to full scale.
//   Sampler         the sample and hold: a fractional phase accumulator whose period is
//                   randomised per hold by Jitter.
//   HermiteDelay    the Wobble delay line, read with 4-point cubic Hermite interpolation.
//   QuadOsc         a drift-free sine LFO by rotation (no sin() per sample).
//   SmoothRandom    the slow speed drift of a warped record.
//   Crackle         sparse vinyl clicks and pops: impulses through two resonators.
//   VinylNoise      pink surface noise, band limited.
//
// Nothing here allocates except HermiteDelay::prepare().

#ifndef DUST_DSP_H
#define DUST_DSP_H

#include "dsp/biquad.h"
#include "dsp/math.h"
#include "dsp/noise.h"

#include <cmath>
#include <cstring>
#include <vector>

// The per-sample stages must inline into the stereo loops.
#if defined(__GNUC__) || defined(__clang__)
#define DUST_INLINE __attribute__((always_inline))
#else
#define DUST_INLINE
#endif

namespace dust {

using mpc::dsp::BiquadCoeffs;
using mpc::dsp::clamp;
using mpc::dsp::kPi;

// ---------------------------------------------------------------------------
// Filters
// ---------------------------------------------------------------------------

// Stepping biquad coefficients once per sub-block on a running signal leaves a small step in
// the output every sub-block, a faint zipper while Rate or Lowpass moves. Linear interpolation
// between two stable sets stays stable (the stability region of a second-order section is
// convex), so the coefficients ramp per sample instead. process<false> skips the ramp once the
// filter has landed, which is the steady state.
struct RampedBiquad
{
    BiquadCoeffs c, d, t;             // current, per-sample delta, target
    float z1 = 0.0f, z2 = 0.0f;

    RampedBiquad() { d.b0 = 0.0f; }
    void set(const BiquadCoeffs& to) { c = t = to; d = zero(); }
    void land() { c = t; d = zero(); }
    void rampTo(const BiquadCoeffs& to, int n)
    {
        land();
        const float inv = 1.0f / (float)n;
        t = to;
        d.b0 = (t.b0 - c.b0) * inv; d.b1 = (t.b1 - c.b1) * inv; d.b2 = (t.b2 - c.b2) * inv;
        d.a1 = (t.a1 - c.a1) * inv; d.a2 = (t.a2 - c.a2) * inv;
    }
    template <bool kRamp> DUST_INLINE float process(float x)
    {
        if (kRamp) { c.b0 += d.b0; c.b1 += d.b1; c.b2 += d.b2; c.a1 += d.a1; c.a2 += d.a2; }
        const float y = c.b0 * x + z1;
        z1 = c.b1 * x - c.a1 * y + z2;
        z2 = c.b2 * x - c.a2 * y;
        return y;
    }
    void reset() { z1 = z2 = 0.0f; }

private:
    static BiquadCoeffs zero() { BiquadCoeffs z; z.b0 = 0.0f; return z; }
};

// Butterworth section Qs: 1 / (2 cos(pi (2k + 1) / (4 N))) for an N-section (2N-pole) cascade.
constexpr int kAaSections = 4;        // 8th order: the anti-alias filter before the sampler
constexpr int kLpSections = 2;        // 4th order: the reconstruction filter after it
constexpr float kAaQ[kAaSections] = {0.50980f, 0.60134f, 0.89998f, 2.56292f};
constexpr float kLpQ[kLpSections] = {0.54120f, 1.30656f};

template <int N>
struct Cascade
{
    RampedBiquad s[N];

    void design(double sr, float hz, const float (&q)[N], BiquadCoeffs (&out)[N]) const
    {
        for (int i = 0; i < N; ++i) out[i] = BiquadCoeffs::lowpass(sr, hz, q[i]);
    }
    void set(const BiquadCoeffs (&c)[N]) { for (int i = 0; i < N; ++i) s[i].set(c[i]); }
    void rampTo(const BiquadCoeffs (&c)[N], int n) { for (int i = 0; i < N; ++i) s[i].rampTo(c[i], n); }
    void land() { for (RampedBiquad& b : s) b.land(); }
    void reset() { for (RampedBiquad& b : s) b.reset(); }
    template <bool kRamp> DUST_INLINE float process(float x)
    {
        for (int i = 0; i < N; ++i) x = s[i].template process<kRamp>(x);
        return x;
    }
};

// ---------------------------------------------------------------------------
// The converter
// ---------------------------------------------------------------------------

// Linear to 0.9, then a knee that rises to full scale and never reaches it:
// f(a) = 1 - 0.01 / (0.1 + a - 0.9). f(0.9) = 0.9 and f'(0.9) = 1, so the curve and its slope
// are continuous at the knee, and f(a) < 1 for every a. One divide, no transcendentals.
DUST_INLINE inline float converterClip(float x)
{
    const float a = std::fabs(x);
    if (a <= 0.9f) return x;
    const float y = 1.0f - 0.01f / (0.1f + a - 0.9f);
    return x < 0.0f ? -y : y;
}

// mu-law, mu = 255. ln(1 + 255 a) / ln(256) = log2(1 + 255 a) / 8, so both directions are one
// log2 / exp2 and a multiply. Odd symmetric, exact at 0 (no DC offset at silence) and at +-1.
struct MuLaw
{
    static constexpr float kMu = 255.0f;
    static DUST_INLINE float compress(float x)
    {
        const float a = std::fabs(x);
        const float c = std::log2(1.0f + kMu * a) * (1.0f / 8.0f);
        return x < 0.0f ? -c : c;
    }
    static DUST_INLINE float expand(float y)
    {
        const float a = std::fabs(y);
        const float e = (std::exp2(8.0f * a) - 1.0f) * (1.0f / kMu);
        return y < 0.0f ? -e : e;
    }
};

// Mid-tread quantiser, step 2 / 2^Bits. Bits is a float: 12.5 bits is a real step between the
// 12- and 13-bit ones, so the knob never jumps. The output is clamped to full scale, because
// rounding the top code of a fractional-bit grid can land just outside it.
struct Quantiser
{
    float step = 1.0f, inv = 1.0f;
    bool mu = false;

    void setBits(float bits)
    {
        step = 2.0f * std::exp2(-bits);
        inv = 1.0f / step;
    }
    DUST_INLINE float process(float x) const
    {
        if (mu)
        {
            const float c = MuLaw::compress(x);
            return clamp(MuLaw::expand(clamp(std::round(c * inv) * step, -1.0f, 1.0f)), -1.0f, 1.0f);
        }
        return clamp(std::round(x * inv) * step, -1.0f, 1.0f);
    }
};

// Sample and hold at Rate. `inc` is the hold rate over the sample rate, so the hold period is
// fractional and Rate is continuous. Jitter gives every hold its own period, up to +-50 %;
// the period is never shorter than one sample, which is all the converter can do.
struct Sampler
{
    float phase = 0.0f, inc = 1.0f, held = 0.0f;
    mpc::dsp::Xorshift32 rng{0x5Eu};

    void reset(uint32_t seed) { phase = 0.0f; held = 0.0f; inc = 1.0f; rng.reseed(seed); }
    // incBase: Rate / sampleRate (<= 1). jitter: 0..1.
    DUST_INLINE bool step(float incBase, float jitter)
    {
        phase += inc;
        if (phase < 1.0f) return false;
        phase -= 1.0f;
        if (phase >= 1.0f) phase = 0.0f;          // only reachable if incBase was clamped up
        inc = jitter > 0.0f ? clamp(incBase / (1.0f + 0.5f * jitter * rng.nextBipolar()), incBase * 0.5f, 1.0f)
                            : incBase;
        return true;
    }
};

// ---------------------------------------------------------------------------
// Wobble: delay line and modulation sources
// ---------------------------------------------------------------------------

class HermiteDelay
{
public:
    void prepare(int maxDelaySamples)                       // allocates; prepare-time only
    {
        int size = 16;
        while (size < maxDelaySamples + 4) size <<= 1;
        buf_.assign((size_t)size, 0.0f);
        mask_ = size - 1;
        maxDelay_ = (float)maxDelaySamples;
        w_ = 0;
    }
    void reset()
    {
        if (!buf_.empty()) std::memset(buf_.data(), 0, sizeof(float) * buf_.size());
        w_ = 0;
    }
    DUST_INLINE void write(float x)
    {
        buf_[(size_t)w_] = x;
        w_ = (w_ + 1) & mask_;
    }
    // x[n - delay], where x[n] is the last written sample. delay >= 1: the 4-point read needs
    // one newer neighbour.
    DUST_INLINE float read(float delay) const
    {
        delay = clamp(delay, 1.0f, maxDelay_);
        const int d = (int)delay;
        const float t = delay - (float)d;
        const int i1 = (w_ - 1 - d) & mask_;
        const float y0 = buf_[(size_t)((i1 + 1) & mask_)];
        const float y1 = buf_[(size_t)i1];
        const float y2 = buf_[(size_t)((i1 - 1) & mask_)];
        const float y3 = buf_[(size_t)((i1 - 2) & mask_)];
        const float c0 = y1;                                 // Catmull-Rom, y1 at t = 0
        const float c1 = 0.5f * (y2 - y0);
        const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * t + c2) * t + c1) * t + c0;
    }

private:
    std::vector<float> buf_;
    int mask_ = 0, w_ = 0;
    float maxDelay_ = 0.0f;
};

// Sine and cosine by rotation: 4 multiplies per sample, no drift (renormalised per block).
struct QuadOsc
{
    float s = 0.0f, c = 1.0f, ds = 0.0f, dc = 1.0f;

    void setFrequency(float hz, double sr)                   // control rate (sin/cos)
    {
        const float w = 2.0f * kPi * hz / (float)sr;
        ds = std::sin(w);
        dc = std::cos(w);
    }
    void setPhase(float radians) { s = std::sin(radians); c = std::cos(radians); }
    DUST_INLINE void step()
    {
        const float ns = s * dc + c * ds;
        c = c * dc - s * ds;
        s = ns;
    }
    void renormalise()
    {
        const float g = 1.5f - 0.5f * (s * s + c * c);
        s *= g;
        c *= g;
    }
};

// Smooth random wander in -1..1: a new random target every `hold` control steps, followed
// through two one-pole stages, so the output has no corners.
struct SmoothRandom
{
    mpc::dsp::Xorshift32 rng{1u};
    float target = 0.0f, s1 = 0.0f, s2 = 0.0f, coeff = 0.01f;
    int holdSteps = 64, count = 0;

    void configure(uint32_t seed, float cutoffHz, float controlRateHz, int hold)
    {
        rng.reseed(seed);
        coeff = 1.0f - std::exp(-2.0f * kPi * cutoffHz / controlRateHz);
        holdSteps = hold;
        count = 0;
        target = s1 = s2 = 0.0f;
    }
    float step()                                             // once per control step
    {
        if (--count <= 0) { target = rng.nextBipolar(); count = holdSteps; }
        s1 += coeff * (target - s1);
        s2 += coeff * (s1 - s2);
        return s2;
    }
};

// ---------------------------------------------------------------------------
// Vinyl wear
// ---------------------------------------------------------------------------

// Clicks and pops: a Poisson stream of impulses through two resonators, a bright one for the
// ticks of surface dust and a low one for the pops of a scratch. One in twelve events is a pop.
// The event rate grows with Crackle^1.5, from silence to a steady roar.
struct Crackle
{
    mpc::dsp::Xorshift32 rng{7u};
    mpc::dsp::Biquad tick, pop;
    float tickHz = 3000.0f, popHz = 700.0f;

    void prepare(double sr, uint32_t seed, float tickCentre, float popCentre)
    {
        rng.reseed(seed);
        tickHz = tickCentre;
        popHz = popCentre;
        tick.setCoeffs(BiquadCoeffs::bandpass(sr, tickHz, 1.6f));
        pop.setCoeffs(BiquadCoeffs::bandpass(sr, popHz, 1.1f));
        reset();
    }
    void reset() { tick.reset(); pop.reset(); }
    // `prob` is the chance of an event in this sample (rate / sampleRate).
    DUST_INLINE float process(float prob)
    {
        float t = 0.0f, p = 0.0f;
        if (rng.nextFloat() < prob)
        {
            const float a = rng.nextBipolar();
            if ((rng.next() & 15u) < 2u) p = 2.6f * a;       // a pop: louder, lower, rarer
            else t = a;
        }
        return tick.process(t) + pop.process(p);
    }
};

// Surface noise: pink noise band limited to roughly 140 Hz .. 6 kHz, which is where a worn
// record hisses. Two one-poles, so the colour is gentle rather than a notch.
struct VinylNoise
{
    mpc::dsp::PinkNoise pink;
    float lo = 0.0f, hi = 0.0f, loCoeff = 0.02f, hiCoeff = 0.5f;

    void prepare(double sr, uint32_t seed, float lowCutHz, float highCutHz)
    {
        pink.reseed(seed);
        loCoeff = 1.0f - std::exp(-2.0f * kPi * lowCutHz / (float)sr);
        hiCoeff = 1.0f - std::exp(-2.0f * kPi * highCutHz / (float)sr);
        reset();
    }
    void reset() { pink.reset(); lo = hi = 0.0f; }
    DUST_INLINE float process()
    {
        const float n = pink.process();
        lo += loCoeff * (n - lo);                            // what to remove: below lowCut
        hi += hiCoeff * ((n - lo) - hi);                     // what to keep: below highCut
        return hi;
    }
};

} // namespace dust

#endif // DUST_DSP_H
