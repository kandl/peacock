// flare_dsp.h - the DSP building blocks of Flare, the Peacock distortion.
//
// SPDX-License-Identifier: MIT
//
// Data first. Everything that differs between circuits as numbers (how hard Drive 0 dB hits
// the curve, how far Bias moves it, the post voicing filter, the output level) is one row of
// kCircuits. What differs as physics is a shaper: a function of the oversampled input (and,
// for the stateful circuits, its own memory). Every circuit runs at 4x through the same pair
// of polyphase halfbands.
//
//   Tube     triode: soft polynomial knee on the grid-current side, a later, harder knee on
//            the cutoff side (even harmonics at Bias 0), power-supply sag (Character)
//   Fuzz     two-transistor fuzz: hard asymmetric clipping behind a dead zone that a starved
//            bias opens (Character: Gate), and a bias that the signal itself drags around,
//            so decaying notes sputter
//   Fold     wavefolder: round sine folds to sharp triangle folds (Character), Bias offsets it
//   Rectify  diode rectifier into a soft ceiling: half wave to full wave (Character), the
//            full wave an octave up
//   Shred    auto-ranging converter: its grid follows the signal's level, and it only writes a
//            new value when the input has moved a whole step (Character: how coarse)
//   Slew     overloaded op-amp: a saturating input stage with finite bandwidth (shrinks as Drive
//            rises) and a slew limit (Character), rails, silicon diodes to ground
//
// Anti-aliasing: 4x oversampling everywhere; the static curves (Tube, Fuzz, Fold, Rectify) also
// use first-order antiderivative anti-aliasing (ADAA). Each curve gives the exact mean of
// itself over an interval [b, a] without dividing by a small a - b: inside one segment by a
// closed form, across segments as a length-weighted average of segment means.

#ifndef FLARE_DSP_H
#define FLARE_DSP_H

#include "dsp/math.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#define FLARE_INLINE inline __attribute__((always_inline))
#else
#define FLARE_INLINE inline
#endif

namespace flare {

using mpc::dsp::kPi;

// ---------------------------------------------------------------------------
// Circuits
// ---------------------------------------------------------------------------

enum Circuit { kTube, kFuzz, kFold, kRectify, kShred, kSlew, kNumCircuits };

struct CircuitSpec
{
    float inCal;      // gain into the curve at Drive 0 dB: a 0 dBFS peak lands this far up
    float knee;       // where the curve starts to bend, curve units (Viz Heat measures from here)
    float biasScale;  // curve offset at Bias 100 %
    float voiceHz;    // post voicing low pass (one pole, base rate)
};

constexpr CircuitSpec kCircuits[kNumCircuits] = {
    //  inCal  knee   bias   voiceHz
    {  0.70f, 0.45f, 0.45f, 12000.f },   // Tube
    {  0.80f, 0.60f, 0.40f,  6500.f },   // Fuzz
    {  0.40f, 1.00f, 1.00f, 14000.f },   // Fold: Drive 40 dB folds a full-scale sine about ten times
    {  0.25f, 0.60f, 0.50f,  9000.f },   // Rectify: rectifies at any level; Drive only flattens it
    {  0.90f, 0.50f, 1.00f, 16000.f },   // Shred
    {  0.80f, 0.60f, 0.80f, 18000.f },   // Slew
};

// Low-frequency group delay of a one-pole low pass y += a (x - y), in samples.
inline float onePoleDelay(float a) { return (1.0f - a) / a; }

// ---------------------------------------------------------------------------
// Fast sine (range reduced, odd polynomial; error under 2e-6 for |x| < 400)
// ---------------------------------------------------------------------------

FLARE_INLINE float fastSin(float x)
{
    constexpr float kInvPi = 0.318309886f, kPiHi = 3.140625f, kPiLo = 9.67653590e-4f;
    const float k = std::nearbyint(x * kInvPi);
    float r = (x - k * kPiHi) - k * kPiLo;            // r in [-pi/2, pi/2]
    const float r2 = r * r;
    float s = r * (1.0f + r2 * (-1.6666667e-1f + r2 * (8.3333310e-3f + r2 * (-1.9840874e-4f + r2 * 2.7525562e-6f))));
    const int ki = (int)k;
    return (ki & 1) ? -s : s;
}

FLARE_INLINE float sinc(float x)   // sin(x) / x
{
    const float x2 = x * x;
    if (x2 < 0.01f) return 1.0f - x2 * (1.0f / 6.0f) * (1.0f - x2 * 0.05f);
    return fastSin(x) / x;
}

// ---------------------------------------------------------------------------
// Curve sides. A side is a function g(u) for u >= 0 with g(0) = 0 and slope 1 at 0; a curve is
// a positive side and a (mirrored) negative side. Each side integrates itself over [lo, hi]
// with 0 <= lo <= hi, as (hi - lo) times the mean, never as a difference of large values.
// ---------------------------------------------------------------------------

// A soft polynomial knee (Ferro's tape curve, scaled): g(u) = C * p(u / L), L = C * 35 / 16,
// p(t) = t - t^3 + 3/5 t^5 - 1/7 t^7, whose slope (1 - t^2)^3 reaches 0 at the ceiling C with
// three zero derivatives. Bends gently from the first dB.
struct PolySide
{
    float C = 1.0f, L = 35.0f / 16.0f, c4 = 0.0f, c6 = 0.0f, c8 = 0.0f;

    void set(float ceiling)
    {
        C = ceiling;
        L = ceiling * (35.0f / 16.0f);
        const float L2 = L * L;
        c4 = -1.0f / (4.0f * L2);
        c6 = 1.0f / (10.0f * L2 * L2);
        c8 = -1.0f / (56.0f * L2 * L2 * L2);
    }
    FLARE_INLINE float f(float u) const
    {
        if (u >= L) return C;
        const float u2 = u * u;
        return u * (1.0f + u2 * (4.0f * c4 + u2 * (6.0f * c6 + u2 * (8.0f * c8))));
    }
    // Mean of f over [b, a], both in [0, L]: (F(a) - F(b)) / (a - b) as a symmetric polynomial.
    FLARE_INLINE float meanIn(float a, float b) const
    {
        const float a2 = a * a, b2 = b * b, s = a2 + b2, p = a2 * b2;
        return (a + b) * (0.5f + c4 * s + c6 * (s * s - p) + c8 * s * (s * s - 2.0f * p));
    }
    // Integral over [lo, hi], 0 <= lo <= hi.
    FLARE_INLINE float integral(float lo, float hi) const
    {
        if (lo >= L) return (hi - lo) * C;
        if (hi <= L) return (hi - lo) * meanIn(hi, lo);
        return (L - lo) * meanIn(L, lo) + (hi - L) * C;
    }
    FLARE_INLINE float linearTo() const { return 0.0f; }   // bends from the start
    // Mean over [lo, hi], 0 <= lo < hi: no division unless the interval spans the ceiling.
    FLARE_INLINE float mean(float lo, float hi) const
    {
        if (hi <= L) return meanIn(hi, lo);
        if (lo >= L) return C;
        return integral(lo, hi) / (hi - lo);
    }
};

// A quadratic knee: g(u) = u up to L - w, a parabola across [L - w, L + w], then flat at L.
// C1 everywhere; w small is a hard clip, w = L a very soft one.
struct KneeSide
{
    float L = 1.0f, w = 0.2f, p = 0.8f, q = 1.2f, inv12w = 1.0f / 2.4f, inv4w = 1.0f / 0.8f;

    void set(float level, float width)
    {
        L = level;
        w = width;
        p = L - w;
        q = L + w;
        inv12w = 1.0f / (12.0f * w);
        inv4w = 1.0f / (4.0f * w);
    }
    FLARE_INLINE float f(float u) const
    {
        if (u <= p) return u;
        if (u >= q) return L;
        const float d = u - p;
        return u - d * d * inv4w;
    }
    // Mean over [b, a] inside the knee segment.
    FLARE_INLINE float meanKnee(float a, float b) const
    {
        const float A = a - p, B = b - p;
        return 0.5f * (a + b) - (A * A + A * B + B * B) * inv12w;
    }
    FLARE_INLINE float integral(float lo, float hi) const
    {
        float acc = 0.0f;
        if (lo < p)
        {
            const float e = hi < p ? hi : p;
            acc += (e - lo) * 0.5f * (lo + e);
            lo = e;
            if (lo >= hi) return acc;
        }
        if (lo < q)
        {
            const float e = hi < q ? hi : q;
            acc += (e - lo) * meanKnee(e, lo);
            lo = e;
            if (lo >= hi) return acc;
        }
        return acc + (hi - lo) * L;
    }
    FLARE_INLINE float linearTo() const { return p; }   // g(u) = u up to here
    FLARE_INLINE float mean(float lo, float hi) const   // 0 <= lo < hi
    {
        if (hi <= p) return 0.5f * (lo + hi);
        if (lo >= q) return L;
        if (lo >= p && hi <= q) return meanKnee(hi, lo);
        return integral(lo, hi) / (hi - lo);
    }
};

// A two-sided curve from a positive and a negative side: f(v) = pos(v) for v >= 0 and
// -neg(-v) below. adaa() is the mean over [prev, v].
template <class Pos, class Neg>
struct TwoSided
{
    Pos pos;
    Neg neg;

    FLARE_INLINE float f(float v) const { return v >= 0.0f ? pos.f(v) : -neg.f(-v); }
    FLARE_INLINE float integral(float lo, float hi) const   // lo <= hi
    {
        if (lo >= 0.0f) return pos.integral(lo, hi);
        if (hi <= 0.0f) return -neg.integral(-hi, -lo);
        return pos.integral(0.0f, hi) - neg.integral(0.0f, -lo);
    }
    FLARE_INLINE float adaa(float a, float b) const
    {
        if (a == b) return f(a);
        const float lo = a < b ? a : b, hi = a < b ? b : a;
        if (lo >= 0.0f) return pos.mean(lo, hi);
        if (hi <= 0.0f) return -neg.mean(-hi, -lo);
        if (hi <= pos.linearTo() && -lo <= neg.linearTo()) return 0.5f * (lo + hi);   // across 0, both sides straight
        return (pos.integral(0.0f, hi) - neg.integral(0.0f, -lo)) / (hi - lo);
    }
};

// ---------------------------------------------------------------------------
// The static curves
// ---------------------------------------------------------------------------

// Tube: the grid-current side (positive) bends early and softly, the cutoff side later and
// harder. The two sides differ from the cubic term on, so a plain sine gets H2 at Bias 0.
struct TubeCurve : TwoSided<PolySide, KneeSide>
{
    TubeCurve() { pos.set(0.82f); neg.set(1.25f, 0.42f); }
};

// Fuzz: a dead zone of half-width theta (the starved bias: Gate) in front of a hard knee on
// each side. The negative transistor clips lower and softer. Inside the dead zone the output
// is 0, so a decaying note falls through the gate in irregular bursts.
struct DeadKneeSide
{
    KneeSide k;
    float theta = 0.0f;
    FLARE_INLINE float f(float u) const { return u <= theta ? 0.0f : k.f(u - theta); }
    FLARE_INLINE float integral(float lo, float hi) const
    {
        if (hi <= theta) return 0.0f;
        if (lo < theta) lo = theta;
        return k.integral(lo - theta, hi - theta);
    }
    FLARE_INLINE float linearTo() const { return theta > 0.0f ? -1.0f : k.p; }   // none while the gate is open
    FLARE_INLINE float mean(float lo, float hi) const   // 0 <= lo < hi
    {
        if (hi <= theta) return 0.0f;
        if (lo >= theta) return k.mean(lo - theta, hi - theta);
        return k.integral(0.0f, hi - theta) / (hi - lo);
    }
};

struct FuzzCurve : TwoSided<DeadKneeSide, DeadKneeSide>
{
    FuzzCurve() { pos.k.set(1.0f, 0.10f); neg.k.set(0.78f, 0.24f); }
    void setGate(float theta)
    {
        pos.theta = theta;
        neg.theta = 1.35f * theta;   // the cutoff side opens later: the gate is lopsided
    }
};

// Fold: (1 - c) sin(v) + c T(v), T the unit-slope triangle of period 4 (peaks +-1 at v = +-1).
// The sine folds roundly from v = pi/2, the triangle sharply from v = 1.
struct FoldCurve
{
    static FLARE_INLINE float tri(float v)
    {
        float t = v + 1.0f;
        t -= 4.0f * std::floor(t * 0.25f);
        return t < 2.0f ? t - 1.0f : 3.0f - t;
    }
    // Antiderivative of tri, periodic and bounded in [-0.5, 0.5].
    static FLARE_INLINE float triInt(float v)
    {
        float t = v + 1.0f;
        t -= 4.0f * std::floor(t * 0.25f);
        if (t < 2.0f) { const float d = t - 1.0f; return 0.5f * d * d - 0.5f; }
        const float d = 3.0f - t;
        return 0.5f - 0.5f * d * d;
    }
    // Mean over [b, a]: sin exactly as sin(m) sinc(d / 2); the triangle by its bounded
    // antiderivative, or its midpoint value when a and b are too close to divide.
    static FLARE_INLINE float adaa(float a, float b, float c)
    {
        const float m = 0.5f * (a + b), d = a - b;
        const float s = fastSin(m) * sinc(0.5f * d);
        const float t = std::fabs(d) > 1.0e-3f ? (triInt(a) - triInt(b)) / d : tri(m);
        return s + c * (t - s);
    }
    static FLARE_INLINE float f(float v, float c) { const float s = fastSin(v); return s + c * (tri(v) - s); }
};

// Rectify: a soft-clipped signal whose negative half comes back flipped and scaled by c:
// f(v) = S(v) for v >= 0, c S(-v) below (c = 0 half wave, 1 full wave: the fundamental cancels
// and the octave is left). Scaling after the ceiling keeps Character's balance between the
// fundamental and the octave at any Drive.
struct RectifyCurve
{
    PolySide s;
    RectifyCurve() { s.set(1.0f); }
    FLARE_INLINE float f(float v, float c) const { return v >= 0.0f ? s.f(v) : c * s.f(-v); }
    FLARE_INLINE float meanS(float x, float y) const   // mean of S over [min, max] of x, y >= 0
    {
        if (x == y) return s.f(x);
        const float lo = x < y ? x : y, hi = x < y ? y : x;
        return s.mean(lo, hi);
    }
    FLARE_INLINE float adaa(float a, float b, float c) const
    {
        if (a >= 0.0f && b >= 0.0f) return meanS(a, b);
        if (a <= 0.0f && b <= 0.0f) return c * meanS(-a, -b);
        const float pos = a > b ? a : b, neg = a > b ? b : a;   // pos > 0 > neg
        const float area = pos * meanS(pos, 0.0f) + c * (-neg) * meanS(-neg, 0.0f);
        return area / (pos - neg);
    }
};

// ---------------------------------------------------------------------------
// The stateful circuits (one instance per channel)
// ---------------------------------------------------------------------------

// Shred: an auto-ranging converter. Its step is a fraction of the signal's own peak level
// (followed with an instant attack and a 25 ms release), so quiet tails are cut into as many
// steps as loud hits instead of vanishing. It writes a new value only when the input has moved
// more than the dead band from the held one; slow movements freeze and fast ones get through,
// so the hold time is set by the signal's slope, not by a clock. Bias slides the grid by up to
// half a step (mid-tread to mid-rise). A new value lands where the input crossed the dead band
// between two samples: the sample it lands in gets the step's mean over it (first-order
// antiderivative anti-aliasing of a step), so the steps do not jitter on the 4x grid.
struct ShredState
{
    float held = 0.0f, env = 0.0f;
    void reset() { held = env = 0.0f; }

    // v, pv: this and the previous oversampled input; frac: step as a fraction of the
    // envelope; hyst: extra dead band in steps; shift: grid offset in steps; rel: envelope
    // release coefficient per sample.
    FLARE_INLINE float process(float v, float pv, float frac, float hyst, float shift, float rel)
    {
        const float c = v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v);   // the converter clips
        const float a = std::fabs(c);
        env = a > env ? a : env + rel * (a - env);
        const float step = frac * (env + 0.02f);
        const float band = step * (0.5f + hyst);
        const float d = c - held;
        if (std::fabs(d) <= band) return held;
        const float cp = pv > 1.0f ? 1.0f : (pv < -1.0f ? -1.0f : pv);
        const float edge = d > 0.0f ? held + band : held - band;
        float t = c != cp ? (edge - cp) / (c - cp) : 0.0f;   // where in the interval it crossed
        t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
        const float old = held;
        held = step * (std::nearbyint(c / step - shift) + shift);
        return old * t + held * (1.0f - t);
    }
};

// Slew: an op-amp whose input stage saturates. dy = step * sat(e / S): small errors follow a
// one-pole low pass at the closed-loop bandwidth (step / S per sample), large ones are capped
// at step per sample, the slew limit; step differs up and down with Bias (the stage's two
// current sources). sat is the input pair's soft limit (a quadratic knee from 0.5 to 1.5),
// averaged over the sample's input movement with y held, so a reversal lands between samples.
// The output eases into rails at +-1.45, then a pair of silicon diodes to ground clips it
// softly.
struct SlewState
{
    float y = 0.0f;
    void reset() { y = 0.0f; }
    // v, pv: this and the previous oversampled input; inv: 1 / S.
    template <class Sat>
    FLARE_INLINE float process(float v, float pv, float inv, float stepUp, float stepDown, const Sat& sat, const KneeSide& diode)
    {
        constexpr float kRail = 1.45f, kInvRail2 = 1.0f / (1.45f * 1.45f);
        const float m = sat.adaa((v - y) * inv, (pv - y) * inv);
        float dy = (m >= 0.0f ? stepUp : stepDown) * m;
        if (dy * y > 0.0f)   // towards a rail: the swing left shrinks the step
        {
            const float room = 1.0f - y * y * kInvRail2;
            dy *= room > 0.0f ? room : 0.0f;
        }
        y += dy;
        y = y > kRail ? kRail : (y < -kRail ? -kRail : y);
        return y >= 0.0f ? diode.f(y) : -diode.f(-y);
    }
};

// The input pair's limit for Slew: unit slope, a quadratic knee from 0.5 to 1.5, flat at 1.
struct SlewSat : TwoSided<KneeSide, KneeSide>
{
    SlewSat() { pos.set(1.0f, 0.5f); neg.set(1.0f, 0.5f); }
};

// ---------------------------------------------------------------------------
// Oversampling: two cascaded 2x polyphase IIR halfbands (the structure of Laurent de Soras'
// public-domain HIIR). The outer stage (base <-> 2x) is Ferro's: 6 coefficients, flat to
// 21 kHz, 74.5 dB from 23.8 kHz. The inner stage (2x <-> 4x) only has to reject images from
// 66 kHz: 3 coefficients, -86.8 dB there (tests/halfband_design.py), below the ADAA's own floor.
// ---------------------------------------------------------------------------

template <int N> struct HalfbandCoefs;
template <> struct HalfbandCoefs<6>
{
    static constexpr float c[6] = {0.068204076045f, 0.240270357972f, 0.448676235926f,
                                   0.641122367146f, 0.799997563690f, 0.934482235535f};
};
template <> struct HalfbandCoefs<3>
{
    static constexpr float c[3] = {0.072113f, 0.29035f, 0.689012f};
};

template <int N>
struct Halfband
{
    float x[N] = {}, y[N] = {};
    void reset() { std::memset(x, 0, sizeof(x)); std::memset(y, 0, sizeof(y)); }
    // Even coefficients are the first branch's, odd ones the second's (HIIR's order).
    FLARE_INLINE void step(float& s0, float& s1)
    {
        const float* k = HalfbandCoefs<N>::c;
        for (int i = 0; i + 1 < N; i += 2)
        {
            const float t0 = x[i], t1 = x[i + 1];
            x[i] = s0;
            x[i + 1] = s1;
            s0 = (s0 - y[i]) * k[i] + t0;
            s1 = (s1 - y[i + 1]) * k[i + 1] + t1;
            y[i] = s0;
            y[i + 1] = s1;
        }
        if (N & 1)
        {
            const float t0 = x[N - 1];
            x[N - 1] = s0;
            s0 = (s0 - y[N - 1]) * k[N - 1] + t0;
            y[N - 1] = s0;
        }
    }
    FLARE_INLINE void up(float in, float& o0, float& o1) { float a = in, b = in; step(a, b); o0 = a; o1 = b; }
    FLARE_INLINE float down(float i0, float i1) { float a = i1, b = i0; step(a, b); return 0.5f * (a + b); }
};

// One channel's 4x round trip.
struct Oversampler
{
    Halfband<6> outerUp, outerDown;
    Halfband<3> innerUp, innerDown;
    void reset() { outerUp.reset(); outerDown.reset(); innerUp.reset(); innerDown.reset(); }
    FLARE_INLINE void up(float x, float (&o)[4])
    {
        float a0, a1;
        outerUp.up(x, a0, a1);
        innerUp.up(a0, o[0], o[1]);
        innerUp.up(a1, o[2], o[3]);
    }
    FLARE_INLINE float down(const float (&s)[4])
    {
        const float d0 = innerDown.down(s[0], s[1]);
        const float d1 = innerDown.down(s[2], s[3]);
        return outerDown.down(d0, d1);
    }
};

// Low-frequency group delay of the inner stage plus ADAA's half sample at 4x, in base samples.
// Measured at Drive 0 on a quiet signal; the feedback loop counts it in its length.
constexpr float kInnerDelay = 0.97f;
// Group delay of the outer allpass pair at low frequencies, base samples (sum of (1-c)/(1+c)).
constexpr float kOuterDelay = 2.230f;

// The wet lined up with a dry that is only delayed, by whole samples. At small signal the 4x
// round trip is an allpass whose group delay rises from 3.2 samples at DC to 6.5 at 16 kHz
// (44.1 kHz). This base-rate allpass after it (one first-order and two second-order sections,
// tests/align_design.py) straightens that into kAlignDelay samples, within 3.5 degrees from
// 20 Hz to 18 kHz, at any sample rate (the design is in normalised frequency). The circuit's
// voicing low pass delays by a fraction of a sample more, which a first-order (Thiran) allpass
// with a ramped coefficient makes up to a whole sample or two; the plugin sets it per circuit.
constexpr int kAlignDelay = 10;
constexpr float kAlignCoefs[5] = {-0.5021285f, -0.8239342f, 0.3161831f, 0.1111415f, 0.3307537f};

// The first-order allpass whose low-frequency delay is d samples (d > 0).
inline float thiranCoef(float d) { return (1.0f - d) / (1.0f + d); }

struct WetAlign
{
    float v1x = 0.0f, v1y = 0.0f;              // the voicing's Thiran section
    float f1x = 0.0f, f1y = 0.0f;              // the round trip's first-order section
    float x1[2] = {}, x2[2] = {}, y1[2] = {}, y2[2] = {};   // its two second-order sections
    void reset() { *this = WetAlign(); }
    // v: the Thiran coefficient for this sample. Each section's last output comes in last, in
    // one multiply-add: the recursions, not the arithmetic, set the cost.
    FLARE_INLINE float process(float s, float v)
    {
        float out = (v * s + v1x) - v * v1y;
        v1x = s; v1y = out; s = out;
        out = (kAlignCoefs[0] * s + f1x) - kAlignCoefs[0] * f1y;
        f1x = s; f1y = out; s = out;
        for (int i = 0; i < 2; ++i)
        {
            const float a1 = kAlignCoefs[1 + 2 * i], a2 = kAlignCoefs[2 + 2 * i];
            out = (a2 * s + a1 * x1[i] + x2[i] - a2 * y2[i]) - a1 * y1[i];
            x2[i] = x1[i]; x1[i] = s;
            y2[i] = y1[i]; y1[i] = out;
            s = out;
        }
        return s;
    }
};

// ---------------------------------------------------------------------------
// Filters
// ---------------------------------------------------------------------------

// First-order shelf from H(s) = (1 + s/wz) / (1 + s/wp), and its exact inverse (Ferro).
struct FirstOrder
{
    float b0 = 1.0f, b1 = 0.0f, a1 = 0.0f;
    void setShelf(double sr, float zeroHz, float poleHz, float gain = 1.0f)
    {
        const float nyq = 0.49f * (float)sr;
        const float wz = std::tan(kPi * mpc::dsp::clamp(zeroHz, 1.0f, nyq) / (float)sr);
        const float wp = std::tan(kPi * mpc::dsp::clamp(poleHz, 1.0f, nyq) / (float)sr);
        const float g = gain * wp / wz;
        const float inv = 1.0f / (1.0f + wp);
        b0 = g * (1.0f + wz) * inv;
        b1 = g * (wz - 1.0f) * inv;
        a1 = (wp - 1.0f) * inv;
    }
    void setInverseOf(const FirstOrder& f)
    {
        const float inv = 1.0f / f.b0;
        b0 = inv;
        b1 = f.a1 * inv;
        a1 = f.b1 * inv;
    }
};

// A first-order section whose coefficients ramp linearly to a new set across one sub-block.
struct RampedFirstOrder
{
    float b0 = 1.0f, b1 = 0.0f, a1 = 0.0f, z = 0.0f;
    float db0 = 0.0f, db1 = 0.0f, da1 = 0.0f;
    float t0 = 1.0f, t1 = 0.0f, ta1 = 0.0f;

    void set(const FirstOrder& c) { b0 = t0 = c.b0; b1 = t1 = c.b1; a1 = ta1 = c.a1; db0 = db1 = da1 = 0.0f; }
    void land() { b0 = t0; b1 = t1; a1 = ta1; db0 = db1 = da1 = 0.0f; }
    void rampTo(const FirstOrder& c, int n)
    {
        land();
        const float inv = 1.0f / (float)n;
        t0 = c.b0; t1 = c.b1; ta1 = c.a1;
        db0 = (t0 - b0) * inv; db1 = (t1 - b1) * inv; da1 = (ta1 - a1) * inv;
    }
    template <bool kRamp> FLARE_INLINE float process(float x)
    {
        if (kRamp) { b0 += db0; b1 += db1; a1 += da1; }
        const float y = b0 * x + z;
        z = b1 * x - a1 * y;
        return y;
    }
    void reset() { z = 0.0f; }
};

// Topology-preserving state variable filter (Zavalishin / Cytomic), 2nd order. Its
// coefficients can move every control step without zipper: the state is the integrators'.
struct Svf
{
    float ic1 = 0.0f, ic2 = 0.0f;
    void reset() { ic1 = ic2 = 0.0f; }
    struct Coefs { float a1 = 1.0f, a2 = 0.0f, a3 = 0.0f, k = 1.414f; };
    static Coefs coefs(float hz, float q, float sr)
    {
        Coefs c;
        const float g = std::tan(kPi * mpc::dsp::clamp(hz, 5.0f, 0.45f * sr) / sr);
        c.k = 1.0f / q;
        c.a1 = 1.0f / (1.0f + g * (g + c.k));
        c.a2 = g * c.a1;
        c.a3 = g * c.a2;
        return c;
    }
    // Returns the low pass; band and high pass by reference.
    FLARE_INLINE float process(float v0, const Coefs& c, float& bp, float& hp)
    {
        const float v3 = v0 - ic2;
        const float v1 = c.a1 * ic1 + c.a2 * v3;
        const float v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        bp = v1;
        hp = v0 - c.k * v1 - v2;
        return v2;
    }
    FLARE_INLINE float lowpass(float v0, const Coefs& c) { float b, h; return process(v0, c, b, h); }
    FLARE_INLINE float highpass(float v0, const Coefs& c) { float b, h; process(v0, c, b, h); return h; }
};

// ---------------------------------------------------------------------------
// Delay lines: the feedback loop's (cubic Hermite read) and the dry path's (whole samples)
// ---------------------------------------------------------------------------

class HermiteDelay
{
public:
    void prepare(int maxDelaySamples)   // allocates: prepare-time only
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
    FLARE_INLINE void write(float x)
    {
        buf_[(size_t)w_] = x;
        w_ = (w_ + 1) & mask_;
    }
    // x[n - delay], x[n] the last sample written; delay >= 1.
    FLARE_INLINE float read(float delay) const
    {
        delay = mpc::dsp::clamp(delay, 1.0f, maxDelay_);
        const int d = (int)delay;
        const float t = delay - (float)d;
        const int i1 = (w_ - 1 - d) & mask_;
        const float y0 = buf_[(size_t)((i1 + 1) & mask_)];
        const float y1 = buf_[(size_t)i1];
        const float y2 = buf_[(size_t)((i1 - 1) & mask_)];
        const float y3 = buf_[(size_t)((i1 - 2) & mask_)];
        const float c1 = 0.5f * (y2 - y0);
        const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * t + c2) * t + c1) * t + y1;
    }
    // x[n - delay] exactly, for a whole number of samples (delay >= 0, within the line).
    FLARE_INLINE float tap(int delay) const { return buf_[(size_t)((w_ - 1 - delay) & mask_)]; }

private:
    std::vector<float> buf_;
    int mask_ = 0, w_ = 0;
    float maxDelay_ = 0.0f;
};

// ---------------------------------------------------------------------------
// The Motion LFO
// ---------------------------------------------------------------------------

enum LfoShape { kSine, kTriangle, kSawUp, kSawDown, kSquare, kSampleHold, kDrift, kNumShapes };

// Value of a shape at phase p in [0, 1), -1..1. S&H and Drift use the random values `from`
// (the previous cycle's) and `to` (this cycle's): S&H holds `to`; Drift glides from one to the
// other along a smoothstep, so it wanders without corners.
inline float lfoShape(int shape, float p, float from, float to)
{
    switch (shape)
    {
        case kSine:       return std::sin(2.0f * kPi * p);
        case kTriangle:   return p < 0.25f ? 4.0f * p : (p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f);
        case kSawUp:      return 2.0f * p - 1.0f;
        case kSawDown:    return 1.0f - 2.0f * p;
        case kSquare:     return p < 0.5f ? 1.0f : -1.0f;
        case kSampleHold: return to;
        default:          { const float s = p * p * (3.0f - 2.0f * p); return from + s * (to - from); }
    }
}

} // namespace flare

#endif // FLARE_DSP_H
