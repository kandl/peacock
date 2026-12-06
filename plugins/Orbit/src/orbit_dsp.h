// orbit_dsp.h - the building blocks of Orbit's voices: four-lane vector maths, the operator
// waves, the algorithm table, envelopes and LFOs.
//
// SPDX-License-Identifier: MIT
//
// Orbit renders its eight voices as one vector of eight lanes, one voice per lane, so every
// operator, envelope ramp and filter runs on all voices at once. The vectors are the compiler's
// generic vector extension: clang splits each eight-lane operation into two NEON instructions
// on the MPC's 32-bit Cortex-A17 and its 64-bit cores (and the native SIMD unit on a desktop),
// without -ffast-math and without intrinsics. The two halves are independent, so the core runs
// them side by side: that hides most of the latency of D's feedback, a chain of about fifteen
// dependent operations per sample that two separate groups of four would wait on one after
// the other. Everything here is allocation free except WaveTables, which is built once.

#ifndef ORBIT_DSP_H
#define ORBIT_DSP_H

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace orbit {

typedef float fv __attribute__((vector_size(32)));
typedef int32_t iv __attribute__((vector_size(32)));
typedef uint32_t uv __attribute__((vector_size(32)));
typedef float f4 __attribute__((vector_size(16)));

constexpr int kLanes = 8;
constexpr int kVoices = kLanes;
constexpr int kOps = 4;                 // A, B, C, D
constexpr int kChunk = 16;              // control-rate period in samples
constexpr float kTwoPi = 6.28318530717958647692f;

inline f4 lo4(fv v) { return __builtin_shufflevector(v, v, 0, 1, 2, 3); }
inline f4 hi4(fv v) { return __builtin_shufflevector(v, v, 4, 5, 6, 7); }
inline fv vf(float x) { return fv{x, x, x, x, x, x, x, x}; }
inline fv vload(const float* p) { fv v; std::memcpy(&v, p, sizeof v); return v; }
inline void vstore(float* p, fv v) { std::memcpy(p, &v, sizeof v); }
inline fv vmin(fv a, fv b) { return a < b ? a : b; }
inline fv vmax(fv a, fv b) { return a > b ? a : b; }
inline fv vclamp(fv x, float lo, float hi) { return vmin(vmax(x, vf(lo)), vf(hi)); }
inline fv vabs(fv x) { return (fv)((iv)x & 0x7fffffff); }
inline float hsum(fv v)
{
    const f4 h = lo4(v) + hi4(v);
    return (h[0] + h[1]) + (h[2] + h[3]);
}

// The lane sums of four vectors: {hsum(a), hsum(b), hsum(c), hsum(d)}, by pairwise adds.
inline f4 hsum4(fv a, fv b, fv c, fv d)
{
    const f4 a2 = lo4(a) + hi4(a), b2 = lo4(b) + hi4(b), c2 = lo4(c) + hi4(c), d2 = lo4(d) + hi4(d);
    const f4 ab = __builtin_shufflevector(a2, b2, 0, 2, 4, 6) + __builtin_shufflevector(a2, b2, 1, 3, 5, 7);
    const f4 cd = __builtin_shufflevector(c2, d2, 0, 2, 4, 6) + __builtin_shufflevector(c2, d2, 1, 3, 5, 7);
    return __builtin_shufflevector(ab, cd, 0, 2, 4, 6) + __builtin_shufflevector(ab, cd, 1, 3, 5, 7);
}
inline iv toInt(fv x) { return __builtin_convertvector(x, iv); }
inline fv toFloat(iv x) { return __builtin_convertvector(x, fv); }

// sin(2 pi p / 2^32). The phase is folded into a triangle in integers (a quarter turn ahead,
// then mirrored: [-1/4, 1/4] turn, where sine is odd and monotonic) and fed to a 7th-order odd
// minimax polynomial: 7.4e-7 peak error, so the harmonics it adds sit below -120 dB.
inline fv sineOf(uv p)
{
    const iv s = (iv)(p + 0x40000000u);
    const iv t = (s ^ (s >> 31)) - 0x40000000;
    const fv y = toFloat(t) * (1.0f / 1073741824.0f);           // -1..1 for -1/4..1/4 turn
    const fv y2 = y * y, y4 = y2 * y2;
    // Estrin's split: two short multiply-adds side by side instead of one chain of three.
    const fv lo = 1.5707910060882568f + y2 * -0.645892858505249f;
    const fv hi = 0.0794343426823616f + y2 * -0.004333094693720341f;
    return y * (lo + y4 * hi);
}

// The phase moved by pm turns, at 2^-24 of a turn (-144 dB of phase noise). pm x 2^24 must fit
// an int32, so |pm| < 128 turns: the engine bounds every input it passes (see opStep).
inline uv withPm(uv p, fv pm) { return p + ((uv)toInt(pm * 16777216.0f) << 8); }

// Fold's wavefolder: identity between -1 and 1 and mirrored at every odd integer beyond, so a
// wave with nothing added comes out unchanged and every unit of input folds it once more.
inline fv foldTri(fv x)
{
    x = vclamp(x, -200.0f, 200.0f);
    fv t = (x + 1.0f) * 0.25f + 64.0f;
    t -= toFloat(toInt(t));
    return 1.0f - vabs(4.0f * t - 2.0f);
}

// 2^x, 2.7e-6 relative error (0.005 cent), for |x| < 60.
inline fv exp2v(fv x)
{
    x = vclamp(x, -60.0f, 60.0f);
    const iv xi = toInt(x + 64.0f) - 64;
    const fv f = x - toFloat(xi);
    const fv p = 1.0000026226043701f + f * (0.6930038332939148f + f * (0.2414427548646927f
               + f * (0.052011456340551376f + f * 0.013534171506762505f)));
    return (fv)((iv)p + (xi << 23));
}

// 1 / a for a > 0: a bit-level guess and three Newton steps (4e-8 relative). NEON on the
// Cortex-A17 has no vector divide, and the scalar one would run four times per call.
inline fv rcpv(fv a)
{
    fv x = (fv)((int32_t)0x7EF311C3 - (iv)a);
    x = x * (2.0f - a * x);
    x = x * (2.0f - a * x);
    x = x * (2.0f - a * x);
    return x;
}

// Bounds a signal near +-limit with a cubic knee; transparent (under 0.1 %) below limit / 4.
inline fv knee(fv x, float limit)
{
    const fv u = vclamp(x * (1.0f / limit), -1.5f, 1.5f);
    return limit * (u - (4.0f / 27.0f) * u * u * u);
}

// ---------------------------------------------------------------------------- operator waves

enum Wave { kSine = 0, kTri, kSaw, kSquare, kHalf, kNoise, kNumWaves };
enum Mode { kModeFM = 0, kModeRing, kModeFold };

// Band-limited single cycles for Tri, Saw, Square and Half, two tables per octave from 20 Hz.
// Each table holds the harmonics that stay below 24 kHz at the top of its half octave: anything
// above Nyquist folds back above 20 kHz, out of hearing. 2048 points stored as (value, slope)
// pairs, so a read is one load and one multiply-add per lane.
class WaveTables
{
public:
    static constexpr int kBits = 11, kSize = 1 << kBits, kBands = 22;
    static constexpr float kBaseHz = 20.0f;

    static const WaveTables& get()
    {
        static const WaveTables tables;   // built on first use, from the plugin constructor
        return tables;
    }

    // The table for one wave in half-octave band b = floor(2 log2(hz / 20)). Waves without a
    // table (Sine, Noise) get a valid one they never read, so a lane never holds a null pointer.
    const float* band(int wave, int b) const
    {
        if (wave < kTri || wave > kHalf) wave = kSaw;
        b = b < 0 ? 0 : (b >= kBands ? kBands - 1 : b);
        return data_.data() + ((size_t)(wave - kTri) * kBands + (size_t)b) * 2 * kSize;
    }

private:
    WaveTables() : data_((size_t)4 * kBands * 2 * kSize)
    {
        std::vector<double> y(kSize);
        for (int w = kTri; w <= kHalf; ++w)
            for (int b = 0; b < kBands; ++b)
            {
                const double top = kBaseHz * std::pow(2.0, (b + 1) * 0.5);
                int harmonics = (int)(24000.0 / top);
                if (harmonics > kSize / 4) harmonics = kSize / 4;
                if (harmonics < 1) harmonics = 1;
                for (int i = 0; i < kSize; ++i)
                {
                    const double th = 2.0 * M_PI * i / kSize;
                    double v = 0.0;
                    for (int h = 1; h <= harmonics; ++h)
                    {
                        if (w == kSaw) v += (h % 2 ? 2.0 : -2.0) / (M_PI * h) * std::sin(h * th);
                        else if (w == kSquare) { if (h % 2) v += 4.0 / (M_PI * h) * std::sin(h * th); }
                        else if (w == kTri) { if (h % 2) v += ((h / 2) % 2 ? -8.0 : 8.0) / (M_PI * M_PI * h * h) * std::sin(h * th); }
                        else if (h == 1) v += 0.5 * std::sin(th);                       // Half
                        else if (h % 2 == 0) v -= 2.0 / (M_PI * (h * h - 1.0)) * std::cos(h * th);
                    }
                    // Half-wave rectified sine without its DC (1 / pi), scaled to peak at 1.
                    if (w == kHalf) v *= 1.0 / (1.0 - 1.0 / M_PI);
                    y[(size_t)i] = v;
                }
                float* t = data_.data() + ((size_t)(w - kTri) * kBands + (size_t)b) * 2 * kSize;
                for (int i = 0; i < kSize; ++i)
                {
                    t[2 * i] = (float)y[(size_t)i];
                    t[2 * i + 1] = (float)(y[(size_t)((i + 1) % kSize)] - y[(size_t)i]);
                }
            }
    }

    std::vector<float> data_;
};

// Linear interpolation in one table per lane.
inline fv tableRead(const float* const tab[kLanes], uv p)
{
    const uv idx = (p >> (32 - WaveTables::kBits)) << 1;
    const fv frac = toFloat((iv)(p & ((1u << (32 - WaveTables::kBits)) - 1u))) * (1.0f / (float)(1u << (32 - WaveTables::kBits)));
    fv v, d;
    for (int l = 0; l < kLanes; ++l)
    {
        v[l] = tab[l][idx[l]];
        d[l] = tab[l][idx[l] + 1];
    }
    return v + frac * d;
}

// White noise per lane: xorshift32, bipolar -1..1.
inline fv noiseNext(uv& s)
{
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return toFloat((iv)s) * (1.0f / 2147483648.0f);
}

// The Noise wave: a new random value each time the operator's phase passes zero, so it is
// white noise sample-and-held at the operator's frequency. Above a quarter of the sample rate
// it simply changes every sample.
struct NoiseOsc
{
    uv prev = {};
    fv held = {};
    uv rng = {0x9E3779B9u, 0x7F4A7C15u, 0x85EBCA6Bu, 0xC2B2AE35u, 0x27D4EB2Fu, 0x165667B1u, 0xD3A2646Cu, 0xFD7046C5u};

    fv next(uv p, iv fast)
    {
        const iv wrapped = (iv)((prev >> 31) & ~(p >> 31)) != 0;
        prev = p;
        const fv fresh = noiseNext(rng);
        held = (wrapped | fast) != 0 ? fresh : held;
        return held;
    }
};

// ---------------------------------------------------------------------------- algorithms

// into[k] is the set of operators that modulate operator k (bit j = operator j, A = bit 0).
// Every algorithm only lets a later letter modulate an earlier one, so evaluating D, C, B, A
// in that order always has a modulator's sample ready before its target needs it.
struct Algorithm
{
    uint8_t into[kOps];
    uint8_t carriers;
};

constexpr uint8_t kA = 1, kB = 2, kC = 4, kD = 8;
constexpr Algorithm kAlgorithms[8] = {
    {{kB, kC, kD, 0}, kA},                    // Stack  D->C->B->A
    {{kB, kC | kD, 0, 0}, kA},                // Pair   C->B, D->B, B->A
    {{kB | kC, 0, kD, 0}, kA},                // Fork   D->C->A, B->A
    {{kB, 0, kD, 0}, kA | kC},                // Twins  D->C, B->A
    {{kD, kD, kD, 0}, kA | kB | kC},          // Crown  D->A, D->B, D->C
    {{0, 0, kD, 0}, kA | kB | kC},            // Trio   D->C
    {{0, kC, kD, 0}, kA | kB},                // Tower  D->C->B
    {{0, 0, 0, 0}, kA | kB | kC | kD},        // Organ
};
constexpr int kNumAlgorithms = 8;

// ---------------------------------------------------------------------------- envelopes

// ADSR shape shared by every voice (the times are global parameters). Attack heads for 1.3 and
// stops at 1, Decay heads for Sustain - 0.1 and stops at Sustain, Release heads for -0.1 and
// stops at 0, so every segment is an exponential that arrives in its stated time instead of
// creeping towards its target for ever.
struct EnvShape
{
    float atk16 = 0.0f, dec16 = 0.0f, rel16 = 0.0f;  // pull towards the target over one chunk
    float atk = 0.0f, dec = 0.0f, rel = 0.0f;        // and over one sample
    float sus = 0.0f;

    // Recomputes only when an input changed (it runs once per block).
    void set(float atkMs, float decMs, float sus01, float relMs, float sr)
    {
        if (atkMs == in_[0] && decMs == in_[1] && sus01 == in_[2] && relMs == in_[3] && sr == in_[4]) return;
        in_[0] = atkMs; in_[1] = decMs; in_[2] = sus01; in_[3] = relMs; in_[4] = sr;
        sus = sus01;
        atk = segment(atkMs, 0.3f / 1.3f, sr);
        dec = segment(decMs, 0.1f / (1.1f - sus01), sr);
        rel = segment(relMs, 0.1f / 1.1f, sr);
        atk16 = std::pow(atk, (float)kChunk);
        dec16 = std::pow(dec, (float)kChunk);
        rel16 = std::pow(rel, (float)kChunk);
    }

    // The per-sample factor that shrinks the distance to the target to `left` in ms.
    static float segment(float ms, float left, float sr)
    {
        const float n = ms * 0.001f * sr;
        return n <= 1.0f ? 0.0f : std::pow(left, 1.0f / n);
    }

private:
    float in_[5] = {-1.0f, -1.0f, -1.0f, -1.0f, -1.0f};
};

// One envelope per voice, all eight advanced together once per chunk.
struct EnvBank
{
    static constexpr int32_t kIdle = 0, kAttack = 1, kDecay = 2, kSustain = 3, kRelease = 4;
    fv y = {};
    iv stage = {};

    void trigger(int v) { stage[v] = kAttack; }           // from wherever it is: no jump, no click
    void release(int v) { if (stage[v] != kIdle) stage[v] = kRelease; }
    void clear(int v) { y[v] = 0.0f; stage[v] = kIdle; }
    bool idle(int v) const { return stage[v] == kIdle || (stage[v] == kSustain && y[v] <= 0.0f); }
    iv idleMask() const { return (stage == kIdle) | ((stage == kSustain) & (y <= 0.0f)); }

    void advance(const EnvShape& s, int n)
    {
        const bool full = n == kChunk;
        const float ca = full ? s.atk16 : std::pow(s.atk, (float)n);
        const float cd = full ? s.dec16 : std::pow(s.dec, (float)n);
        const float cr = full ? s.rel16 : std::pow(s.rel, (float)n);
        const iv atk = stage == kAttack, dec = stage == kDecay, sus = stage == kSustain, rel = stage == kRelease;
        // Sustain follows the Sustain knob at the decay speed, so turning it never steps.
        const fv target = atk != 0 ? vf(1.3f) : (dec != 0 ? vf(s.sus - 0.1f) : (sus != 0 ? vf(s.sus) : vf(-0.1f)));
        const fv c = atk != 0 ? vf(ca) : ((dec | sus) != 0 ? vf(cd) : vf(cr));
        fv ny = target + (y - target) * c;
        ny = stage == kIdle ? y : ny;
        const iv aDone = atk & (ny >= 1.0f), dDone = dec & (ny <= s.sus), rDone = rel & (ny <= 0.0f);
        ny = aDone != 0 ? vf(1.0f) : (dDone != 0 ? vf(s.sus) : (rDone != 0 ? vf(0.0f) : ny));
        stage = aDone != 0 ? (iv)(stage + 1) : (dDone != 0 ? (iv)(stage + 1) : (rDone != 0 ? iv{} : stage));
        y = ny;
    }
};

// ---------------------------------------------------------------------------- LFOs

// sin(2 pi x) for x in [0, 1), the same polynomial as sineOf, for one value at a time.
inline float sineTurns(float x)
{
    const float y = x < 0.25f ? 4.0f * x : (x < 0.75f ? 2.0f - 4.0f * x : 4.0f * x - 4.0f);
    const float y2 = y * y;
    return y * (1.5707910060882568f + y2 * (-0.645892858505249f + y2 * (0.0794343426823616f + y2 * -0.004333094693720341f)));
}

enum LfoShape { kLfoSine = 0, kLfoTriangle, kLfoSaw, kLfoSquare, kLfoSH, kLfoDrift };

// Control-rate LFO. Phase 0 is where a sine starts rising through zero; Triangle and Saw also
// start at zero rising, Square starts high. S&H holds a new random value per cycle; Drift is a
// Catmull-Rom curve through random points, one per cycle.
struct Lfo
{
    double phase = 0.0;
    float pts[4] = {0, 0, 0, 0};
    uint32_t rng = 0x2545F491u;

    float random()
    {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return (float)(int32_t)rng * (1.0f / 2147483648.0f);
    }

    void restart()
    {
        phase = 0.0;
        for (float& p : pts) p = random();
        pts[1] = 0.0f;      // Drift starts from zero, like the other shapes
    }

    // Advance by `cycles` (rate x time) and return the value at the new phase.
    float advance(double cycles, int shape)
    {
        phase += cycles;
        if (phase >= 1.0)
        {
            const double whole = std::floor(phase);
            phase -= whole;
            const int steps = whole > 4.0 ? 4 : (int)whole;
            for (int i = 0; i < steps; ++i)
            {
                pts[0] = pts[1]; pts[1] = pts[2]; pts[2] = pts[3]; pts[3] = random();
            }
        }
        return value(shape);
    }

    // Lock to a phase computed elsewhere (tempo sync). A new cycle still draws a new point.
    float setPhase(double ph, int shape)
    {
        if (ph < phase - 0.5) { pts[0] = pts[1]; pts[1] = pts[2]; pts[2] = pts[3]; pts[3] = random(); }
        phase = ph;
        return value(shape);
    }

    float value(int shape) const
    {
        const float p = (float)phase;
        switch (shape)
        {
            case kLfoSine: return sineTurns(p);
            case kLfoTriangle: return p < 0.25f ? 4.0f * p : (p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f);
            case kLfoSaw: return p < 0.5f ? 2.0f * p : 2.0f * p - 2.0f;
            case kLfoSquare: return p < 0.5f ? 1.0f : -1.0f;
            case kLfoSH: return pts[1];
            default:
            {
                const float t = p, t2 = t * t, t3 = t2 * t;
                const float v = 0.5f * ((2.0f * pts[1]) + (-pts[0] + pts[2]) * t
                              + (2.0f * pts[0] - 5.0f * pts[1] + 4.0f * pts[2] - pts[3]) * t2
                              + (-pts[0] + 3.0f * pts[1] - 3.0f * pts[2] + pts[3]) * t3);
                return v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v);
            }
        }
    }
};

} // namespace orbit

#endif // ORBIT_DSP_H
