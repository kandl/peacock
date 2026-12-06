// peacock/analog.h - the shared analog core of the Peacock synths: band-limited oscillators
// with hard sync, three resonant filter models and a high-pass, a 2x oversampler, drift and an
// RC envelope. Mirage, Ember and Tide build on it, so a Ladder sounds the same in all three.
//
// SPDX-License-Identifier: MIT
//
// Every piece is a template on its lane type T: `float` (one voice), `f4` or `f8` (Clang
// vectors of 4 or 8 floats, one voice per lane, as Orbit runs its eight voices). The same code
// runs on all three and gives the same samples. Per-sample maths is polynomial or rational
// (no std:: maths per lane per sample); vector code uses only the compiler's generic vector
// extension, so it builds for arm32 NEON, arm64, x86 and clang-cl alike.
//
// Osc<T>   one oscillator: Saw, Pulse (PWM), Tri, Sine and a Sub square an octave down, all
//          from one phase and mixed in one call. Steps are corrected with a
//          4-point polyBLEP (cubic B-spline), the triangle's corners with the matching
//          polyBLAMP. Output is 2 samples late (kLatency), so steps that cannot be predicted
//          (hard sync, FM) get both halves of the kernel. Hard sync resets to the master's
//          wrap at its fractional position, BLEP and BLAMP corrected. Linear FM: pass a
//          per-sample increment (inc * (1 + index * mod)); not through-zero (inc >= 0).
//            Mix<T> m; m.saw = 1; m.pulse = 0.5;            // levels per wave, any value
//            y = osc.next(hz / sr, pw, m);                   // pw 0.5 square, 0.02..0.98
//            y2 = slave.next(hz2 / sr, pw, m2, osc);         // hard sync to osc (run it first)
//            osc.setPhase(lane, 0.0f);                       // optional reset on note on
//          inc is clamped to 0..0.45; alias under -52 dB up to 4.5 kHz at 44.1 kHz. The
//          kernel softens steps by -3 dB at 10 kHz, -7.9 dB at 16 kHz (at 44.1 kHz).
// Ladder<T> the four-pole transistor ladder. One tanh at the ladder's input, which
//          carries input plus feedback (the differential pair at its bottom), not one per
//          stage: the stages stay linear. The zero-delay loop is solved exactly by Mystran's
//          linearisation (the tanh's gain taken at an extrapolated guess of its input), so no
//          tanh or divide sits on the sample-to-sample path. Outputs lp24, lp12, bp (12 dB a
//          side), hp (24 dB). Self-oscillates from res 0.87; at res 1 a sine at the cutoff,
//          within 2 cents from C1 to C6 (+8 at C7), THD -55 dB, -12 dBFS. From silence it
//          builds up over about 60 cycles (0.5 s at C3); any input starts it at once.
//          setCompensation(0..1) restores the bass resonance takes away (-15 dB at res 1).
// Svf<T>   the two-pole state-variable filter, TPT. The input and the band
//          state saturate softly: rich near res 1 (Q 50), never self-oscillating. lp, bp
//          (unity peak), hp, and out.morph(m): 0 LP, 0.5 notch, 1 HP, continuous.
// Scream<T> the diode-clipped feedback low-pass: two one-poles, the output fed back through a
//          high-pass, the feedback node clipped by a mismatched diode pair (cubic knee, a bias
//          for even harmonics). Self-oscillates past res 0.9 and howls, growls with drive,
//          bounded by the diodes. Chosen over a diode ladder: cheaper, and the more vocal.
//            Every resonant filter:  f.prepare(sr); f.reset();
//              out = f.process(x, cutoffHz, res, drive);   // all T, per sample
//            cutoffHz: clamped to 5 Hz .. 0.45 x sr, prewarped, within 0.1 % from 50 Hz to
//            12 kHz; per sample, so audio-rate FM works. res 0..1. drive 0..1: input gain
//            x1..x16 into the nonlinearity with a makeup of x1..x0.25, so a driven signal keeps
//            its level (and a self-oscillation falls 12 dB at full drive). Same call for all
//            three: a synth switches models by running both for a few ms and crossfading.
// HighPass<T> non-resonant one-pole (a pre-filter HPF): setCutoff(hz) per block, process(x).
// Oversampler2x<T> half-band FIR (55 taps, 14 multiplies): down(a, b) two samples at 2x to one,
//          up(x, a, b) one to two. Flat to 18.9 kHz, -86 dB from 26.1 kHz. 13.5 samples late.
// Drift<T> slow, aperiodic wander per lane: two-pole filtered noise at `rate` plus a faster,
//          smaller one at 7 x rate. seed(lane, s) per voice (unseeded lanes wander alike),
//          setRate(hz, updateHz), next() once per update (control rate is fine): -1..1,
//          RMS 0.4. Scale to cents for pitch (a few), to octaves for cutoff (a little).
// Env<T>   ADSR with RC curves: attack charges toward 1.3 and stops at 1, decay and release
//          fall toward a target past their end, so each arrives in its stated time. gate()
//          retriggers from the current level; the sustain level glides at the decay speed.
//          Call next() every sample, or every k samples after set(..., sr / k). (The SDK's
//          ADSR is scalar and its sustain steps.)
// fastTanh, fastExp2 (pitch), rcp, sinTurns, knee, onePoleG: the approximations, on their own.
//
// Cost on an M1 Max at -O2, ns per output sample (shared/tests/analog/run.py measures it all):
//   8 voices on f8, 2 Osc (saw + pulse) + Ladder ...... 36 ns (0.16 % of real time)
//     the same with Svf 38, Scream 39, osc 2 hard-synced 41
//   Ember: 3 scalar Osc + Ladder at 88.2 kHz + down ... 36 ns
//   Alone, 8 lanes: Osc saw + pulse 5.5, a synced pair on all waves 16, Ladder 12, Svf 14,
//   Scream 16. Any lane's step (wrap, edge, sync) runs the correction for all eight.
// Run envelopes and drift at control rate where you can: per sample an 8-lane Env is 12 ns.

#ifndef PEACOCK_ANALOG_H
#define PEACOCK_ANALOG_H

#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace peacock {
namespace analog {

// ---------------------------------------------------------------------------------- lanes

typedef float f4 __attribute__((vector_size(16)));
typedef float f8 __attribute__((vector_size(32)));
typedef int32_t i4 __attribute__((vector_size(16)));
typedef int32_t i8 __attribute__((vector_size(32)));
typedef uint32_t u4 __attribute__((vector_size(16)));
typedef uint32_t u8 __attribute__((vector_size(32)));

template <class T> struct Lanes;
template <> struct Lanes<float> { typedef int32_t I; typedef uint32_t U; static constexpr int N = 1; };
template <> struct Lanes<f4> { typedef i4 I; typedef u4 U; static constexpr int N = 4; };
template <> struct Lanes<f8> { typedef i8 I; typedef u8 U; static constexpr int N = 8; };

template <class T> using IntOf = typename Lanes<T>::I;
template <class T> using UintOf = typename Lanes<T>::U;
template <class T> using MaskOf = decltype(T{} < T{});      // bool, or an int vector of -1 / 0

// Per-sample code is forced inline: a call per sample would pass every vector through memory.
#define PEACOCK_ANALOG_INLINE inline __attribute__((always_inline))

#if defined(__has_builtin)
#if __has_builtin(__builtin_elementwise_min) && __has_builtin(__builtin_elementwise_max) && __has_builtin(__builtin_elementwise_abs)
#define PEACOCK_ANALOG_ELEMENTWISE 1
#endif
#endif

template <class T> inline T splat(float x) { return T{} + x; }
#ifdef PEACOCK_ANALOG_ELEMENTWISE      // one instruction each instead of a compare and a select
template <class T> inline T vmin(T a, T b) { return __builtin_elementwise_min(a, b); }
template <class T> inline T vmax(T a, T b) { return __builtin_elementwise_max(a, b); }
template <class T> inline T vabs(T x) { return __builtin_elementwise_abs(x); }
#else
template <class T> inline T vmin(T a, T b) { return a < b ? a : b; }
template <class T> inline T vmax(T a, T b) { return a > b ? a : b; }
template <class T> inline T vabs(T x) { return x < 0.0f ? -x : x; }
#endif
template <class T> inline T clampv(T x, float lo, float hi) { return vmin(vmax(x, splat<T>(lo)), splat<T>(hi)); }

// True if any lane of a mask is set (a scalar mask is a bool or the int of bool & bool).
template <class V> inline bool any(V m)
{
    if constexpr (std::is_scalar<V>::value) return m != 0;
    else
    {
        uint64_t w[sizeof(V) / 8];
        std::memcpy(w, &m, sizeof m);
        uint64_t o = 0;
        for (uint64_t x : w) o |= x;
        return o != 0;
    }
}

template <class T> inline IntOf<T> bitsOf(T x) { IntOf<T> i; std::memcpy(&i, &x, sizeof x); return i; }
template <class T> inline T fromBits(IntOf<T> i) { T x; std::memcpy(&x, &i, sizeof x); return x; }
template <class T> inline IntOf<T> toInt(T x)
{
    if constexpr (Lanes<T>::N == 1) return (int32_t)x;
    else return __builtin_convertvector(x, IntOf<T>);
}
template <class T> inline T toFloat(IntOf<T> i)
{
    if constexpr (Lanes<T>::N == 1) return (float)i;
    else return __builtin_convertvector(i, T);
}
// One lane of a float, int or vector value (a scalar is its own lane 0).
template <class V> inline auto getLane(const V& v, int i)
{
    if constexpr (std::is_scalar<V>::value) { (void)i; return v; }
    else return v[i];
}
template <class V, class E> inline void setLane(V& v, int i, E x)
{
    if constexpr (std::is_scalar<V>::value) { (void)i; v = (V)x; }
    else v[i] = x;
}

// ---------------------------------------------------------------------------------- maths

// 1 / a for a > 0: a bit-level guess and three Newton steps (4e-8 relative). NEON on the
// Cortex-A17 has no vector divide; the scalar path uses the same steps so lanes match.
template <class T> inline T rcp(T a)
{
    T x = fromBits<T>(0x7EF311C3 - bitsOf(a));
    x = x * (2.0f - a * x);
    x = x * (2.0f - a * x);
    x = x * (2.0f - a * x);
    return x;
}

// The same with two steps: 2.4e-4 relative, for gains that need no more.
template <class T> inline T rcpFast(T a)
{
    T x = fromBits<T>(0x7EF311C3 - bitsOf(a));
    x = x * (2.0f - a * x);
    x = x * (2.0f - a * x);
    return x;
}

// tanh by its [7/6] continued fraction, clamped where that reaches 1 (|x| = 4.97): 1e-8 below
// |x| = 2, 1e-4 at worst, odd, monotonic and never above 1.
template <class T> inline T fastTanh(T x)
{
    x = clampv(x, -4.97179f, 4.97179f);
    const T x2 = x * x;
    const T num = x * (135135.0f + x2 * (17325.0f + x2 * (378.0f + x2)));
    const T den = 135135.0f + x2 * (62370.0f + x2 * (3150.0f + x2 * 28.0f));
    return num * rcp(den);
}

// 2^x, 2.7e-6 relative (0.005 cent), for |x| < 60.
template <class T> inline T fastExp2(T x)
{
    x = clampv(x, -60.0f, 60.0f);
    const IntOf<T> xi = toInt(x + 64.0f) - 64;
    const T f = x - toFloat<T>(xi);
    const T p = 1.0000026226043701f + f * (0.6930038332939148f + f * (0.2414427548646927f
              + f * (0.052011456340551376f + f * 0.013534171506762505f)));
    return fromBits<T>(bitsOf(p) + xi * (1 << 23));
}

// sin(pi / 2 * y) for y in [-1, 1]: 7th-order minimax, 7.4e-7 peak error.
template <class T> inline T sinHalfPi(T y)
{
    const T y2 = y * y;
    return y * (1.5707910060882568f + y2 * (-0.645892858505249f + y2 * (0.0794343426823616f + y2 * -0.004333094693720341f)));
}

// sin(2 pi p) for a phase p in [0, 1).
template <class T> inline T sinTurns(T p)
{
    T q = p + 0.25f;
    q = q >= 1.0f ? q - 1.0f : q;
    return sinHalfPi(1.0f - 4.0f * vabs(q - 0.5f));
}

// Cubic soft clip to +-limit: transparent (under 0.1 %) below limit / 4, flat beyond 1.5 limit.
template <class T> inline T knee(T x, float limit)
{
    const T v = clampv(x, -1.5f * limit, 1.5f * limit);
    return v * (1.0f - (4.0f / (27.0f * limit * limit)) * (v * v));
}

// The TPT one-pole gain G = g / (1 + g), g = tan(pi x), for x = cutoff / sample rate in
// [0, 0.45]: a degree-6 polynomial, 4.3e-4 relative (0.74 cent at worst). No tan, no divide.
template <class T> inline T onePoleG(T x)
{
    return x * (3.140254982735761f + x * (-9.653444796778823f + x * (34.979570985726774f + x * (-84.85710239027877f
           + x * (123.12634943115812f + x * -69.27586466600644f)))));
}

template <class T> inline T bipolarNoise(UintOf<T>& s)
{
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return toFloat<T>((IntOf<T>)s) * (1.0f / 2147483648.0f);
}

inline uint32_t hashSeed(uint32_t s)
{
    s ^= s >> 16; s *= 0x7FEB352Du; s ^= s >> 15; s *= 0x846CA68Bu; s ^= s >> 16;
    return s ? s : 0x9E3779B9u;
}

// ---------------------------------------------------------------------------------- Osc

template <class T>
struct Mix
{
    T saw{}, pulse{}, tri{}, sine{}, sub{};
};

template <class T>
class Osc
{
public:
    typedef MaskOf<T> M;
    static constexpr int kLatency = 2;
    static constexpr float kMaxInc = 0.45f;

    void reset()
    {
        p_ = z1_ = z2_ = f1_ = ago_ = T{};
        sub_ = splat<T>(1.0f);
        wrapped_ = M{};
    }

    // Phase in turns (0..1). Resetting a sounding oscillator steps it: do it while silent.
    void setPhase(int lane, float turns)
    {
        setLane(p_, lane, turns - std::floor(turns));
        setLane(sub_, lane, 1.0f);
    }
    float phase(int lane) const { return getLane(p_, lane); }

    // inc = frequency / sample rate per lane, per sample; pw = duty cycle (0.5 = square).
    PEACOCK_ANALOG_INLINE T next(T inc, T pw, const Mix<T>& m) { return run<false>(inc, pw, m, nullptr); }
    PEACOCK_ANALOG_INLINE T next(T inc, T pw, const Mix<T>& m, const Osc& master) { return run<true>(inc, pw, m, &master); }

private:
    template <bool kSync>
    PEACOCK_ANALOG_INLINE T run(T inc, T pw, const Mix<T>& m, const Osc* master)
    {
        inc = clampv(inc, 0.0f, kMaxInc);
        pw = clampv(pw, 0.02f, 0.98f);
        const T p0 = p_;
        const T pu = p0 + inc;                          // unwrapped
        M wrap = pu >= 1.0f;
        T p = wrap ? pu - 1.0f : pu;
        M half = (p0 < 0.5f) & (pu >= 0.5f);            // the triangle's peak
        T xf = pu - pw;
        xf = xf >= 1.0f ? xf - 1.0f : xf;
        M fall = (xf >= 0.0f) & (xf < inc);             // the pulse's falling edge
        M reset{};
        T ds{};
        if constexpr (kSync)
        {
            reset = master->wrapped_;
            ds = master->ago_;
        }

        T cur = f1_;                                    // sample n, with what earlier steps left
        f1_ = T{};
        wrapped_ = M{};
        if (any(wrap | half | fall | reset))
        {
            const T rinc = rcpFast(vmax(inc, splat<T>(1e-6f)));
            const T dw = (pu - 1.0f) * rinc, dh = (pu - 0.5f) * rinc, df = xf * rinc;
            T pPre{};
            if constexpr (kSync)
            {
                if (any(reset))
                {
                    // A reset ds samples ago cancels every natural event that would come later.
                    const M before = reset == 0;
                    wrap = wrap & (before | (dw > ds));
                    half = half & (before | (dh > ds));
                    fall = fall & (before | (df > ds));
                    // Where the wave was at the reset, consistent with the wrap decided above.
                    pPre = p0 + (1.0f - ds) * inc;
                    pPre = wrap ? vmax(pPre - 1.0f, T{}) : vmin(pPre, splat<T>(1.0f));
                }
            }
            if (any(wrap))
            {
                addStep(cur, wrap, dw, -2.0f * m.saw + 2.0f * m.pulse - 2.0f * sub_ * m.sub);
                if (any(m.tri != 0.0f)) addRamp(cur, wrap, dw, 8.0f * inc * m.tri);
                sub_ = wrap ? -sub_ : sub_;
                wrapped_ = wrap;
                ago_ = dw;
            }
            if (any(half & (m.tri != 0.0f))) addRamp(cur, half, dh, -8.0f * inc * m.tri);
            if (any(fall & (m.pulse != 0.0f))) addStep(cur, fall, df, -2.0f * m.pulse);
            if constexpr (kSync)
            {
                if (any(reset))
                {
                    // Jump from wherever the wave was to phase 0: saw -1, pulse high, tri -1, sine 0.
                    const T pulsePre = pPre < pw ? splat<T>(1.0f) : splat<T>(-1.0f);
                    const T h = m.saw * (-2.0f * pPre) + m.pulse * (1.0f - pulsePre)
                              + m.tri * (-2.0f + 4.0f * vabs(pPre - 0.5f)) - m.sine * sinTurns(pPre)
                              - 2.0f * sub_ * m.sub;
                    T cosPre = pPre + 0.25f;
                    cosPre = sinTurns(cosPre >= 1.0f ? cosPre - 1.0f : cosPre);
                    const T s = inc * (m.tri * (pPre < 0.5f ? T{} : splat<T>(8.0f))
                                       + m.sine * (6.2831853f * (1.0f - cosPre)));
                    addStep(cur, reset, ds, h);
                    addRamp(cur, reset, ds, s);
                    sub_ = reset ? -sub_ : sub_;
                    p = reset ? ds * inc : p;
                    wrapped_ = wrapped_ | reset;
                    ago_ = reset ? ds : ago_;
                }
            }
        }
        p_ = p;

        T sine{};
        if (any(m.sine != 0.0f)) sine = m.sine * sinTurns(p);
        cur += m.saw * (2.0f * p - 1.0f)
             + m.pulse * ((p < pw ? splat<T>(1.0f) : splat<T>(-1.0f)) + (1.0f - 2.0f * pw))
             + m.tri * (1.0f - 4.0f * vabs(p - 0.5f))
             + m.sub * sub_ + sine;
        const T out = z2_;
        z2_ = z1_;
        z1_ = cur;
        return out;
    }

    // A step of height h, d samples ago (0..1), spread over samples n-2 .. n+1 (cubic B-spline).
    PEACOCK_ANALOG_INLINE void addStep(T& cur, M on, T d, T h)
    {
        d = clampv(d, 0.0f, 1.0f);
        h = on ? h : T{};
        const T e = 1.0f - d, d2 = d * d, e2 = e * e;
        z2_ += h * ((1.0f / 24.0f) * d2 * d2);
        z1_ += h * ((1.0f / 24.0f) + d * ((1.0f / 6.0f) + d * (0.25f + d * ((1.0f / 6.0f) - 0.125f * d))));
        cur += h * (-0.5f + d * ((2.0f / 3.0f) + d2 * (-(1.0f / 3.0f) + 0.125f * d)));
        f1_ -= h * ((1.0f / 24.0f) * e2 * e2);
    }

    // A change of slope of s per sample, d samples ago: the integrated kernel.
    PEACOCK_ANALOG_INLINE void addRamp(T& cur, M on, T d, T s)
    {
        d = clampv(d, 0.0f, 1.0f);
        s = on ? s : T{};
        const T e = 1.0f - d, d2 = d * d, e2 = e * e;
        z2_ += s * ((1.0f / 120.0f) * d2 * d2 * d);
        z1_ += s * ((1.0f / 120.0f) + d * ((1.0f / 24.0f) + d * ((1.0f / 12.0f) + d * ((1.0f / 12.0f) + d * ((1.0f / 24.0f) - 0.025f * d)))));
        cur += s * ((7.0f / 30.0f) + d * (-0.5f + d * ((1.0f / 3.0f) + d2 * (-(1.0f / 12.0f) + 0.025f * d))));
        f1_ += s * ((1.0f / 120.0f) * e2 * e2 * e);
    }

    T p_{}, sub_ = splat<T>(1.0f), z1_{}, z2_{}, f1_{};
    M wrapped_{};
    T ago_{};
};

// ---------------------------------------------------------------------------------- filters

// Input gain into a filter's nonlinearity for drive 0..1 (x1..x16), and the makeup that keeps
// a driven filter near the level of a clean one (x1..x0.25, about 1 / sqrt(gain)).
template <class T> inline T driveGain(T drive) { return 1.0f + drive * (3.0f + 12.0f * drive); }
template <class T> inline T driveMakeup(T drive) { return 1.0f + drive * (-1.6f + 0.85f * drive); }

template <class T>
struct LadderOut
{
    T lp24, lp12, bp, hp;       // bp: 12 dB each side; hp: 24 dB
};

template <class T>
class Ladder
{
public:
    static constexpr float kMaxK = 4.6f;      // feedback at res 1; 4 is the edge of oscillation
    static constexpr float kLevel = 2.0f;     // the tanh's knee, in signal units

    void prepare(float sampleRate) { invFs_ = 1.0f / sampleRate; minX_ = 5.0f * invFs_; }
    void reset() { s1_ = s2_ = s3_ = s4_ = a1_ = a2_ = a3_ = T{}; }
    // 0..1: how much of the bass that resonance takes away comes back (1: unity at DC).
    void setCompensation(T amount) { comp_ = clampv(amount, 0.0f, 1.0f); }

    PEACOCK_ANALOG_INLINE LadderOut<T> process(T x, T cutoffHz, T res, T drive)
    {
        const T G = onePoleG(clampv(cutoffHz * invFs_, minX_, 0.45f));
        const T k = clampv(res, 0.0f, 1.0f) * kMaxK;
        drive = clampv(drive, 0.0f, 1.0f);
        const T one = 1.0f - G, G2 = G * G, G3 = G2 * G, G4 = G2 * G2;
        // The ladder input is u = L tanh(a / L), a = in - k y4. Mystran's linearisation: take
        // the tanh's gain tanh(a / L) / (a / L) at a guess of a, and the loop is linear, so
        // u = c a solves it without delay. The guess extrapolates a from two and three samples
        // back, which keeps every tanh and divide off the path from one sample's states to the
        // next (and self-oscillation in tune); the clamp bounds a bad guess.
        const T guess = (3.0f * a2_ - 2.0f * a3_) * (1.0f / kLevel);
        const T x2 = vmin(guess * guess, splat<T>(kTanhClip * kTanhClip));
        const T P = 945.0f + x2 * (105.0f + x2);              // tanh's [5/4] fraction, 1.4e-3
        const T Q = 945.0f + x2 * (420.0f + x2 * 15.0f);
        const T c = P * rcpFast(Q + P * (k * G4));
        // Stage i gives y_i = G^i u + S_i, S_i being what the states alone contribute.
        const T S1 = one * s1_, S2 = one * (s2_ + G * s1_), S3 = one * (s3_ + G * s2_ + G2 * s1_);
        const T S4 = one * ((s4_ + G * s3_) + G2 * (s2_ + G * s1_));
        // The 1e-6 offset is the ladder's own noise floor: it starts self-oscillation and keeps
        // decays out of denormals.
        a3_ = a2_;
        a2_ = a1_;
        a1_ = (x * driveGain(drive) + 1e-6f) * (1.0f + comp_ * k) - k * S4;
        const T u = clampv(a1_ * c, -kLevel, kLevel);     // a jump from silence lasts one sample
        const T y1 = G * u + S1, y2 = G2 * u + S2, y3 = G3 * u + S3, y4 = G4 * u + S4;
        s1_ = 2.0f * y1 - s1_;
        s2_ = 2.0f * y2 - s2_;
        s3_ = 2.0f * y3 - s3_;
        s4_ = 2.0f * y4 - s4_;
        const T g = driveMakeup(drive);
        return {g * y4, g * y2, g * 4.0f * (y2 - 2.0f * y3 + y4), g * (u - 4.0f * y1 + 6.0f * y2 - 4.0f * y3 + y4)};
    }

private:
    static constexpr float kTanhClip = 3.64674f;   // where the [5/4] fraction reaches 1
    float invFs_ = 1.0f / 44100.0f, minX_ = 5.0f / 44100.0f;
    T s1_{}, s2_{}, s3_{}, s4_{}, a1_{}, a2_{}, a3_{}, comp_{};
};

template <class T>
struct SvfOut
{
    T lp, bp, hp;               // bp is normalised: unity at its peak

    // 0 low-pass, 0.5 notch (lp + hp), 1 high-pass, continuous between.
    T morph(T m) const
    {
        m = clampv(m, 0.0f, 1.0f);
        return m < 0.5f ? lp + 2.0f * m * hp : 2.0f * (1.0f - m) * lp + hp;
    }
};

template <class T>
class Svf
{
public:
    static constexpr float kLevel = 2.0f;     // where the band state saturates
    static constexpr float kInLevel = 3.0f;   // the input stage's, so drive saturates
    static constexpr float kLowLevel = 16.0f; // the low-pass state's hard bound, never reached in use

    void prepare(float sampleRate) { invFs_ = 1.0f / sampleRate; minX_ = 5.0f * invFs_; }
    void reset() { s1_ = s2_ = T{}; }

    PEACOCK_ANALOG_INLINE SvfOut<T> process(T x, T cutoffHz, T res, T drive)
    {
        const T xn = clampv(cutoffHz * invFs_, minX_, 0.45f);
        const T s = sinHalfPi(2.0f * xn), c = sinHalfPi(1.0f - 2.0f * xn);   // sin, cos of pi xn
        const T r1 = 1.0f - clampv(res, 0.0f, 1.0f);
        const T R = 0.01f + 0.99f * r1 * r1;        // damping: Q 0.5 at res 0, 50 at res 1
        // g = tan(pi xn) = s / c and d = 1 / (1 + 2 R g + g^2) = c^2 / (1 + 2 R s c), one reciprocal.
        const T a = 1.0f + 2.0f * R * s * c;
        const T q = rcp(c * a);
        const T g = s * a * q, d = c * c * c * q;
        drive = clampv(drive, 0.0f, 1.0f);
        const T hp = (d * knee(x * driveGain(drive), kInLevel) - d * s2_) - (d * (2.0f * R + g)) * s1_;
        const T bp = g * hp + s1_, lp = g * bp + s2_;
        s1_ = knee((2.0f * g) * hp + s1_, kLevel);
        s2_ = clampv((2.0f * g) * bp + s2_, -kLowLevel, kLowLevel);
        const T m = driveMakeup(drive);
        return {m * lp, m * 2.0f * R * bp, m * hp};
    }

private:
    float invFs_ = 1.0f / 44100.0f, minX_ = 5.0f / 44100.0f;
    T s1_{}, s2_{};
};

template <class T>
struct ScreamOut
{
    T lp;
};

template <class T>
class Scream
{
public:
    static constexpr float kMaxK = 2.2f;      // feedback at res 1; 2 is the edge of oscillation
    static constexpr float kLevel = 1.2f;     // the diodes' clipping level
    static constexpr float kBias = 0.1f;      // their mismatch: even harmonics, the growl
    static constexpr float kKneeAtBias = kBias - (4.0f / 27.0f) * kBias * kBias * kBias;

    void prepare(float sampleRate) { invFs_ = 1.0f / sampleRate; minX_ = 5.0f * invFs_; }
    void reset() { s1_ = s2_ = s3_ = T{}; }

    PEACOCK_ANALOG_INLINE ScreamOut<T> process(T x, T cutoffHz, T res, T drive)
    {
        const T G = onePoleG(clampv(cutoffHz * invFs_, minX_, 0.45f));
        const T one = 1.0f - G;
        const T K = 0.01f + clampv(res, 0.0f, 1.0f) * (kMaxK - 0.01f);
        drive = clampv(drive, 0.0f, 1.0f);
        const T y1 = G * (x * driveGain(drive)) + one * s1_;
        s1_ = 2.0f * y1 - s1_;
        // Node u feeds the second low-pass; the output K y2 comes back through a high-pass.
        // Solved without delay, u = (y1 + K one^2 s2 - one s3) / (1 - K G one), then clipped by
        // the diodes: u = L (knee(u / L + bias) - knee(bias)). Constants are folded so the
        // path from the states back to themselves is a few multiply-adds and the clipper.
        const T aL = rcp(1.0f - K * G * one) * (1.0f / kLevel);
        const T z = (aL * y1 + kBias) + (aL * K * one * one) * s2_ - (aL * one) * s3_;
        const T kn = knee(z, 1.0f) - kKneeAtBias;
        const T y2 = (G * kLevel) * kn + one * s2_;
        s2_ = 2.0f * y2 - s2_;
        s3_ = 2.0f * ((G * K) * y2 + one * s3_) - s3_;
        return {driveMakeup(drive) * y2};
    }

private:
    float invFs_ = 1.0f / 44100.0f, minX_ = 5.0f / 44100.0f;
    T s1_{}, s2_{}, s3_{};
};

template <class T>
class HighPass
{
public:
    void prepare(float sampleRate) { invFs_ = 1.0f / sampleRate; }
    void reset() { s_ = T{}; }
    void setCutoff(T hz) { G_ = onePoleG(clampv(hz * invFs_, 0.0f, 0.45f)); }

    PEACOCK_ANALOG_INLINE T process(T x)
    {
        const T v = G_ * (x - s_);
        const T lp = v + s_;
        s_ = lp + v;
        return x - lp;
    }

private:
    float invFs_ = 1.0f / 44100.0f;
    T G_{}, s_{};
};

// ---------------------------------------------------------------------------------- 2x

// Half-band FIR, 55 taps of which 14 distinct non-zero pairs and the centre (0.5): flat to
// 18.9 kHz (0.0004 dB ripple), -86 dB from 26.1 kHz at 88.2 kHz, so nothing that folds below
// 18 kHz survives. Both directions are 13.5 base-rate samples late.
template <class T>
class Oversampler2x
{
public:
    static constexpr int kPairs = 14;
    static constexpr float kLatency = 13.5f;

    void reset()
    {
        for (T& v : a_) v = T{};
        for (T& v : b_) v = T{};
        for (T& v : x_) v = T{};
        posA_ = posB_ = posX_ = 0;
    }

    // Two consecutive samples at twice the rate (a first) to one at the base rate.
    PEACOCK_ANALOG_INLINE T down(T a, T b)
    {
        push<kPairs>(a_, posA_, a);
        push<2 * kPairs>(b_, posB_, b);
        const T* bl = b_ + posB_;
        T acc = 0.5f * a_[posA_ + kPairs - 1];
        for (int k = 0; k < kPairs; ++k) acc += kCoef[k] * (bl[kPairs - 1 - k] + bl[kPairs + k]);
        return acc;
    }

    // One sample at the base rate to two at twice the rate (first, then second).
    PEACOCK_ANALOG_INLINE void up(T x, T& first, T& second)
    {
        push<2 * kPairs>(x_, posX_, x);
        const T* xl = x_ + posX_;
        T acc{};
        for (int k = 0; k < kPairs; ++k) acc += kCoef[k] * (xl[kPairs - 1 - k] + xl[kPairs + k]);
        first = 2.0f * acc;
        second = xl[kPairs - 1];
    }

private:
    // A delay line stored twice, so the newest N samples are always contiguous from pos.
    template <int N> static void push(T* buf, int& pos, T x)
    {
        pos = (pos == 0 ? N : pos) - 1;
        buf[pos] = x;
        buf[pos + N] = x;
    }

    static constexpr float kCoef[kPairs] = {
        3.168400580e-01f, -1.017645170e-01f, 5.666132763e-02f, -3.613274913e-02f, 2.409860238e-02f,
        -1.619972045e-02f, 1.075488127e-02f, -6.950336414e-03f, 4.317776862e-03f, -2.542979637e-03f,
        1.395586961e-03f, -6.946483538e-04f, 2.993815435e-04f, -1.052188450e-04f};
    T a_[2 * kPairs]{}, b_[4 * kPairs]{}, x_[4 * kPairs]{};
    int posA_ = 0, posB_ = 0, posX_ = 0;
};

// ---------------------------------------------------------------------------------- drift

// The slow, never-repeating wander of an old oscillator: noise through two one-poles at the
// rate (the thermal drift) plus a smaller one at seven times the rate (the restlessness).
// Not an LFO: no period, no shape, each voice on its own seed.
template <class T>
class Drift
{
public:
    // A different seed per voice. Starts mid-wander, so a fresh voice is already out of tune.
    void seed(int lane, uint32_t s)
    {
        uint32_t h = hashSeed(s);
        setLane(rng_, lane, h);
        float w[4];
        for (float& x : w)
        {
            h ^= h << 13; h ^= h >> 17; h ^= h << 5;
            x = (float)(int32_t)h * (1.0f / 2147483648.0f);
        }
        setLane(a1_, lane, w[0]); setLane(a2_, lane, w[1]);
        setLane(b1_, lane, w[2]); setLane(b2_, lane, w[3]);
        setLane(rng_, lane, h);
    }

    // rateHz: the slow wander's corner (0.05..2 Hz suits pitch); updateHz: how often next() runs.
    void setRate(float rateHz, float updateHz)
    {
        ca_ = coef(rateHz, updateHz, ga_);
        cb_ = coef(7.0f * rateHz, updateHz, gb_);
    }

    // About -1..1, RMS ~0.4.
    PEACOCK_ANALOG_INLINE T next()
    {
        const T w1 = bipolarNoise<T>(rng_) * ga_;
        const T w2 = bipolarNoise<T>(rng_) * gb_;
        a1_ += ca_ * (w1 - a1_);
        a2_ += ca_ * (a1_ - a2_);
        b1_ += cb_ * (w2 - b1_);
        b2_ += cb_ * (b1_ - b2_);
        return knee(0.4f * a2_ + 0.12f * b2_, 1.0f);
    }

private:
    // One-pole coefficient for a corner, and the input gain that gives the pair unit RMS.
    static float coef(float hz, float updateHz, float& gain)
    {
        const double c = 1.0 - std::exp(-6.283185307179586 * (double)hz / (double)updateHz);
        const double q = (1.0 - c) * (1.0 - c);
        const double var = (1.0 / 3.0) * c * c * c * c * (1.0 + q) / ((1.0 - q) * (1.0 - q) * (1.0 - q));
        gain = (float)(1.0 / std::sqrt(var));
        return (float)c;
    }

    UintOf<T> rng_ = UintOf<T>{} + 0x2545F491u;
    T a1_{}, a2_{}, b1_{}, b2_{};
    float ca_ = 0.0f, cb_ = 0.0f, ga_ = 0.0f, gb_ = 0.0f;
};

// ---------------------------------------------------------------------------------- Env

// ADSR with RC curves, one per lane. Attack heads for 1.3 and stops at 1; Decay heads for
// Sustain - 0.1 and stops at Sustain; Release heads for -0.1 and stops at 0: each segment
// arrives in its stated time instead of creeping. Sustain is a target approached at the decay
// speed, so turning it glides. gate(on) restarts the attack from the current level.
template <class T>
class Env
{
public:
    typedef IntOf<T> I;
    static constexpr int32_t kIdle = 0, kAttack = 1, kDecay = 2, kSustain = 3, kRelease = 4;

    // Times in ms, sustain 0..1, rate = calls to next() per second. Cheap when nothing changed.
    void set(float attackMs, float decayMs, float sustain, float releaseMs, float rate)
    {
        sustain = sustain < 0.0f ? 0.0f : (sustain > 1.0f ? 1.0f : sustain);
        if (attackMs == in_[0] && decayMs == in_[1] && sustain == in_[2] && releaseMs == in_[3] && rate == in_[4]) return;
        in_[0] = attackMs; in_[1] = decayMs; in_[2] = sustain; in_[3] = releaseMs; in_[4] = rate;
        sus_ = sustain;
        atk_ = segment(attackMs, 0.3f / 1.3f, rate);
        dec_ = segment(decayMs, 0.1f / (1.1f - sustain), rate);
        rel_ = segment(releaseMs, 0.1f / 1.1f, rate);
    }

    void gate(int lane, bool on)
    {
        const int32_t st = getLane(stage_, lane);
        setLane(stage_, lane, on ? kAttack : (st == kIdle ? kIdle : kRelease));
    }
    void clear(int lane) { setLane(y_, lane, 0.0f); setLane(stage_, lane, kIdle); }
    void reset() { y_ = T{}; stage_ = I{}; }
    bool idle(int lane) const { return getLane(stage_, lane) == kIdle; }
    T level() const { return y_; }

    PEACOCK_ANALOG_INLINE T next()
    {
        const I st = stage_;
        const auto atk = st == kAttack, dec = st == kDecay, rel = st == kRelease;
        const T target = atk ? splat<T>(1.3f) : (dec ? splat<T>(sus_ - 0.1f) : (rel ? splat<T>(-0.1f) : splat<T>(sus_)));
        const T c = atk ? splat<T>(atk_) : (rel ? splat<T>(rel_) : splat<T>(dec_));
        T y = target + (y_ - target) * c;
        y = st == kIdle ? y_ : y;
        const auto aDone = atk & (y >= 1.0f);
        const auto dDone = dec & (y <= sus_);
        const auto rDone = rel & (y <= 0.0f);
        // Decay lands on Sustain only when it came down to it; if Sustain was raised above
        // the level, the sustain stage glides up from where it is.
        y = aDone ? splat<T>(1.0f) : (dDone ? (y_ >= sus_ ? splat<T>(sus_) : y) : (rDone ? T{} : y));
        stage_ = (aDone | dDone) ? (I)(st + 1) : (rDone ? I{} : st);
        y_ = y;
        return y;
    }

private:
    static float segment(float ms, float left, float rate)
    {
        const float n = ms * 0.001f * rate;
        return n <= 1.0f ? 0.0f : std::pow(left, 1.0f / n);
    }

    T y_{};
    I stage_{};
    float sus_ = 1.0f, atk_ = 0.0f, dec_ = 0.0f, rel_ = 0.0f;
    float in_[5] = {-1.0f, -1.0f, -1.0f, -1.0f, -1.0f};
};

} // namespace analog
} // namespace peacock

#endif // PEACOCK_ANALOG_H
