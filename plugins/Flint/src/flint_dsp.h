// flint_dsp.h - Flint's drum engine: the building blocks and the one renderer every model uses.
//
// SPDX-License-Identifier: MIT
//
// Data shapes:
//   Hit    the recipe of one strike, written by a model (flint_models.h) from the voice's knobs,
//          the velocity and the strike's Vary and Drift draws. Plain numbers in seconds, hertz
//          and gains; it holds no state and is never changed after the strike starts.
//   Slot   one sounding strike: the Hit turned into coefficients plus the running state of its
//          layers. Each drum owns two, so a new strike starts fresh while the last one fades out
//          over a few milliseconds (no click, nothing cut).
//
// A strike is up to five layers summed, then a filter, a soft clipper and a gain:
//
//   body    Sine     one sine (and an optional second partial) on an exponential pitch sweep
//           Fm       a sine phase-modulated by a second on the same sweep, the index decaying
//           Modal    up to 8 decaying resonators (complex one-poles) struck by a raised-cosine
//                    pulse: membranes, bars, plates, glass. A pitch drop moves them per chunk
//           Squares  up to 6 band-limited squares (polyBLEP) at inharmonic ratios: metal
//   noise   white noise through a two-pole filter, its envelope Plain (one decay), Bursts
//           (a clap's hand claps, each with its own filter centre, then a tail) or Crackle
//           (sparse random impulses whose rate follows the decay)
//   click   a noise blip of a millisecond or two: a beater, a stick
//   post    filter (off, LP, HP, BP), soft clipper with make-up, gain, the attack ramp
//
// Rates: everything per sample except the modal pitch drop, which recomputes the resonators'
// rotation every kChunk samples (0.36 ms) while the drop is moving.

#ifndef FLINT_DSP_H
#define FLINT_DSP_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace flint {

constexpr float kPi = 3.14159265f;
constexpr float kTwoPi = 6.28318531f;
constexpr int kChunk = 16;          // the modal pitch drop's update interval, samples
constexpr int kMaxModes = 8;
constexpr int kMaxSquares = 6;
constexpr int kMaxBursts = 8;
constexpr int kScratch = 64;        // the longest run a Slot renders at once

enum Body { kBodyNone = 0, kBodySine, kBodyFm, kBodyModal, kBodySquares };
enum FilterMode { kOff = 0, kLp, kHp, kBp };
enum NoiseEnv { kEnvPlain = 0, kEnvBursts, kEnvCrackle };

inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

// sin(2 pi p) for p in [0, 1): folded to a quarter cycle, a 7th-order fit, error under 1e-6
// (its harmonics sit near -120 dB).
inline float sin2pi(float p)
{
    const float x = p - 0.5f;                       // sin(2 pi p) = -sin(2 pi x), x in [-0.5, 0.5)
    const float ax = std::fabs(x);
    const float y = 0.25f - std::fabs(ax - 0.25f);  // the same sine folded into [0, 0.25]
    const float z = (x < 0.0f ? -y : y) * kTwoPi;
    const float z2 = z * z;
    return -z * (1.0f + z2 * (-0.16665682f + z2 * (0.00831238f + z2 * -0.00018493f)));
}

inline float wrap01(float p)
{
    p -= (float)(int)p;
    return p < 0.0f ? p + 1.0f : p;
}

// Per-sample multiplier that falls 60 dB in t60 seconds.
inline float decayCoef(float t60, float sr) { return std::exp(-6.9077553f / (std::fmax(t60, 1.0e-4f) * sr)); }
// Per-sample multiplier with time constant tau (to 1/e).
inline float tauCoef(float tau, float sr) { return std::exp(-1.0f / (std::fmax(tau, 1.0e-5f) * sr)); }

// The voices' soft clipper: a cubic that reaches 1 with zero slope at 1.5. Cheaper than tanh
// (no division), which matters with eight of them per sample.
inline float softClip(float x)
{
    x = clampf(x, -1.5f, 1.5f);
    return x - 0.148148148f * x * x * x;
}

// A linear congruential generator: one multiply-add per number, so the noise in the render loop
// waits 3 cycles on its last number, not the 6 a shift-xor generator takes. Its low bits are weak,
// which a float of the whole word does not hear.
constexpr uint32_t kLcgMul = 1664525u, kLcgAdd = 1013904223u;
constexpr float kInt32ToUnit = 4.656612873e-10f;   // 2^-31

struct Rng
{
    uint32_t s = 0x2545F491u;
    float next()   // [-1, 1)
    {
        s = s * kLcgMul + kLcgAdd;
        return (float)(int32_t)s * kInt32ToUnit;
    }
    float uni() { return 0.5f * next() + 0.5f; }   // [0, 1)
};

// sin(2 pi p) for a 32-bit phase (2^32 is one cycle). The fold to a quarter cycle is integer
// work; the float side is one conversion and the same 7th-order fit as sin2pi.
inline float sinU(uint32_t p)
{
    const int32_t u = (int32_t)p;                                   // [-0.5, 0.5) of a cycle
    const uint32_t au = u < 0 ? 0u - (uint32_t)u : (uint32_t)u;     // [0, 0.5]
    const uint32_t fold = au < 0x40000000u ? au : 0x80000000u - au; // [0, 0.25]
    const int32_t sv = u < 0 ? -(int32_t)fold : (int32_t)fold;
    const float z = (float)sv * (kTwoPi / 4294967296.0f);
    const float z2 = z * z;
    return z * (1.0f + z2 * (-0.16665682f + z2 * (0.00831238f + z2 * -0.00018493f)));
}

// A phase increment in 2^-32 cycles, capped below Nyquist.
inline uint32_t phaseInc(float hz, float sr) { return (uint32_t)(clampf(hz / sr, 0.0f, 0.45f) * 4294967296.0f); }

// A two-pole filter, direct form I. The responses are the state-variable filter's (the same
// analog prototypes through the same prewarped bilinear transform: LP, HP, and BP with its peak
// gain at Q), but the recursion is one multiply-add on the last output, a 4-cycle chain where a
// state-variable filter's is 8 to 11. Filters here are set when a strike starts (a clap moves
// its band at each hand, into noise, where the jump is not heard). kOff passes the input.
struct Biquad
{
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;

    void set(int mode, float hz, float q, float sr)
    {
        if (mode == kOff)
        {
            b0 = 1.0f;
            b1 = b2 = a1 = a2 = 0.0f;
            return;
        }
        const float g = std::tan(kPi * clampf(hz, 10.0f, 0.45f * sr) / sr);
        const float k = 1.0f / std::fmax(q, 0.05f);
        const float inv = 1.0f / (1.0f + k * g + g * g);
        a1 = (2.0f * g * g - 2.0f) * inv;
        a2 = (1.0f - k * g + g * g) * inv;
        if (mode == kLp) { b0 = g * g * inv; b1 = 2.0f * b0; b2 = b0; }
        else if (mode == kBp) { b0 = g * inv; b1 = 0.0f; b2 = -b0; }
        else { b0 = inv; b1 = -2.0f * inv; b2 = inv; }
    }
    void clear() { x1 = x2 = y1 = y2 = 0.0f; }
    float tick(float x)
    {
        const float ff = b0 * x + (b1 * x1 + b2 * x2);
        const float t = ff - a2 * y2;
        const float y = t - a1 * y1;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        return y;
    }
    void flush()
    {
        if (std::fabs(y1) < 1.0e-20f) y1 = 0.0f;
        if (std::fabs(y2) < 1.0e-20f) y2 = 0.0f;
    }
};

// Four floats (GCC / clang vector extensions: NEON on the MPC, SSE or NEON on a desktop).
typedef float F4 __attribute__((vector_size(16)));
typedef int32_t I4 __attribute__((vector_size(16)));
typedef uint32_t U4 __attribute__((vector_size(16)));
inline F4 splat(float x) { return F4{x, x, x, x}; }
inline F4 load4(const float* p) { F4 v; std::memcpy(&v, p, sizeof v); return v; }
inline void store4(float* p, F4 v) { std::memcpy(p, &v, sizeof v); }
inline F4 vmax(F4 a, F4 b) { const I4 m = a > b; return (F4)(((I4)a & m) | ((I4)b & ~m)); }
inline F4 vabs(F4 a) { return (F4)((I4)a & I4{0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF}); }

// The recipe of one strike. A model fills what it uses; the rest stays at these defaults.
struct Hit
{
    int body = kBodyNone;
    float f0 = 100.0f;          // Hz, the fundamental at the end of the sweep
    float bodyGain = 1.0f;
    float bodyDecay = 0.3f;     // s to -60 dB (Sine, Fm, Squares; Modal uses mdecay)
    float bodyHold = 0.0f;      // s at full level before the decay starts
    float sweep = 0.0f;         // pitch envelope: f(t) = f0 (1 + sweep penv), penv falls from 1
    float sweepTau = 0.02f;     // s, penv's time constant
    // Sine: a second partial on the same sweep, with its own decay
    float ratio2 = 0.0f, gain2 = 0.0f, decay2 = 0.1f;
    // Fm: carrier at f(t), modulator at fmRatio x f(t); index in radians, decaying with fmTau
    float fmRatio = 1.0f, fmIndex = 0.0f, fmTau = 0.05f, fmFloor = 0.0f;
    // Modal: frequency ratios to f0, amplitudes, T60s; struck by a raised cosine
    int modes = 0;
    float ratio[kMaxModes] = {}, mgain[kMaxModes] = {}, mdecay[kMaxModes] = {};
    float strike = 0.001f;      // s, the strike's length: shorter is harder and brighter
    float strikeNoise = 0.0f;   // noise mixed into the strike (a rough mallet)
    // Squares
    int squares = 0;
    float sqRatio[kMaxSquares] = {};
    // Noise layer
    float noiseGain = 0.0f, noiseDecay = 0.1f;
    int noiseFilter = kLp;
    float noiseHz = 8000.0f, noiseQ = 0.707f;
    int noiseEnv = kEnvPlain;
    int bursts = 0;             // Bursts: claps before the tail
    float burstGap = 0.01f, burstDecay = 0.004f, burstJitter = 0.0f, burstSpread = 0.0f;
    float crackle = 0.0f;       // Crackle: impulses per second at the start
    float noiseHold = 0.0f;     // s at full level before the noise decays
    // Click
    float clickGain = 0.0f, clickTau = 0.001f, clickHz = 3000.0f;
    // Post
    int post = kOff;
    float postHz = 20000.0f, postQ = 0.707f;
    float drive = 0.0f;         // pre-gain into the soft clipper; 0 is clean
    float attack = 0.0003f;     // s, the ramp every strike starts with
    float gain = 1.0f;
};

// How a strike's noise layer gets its envelope; each is its own render loop.
enum NoiseKind { kNoiseNone = 0, kNoisePlain, kNoiseBursts, kNoiseCrackle };

struct Slot
{
    bool active = false;
    float fade = 1.0f, fadeStep = 0.0f;     // a strike that gives way (handoff, choke) fades to 0

    // Envelopes
    float amp = 0.0f, ampCoef = 0.0f, ampChunk = 0.0f;
    int hold = 0;
    float atk = 0.0f, atkInc = 1.0f;
    float penv = 0.0f, penvCoef = 0.0f;
    float amp2 = 0.0f, amp2Coef = 0.0f;
    float ienv = 0.0f, ienvCoef = 0.0f;
    float nenv = 0.0f, nenvCoef = 0.0f;
    int nhold = 0;
    float cenv = 0.0f, cenvCoef = 0.0f;

    // Oscillators: 32-bit phases, so the wrap is the integer's own and costs nothing
    uint32_t ph = 0, ph2 = 0, phm = 0;
    float incK = 0.0f, incSweep = 0.0f;     // phase increment at f0, and its sweep's depth
    uint32_t sqPh[kMaxSquares] = {}, sqInc[kMaxSquares] = {};
    float sqIx[kMaxSquares] = {};

    // Modal
    struct Mode { float re, im, c, s, c1, s1, r, p0, env, rChunk; };
    Mode mode[kMaxModes] = {};
    int modeSrc[kMaxModes] = {};   // which Hit mode each running one is (modes too high are skipped)
    int nModes = 0, exciteLeft = 0;
    float excitePh = 0.0f, exciteInc = 0.0f, exciteNorm = 0.0f, xlast = 0.0f;
    float drop = 0.0f;   // the modal pitch drop's depth (Hit::sweep)
    float penvChunk = 1.0f;
    int chunkLeft = 0;

    // Noise layer
    int noise = kNoiseNone;
    Biquad nf;
    int burstLeft = 0, burstTimer = 0, burstIndex = 0;
    float burstCoef = 0.0f, tailCoef = 0.0f, tailEnv = 0.0f;
    float burstHz[kMaxBursts] = {};
    int burstAt[kMaxBursts] = {};
    float crackleP = 0.0f;
    Biquad cf;           // the click's band
    Biquad pf;           // post
    float mk = 1.0f;     // the soft clipper's make-up gain

    Hit h;
    // Three generators, one per layer that draws noise (the noise layer, the click, the strike's
    // roughness), so no layer's numbers depend on how the host splits its blocks.
    Rng rng, crng, xrng;
    float sr = 44100.0f;

    void start(const Hit& hit, float sampleRate, uint32_t seed);
    // Adds this strike's next n samples (n <= kScratch) into out. Returns the run's peak.
    float render(float* out, int n);

    void giveWay(float ms)
    {
        if (!active) return;
        const float step = 1.0f / std::fmax(ms * 0.001f * sr, 1.0f);
        fadeStep = fadeStep > 0.0f ? std::fmax(fadeStep, step) : step;
    }

private:
    template <bool Two> void sineRun(float* b, int n);
    void fmRun(float* b, int n);
    void modalBody(float* b, int n);
    template <int N> void modalRun(const float* x, float* out, int m);
    template <int V> void squaresRun(float* b, int n);
    void clickRun(float* b, int n);
    float finish(const float* b, float* out, int n);
    // The rest of a strike in one pass, so its recursions (noise filter, post filter, the
    // envelopes, the generator) run side by side: noise, post filter, soft clip.
    template <int NK, bool Post, bool Drive> void finishRun(const float* b, float* y, int n);
    float gainInto(const float* y, float* out, int n);
};

inline void Slot::start(const Hit& hit, float sampleRate, uint32_t seed)
{
    h = hit;
    sr = sampleRate;
    rng.s ^= seed * 0x9E3779B9u + 0x7F4A7C15u;
    crng.s = rng.s * 0x2C1B3C6Du + 0x297A2D39u;
    xrng.s = rng.s * 0x5851F42Du + 0x14057B7Fu;
    active = true;
    fade = 1.0f;
    fadeStep = 0.0f;
    const float invSr = 1.0f / sr;

    atk = 0.0f;
    atkInc = 1.0f / std::fmax(h.attack * sr, 1.0f);
    amp = 1.0f;
    ampCoef = decayCoef(h.bodyDecay, sr);
    hold = (int)(h.bodyHold * sr);
    penv = 1.0f;
    penvCoef = tauCoef(h.sweepTau, sr);
    amp2 = 1.0f;
    amp2Coef = decayCoef(h.decay2, sr);
    ienv = 1.0f;
    ienvCoef = tauCoef(h.fmTau, sr);
    ph = ph2 = phm = 0;

    if (h.body == kBodySine || h.body == kBodyFm)
    {
        // The sweep's top stays below Nyquist, and so do the second partial and the modulator.
        const float top = 0.45f * sr;
        const float f0 = clampf(h.f0, 1.0f, top);
        const float sweep = clampf(h.sweep, 0.0f, top / f0 - 1.0f);
        incK = f0 * invSr * 4294967296.0f;
        incSweep = incK * sweep;
        const float peak = f0 * (1.0f + sweep);
        if (h.body == kBodySine && h.ratio2 * peak >= top) h.gain2 = 0.0f;
        if (h.body == kBodyFm) h.fmRatio = clampf(h.fmRatio, 0.0f, top / peak);
    }

    if (h.body == kBodySquares)
    {
        for (int k = 0; k < kMaxSquares; ++k)
        {
            const bool on = k < h.squares;
            const uint32_t inc = on ? std::max(phaseInc(h.f0 * h.sqRatio[k], sr), 1u) : 0u;
            sqInc[k] = inc;
            sqIx[k] = on ? 1.0f / (float)inc : 0.0f;
            // Free-running analog oscillators: any phase. Unused ones sit a quarter cycle in,
            // never near an edge.
            sqPh[k] = on ? (uint32_t)(rng.uni() * 4294967295.0f) : 0x40000000u;
        }
    }

    nModes = 0;
    drop = 0.0f;
    if (h.body == kBodyModal)
    {
        drop = h.sweep;
        float slowest = 0.0f;
        for (int k = 0; k < h.modes && nModes < kMaxModes; ++k)
        {
            const float p = h.f0 * h.ratio[k] * invSr;
            if (p >= 0.45f || h.mgain[k] == 0.0f) continue;
            modeSrc[nModes] = k;
            Mode& m = mode[nModes++];
            m.r = decayCoef(h.mdecay[k], sr);
            m.p0 = p;
            m.c1 = m.r * std::cos(kTwoPi * p);
            m.s1 = m.r * std::sin(kTwoPi * p);
            const float pd = std::fmin(p * (1.0f + drop), 0.45f);
            m.c = drop > 0.0f ? m.r * std::cos(kTwoPi * pd) : m.c1;
            m.s = drop > 0.0f ? m.r * std::sin(kTwoPi * pd) : m.s1;
            m.re = 0.0f;
            m.im = 0.0f;
            m.env = h.mgain[k];
            m.rChunk = std::pow(m.r, (float)kScratch);
            slowest = std::fmax(slowest, m.r);
        }
        // The strike: a raised cosine of h.strike seconds with unit area, so a mode well below
        // 1 / strike gets its whole mgain and the ones above it less (a soft mallet is dark).
        const int len = (int)std::fmax(h.strike * sr, 2.0f);
        exciteLeft = len;
        excitePh = 0.0f;
        xlast = 0.0f;
        exciteInc = 1.0f / (float)len;
        exciteNorm = 1.0f / (float)len;   // the pulse (1 - cos) has area len
        ampCoef = slowest;                // amp tracks the slowest mode, for the end-of-life test
        penvChunk = std::pow(penvCoef, (float)kChunk);
        chunkLeft = 0;
    }
    ampChunk = std::pow(ampCoef, (float)kScratch);

    nenv = 1.0f;
    nenvCoef = decayCoef(h.noiseDecay, sr);
    nhold = (int)(h.noiseHold * sr);
    tailEnv = 0.0f;
    burstLeft = 0;
    noise = h.noiseGain > 0.0f ? (h.noiseEnv == kEnvBursts ? kNoiseBursts : (h.noiseEnv == kEnvCrackle ? kNoiseCrackle : kNoisePlain))
                               : kNoiseNone;
    if (noise != kNoiseNone)
    {
        nf.clear();
        nf.set(h.noiseFilter, h.noiseHz, h.noiseQ, sr);
        if (noise == kNoiseBursts)
        {
            const int n = h.bursts < 1 ? 1 : (h.bursts > kMaxBursts ? kMaxBursts : h.bursts);
            int t = 0;
            for (int b = 0; b < n; ++b)
            {
                burstAt[b] = t;
                burstHz[b] = h.noiseHz * (1.0f + h.burstSpread * rng.next());
                const float gap = h.burstGap * (1.0f + h.burstJitter * rng.next());
                t += (int)(std::fmax(gap, 0.0015f) * sr);
            }
            burstLeft = n;
            burstIndex = 0;
            burstTimer = 0;
            burstCoef = tauCoef(h.burstDecay, sr);
            tailCoef = nenvCoef;
            nenv = 0.0f;
        }
        else if (noise == kNoiseCrackle)
        {
            crackleP = h.crackle / sr;
        }
    }
    else
    {
        nenv = 0.0f;
    }
    cenv = h.clickGain > 0.0f ? 1.0f : 0.0f;
    cenvCoef = tauCoef(h.clickTau, sr);
    if (h.clickGain > 0.0f)
    {
        cf.clear();
        cf.set(kBp, h.clickHz, 0.6f, sr);
    }
    pf.clear();
    pf.set(h.post, h.postHz, h.postQ, sr);
    mk = h.drive > 0.0f ? 0.5f / softClip(0.5f * h.drive) : 1.0f;
}

// ---------------------------------------------------------------------------------------- body

template <bool Two> inline void Slot::sineRun(float* b, int n)
{
    const float k0 = incK, ks = incSweep, pc = penvCoef, g = h.bodyGain, ac = ampCoef;
    const float r2 = h.ratio2, g2 = h.gain2, a2c = amp2Coef;
    uint32_t p = ph, q = ph2;
    float e = penv, a = amp, a2 = amp2;
    int hd = hold;
    for (int i = 0; i < n; ++i)
    {
        const float inc = k0 + ks * e;
        e *= pc;
        p += (uint32_t)inc;
        float y = sinU(p);
        if (Two)
        {
            q += (uint32_t)(inc * r2);
            y += g2 * a2 * sinU(q);
            a2 *= a2c;
        }
        b[i] = g * a * y;
        if (hd > 0) --hd;
        else a *= ac;
    }
    ph = p; ph2 = q; penv = e; amp = a; amp2 = a2; hold = hd;
}

inline void Slot::fmRun(float* b, int n)
{
    const float k0 = incK, ks = incSweep, pc = penvCoef, rm = h.fmRatio;
    const float idx = h.fmIndex * (1.0f / kTwoPi), fl = h.fmFloor, ic = ienvCoef;
    const float g = h.bodyGain, ac = ampCoef;
    uint32_t p = ph, m = phm;
    float e = penv, a = amp, ie = ienv;
    int hd = hold;
    for (int i = 0; i < n; ++i)
    {
        const float inc = k0 + ks * e;
        e *= pc;
        p += (uint32_t)inc;
        m += (uint32_t)(inc * rm);
        // The modulation in cycles, its whole turns dropped, as a phase offset.
        const float mod = idx * (fl + (1.0f - fl) * ie) * sinU(m);
        ie *= ic;
        const float frac = mod - (float)(int32_t)mod;                     // (-1, 1)
        const uint32_t off = (uint32_t)(int32_t)(frac * 2147483648.0f) << 1;
        b[i] = g * a * sinU(p + off);
        if (hd > 0) --hd;
        else a *= ac;
    }
    ph = p; phm = m; penv = e; amp = a; ienv = ie; hold = hd;
}

// N modes side by side per sample (modes past nModes have zero gain and state), so their
// recursions overlap instead of each waiting on its own previous sample.
template <int N> inline void Slot::modalRun(const float* x, float* out, int m)
{
    float re[N], im[N], c[N], s[N], g[N];
    for (int k = 0; k < N; ++k)
    {
        const bool on = k < nModes;
        re[k] = on ? mode[k].re : 0.0f;
        im[k] = on ? mode[k].im : 0.0f;
        c[k] = on ? mode[k].c : 0.0f;
        s[k] = on ? mode[k].s : 0.0f;
        g[k] = on ? h.mgain[modeSrc[k]] * h.bodyGain : 0.0f;
    }
    for (int i = 0; i < m; ++i)
    {
        const float xi = x[i];
        float sum = 0.0f;
        for (int k = 0; k < N; ++k)
        {
            const float t = xi * g[k] - s[k] * im[k];
            const float r2 = c[k] * re[k] + t;
            im[k] = s[k] * re[k] + c[k] * im[k];
            re[k] = r2;
            sum += im[k];
        }
        out[i] = sum;
    }
    for (int k = 0; k < nModes && k < N; ++k)
    {
        mode[k].re = std::fabs(re[k]) < 1.0e-20f ? 0.0f : re[k];
        mode[k].im = std::fabs(im[k]) < 1.0e-20f ? 0.0f : im[k];
    }
}

inline void Slot::modalBody(float* b, int n)
{
    // The strike, into every mode at its gain.
    float x[kScratch];
    int ex = 0;
    if (exciteLeft > 0)
    {
        ex = exciteLeft < n ? exciteLeft : n;
        // The roughness is differenced noise: no DC, so it brightens the strike without moving
        // how hard the low modes are hit.
        const float sn = 0.7f * h.strikeNoise;
        float last = xlast;
        for (int i = 0; i < ex; ++i)
        {
            const float w = (1.0f - sin2pi(wrap01(excitePh + 0.25f))) * exciteNorm;
            const float r = xrng.next();
            x[i] = w * (1.0f + sn * (r - last));
            last = r;
            excitePh += exciteInc;
        }
        xlast = last;
        exciteLeft -= ex;
    }
    for (int i = ex; i < n; ++i) x[i] = 0.0f;
    int i0 = 0;
    while (i0 < n)
    {
        // The pitch drop, recomputed every kChunk samples while it moves.
        if (chunkLeft <= 0)
        {
            chunkLeft = kChunk;
            if (drop > 0.0f)
            {
                const float f = 1.0f + drop * penv;
                for (int k = 0; k < nModes; ++k)
                {
                    Mode& md = mode[k];
                    const float pk = std::fmin(md.p0 * f, 0.45f);
                    md.s = md.r * sin2pi(pk);
                    md.c = md.r * sin2pi(wrap01(pk + 0.25f));
                }
                penv *= penvChunk;
                if (penv < 1.0e-3f)
                {
                    drop = 0.0f;
                    for (int k = 0; k < nModes; ++k) { mode[k].c = mode[k].c1; mode[k].s = mode[k].s1; }
                }
            }
        }
        const int m = (n - i0) < chunkLeft ? (n - i0) : chunkLeft;
        if (nModes <= 2) modalRun<2>(x + i0, b + i0, m);
        else if (nModes <= 4) modalRun<4>(x + i0, b + i0, m);
        else if (nModes <= 6) modalRun<6>(x + i0, b + i0, m);
        else modalRun<kMaxModes>(x + i0, b + i0, m);
        chunkLeft -= m;
        i0 += m;
    }
    amp *= n == kScratch ? ampChunk : std::pow(ampCoef, (float)n);
    // A mode 100 dB under the strike's loudest is dropped, from the top of the list down (the
    // higher modes die first), so a ringing bar ends on the few modes still sounding.
    float top = 0.0f;
    for (int k = 0; k < nModes; ++k)
    {
        Mode& md = mode[k];
        md.env *= n == kScratch ? md.rChunk : std::pow(md.r, (float)n);
        top = std::fmax(top, md.env);
    }
    if (exciteLeft <= 0)
        while (nModes > 1 && mode[nModes - 1].env < 1.0e-5f * top) --nModes;
}

// The squares, four to a vector (two vectors hold six), band-limited by polyBLEP at both edges.
// Doubling a square's phase puts both its edges at zero, and the correction's sign is the naive
// square's own, so with x the distance to the nearest edge in samples a lane is
//   sq (1 - v),  v = max(0, 1 - |x|)^2,  sq = +1 in the first half of the cycle, -1 in the second
// (the textbook two-sample polyBLEP at each edge, with no branch and no second test).
template <int V> inline void Slot::squaresRun(float* b, int n)
{
    U4 p[V], inc[V];
    F4 ix[V];
    I4 on[V];
    for (int v = 0; v < V; ++v)
        for (int l = 0; l < 4; ++l)
        {
            const int k = 4 * v + l;
            const bool use = k < kMaxSquares && k < h.squares;
            p[v][l] = use ? sqPh[k] : 0u;
            inc[v][l] = use ? sqInc[k] : 0u;
            ix[v][l] = use ? sqIx[k] * 0.5f : 0.0f;   // the doubled phase moves 2 inc a sample
            on[v][l] = use ? -1 : 0;
        }
    const int count = h.squares < 4 * V ? h.squares : 4 * V;
    const float g = h.bodyGain / (float)(count > 0 ? count : 1), ac = ampCoef;
    const I4 sign = I4{(int32_t)0x80000000, (int32_t)0x80000000, (int32_t)0x80000000, (int32_t)0x80000000};
    const I4 one = (I4)splat(1.0f);
    float a = amp;
    int hd = hold;
    for (int i = 0; i < n; ++i)
    {
        F4 sum = splat(0.0f);
        for (int v = 0; v < V; ++v)
        {
            const U4 q = p[v] + inc[v];
            p[v] = q;
            const F4 sq = (F4)(one | ((I4)q & sign));
            const F4 x = __builtin_convertvector((I4)(q << 1), F4) * ix[v];
            const F4 m = vmax(splat(1.0f) - vabs(x), splat(0.0f));
            sum += (F4)((I4)(sq - sq * (m * m)) & on[v]);
        }
        b[i] = g * a * ((sum[0] + sum[1]) + (sum[2] + sum[3]));
        if (hd > 0) --hd;
        else a *= ac;
    }
    for (int v = 0; v < V; ++v)
        for (int l = 0; l < 4; ++l)
            if (4 * v + l < kMaxSquares) sqPh[4 * v + l] = p[v][l];
    amp = a;
    hold = hd;
}

// The click: a noise blip through its band, added into the body. Lives a few milliseconds.
inline void Slot::clickRun(float* b, int n)
{
    Biquad f = cf;
    uint32_t s = crng.s;
    float e = cenv;
    const float cg = h.clickGain, cc = cenvCoef;
    for (int i = 0; i < n; ++i)
    {
        s = s * kLcgMul + kLcgAdd;
        b[i] += f.tick((float)(int32_t)s * kInt32ToUnit * cg * e);
        e *= cc;
    }
    f.flush();
    cf = f;
    crng.s = s;
    cenv = e < 1.0e-4f ? 0.0f : e;
}

// ---------------------------------------------------------------------------------------- rest

template <int NK, bool Post, bool Drive>
inline void Slot::finishRun(const float* b, float* y, int n)
{
    Biquad fn = nf, fp = pf;
    uint32_t s = rng.s;
    float e = nenv, t = tailEnv;
    int hd = nhold;
    const float ng = h.noiseGain * kInt32ToUnit, nc = nenvCoef, bc = burstCoef, tc = tailCoef, cp = crackleP;
    const float dr = h.drive;
    for (int i = 0; i < n; ++i)
    {
        float x = b[i];
        if (NK != kNoiseNone)
        {
            s = s * kLcgMul + kLcgAdd;
            const float w = (float)(int32_t)s;
            float src;
            if (NK == kNoisePlain)
            {
                src = w * (ng * e);
                if (hd > 0) --hd;
                else e *= nc;
            }
            else if (NK == kNoiseBursts)
            {
                src = w * (ng * (e + (1.0f - e) * t));   // each hand, then the tail
                e *= bc;
                t *= tc;
            }
            else
            {
                // Crackle: an impulse with chance rate x env per sample, its size and sign random.
                const float u = (float)(s >> 8) * 5.96046448e-8f;   // [0, 1)
                src = 0.0f;
                if (u < cp * e)
                {
                    s = s * kLcgMul + kLcgAdd;
                    const float v = (float)(int32_t)s * kInt32ToUnit;
                    src = h.noiseGain * e * 4.0f * (v >= 0.0f ? 0.4f + 0.6f * v : -0.4f + 0.6f * v);
                }
                e *= nc;
            }
            x += fn.tick(src);
        }
        if (Post) x = fp.tick(x);
        if (Drive) x = softClip(x * dr);
        y[i] = x;
    }
    fn.flush();
    fp.flush();
    nf = fn;
    pf = fp;
    rng.s = s;
    nenv = e;
    tailEnv = t;
    nhold = hd;
}

// The strike's gain, its attack ramp and its fade, added into out. Returns the run's peak.
inline float Slot::gainInto(const float* y, float* out, int n)
{
    const float g = h.gain * (h.drive > 0.0f ? mk : 1.0f);
    if (atk >= 1.0f && fadeStep <= 0.0f)
    {
        // Steady: one gain, four samples at a time.
        const F4 gv = splat(g);
        F4 pv = splat(0.0f);
        int i = 0;
        for (; i + 4 <= n; i += 4)
        {
            const F4 v = load4(y + i) * gv;
            store4(out + i, load4(out + i) + v);
            pv = vmax(pv, vabs(v));
        }
        float pk = std::fmax(std::fmax(pv[0], pv[1]), std::fmax(pv[2], pv[3]));
        for (; i < n; ++i)
        {
            const float v = y[i] * g;
            out[i] += v;
            pk = std::fmax(pk, std::fabs(v));
        }
        return pk;
    }
    float pk = 0.0f;
    const float a0 = atk, ai = atkInc, f0 = fade, fs = fadeStep;
    for (int i = 0; i < n; ++i)
    {
        const float fi = (float)(i + 1);
        // The fade runs linearly and is heard through a smoothstep: no corner where it starts or
        // ends, so a strike that gives way does not splash high frequencies (a linear fade did).
        const float a = std::fmin(a0 + ai * fi, 1.0f), fl = std::fmax(f0 - fs * fi, 0.0f);
        const float v = y[i] * (g * a * (fl * fl * (3.0f - 2.0f * fl)));
        out[i] += v;
        pk = std::fmax(pk, std::fabs(v));
    }
    atk = std::fmin(a0 + ai * (float)n, 1.0f);
    fade = std::fmax(f0 - fs * (float)n, 0.0f);
    return pk;
}

inline float Slot::finish(const float* b, float* out, int n)
{
    float y[kScratch];
    const bool post = h.post != kOff, drive = h.drive > 0.0f;
#define FLINT_FINISH(NK) \
    (post ? (drive ? finishRun<NK, true, true>(b, y, n) : finishRun<NK, true, false>(b, y, n)) \
          : (drive ? finishRun<NK, false, true>(b, y, n) : finishRun<NK, false, false>(b, y, n)))
    switch (noise)
    {
        case kNoisePlain: FLINT_FINISH(kNoisePlain); break;
        case kNoiseBursts: FLINT_FINISH(kNoiseBursts); break;
        case kNoiseCrackle: FLINT_FINISH(kNoiseCrackle); break;
        default: FLINT_FINISH(kNoiseNone); break;
    }
#undef FLINT_FINISH
    return gainInto(y, out, n);
}

inline float Slot::render(float* out, int n)
{
    float b[kScratch];
    switch (h.body)
    {
        case kBodySine:
            if (h.gain2 != 0.0f) sineRun<true>(b, n);
            else sineRun<false>(b, n);
            break;
        case kBodyFm: fmRun(b, n); break;
        case kBodyModal: modalBody(b, n); break;
        case kBodySquares:
            if (h.squares <= 4) squaresRun<1>(b, n);
            else squaresRun<2>(b, n);
            break;
        default:
            for (int i = 0; i < n; ++i) b[i] = 0.0f;
            amp = 0.0f;
            break;
    }
    if (cenv > 0.0f) clickRun(b, n);

    float pk = 0.0f;
    if (noise == kNoiseBursts)
    {
        // Each hand starts at its own sample with its own band: the run splits there.
        int i0 = 0;
        while (i0 < n)
        {
            int m = n - i0;
            if (burstLeft > 0)
            {
                const int until = burstAt[burstIndex] - burstTimer;
                if (until <= 0)
                {
                    nf.set(h.noiseFilter, burstHz[burstIndex], h.noiseQ, sr);
                    nenv = 1.0f;
                    ++burstIndex;
                    if (--burstLeft == 0) tailEnv = 1.0f;   // the last hand opens the tail
                    continue;
                }
                m = m < until ? m : until;
                burstTimer += m;
            }
            pk = std::fmax(pk, finish(b + i0, out + i0, m));
            i0 += m;
        }
    }
    else
    {
        pk = finish(b, out, n);
    }

    // ---- a layer 100 dB down stops running (its filter's tail is quieter still)
    if (noise != kNoiseNone && burstLeft <= 0 && nhold <= 0 && nenv + tailEnv < 1.0e-5f)
    {
        noise = kNoiseNone;
        nenv = tailEnv = 0.0f;
    }
    if (h.gain2 != 0.0f && amp2 < 1.0e-5f) h.gain2 = 0.0f;

    // ---- end of life: faded out, or every layer 80 dB down and the strike over
    const float life = std::fmax(std::fmax(amp * h.bodyGain, nenv + tailEnv), cenv * h.clickGain);
    if (fade <= 0.0f || (life < 1.0e-4f && exciteLeft <= 0 && burstLeft <= 0 && pk < 1.0e-4f)) active = false;
    return pk;
}

} // namespace flint

#endif // FLINT_DSP_H
