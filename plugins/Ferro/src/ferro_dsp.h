// ferro_dsp.h - the DSP building blocks of Ferro, the Peacock tape machine.
//
// SPDX-License-Identifier: MIT
//
// Data first. Everything that makes one machine sound different from another lives in
// one row of kMachines (MachineModel), indexed by the Machine choice. The DSP code reads
// the row and never branches on the machine. When the user switches machines, the plugin
// glides a working copy of the row toward the new one (glide()), so filters, emphasis and
// wow depths move smoothly instead of jumping.
//
// Blocks in this file, in signal order:
//   FirstOrder     first-order sections: record pre-emphasis shelf and its exact inverse
//                  (playback de-emphasis), the age HF-loss shelf, the tone split.
//   Halfband2x     2x polyphase IIR halfband (two allpass branches), for the oversampled
//                  saturation. 6 coefficients, designed by tests/halfband_design.py:
//                  flat to 21 kHz, images and aliases rejected by 74.5 dB from 23.8 kHz.
//   TapeCurve      the saturation curve: an odd 7th-order polynomial whose slope is
//                  (1 - (x/L)^2)^3, so it bends gently from the first dB and meets its
//                  ceiling of 1 at x = L with three zero derivatives (no corner). It runs
//                  with first-order antiderivative anti-aliasing (ADAA), computed in a
//                  closed form that never divides by a small difference.
//   HermiteDelay   the wow/flutter delay line, 4-point cubic Hermite read.
//   QuadOsc        a drift-free sine LFO by rotation (no sin() per sample).
//   SmoothRandom   slow random drift: random targets through two one-pole stages.
//
// The anti-aliasing choice (2x oversampling + ADAA on the polynomial, instead of 2x or 4x
// oversampling of a tanh) is measured by tests/sat_bench.cpp; the numbers are in README.md.

#ifndef FERRO_DSP_H
#define FERRO_DSP_H

#include "dsp/biquad.h"
#include "dsp/math.h"
#include "dsp/noise.h"

#include <cmath>
#include <cstring>
#include <vector>

// The per-sample stages must inline into the stereo loops. At -O2 the compiler declined for
// the templated record/playback stages, which cost 10 % CPU (render: 0.250 -> 0.225 %).
#if defined(__GNUC__) || defined(__clang__)
#define FERRO_INLINE __attribute__((always_inline))
#else
#define FERRO_INLINE
#endif

namespace ferro {

using mpc::dsp::kPi;

// ---------------------------------------------------------------------------
// Machines
// ---------------------------------------------------------------------------

enum Machine { k30Ips, k15Ips, k7Ips, kCassette, kVhs, kNumMachines };

// One row per machine. Depths are given at 100 % of their knob; Head Bump 50 % is the
// nominal bump below (0 % = none, 100 % = twice the nominal dB).
// The corner of a 2nd-order Butterworth-family low pass whose -3 dB point is f3dB at this Q:
// |H(w)|^2 = 1/2 at w^2 = ((2 - 1/Q^2) + sqrt((2 - 1/Q^2)^2 + 4)) / 2, in units of the corner.
inline float lowpassCornerFor(float f3dB, float q)
{
    const float k = 2.0f - 1.0f / (q * q);
    return f3dB / std::sqrt(0.5f * (k + std::sqrt(k * k + 4.0f)));
}

struct MachineModel
{
    float hfLossHz;      // playback HF loss: -3 dB point of a 2nd-order low pass
    float hfLossQ;       // its Q
    float emphHz;        // record pre-emphasis shelf: starts rising here ...
    float emphDb;        // ... by this much. Highs reach the curve this much hotter, so they
                         // saturate earlier; the matching de-emphasis restores the balance.
    float headroomDb;    // tape headroom vs 15 IPS: + is cleaner, - saturates earlier
    float bumpHz;        // head bump centre
    float bumpDb;        // head bump peak gain at Head Bump 50 % (the dip above takes ~0.35 dB off)
    float bumpQ;
    float dipDb;         // the dip one octave above the bump, at Head Bump 50 %
    float wowHz;         // wow LFO rate
    float wowCents;      // wow depth (peak) at Wow 100 %
    float flutterHz;     // flutter LFO rate
    float flutterCents;  // flutter depth (peak) at Flutter 100 %
    float driftCents;    // slow random speed drift (peak) at Wow 100 %
    float hissDb;        // hiss level vs the -48 dBFS reference at Hiss 100 %
    float hissTilt;      // hiss colour: -1 dark rumble .. 0 pink .. +1 bright, airy hiss
    float hissBuzz;      // 0..1 VHS head-switching buzz mixed into the hiss
};

constexpr MachineModel kMachines[kNumMachines] = {
    //  hfLoss   Q      emphHz emphDb headroom bumpHz bumpDb bumpQ dipDb  wowHz wowCt flutHz flutCt driftCt hissDb tilt   buzz
    { 20000.f, 0.71f, 9000.f, 4.f,  +3.f,  45.f, 1.95f, 1.0f, -0.8f, 0.45f,  6.f, 9.5f,  3.f,  2.f,  -6.f, +0.3f, 0.0f },  // 30 IPS
    { 16000.f, 0.71f, 4500.f, 6.f,   0.f,  65.f, 2.55f, 1.0f, -1.0f, 0.55f, 10.f, 8.0f,  5.f,  3.f,  -3.f, +0.2f, 0.0f },  // 15 IPS
    { 11000.f, 0.71f, 2300.f, 8.f,  -1.f,  90.f, 3.15f, 0.9f, -1.3f, 0.60f, 16.f, 7.0f,  8.f,  5.f,   0.f,  0.0f, 0.0f },  // 7.5 IPS
    {  8000.f, 0.75f, 1400.f, 10.f, -3.f, 110.f, 2.9f, 0.8f, -1.5f, 0.70f, 28.f, 6.5f, 12.f,  8.f,  +2.f, +0.6f, 0.0f },  // Cassette
    {  5500.f, 0.80f, 1800.f, 9.f,  -2.f, 140.f, 2.4f, 0.8f, -1.5f, 0.35f, 36.f, 5.0f, 10.f, 12.f,  +1.f, -0.3f, 0.6f },  // VHS
};

// Moves `cur` a fraction t of the way toward `to`, field by field.
inline void glide(MachineModel& cur, const MachineModel& to, float t)
{
    auto g = [t](float& a, float b) { a += t * (b - a); };
    g(cur.hfLossHz, to.hfLossHz);   g(cur.hfLossQ, to.hfLossQ);
    g(cur.emphHz, to.emphHz);       g(cur.emphDb, to.emphDb);
    g(cur.headroomDb, to.headroomDb);
    g(cur.bumpHz, to.bumpHz);       g(cur.bumpDb, to.bumpDb);   g(cur.bumpQ, to.bumpQ);   g(cur.dipDb, to.dipDb);
    g(cur.wowHz, to.wowHz);         g(cur.wowCents, to.wowCents);
    g(cur.flutterHz, to.flutterHz); g(cur.flutterCents, to.flutterCents);
    g(cur.driftCents, to.driftCents);
    g(cur.hissDb, to.hissDb);       g(cur.hissTilt, to.hissTilt);  g(cur.hissBuzz, to.hissBuzz);
}

inline float distance(const MachineModel& a, const MachineModel& b)
{
    // Relative distance on the fields that steer filters; enough to know when a glide is done.
    return std::fabs(a.hfLossHz - b.hfLossHz) / b.hfLossHz + std::fabs(a.emphHz - b.emphHz) / b.emphHz
         + std::fabs(a.bumpHz - b.bumpHz) / b.bumpHz + std::fabs(a.bumpDb - b.bumpDb) + std::fabs(a.emphDb - b.emphDb)
         + std::fabs(a.wowCents - b.wowCents) * 0.01f + std::fabs(a.hissDb - b.hissDb);
}

// ---------------------------------------------------------------------------
// First-order sections
// ---------------------------------------------------------------------------

struct FirstOrder
{
    float b0 = 1.0f, b1 = 0.0f, a1 = 0.0f;
    float z = 0.0f;   // transposed direct form II state

    float process(float x)
    {
        const float y = b0 * x + z;
        z = b1 * x - a1 * y;
        return y;
    }
    void reset() { z = 0.0f; }

    // Shelf from the analog prototype H(s) = (1 + s/wz) / (1 + s/wp): unity at DC, gain
    // wp/wz at high frequencies (a boost when poleHz > zeroHz, a cut when poleHz < zeroHz).
    // Bilinear transform with both corners prewarped. Uses tan(): call at control rate.
    void setShelf(double sr, float zeroHz, float poleHz)
    {
        const float nyq = 0.49f * (float)sr;
        const float wz = std::tan(kPi * mpc::dsp::clamp(zeroHz, 1.0f, nyq) / (float)sr);
        const float wp = std::tan(kPi * mpc::dsp::clamp(poleHz, 1.0f, nyq) / (float)sr);
        // H(z) = (wp/wz) * ((1 + wz) + (wz - 1) z^-1) / ((1 + wp) + (wp - 1) z^-1)
        const float g = wp / wz;
        const float inv = 1.0f / (1.0f + wp);
        b0 = g * (1.0f + wz) * inv;
        b1 = g * (wz - 1.0f) * inv;
        a1 = (wp - 1.0f) * inv;
    }
    // The exact inverse of `f` (numerator and denominator swapped). `f` must be minimum phase,
    // which every shelf from setShelf() is.
    void setInverseOf(const FirstOrder& f)
    {
        const float inv = 1.0f / f.b0;
        b0 = inv;
        b1 = f.a1 * inv;
        a1 = f.b1 * inv;
    }
};

// Filters whose coefficients ramp linearly, sample by sample, to a new set across one control
// sub-block. Stepping coefficients once per sub-block on a running signal leaves a small step
// in the output every sub-block, a faint zipper while a machine change glides (measured:
// -61 dBFS above 12 kHz under a -12 dBFS sine); a per-sample ramp removes the steps.
// Linear interpolation between two stable sets stays stable: the stability regions of first-
// and second-order sections are convex. process<false> skips the ramp in steady state.
struct RampedFirstOrder
{
    float b0 = 1.0f, b1 = 0.0f, a1 = 0.0f, z = 0.0f;
    float db0 = 0.0f, db1 = 0.0f, da1 = 0.0f;
    float t0 = 1.0f, t1 = 0.0f, ta1 = 0.0f;   // target

    void set(const FirstOrder& c) { b0 = t0 = c.b0; b1 = t1 = c.b1; a1 = ta1 = c.a1; db0 = db1 = da1 = 0.0f; }
    void land() { b0 = t0; b1 = t1; a1 = ta1; db0 = db1 = da1 = 0.0f; }
    void rampTo(const FirstOrder& c, int n)
    {
        land();
        const float inv = 1.0f / (float)n;
        t0 = c.b0; t1 = c.b1; ta1 = c.a1;
        db0 = (t0 - b0) * inv; db1 = (t1 - b1) * inv; da1 = (ta1 - a1) * inv;
    }
    FirstOrder target() const { FirstOrder f; f.b0 = t0; f.b1 = t1; f.a1 = ta1; return f; }
    template <bool kRamp> FERRO_INLINE float process(float x)
    {
        if (kRamp) { b0 += db0; b1 += db1; a1 += da1; }
        const float y = b0 * x + z;
        z = b1 * x - a1 * y;
        return y;
    }
    void reset() { z = 0.0f; }
};

struct RampedBiquad
{
    mpc::dsp::BiquadCoeffs c, d, t;   // current, per-sample delta, target
    float z1 = 0.0f, z2 = 0.0f;

    RampedBiquad() { d.b0 = 0.0f; }
    void set(const mpc::dsp::BiquadCoeffs& to) { c = t = to; d = zero(); }
    void land() { c = t; d = zero(); }
    void rampTo(const mpc::dsp::BiquadCoeffs& to, int n)
    {
        land();
        const float inv = 1.0f / (float)n;
        t = to;
        d.b0 = (t.b0 - c.b0) * inv; d.b1 = (t.b1 - c.b1) * inv; d.b2 = (t.b2 - c.b2) * inv;
        d.a1 = (t.a1 - c.a1) * inv; d.a2 = (t.a2 - c.a2) * inv;
    }
    template <bool kRamp> FERRO_INLINE float process(float x)
    {
        if (kRamp) { c.b0 += d.b0; c.b1 += d.b1; c.b2 += d.b2; c.a1 += d.a1; c.a2 += d.a2; }
        const float y = c.b0 * x + z1;
        z1 = c.b1 * x - c.a1 * y + z2;
        z2 = c.b2 * x - c.a2 * y;
        return y;
    }
    void reset() { z1 = z2 = 0.0f; }

private:
    static mpc::dsp::BiquadCoeffs zero() { mpc::dsp::BiquadCoeffs z; z.b0 = 0.0f; return z; }
};

// ---------------------------------------------------------------------------
// 2x polyphase IIR halfband
// ---------------------------------------------------------------------------
// Structure of Laurent de Soras' public-domain HIIR library: H(z) = (A0(z^2) + z^-1 A1(z^2)) / 2,
// even-index coefficients in branch A0, odd-index in A1, each a cascade of first-order
// allpasses (c + z^-1) / (1 + c z^-1) running at the low rate.

constexpr int kHalfbandCoefs = 6;
constexpr float kHalfband[kHalfbandCoefs] = {
    0.068204076045f, 0.240270357972f, 0.448676235926f, 0.641122367146f, 0.799997563690f, 0.934482235535f,
};

struct Halfband2x
{
    float x[kHalfbandCoefs] = {};
    float y[kHalfbandCoefs] = {};

    void reset() { std::memset(x, 0, sizeof(x)); std::memset(y, 0, sizeof(y)); }

    // One low-rate step of both branches: s0 through A0, s1 through A1.
    void step(float& s0, float& s1)
    {
        for (int i = 0; i < kHalfbandCoefs; i += 2)
        {
            const float t0 = x[i], t1 = x[i + 1];
            x[i] = s0;
            x[i + 1] = s1;
            s0 = (s0 - y[i]) * kHalfband[i] + t0;
            s1 = (s1 - y[i + 1]) * kHalfband[i + 1] + t1;
            y[i] = s0;
            y[i + 1] = s1;
        }
    }
    // Upsampler: one input sample -> two output samples (earlier first).
    void up(float in, float& out0, float& out1)
    {
        float a = in, b = in;
        step(a, b);
        out0 = a;
        out1 = b;
    }
    // Downsampler: two input samples (earlier first) -> one output sample.
    float down(float in0, float in1)
    {
        float a = in1, b = in0;
        step(a, b);
        return 0.5f * (a + b);
    }
};

// ---------------------------------------------------------------------------
// The saturation curve
// ---------------------------------------------------------------------------
// f(x) = L * (t - t^3 + 3/5 t^5 - 1/7 t^7), t = x / L, for |x| < L, and +-1 beyond.
// f'(x) = (1 - t^2)^3: slope 1 at 0, falling smoothly to 0 at the ceiling. L = 35/16 makes
// the ceiling exactly 1. Small-signal: f(x) ~ x - x^3 / L^2 (a third of tanh's cubic term,
// so quiet material stays clean while peaks bend).
// F(x) = c2 x^2 + c4 x^4 + c6 x^6 + c8 x^8 is its antiderivative inside the knee.

struct TapeCurve
{
    static constexpr float L = 35.0f / 16.0f;
    static constexpr float L2 = L * L;
    static constexpr float c2 = 0.5f;
    static constexpr float c4 = -1.0f / (4.0f * L2);
    static constexpr float c6 = 1.0f / (10.0f * L2 * L2);
    static constexpr float c8 = -1.0f / (56.0f * L2 * L2 * L2);

    static float f(float x)
    {
        if (x >= L) return 1.0f;
        if (x <= -L) return -1.0f;
        const float x2 = x * x;
        return x * (1.0f + x2 * (4.0f * c4 + x2 * (6.0f * c6 + x2 * (8.0f * c8))));
    }

    // (F(a) - F(b)) / (a - b) for |a|, |b| <= L, as a symmetric polynomial: exact at a == b
    // (where it equals f(a)), and no cancellation for close a, b.
    static float meanSlope(float a, float b)
    {
        const float a2 = a * a, b2 = b * b;
        const float s = a2 + b2, p = a2 * b2;
        return (a + b) * (c2 + c4 * s + c6 * (s * s - p) + c8 * s * (s * s - 2.0f * p));
    }

    // First-order ADAA: the average of f over [b, a] (b = previous input, a = current input).
    // The common case (both inside the knee) is one symmetric polynomial, kept inline.
    static float adaa(float a, float b)
    {
        if (std::fabs(a) <= L && std::fabs(b) <= L) return meanSlope(a, b);
        return adaaClamped(a, b);
    }

    // At least one end beyond the ceiling: split the interval at the clamp points so every
    // piece stays well conditioned.
    static float adaaClamped(float a, float b)
    {
        const float lo = a < b ? a : b;
        const float hi = a < b ? b : a;
        if (lo >= L) return 1.0f;
        if (hi <= -L) return -1.0f;
        if (lo >= -L && hi <= L) return meanSlope(a, b);
        const float pl = lo > -L ? lo : -L;
        const float ph = hi < L ? hi : L;
        float area = (ph - pl) * meanSlope(ph, pl);
        if (hi > L) area += hi - L;
        if (lo < -L) area -= -L - lo;
        return area / (hi - lo);
    }
};

// ---------------------------------------------------------------------------
// Delay line with cubic Hermite read (for the wow/flutter modulation)
// ---------------------------------------------------------------------------

class HermiteDelay
{
public:
    // Allocates. Prepare-time only.
    void prepare(int maxDelaySamples)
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
    void write(float x)
    {
        buf_[(size_t)w_] = x;
        w_ = (w_ + 1) & mask_;
    }
    // x[n - delay], where x[n] is the last written sample. delay >= 1 (the 4-point read needs
    // one newer neighbour).
    float read(float delay) const
    {
        delay = mpc::dsp::clamp(delay, 1.0f, maxDelay_);
        const int d = (int)delay;
        const float t = delay - (float)d;
        // y1 = x[n - d], y2 = x[n - d - 1]; y0 and y3 are the outer neighbours.
        const int i1 = (w_ - 1 - d) & mask_;
        const float y0 = buf_[(size_t)((i1 + 1) & mask_)];
        const float y1 = buf_[(size_t)i1];
        const float y2 = buf_[(size_t)((i1 - 1) & mask_)];
        const float y3 = buf_[(size_t)((i1 - 2) & mask_)];
        // Catmull-Rom between y1 (t = 0) and y2 (t = 1).
        const float c0 = y1;
        const float c1 = 0.5f * (y2 - y0);
        const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * t + c2) * t + c1) * t + c0;
    }
    float maxDelay() const { return maxDelay_; }

private:
    std::vector<float> buf_;
    int mask_ = 0, w_ = 0;
    float maxDelay_ = 0.0f;
};

// ---------------------------------------------------------------------------
// Modulation sources
// ---------------------------------------------------------------------------

// Sine and cosine by rotation: 4 multiplies per sample, no drift (renormalised per block).
struct QuadOsc
{
    float s = 0.0f, c = 1.0f, ds = 0.0f, dc = 1.0f;

    void setFrequency(float hz, double sr)   // control rate (sin/cos)
    {
        const float w = 2.0f * kPi * hz / (float)sr;
        ds = std::sin(w);
        dc = std::cos(w);
    }
    void setPhase(float radians) { s = std::sin(radians); c = std::cos(radians); }
    void step()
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

// Smooth random wander in -1..1: a new random target every `holdSteps` control steps,
// followed through two one-pole stages, so the output has no corners.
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
    float step()   // once per control step
    {
        if (--count <= 0) { target = rng.nextBipolar(); count = holdSteps; }
        s1 += coeff * (target - s1);
        s2 += coeff * (s1 - s2);
        return s2;
    }
};

} // namespace ferro

#endif // FERRO_DSP_H
