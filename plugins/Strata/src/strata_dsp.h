// strata_dsp.h - Strata's building blocks: envelopes, LFOs, the wavetable read kernels and the
// voice filters, four voices to a SIMD vector.
//
// SPDX-License-Identifier: MIT

#ifndef STRATA_DSP_H
#define STRATA_DSP_H

#include "strata_tables.h"

#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(__ARM_NEON) && !defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace strata {

constexpr int kChunk = 16;          // the matrix and everything control-rate updates this often
constexpr int kMaxCopies = 4;

// ---------------------------------------------------------------------------------------------
// Small maths
// ---------------------------------------------------------------------------------------------

// 2^x to about 3e-6 relative (0.005 cent) over the range a synth uses; no library call.
inline float exp2Fast(float x)
{
    x = x < -60.0f ? -60.0f : (x > 60.0f ? 60.0f : x);
    const float fl = std::floor(x);
    const float f = x - fl;
    // minimax-ish polynomial for 2^f on [0, 1)
    const float p = 1.0f + f * (0.693147182f + f * (0.240226507f + f * (0.0555041087f + f * (0.00961812911f + f * 0.00133335581f))));
    int32_t e;
    std::memcpy(&e, &p, 4);
    e += (int32_t)fl << 23;
    float r;
    std::memcpy(&r, &e, 4);
    return r;
}

// floor(log2(x)) for x > 0, from the float's exponent bits.
inline int ilog2(float x)
{
    int32_t e;
    std::memcpy(&e, &x, 4);
    return ((e >> 23) & 0xFF) - 127;
}

inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

// Four floats (GCC / clang vector extensions: NEON on the MPC, SSE or NEON on a desktop).
typedef float F4 __attribute__((vector_size(16)));
typedef int32_t I4 __attribute__((vector_size(16)));
typedef uint32_t U4 __attribute__((vector_size(16)));

inline F4 splat(float x) { return F4{x, x, x, x}; }
inline F4 vmin(F4 a, F4 b) { const I4 m = a < b; return (F4)(((I4)a & m) | ((I4)b & ~m)); }
inline F4 vmax(F4 a, F4 b) { const I4 m = a > b; return (F4)(((I4)a & m) | ((I4)b & ~m)); }

// exp2Fast for four values at once (the same floor, polynomial and exponent bits).
inline F4 exp2v(F4 x)
{
    x = vmin(vmax(x, splat(-60.0f)), splat(60.0f));
    const I4 ti = __builtin_convertvector(x, I4);           // towards zero
    const I4 below = __builtin_convertvector(ti, F4) > x;    // negative, not whole: floor is one less
    const I4 fi = ti + below;                               // below is -1 where true
    const F4 f = x - __builtin_convertvector(fi, F4);
    const F4 p = splat(1.0f) + f * (splat(0.693147182f) + f * (splat(0.240226507f) + f * (splat(0.0555041087f) +
                 f * (splat(0.00961812911f) + f * splat(0.00133335581f)))));
    return (F4)((I4)p + (fi << 23));
}

inline F4 recip(F4 x)
{
#if defined(__ARM_NEON) && !defined(__aarch64__)
    // ARMv7 NEON has no vector divide: estimate plus two Newton steps (about 1e-7 relative).
    float32x4_t v = (float32x4_t)x;
    float32x4_t r = vrecpeq_f32(v);
    r = vmulq_f32(vrecpsq_f32(v, r), r);
    r = vmulq_f32(vrecpsq_f32(v, r), r);
    return (F4)r;
#else
    return splat(1.0f) / x;
#endif
}

// ---------------------------------------------------------------------------------------------
// Envelope: the SDK ADSR's curves (attack charges towards 1.3, decay and release fall towards
// just below their target), steppable one sample at a time or a whole chunk at once. A Sustain
// change while a note holds glides there (10 ms one-pole) instead of stepping the level.
// ---------------------------------------------------------------------------------------------

class Env
{
public:
    enum Stage { Idle = 0, Attack, Decay, Sustain, Release };

    void setSampleRate(float sr) { sr_ = sr; }
    void set(float attackMs, float decayMs, float sustain, float releaseMs)
    {
        sustain_ = clampf(sustain, 0.0f, 1.0f);
        attack_ = coef(attackMs, kAttackRatio);
        decay_ = coef(decayMs, kDecayRatio);
        release_ = coef(releaseMs, kDecayRatio);
        for (int s = 0; s < 3; ++s)
        {
            const float c = s == 0 ? attack_ : (s == 1 ? decay_ : release_);
            const float logc = c > 0.0f ? std::log(c) : -1.0e9f;
            for (int k = 0; k <= kChunk; ++k) pow_[s][k] = c > 0.0f ? std::exp(logc * (float)k) : (k == 0 ? 1.0f : 0.0f);
        }
        for (int k = 0; k <= kChunk; ++k) hold_[k] = std::exp(-(float)k / (kHoldGlideMs * 0.001f * sr_));
    }
    // Take another envelope's times and sustain (its precomputed curves) but keep this one's
    // stage and level: the voices share one set of coefficients per envelope.
    void setShape(const Env& from)
    {
        sustain_ = from.sustain_;
        attack_ = from.attack_;
        decay_ = from.decay_;
        release_ = from.release_;
        std::memcpy(pow_, from.pow_, sizeof(pow_));
        std::memcpy(hold_, from.hold_, sizeof(hold_));
    }
    void noteOn() { stage_ = Attack; }
    void noteOff() { if (stage_ != Idle) stage_ = Release; }
    void reset() { stage_ = Idle; level_ = 0.0f; }
    bool active() const { return stage_ != Idle; }
    bool releasing() const { return stage_ == Release; }
    float level() const { return level_; }
    Stage stage() const { return stage_; }

    float next()
    {
        switch (stage_)
        {
            case Idle: break;
            case Attack:
                level_ = (1.0f + kAttackRatio) + (level_ - (1.0f + kAttackRatio)) * attack_;
                if (level_ >= 1.0f) { level_ = 1.0f; stage_ = Decay; }
                break;
            case Decay: decayTo(decay_); break;
            case Sustain: level_ = sustain_ + (level_ - sustain_) * hold_[1]; break;
            case Release:
                level_ = -kDecayRatio + (level_ + kDecayRatio) * release_;
                if (level_ <= kSilence) { level_ = 0.0f; stage_ = Idle; }
                break;
        }
        return level_;
    }

    // n samples at once (n <= kChunk). A stage boundary inside the step is taken at its end,
    // which is at most one chunk late for an envelope that only modulates.
    float advance(int n)
    {
        switch (stage_)
        {
            case Idle: break;
            case Attack:
                level_ = (1.0f + kAttackRatio) + (level_ - (1.0f + kAttackRatio)) * pow_[0][n];
                if (level_ >= 1.0f) { level_ = 1.0f; stage_ = Decay; }
                break;
            case Decay: decayTo(pow_[1][n]); break;
            case Sustain: level_ = sustain_ + (level_ - sustain_) * hold_[n]; break;
            case Release:
                level_ = -kDecayRatio + (level_ + kDecayRatio) * pow_[2][n];
                if (level_ <= kSilence) { level_ = 0.0f; stage_ = Idle; }
                break;
        }
        return level_;
    }

private:
    static constexpr float kAttackRatio = 0.3f;
    static constexpr float kDecayRatio = 0.0001f;
    static constexpr float kSilence = 0.0005f;
    static constexpr float kHoldGlideMs = 10.0f;

    // Decay towards Sustain; landing on it from above ends the stage. A level already under
    // Sustain (it was raised) goes to the Sustain stage as it is, which glides up.
    void decayTo(float c)
    {
        if (level_ < sustain_) { stage_ = Sustain; return; }
        level_ = (sustain_ - kDecayRatio) + (level_ - (sustain_ - kDecayRatio)) * c;
        if (level_ <= sustain_) { level_ = sustain_; stage_ = Sustain; }
    }

    float coef(float ms, float ratio) const
    {
        const float samples = ms * 0.001f * sr_;
        if (samples < 1.0f) return 0.0f;
        return std::exp(-std::log((1.0f + ratio) / ratio) / samples);
    }

    float sr_ = 44100.0f;
    float sustain_ = 0.8f, attack_ = 0.0f, decay_ = 0.0f, release_ = 0.0f;
    float pow_[3][kChunk + 1] = {};
    float hold_[kChunk + 1] = {};
    Stage stage_ = Idle;
    float level_ = 0.0f;
};

// ---------------------------------------------------------------------------------------------
// LFO: stepped once per chunk. Shapes Sine, Triangle, Saw (rising), Square, S&H, Drift (a cubic
// through a new random point every cycle). The output passes a 1.5 ms one-pole so a Square or
// S&H edge, or a key-sync restart, never steps a filter or a level.
// ---------------------------------------------------------------------------------------------

struct Lfo
{
    enum Shape { Sine = 0, Triangle, Saw, Square, SampleHold, Drift };

    float phase = 0.0f, out = 0.0f;
    float pts[4] = {0, 0, 0, 0};       // Drift: the last four random points
    float held = 0.0f;                  // S&H
    uint32_t rng = 0x9E3779B9u;

    float random()
    {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return (float)(rng >> 8) * (2.0f / 16777216.0f) - 1.0f;
    }
    void seed(uint32_t s)
    {
        rng = s ? s : 1u;
        held = random();
        for (float& p : pts) p = random();
    }
    void restart() { phase = 0.0f; }
    void newCycle()
    {
        held = random();
        pts[0] = pts[1]; pts[1] = pts[2]; pts[2] = pts[3]; pts[3] = random();
    }
    // Follow the host's position: a phase that went backwards started a new cycle.
    void syncTo(float p)
    {
        if (p < phase - 0.5f) newCycle();
        phase = p;
    }

    float shapeAt(int shape) const
    {
        const float p = phase;
        switch (shape)
        {
            case Sine:
            {
                // sin(2 pi p) as the refined parabola Veil uses (within 0.1 % of a sine)
                const float t = p < 0.5f ? p : p - 1.0f;                            // -0.5..0.5
                const float par = 8.0f * t - 16.0f * t * (t < 0.0f ? -t : t);
                return 0.775f * par + 0.225f * par * (par < 0.0f ? -par : par);
            }
            case Triangle: return p < 0.25f ? 4.0f * p : (p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f);
            case Saw: return 2.0f * p - 1.0f;
            case Square: return p < 0.5f ? 1.0f : -1.0f;
            case SampleHold: return held;
            default:
            {
                // Catmull-Rom through pts[0..3], between pts[1] and pts[2]
                const float t = p;
                const float p0 = pts[0], p1 = pts[1], p2 = pts[2], p3 = pts[3];
                const float y = 0.5f * ((2.0f * p1) + (-p0 + p2) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t * t +
                                        (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t * t * t);
                return clampf(y, -1.0f, 1.0f);
            }
        }
    }

    // Advance by cycles (rate x n / sr) and return the smoothed output. alpha is the one-pole's
    // coefficient for this step.
    float step(int shape, float cycles, float alpha)
    {
        phase += cycles;
        while (phase >= 1.0f)
        {
            phase -= 1.0f;
            newCycle();
        }
        out += alpha * (shapeAt(shape) - out);
        return out;
    }
};

// ---------------------------------------------------------------------------------------------
// Wavetable read kernels.
//
// A copy's phase is not accumulated sample by sample. Each voice keeps, per chunk, S[i]: how
// far its fundamental has advanced (in cycles) from the chunk start through sample i. A copy
// whose frequency is `mult` times the fundamental is at phase0 + mult x S[i], so the samples
// of a chunk do not depend on each other and the read loop has no serial chain through the
// phase. S is one prefix sum per voice per chunk, shared by every copy of every oscillator.
// ---------------------------------------------------------------------------------------------

struct LevelRef
{
    const float* base = nullptr;   // frame 0 of this level
    int stride = 0;
    float len = 0.0f;
};

inline float readTable(const LevelRef& L, int frame, float w, float p)
{
    const float x = p * L.len;
    const int j = (int)x;
    const float t = x - (float)j;
    const float* a = L.base + frame * L.stride + j;
    const float* b = a + L.stride;
    const float va = a[0] + t * (a[1] - a[0]);
    const float vb = b[0] + t * (b[1] - b[0]);
    return va + w * (vb - va);
}

// How much the read changes over one sample from p, moving v along the frame (v < 0: back).
// The corners of a warped phase (Bend's knee and restart, Mirror's fold and return, Sync's
// restart) change the output's slope; their polyBLAMP takes the slope on each side from this
// one-sample secant rather than the derivative at the corner, because a frame that is steep
// right there (a saw's band-limited edge at 0) would make the derivative overstate the corner.
inline float stepAlong(const LevelRef& L, int frame, float w, float p, float v)
{
    const float q = p + v;
    return readTable(L, frame, w, q - std::floor(q)) - readTable(L, frame, w, p);
}

// The mip level for a read whose fastest fundamental is inc cycles per sample: level k keeps
// 256 >> k harmonics, and the highest one may reach 0.6 x sr, where it folds back to 0.4 x sr
// (17.6 kHz at 44.1 kHz). The smallest k with (256 >> k) x inc <= 0.6.
inline int mipLevel(float inc)
{
    const float x = inc * (256.0f / 0.6f);
    if (!(x > 1.0f)) return 0;
    const int k = ilog2(x) + 1;
    return k > kLevels - 1 ? kLevels - 1 : k;
}

enum WarpMode { kBend = 0, kSync, kMirror, kCrush, kPlain };

// Per oscillator, per chunk: everything its copies share.
struct OscChunk
{
    int n = 0;
    const float* S = nullptr;       // [n] fundamental phase advance through sample i, in cycles
    const int* frame = nullptr;     // [n] frame below the position (0..62)
    const float* weight = nullptr;  // [n] crossfade towards frame + 1
    // The same when the position stays between two frames for the whole chunk (no audio-rate
    // position): one frame pair, the weight ramping from w0 (sample 0) by dw.
    bool fixed = false;
    int frame0 = 0;
    float w0 = 0.0f, dw = 0.0f;
    const float* fm = nullptr;      // [n] phase offset in cycles, or nullptr
    LevelRef level[2];              // [0] the level for the read's speed; Bend: [0] segment 1, [1] segment 2
    // Warp coefficients at sample 0 and their per-sample steps:
    //   Bend:   c0 knee, c1 slope before, c2 slope after, c3 offset after (1 - c2)
    //   Sync:   c0 slave ratio
    //   Mirror: c0 fold point
    //   Crush:  c0 treads per cycle, c1 how far each tread is flattened (0..1), c2 1 / c0 (ramped
    //           between its exact values at the chunk ends)
    float c[4] = {0, 0, 0, 0}, dc[4] = {0, 0, 0, 0};
};

struct CopyState
{
    float phase = 0.0f;   // 0..1 at the chunk start
    float held = 0.0f;    // the output is one sample late, so a step can be corrected on both sides
    int tread = 0;        // Crush: the tread the phase was on
    float last = 0.0f;    // Crush: the previous sample's read, before any step correction
};

inline float wrap01(float x) { return x - (float)(int)x; }   // x >= 0

// One copy for one chunk. Adds held x gain into outL/outR and, when raw is not null, writes the
// copy's own output there too (Osc 3's first copy is a modulation source). Steps in the warped
// phase (Sync's restart, Mirror's return, Crush's treads, the seam between Bend's two levels)
// get a two-sample polyBLEP; corners (a change of slope: Bend's knee and restart, Mirror's fold
// and return, Sync's restart) a two-sample polyBLAMP. Both go half on the sample before the
// event and half on the one after, which is why the output runs one sample late.
// mult x max(S[i] - S[i-1]) must stay below 0.5 (the caller limits it).
template <int Mode, bool FM>
inline void renderCopy(const OscChunk& c, CopyState& st, float mult, float gL, float dgL, float gR, float dgR,
                       float* outL, float* outR, float* raw)
{
    const float ph0 = st.phase;
    float prevA = ph0, held = st.held, ph = ph0, last = st.last, prevPh = ph0;
    int prevK = 0, tread = st.tread;
    float c0 = c.c[0], c1 = c.c[1], c2 = c.c[2], c3 = c.c[3];
    const float d0 = c.dc[0], d1 = c.dc[1], d2 = c.dc[2], d3 = c.dc[3];
    const LevelRef L0 = c.level[0];
    const LevelRef L1 = c.level[1];
    for (int i = 0; i < c.n; ++i)
    {
        const float a = ph0 + mult * c.S[i];
        const int ka = (int)a;
        ph = a - (float)ka;
        const bool wrapped = ka != prevK;
        const float d = a - prevA;
        prevK = ka;
        prevA = a;
        const int fr = c.frame[i];
        const float w = c.weight[i];
        const float off = FM ? c.fm[i] + 8.0f : 0.0f;
        float y, jump = 0.0f, after = 0.0f, kink = 0.0f;   // kink: the change of slope per sample
        if (Mode == kPlain)
        {
            const float p = FM ? wrap01(ph + off) : ph;
            y = readTable(L0, fr, w, p);
        }
        else if (Mode == kBend)
        {
            // Segment 1 (before the knee) reads level[0], segment 2 level[1]: each at the level
            // its own speed needs.
            const bool first = ph < c0;
            float p = first ? ph * c1 : ph * c2 + c3;
            p = FM ? wrap01(p + off) : (p < 1.0f ? p : 0.0f);
            y = readTable(first ? L0 : L1, fr, w, p);
            if (wrapped || (ph >= c0 && prevPh < c0))
            {
                // The restart (segment 2 at 1 -> segment 1 at 0) or the knee (1 -> 2 at 0.5): the
                // speed changes from c2 to c1 or back, and the two levels meet.
                const bool knee = !wrapped;
                after = clampf((knee ? ph - c0 : ph) / d, 0.0f, 1.0f);
                const float at = knee ? 0.5f : 0.0f, pa = FM ? wrap01(at + off) : at;
                const float pb = FM ? wrap01((knee ? 0.5f : 1.0f) + off) : (knee ? 0.5f : 1.0f);
                const float pb0 = pb >= 1.0f ? 0.0f : pb, v1 = c1 * d, v2 = c2 * d;
                jump = knee ? readTable(L1, fr, w, pa) - readTable(L0, fr, w, pb0)
                            : readTable(L0, fr, w, pa) - readTable(L1, fr, w, pb0);
                kink = knee ? stepAlong(L1, fr, w, pa, v2) + stepAlong(L0, fr, w, pb0, -v1)
                            : stepAlong(L0, fr, w, pa, v1) + stepAlong(L1, fr, w, pb0, -v2);
            }
        }
        else if (Mode == kSync)
        {
            // The slave reads c0 times as fast and restarts with the master.
            const float p = wrap01(ph * c0);
            if (wrapped)
            {
                after = clampf(ph / d, 0.0f, 1.0f);
                const float pb = FM ? wrap01(c0 + off) : wrap01(c0), pa = FM ? wrap01(off) : 0.0f;
                jump = readTable(L0, fr, w, pa) - readTable(L0, fr, w, pb);
                kink = stepAlong(L0, fr, w, pa, c0 * d) + stepAlong(L0, fr, w, pb, -c0 * d);
            }
            y = readTable(L0, fr, w, FM ? wrap01(p + off) : p);
        }
        else if (Mode == kMirror)
        {
            // Forward up to the fold, then back the same way at the same speed; at the end of the
            // cycle the read has reached 2 x fold - 1 and jumps to 0.
            const float p = ph < c0 ? ph : 2.0f * c0 - ph;
            if (wrapped)
            {
                after = clampf(ph / d, 0.0f, 1.0f);
                const float pb = FM ? wrap01(2.0f * c0 - 1.0f + off) : 2.0f * c0 - 1.0f;
                const float pa = FM ? wrap01(off) : 0.0f;
                jump = readTable(L0, fr, w, pa) - readTable(L0, fr, w, pb);
                kink = stepAlong(L0, fr, w, pa, d) + stepAlong(L0, fr, w, pb, d);    // backwards, then forwards
            }
            else if (ph >= c0 && prevPh < c0)
            {
                // The fold: forwards, then backwards at the same speed.
                after = clampf((ph - c0) / d, 0.0f, 1.0f);
                kink = 2.0f * stepAlong(L0, fr, w, FM ? wrap01(c0 + off) : c0, -d);
            }
            y = readTable(L0, fr, w, FM ? wrap01(p + off) : p);
        }
        else   // kCrush
        {
            // Treads of 1 / c0 of a cycle, each flattened by c1 (1 = flat, a true staircase).
            const float x = ph * c0;
            const int k = (int)x;
            const float q = (float)k * c2;
            const float p = ph - c1 * (ph - q);
            if (wrapped)
            {
                after = clampf(ph / d, 0.0f, 1.0f);
                const float lastQ = (float)(int)(c0 - 1.0e-4f) * c2;      // last tread of the cycle
                float pb = 1.0f - c1 * (1.0f - lastQ);
                pb = pb >= 1.0f ? pb - 1.0f : pb;
                const float pa = FM ? wrap01(off) : 0.0f;
                if (FM) pb = wrap01(pb + off);
                jump = readTable(L0, fr, w, pa) - readTable(L0, fr, w, pb);
            }
            y = readTable(L0, fr, w, FM ? wrap01(p + off) : p);
            if (!wrapped && k != tread)
            {
                // Crossed the tread edge at q: just before it the read was at q - c1 / c0.
                after = clampf((ph - q) / d, 0.0f, 1.0f);
                if (FM)
                {
                    const float pa = wrap01(q + off);
                    float pb = q - c1 * c2;
                    pb = wrap01((pb < 0.0f ? pb + 1.0f : pb) + off);
                    jump = readTable(L0, fr, w, pa) - readTable(L0, fr, w, pb);
                }
                else
                {
                    // Treads come as often as every other sample, so the step is estimated
                    // from the two reads around it instead of two more: from the last sample to
                    // this one the read moved c1 / c0 (the step) plus (1 - c1) d (the slope).
                    jump = (y - last) * c1 / (c1 + (1.0f - c1) * d * c0);
                }
            }
            tread = k;
            last = y;
        }
        if (Mode != kPlain && (jump != 0.0f || kink != 0.0f))
        {
            const float h = 0.5f * jump, r = kink * (1.0f / 6.0f), tb = 1.0f - after;
            held += (h + r * after) * after * after;     // the sample before the event
            y += (r * tb - h) * tb * tb;                 // the sample after it
        }
        prevPh = ph;
        outL[i] += held * gL;
        outR[i] += held * gR;
        if (raw) raw[i] = held;
        held = y;
        gL += dgL;
        gR += dgR;
        c0 += d0; c1 += d1; c2 += d2; c3 += d3;
    }
    st.phase = ph;
    st.held = held;
    st.tread = tread;
    st.last = last;
}

// The copies of one oscillator variant for one chunk: which states, each one's frequency
// factor and its gains (at sample 0, and per-sample steps). Copy 0, if listed first with
// raw set, also writes the modulation output.
struct CopySet
{
    int count = 0;
    int index[kMaxCopies];
    float mult[kMaxCopies], gL[kMaxCopies], dgL[kMaxCopies], gR[kMaxCopies], dgR[kMaxCopies];
    float* raw = nullptr;    // for index[0] == 0
};

typedef void (*OscKernel)(const OscChunk&, CopyState*, const CopySet&, float*, float*);

template <int Mode, bool FM>
inline void renderCopies(const OscChunk& c, CopyState* st, const CopySet& set, float* outL, float* outR)
{
    for (int k = 0; k < set.count; ++k)
    {
        const int i = set.index[k];
        renderCopy<Mode, FM>(c, st[i], set.mult[k], set.gL[k], set.dgL[k], set.gR[k], set.dgR[k], outL, outR,
                             i == 0 ? set.raw : nullptr);
    }
}

inline OscKernel oscKernel(int mode, bool fm)
{
    switch (mode)
    {
        case kBend: return fm ? renderCopies<kBend, true> : renderCopies<kBend, false>;
        case kSync: return fm ? renderCopies<kSync, true> : renderCopies<kSync, false>;
        case kMirror: return fm ? renderCopies<kMirror, true> : renderCopies<kMirror, false>;
        case kCrush: return fm ? renderCopies<kCrush, true> : renderCopies<kCrush, false>;
        default: return fm ? renderCopies<kPlain, true> : renderCopies<kPlain, false>;
    }
}

// The common read, written for speed: Warp 0 (or no warp mode), the frame pair fixed for the
// chunk, optionally phase-modulated. Four samples at a time: each sample's two neighbouring
// points of a frame are one 8-byte load, so a sample costs two loads for both frames.
// Integer indices wrap with the level's length (a power of two), so the phase never needs
// its own wrap: read position x phase-advance x length lands on the right sample directly.
typedef float F2 __attribute__((vector_size(8)));

inline F4 loadPairs(const float* p, const float* q)   // {p[0], p[1], q[0], q[1]}
{
    F2 a, b;
    std::memcpy(&a, p, 8);
    std::memcpy(&b, q, 8);
    return __builtin_shufflevector(a, b, 0, 1, 2, 3);
}

template <bool FM, bool Raw>
inline void renderPlainFixed(const OscChunk& c, CopyState& st, float mult, float gL, float dgL, float gR, float dgR,
                             float* outL, float* outR, float* raw)
{
    const LevelRef L = c.level[0];
    const float* fa = L.base + c.frame0 * L.stride;
    const float* fb = fa + L.stride;
    const float len = L.len;
    const int mask = (int)len - 1;
    const float P = st.phase * len + (FM ? 2.0f * len : 0.0f), M = mult * len;   // FM offsets are above -2 cycles
    float held = st.held, w = c.w0, lastA = P;
    const float dw = c.dw;
    const int n = c.n;
    int i = 0;
    if (n >= 4)
    {
        const F4 iota = {0.0f, 1.0f, 2.0f, 3.0f};
        F4 wv = splat(w) + iota * splat(dw), glv = splat(gL) + iota * splat(dgL), grv = splat(gR) + iota * splat(dgR);
        const F4 w4 = splat(4.0f * dw), gl4 = splat(4.0f * dgL), gr4 = splat(4.0f * dgR);
        const F4 Pv = splat(P), Mv = splat(M), lenv = splat(len);
        const I4 maskv = {mask, mask, mask, mask};
        for (; i + 4 <= n; i += 4)
        {
            F4 sv;
            std::memcpy(&sv, c.S + i, 16);
            F4 A = Pv + Mv * sv;
            if (FM)
            {
                F4 fv;
                std::memcpy(&fv, c.fm + i, 16);
                A += fv * lenv;
            }
            const I4 jf = __builtin_convertvector(A, I4);
            const F4 t = A - __builtin_convertvector(jf, F4);
            const I4 j = jf & maskv;
            const F4 qa0 = loadPairs(fa + j[0], fa + j[1]), qa1 = loadPairs(fa + j[2], fa + j[3]);
            const F4 qb0 = loadPairs(fb + j[0], fb + j[1]), qb1 = loadPairs(fb + j[2], fb + j[3]);
            const F4 a0 = __builtin_shufflevector(qa0, qa1, 0, 2, 4, 6), a1 = __builtin_shufflevector(qa0, qa1, 1, 3, 5, 7);
            const F4 b0 = __builtin_shufflevector(qb0, qb1, 0, 2, 4, 6), b1 = __builtin_shufflevector(qb0, qb1, 1, 3, 5, 7);
            const F4 va = a0 + t * (a1 - a0), vb = b0 + t * (b1 - b0);
            const F4 y = va + wv * (vb - va);
            const F4 d = __builtin_shufflevector(splat(held), y, 0, 4, 5, 6);   // one sample late
            held = y[3];
            F4 ol, orr;
            std::memcpy(&ol, outL + i, 16);
            std::memcpy(&orr, outR + i, 16);
            ol += d * glv;
            orr += d * grv;
            std::memcpy(outL + i, &ol, 16);
            std::memcpy(outR + i, &orr, 16);
            if (Raw) std::memcpy(raw + i, &d, 16);
            wv += w4;
            glv += gl4;
            grv += gr4;
            lastA = A[3];
        }
        w = wv[0];
        gL = glv[0];
        gR = grv[0];
    }
    for (; i < n; ++i)
    {
        float A = P + M * c.S[i];
        if (FM) A += c.fm[i] * len;
        const int jf = (int)A;
        const float t = A - (float)jf;
        const int j = jf & mask;
        const float va = fa[j] + t * (fa[j + 1] - fa[j]);
        const float vb = fb[j] + t * (fb[j + 1] - fb[j]);
        const float y = va + w * (vb - va);
        outL[i] += held * gL;
        outR[i] += held * gR;
        if (Raw) raw[i] = held;
        held = y;
        lastA = A;
        w += dw;
        gL += dgL;
        gR += dgR;
    }
    // Phase for the next chunk, without the FM offset.
    float ph = (lastA - (FM && n > 0 ? c.fm[n - 1] * len : 0.0f)) / len;
    ph -= (float)(int)ph;
    st.phase = ph;
    st.held = held;
}

// renderPlainFixed for K copies in one pass: the copies share the phase advance, the frame
// pair and the weight, and their sum goes to the output once per four samples.
template <bool FM, int K>
inline void renderPlainSet(const OscChunk& c, CopyState* st, const CopySet& set, float* outL, float* outR)
{
    const int n = c.n;
    if (n < 4)
    {
        for (int k = 0; k < K; ++k)
        {
            const int idx = set.index[k];
            if (idx == 0 && set.raw != nullptr)
                renderPlainFixed<FM, true>(c, st[idx], set.mult[k], set.gL[k], set.dgL[k], set.gR[k], set.dgR[k], outL, outR, set.raw);
            else
                renderPlainFixed<FM, false>(c, st[idx], set.mult[k], set.gL[k], set.dgL[k], set.gR[k], set.dgR[k], outL, outR, nullptr);
        }
        return;
    }
    const LevelRef L = c.level[0];
    const float* fa = L.base + c.frame0 * L.stride;
    const float* fb = fa + L.stride;
    const float len = L.len;
    const I4 maskv = {(int)len - 1, (int)len - 1, (int)len - 1, (int)len - 1};
    const F4 iota = {0.0f, 1.0f, 2.0f, 3.0f}, lenv = splat(len);
    float* const raw = set.index[0] == 0 ? set.raw : nullptr;
    F4 P[K], M[K], glv[K], grv[K], gl4[K], gr4[K];
    float held[K], lastA[K];
    for (int k = 0; k < K; ++k)
    {
        const CopyState& s = st[set.index[k]];
        P[k] = splat(s.phase * len + (FM ? 2.0f * len : 0.0f));
        M[k] = splat(set.mult[k] * len);
        glv[k] = splat(set.gL[k]) + iota * splat(set.dgL[k]);
        grv[k] = splat(set.gR[k]) + iota * splat(set.dgR[k]);
        gl4[k] = splat(4.0f * set.dgL[k]);
        gr4[k] = splat(4.0f * set.dgR[k]);
        held[k] = s.held;
        lastA[k] = P[k][0];
    }
    F4 wv = splat(c.w0) + iota * splat(c.dw);
    const F4 w4 = splat(4.0f * c.dw);
    int i = 0;
    for (; i + 4 <= n; i += 4)
    {
        F4 sv;
        std::memcpy(&sv, c.S + i, 16);
        F4 fv = splat(0.0f);
        if (FM)
        {
            std::memcpy(&fv, c.fm + i, 16);
            fv *= lenv;
        }
        F4 accL = splat(0.0f), accR = splat(0.0f);
        for (int k = 0; k < K; ++k)
        {
            F4 A = P[k] + M[k] * sv;
            if (FM) A += fv;
            const I4 jf = __builtin_convertvector(A, I4);
            const F4 t = A - __builtin_convertvector(jf, F4);
            const I4 j = jf & maskv;
            const F4 qa0 = loadPairs(fa + j[0], fa + j[1]), qa1 = loadPairs(fa + j[2], fa + j[3]);
            const F4 qb0 = loadPairs(fb + j[0], fb + j[1]), qb1 = loadPairs(fb + j[2], fb + j[3]);
            const F4 a0 = __builtin_shufflevector(qa0, qa1, 0, 2, 4, 6), a1 = __builtin_shufflevector(qa0, qa1, 1, 3, 5, 7);
            const F4 b0 = __builtin_shufflevector(qb0, qb1, 0, 2, 4, 6), b1 = __builtin_shufflevector(qb0, qb1, 1, 3, 5, 7);
            const F4 va = a0 + t * (a1 - a0), vb = b0 + t * (b1 - b0);
            const F4 y = va + wv * (vb - va);
            const F4 d = __builtin_shufflevector(splat(held[k]), y, 0, 4, 5, 6);   // one sample late
            held[k] = y[3];
            lastA[k] = A[3];
            if (k == 0 && raw != nullptr) std::memcpy(raw + i, &d, 16);
            accL += d * glv[k];
            accR += d * grv[k];
            glv[k] += gl4[k];
            grv[k] += gr4[k];
        }
        F4 ol, orr;
        std::memcpy(&ol, outL + i, 16);
        std::memcpy(&orr, outR + i, 16);
        ol += accL;
        orr += accR;
        std::memcpy(outL + i, &ol, 16);
        std::memcpy(outR + i, &orr, 16);
        wv += w4;
    }
    for (int k = 0; k < K; ++k)
    {
        // The last (n mod 4) samples one copy at a time, then the phase for the next chunk.
        const int mask = (int)len - 1;
        float w = wv[0], gL = glv[k][0], gR = grv[k][0], h = held[k], A = lastA[k];
        for (int q = i; q < n; ++q)
        {
            A = P[k][0] + M[k][0] * c.S[q];
            if (FM) A += c.fm[q] * len;
            const int jf = (int)A;
            const float t = A - (float)jf;
            const int j = jf & mask;
            const float va = fa[j] + t * (fa[j + 1] - fa[j]);
            const float vb = fb[j] + t * (fb[j + 1] - fb[j]);
            const float y = va + w * (vb - va);
            outL[q] += h * gL;
            outR[q] += h * gR;
            if (k == 0 && raw != nullptr) raw[q] = h;
            h = y;
            w += c.dw;
            gL += set.dgL[k];
            gR += set.dgR[k];
        }
        CopyState& s = st[set.index[k]];
        float ph = (A - (FM ? c.fm[n - 1] * len : 0.0f)) / len;
        ph -= (float)(int)ph;
        s.phase = ph;
        s.held = h;
    }
}

template <bool FM>
inline void renderPlainCopies(const OscChunk& c, CopyState* st, const CopySet& set, float* outL, float* outR)
{
    switch (set.count)
    {
        case 1: renderPlainSet<FM, 1>(c, st, set, outL, outR); break;
        case 2: renderPlainSet<FM, 2>(c, st, set, outL, outR); break;
        case 3: renderPlainSet<FM, 3>(c, st, set, outL, outR); break;
        case 4: renderPlainSet<FM, 4>(c, st, set, outL, outR); break;
        default: break;
    }
}

inline OscKernel plainFixedKernel(bool fm) { return fm ? renderPlainCopies<true> : renderPlainCopies<false>; }

// Four reads of a frame pair (rows fa + base and fa + base + stride) at positions p (0..1), each
// crossfaded by w: the read of renderCopy, one lane per sample.
inline F4 readFour(const float* fa, F4 p, F4 len, I4 mask, I4 base, I4 stride, F4 w)
{
    const F4 x = p * len;
    const I4 jf = __builtin_convertvector(x, I4);
    const F4 t = x - __builtin_convertvector(jf, F4);
    const I4 ja = (jf & mask) + base, jb = ja + stride;
    const F4 qa0 = loadPairs(fa + ja[0], fa + ja[1]), qa1 = loadPairs(fa + ja[2], fa + ja[3]);
    const F4 qb0 = loadPairs(fa + jb[0], fa + jb[1]), qb1 = loadPairs(fa + jb[2], fa + jb[3]);
    const F4 a0 = __builtin_shufflevector(qa0, qa1, 0, 2, 4, 6), a1 = __builtin_shufflevector(qa0, qa1, 1, 3, 5, 7);
    const F4 b0 = __builtin_shufflevector(qb0, qb1, 0, 2, 4, 6), b1 = __builtin_shufflevector(qb0, qb1, 1, 3, 5, 7);
    const F4 va = a0 + t * (a1 - a0), vb = b0 + t * (b1 - b0);
    return va + w * (vb - va);
}

// renderCopy written for speed, for n a multiple of 4 (the caller checks): four samples at a
// time for all the copies in one pass, the same arithmetic as renderCopy. The frame pair is
// either fixed for the chunk (Frames false) or read per sample from c.frame / c.weight. The
// rare samples where the warped phase steps get their polyBLEP in a scalar fix-up, exactly as
// renderCopy computes it.
template <int Mode, bool FM, int K, bool Frames>
inline void renderWarpSet(const OscChunk& c, CopyState* st, const CopySet& set, float* outL, float* outR)
{
    const int n = c.n;
    const LevelRef L0 = c.level[0], L1 = c.level[1];
    const int frame0 = Frames ? 0 : c.frame0;
    const float* const fa = L0.base + frame0 * L0.stride;     // reads index from here
    // Bend's second segment reads level[1]: its offset from fa, stride, length and mask.
    const int off1 = Mode == kBend ? (int)((L1.base + frame0 * L1.stride) - fa) : 0;
    const I4 strideA = {L0.stride, L0.stride, L0.stride, L0.stride};
    const I4 strideB = {L1.stride, L1.stride, L1.stride, L1.stride};
    const I4 offB = {off1, off1, off1, off1};
    const int mask0 = (int)L0.len - 1, mask1 = (int)L1.len - 1;
    const I4 maskA = {mask0, mask0, mask0, mask0}, maskB = {mask1, mask1, mask1, mask1};
    const F4 lenA = splat(L0.len), lenB = splat(L1.len);
    const F4 iota = {0.0f, 1.0f, 2.0f, 3.0f}, zero = splat(0.0f), one = splat(1.0f);
    const I4 izero = {0, 0, 0, 0};
    float* const raw = set.index[0] == 0 ? set.raw : nullptr;

    F4 P[K], M[K], glv[K], grv[K], gl4[K], gr4[K];
    float held[K], prevA[K], last[K], invM[K];
    int prevK[K], tread[K];
    for (int k = 0; k < K; ++k)
    {
        const CopyState& s = st[set.index[k]];
        P[k] = splat(s.phase);
        M[k] = splat(set.mult[k]);
        glv[k] = splat(set.gL[k]) + iota * splat(set.dgL[k]);
        grv[k] = splat(set.gR[k]) + iota * splat(set.dgR[k]);
        gl4[k] = splat(4.0f * set.dgL[k]);
        gr4[k] = splat(4.0f * set.dgR[k]);
        held[k] = s.held;
        prevA[k] = s.phase;
        prevK[k] = 0;
        tread[k] = s.tread;
        last[k] = s.last;
        invM[k] = Mode == kCrush ? 1.0f / set.mult[k] : 0.0f;
    }
    F4 wv = splat(c.w0) + iota * splat(c.dw);
    const F4 w4 = splat(4.0f * c.dw);
    I4 frA = izero, frB = izero;     // per-sample frame offsets (Frames)
    F4 cv[4];
    F4 c4[4];
    for (int q = 0; q < 4; ++q)
    {
        cv[q] = splat(c.c[q]) + iota * splat(c.dc[q]);
        c4[q] = splat(4.0f * c.dc[q]);
    }

    for (int i = 0; i < n; i += 4)
    {
        F4 sv;
        std::memcpy(&sv, c.S + i, 16);
        F4 offv = zero;
        if (FM)
        {
            std::memcpy(&offv, c.fm + i, 16);
            offv += splat(8.0f);
        }
        if (Frames)
        {
            I4 fr;
            std::memcpy(&fr, c.frame + i, 16);
            std::memcpy(&wv, c.weight + i, 16);
            frA = fr * strideA;
            frB = fr * strideB;
        }
        // Crush: 1 / treads per cycle for the tread starts.
        const F4 invC0 = cv[2];
        // Crush: 1 / the fundamental's advance per sample (each copy's is that over its mult).
        F4 invDS = zero;
        if (Mode == kCrush)
        {
            const F4 dS = sv - __builtin_shufflevector(splat(i == 0 ? 0.0f : c.S[i - 1]), sv, 0, 4, 5, 6);
            invDS = recip(dS);
        }
        F4 accL = zero, accR = zero;
        for (int k = 0; k < K; ++k)
        {
            const F4 A = P[k] + M[k] * sv;
            const I4 ka = __builtin_convertvector(A, I4);
            const F4 ph = A - __builtin_convertvector(ka, F4);
            // The phase only rises inside a chunk, so a step happened in these four samples
            // exactly when the cycle count (or Crush's tread) at the last one has moved on.
            bool event = ka[3] != prevK[k];
            // Bend's knee and Mirror's fold: the phase crossed c0 inside a cycle.
            I4 cross = izero;
            if (Mode == kBend || Mode == kMirror)
            {
                const F4 phPrev = __builtin_shufflevector(splat(prevA[k] - (float)prevK[k]), ph, 0, 4, 5, 6);
                const I4 kaPrev = __builtin_shufflevector(I4{prevK[k], 0, 0, 0}, ka, 0, 4, 5, 6);
                cross = (ph >= cv[0]) & (phPrev < cv[0]) & (ka == kaPrev);
                event = event || (cross[0] | cross[1] | cross[2] | cross[3]) != 0;
            }

            // The warped read position, 0..1, and (Bend) which segment.
            F4 p;
            I4 second = izero;
            I4 kc = izero;
            F4 qv = zero;
            if (Mode == kPlain) p = ph;
            else if (Mode == kSync)
            {
                p = ph * cv[0];
                p -= __builtin_convertvector(__builtin_convertvector(p, I4), F4);
            }
            else if (Mode == kMirror)
            {
                const I4 before = ph < cv[0];
                const F4 back = splat(2.0f) * cv[0] - ph;
                p = (F4)(((I4)ph & before) | ((I4)back & ~before));
            }
            else if (Mode == kCrush)
            {
                kc = __builtin_convertvector(ph * cv[0], I4);
                qv = __builtin_convertvector(kc, F4) * invC0;
                p = ph - cv[1] * (ph - qv);
            }
            else   // kBend
            {
                const I4 first = ph < cv[0];
                second = ~first;
                const F4 p1 = ph * cv[1], p2 = ph * cv[2] + cv[3];
                p = (F4)(((I4)p1 & first) | ((I4)p2 & second));
                if (!FM) p = (F4)((I4)p & (I4)(p < one));      // p < 1 ? p : 0
            }
            if (FM)
            {
                p += offv;
                p -= __builtin_convertvector(__builtin_convertvector(p, I4), F4);
            }

            // Read the frame pair at p.
            F4 lenv = lenA;
            I4 maskv = maskA, strv = strideA, base = frA;
            if (Mode == kBend)
            {
                lenv = (F4)(((I4)lenA & ~second) | ((I4)lenB & second));
                maskv = (maskA & ~second) | (maskB & second);
                strv = (strideA & ~second) | (strideB & second);
                base = (frA & ~second) | ((offB + frB) & second);
            }
            F4 y = readFour(fa, p, lenv, maskv, base, strv, wv);
            F4 d = __builtin_shufflevector(splat(held[k]), y, 0, 4, 5, 6);   // one sample late
            const float raw3 = y[3];

            // Crush's tread edges (not at a cycle's end) come as often as every other sample:
            // their steps go in all four lanes at once, without branches (as renderCopy).
            if (Mode == kCrush)
            {
                const I4 kaPrev = __builtin_shufflevector(I4{prevK[k], 0, 0, 0}, ka, 0, 4, 5, 6);
                const I4 kcPrev = __builtin_shufflevector(I4{tread[k], 0, 0, 0}, kc, 0, 4, 5, 6);
                const I4 edge = (kc != kcPrev) & (ka == kaPrev);
                const F4 dv = A - __builtin_shufflevector(splat(prevA[k]), A, 0, 4, 5, 6);
                const F4 c0 = cv[0], c1 = cv[1];
                F4 jump;
                if (FM)
                {
                    // Phase modulation moves the read too, so the two reads around the edge.
                    F4 pa = qv + offv, pb = qv - c1 * invC0;
                    pb = pb + (F4)((I4)one & (pb < zero));
                    pb += offv;
                    pa -= __builtin_convertvector(__builtin_convertvector(pa, I4), F4);
                    pb -= __builtin_convertvector(__builtin_convertvector(pb, I4), F4);
                    jump = readFour(fa, pa, lenA, maskA, frA, strideA, wv) - readFour(fa, pb, lenA, maskA, frA, strideA, wv);
                }
                else
                {
                    const F4 yPrev = __builtin_shufflevector(splat(last[k]), y, 0, 4, 5, 6);
                    jump = (y - yPrev) * c1 * recip(c1 + (one - c1) * dv * c0);
                }
                const F4 after = vmin(vmax((ph - qv) * invDS * splat(invM[k]), zero), one), tb = one - after;
                const F4 h = splat(0.5f) * jump;
                y -= (F4)((I4)(h * tb * tb) & edge);
                d = __builtin_shufflevector(splat(held[k]), y, 0, 4, 5, 6) + (F4)((I4)(h * after * after) & edge);
            }

            if (Mode != kPlain && event)
            {
                // The steps and corners, as renderCopy: half before, half after, by where they fell.
                float ys[5] = {d[0], d[1], d[2], d[3], y[3]};
                for (int m = 0; m < 4; ++m)
                {
                    const bool wrapped = ka[m] != (m == 0 ? prevK[k] : ka[m - 1]);
                    const bool crossed = (Mode == kBend || Mode == kMirror) && !wrapped && cross[m] != 0;
                    if (!wrapped && !crossed) continue;
                    const float a = A[m], pr = m == 0 ? prevA[k] : A[m - 1];
                    const float dd = a - pr, phm = ph[m], w = wv[m], c0 = cv[0][m], c1 = cv[1][m];
                    const float off = FM ? offv[m] : 0.0f;
                    const int fr = Frames ? c.frame[i + m] : c.frame0;
                    float after = clampf((crossed ? phm - c0 : phm) / dd, 0.0f, 1.0f), jump = 0.0f, kink = 0.0f;
                    if (Mode == kBend)
                    {
                        const float c2 = cv[2][m], at = crossed ? 0.5f : 0.0f, pa = FM ? wrap01(at + off) : at;
                        const float pb = FM ? wrap01((crossed ? 0.5f : 1.0f) + off) : (crossed ? 0.5f : 0.0f);
                        const float v1 = c1 * dd, v2 = c2 * dd;
                        jump = crossed ? readTable(L1, fr, w, pa) - readTable(L0, fr, w, pb)
                                       : readTable(L0, fr, w, pa) - readTable(L1, fr, w, pb);
                        kink = crossed ? stepAlong(L1, fr, w, pa, v2) + stepAlong(L0, fr, w, pb, -v1)
                                       : stepAlong(L0, fr, w, pa, v1) + stepAlong(L1, fr, w, pb, -v2);
                    }
                    else if (Mode == kSync)
                    {
                        const float pb = FM ? wrap01(c0 + off) : wrap01(c0), pa = FM ? wrap01(off) : 0.0f;
                        jump = readTable(L0, fr, w, pa) - readTable(L0, fr, w, pb);
                        kink = stepAlong(L0, fr, w, pa, c0 * dd) + stepAlong(L0, fr, w, pb, -c0 * dd);
                    }
                    else if (Mode == kMirror)
                    {
                        if (crossed)
                            kink = 2.0f * stepAlong(L0, fr, w, FM ? wrap01(c0 + off) : c0, -dd);
                        else
                        {
                            const float pb = FM ? wrap01(2.0f * c0 - 1.0f + off) : 2.0f * c0 - 1.0f;
                            const float pa = FM ? wrap01(off) : 0.0f;
                            jump = readTable(L0, fr, w, pa) - readTable(L0, fr, w, pb);
                            kink = stepAlong(L0, fr, w, pa, dd) + stepAlong(L0, fr, w, pb, dd);
                        }
                    }
                    else                // kCrush, the cycle's end
                    {
                        const float lastQ = (float)(int)(c0 - 1.0e-4f) * cv[2][m];
                        float pb = 1.0f - c1 * (1.0f - lastQ);
                        pb = pb >= 1.0f ? pb - 1.0f : pb;
                        const float pa = FM ? wrap01(off) : 0.0f;
                        if (FM) pb = wrap01(pb + off);
                        jump = readTable(L0, fr, w, pa) - readTable(L0, fr, w, pb);
                    }
                    const float h = 0.5f * jump, r = kink * (1.0f / 6.0f), tb = 1.0f - after;
                    ys[m] += (h + r * after) * after * after;
                    ys[m + 1] += (r * tb - h) * tb * tb;
                }
                std::memcpy(&d, ys, 16);
                y[3] = ys[4];
            }
            held[k] = y[3];
            prevA[k] = A[3];
            prevK[k] = ka[3];
            if (Mode == kCrush) { tread[k] = kc[3]; last[k] = raw3; }
            if (k == 0 && raw != nullptr) std::memcpy(raw + i, &d, 16);
            accL += d * glv[k];
            accR += d * grv[k];
            glv[k] += gl4[k];
            grv[k] += gr4[k];
        }
        F4 ol, orr;
        std::memcpy(&ol, outL + i, 16);
        std::memcpy(&orr, outR + i, 16);
        ol += accL;
        orr += accR;
        std::memcpy(outL + i, &ol, 16);
        std::memcpy(outR + i, &orr, 16);
        if (!Frames) wv += w4;
        for (int q = 0; q < 4; ++q) cv[q] += c4[q];
    }
    for (int k = 0; k < K; ++k)
    {
        CopyState& s = st[set.index[k]];
        s.phase = prevA[k] - (float)prevK[k];
        s.held = held[k];
        if (Mode == kCrush) { s.tread = tread[k]; s.last = last[k]; }
    }
}

template <int Mode, bool FM, bool Frames>
inline void renderWarpCopies(const OscChunk& c, CopyState* st, const CopySet& set, float* outL, float* outR)
{
    switch (set.count)
    {
        case 1: renderWarpSet<Mode, FM, 1, Frames>(c, st, set, outL, outR); break;
        case 2: renderWarpSet<Mode, FM, 2, Frames>(c, st, set, outL, outR); break;
        case 3: renderWarpSet<Mode, FM, 3, Frames>(c, st, set, outL, outR); break;
        case 4: renderWarpSet<Mode, FM, 4, Frames>(c, st, set, outL, outR); break;
        default: break;
    }
}

template <bool Frames>
inline OscKernel vectorKernelFor(int mode, bool fm)
{
    switch (mode)
    {
        case kBend: return fm ? renderWarpCopies<kBend, true, Frames> : renderWarpCopies<kBend, false, Frames>;
        case kSync: return fm ? renderWarpCopies<kSync, true, Frames> : renderWarpCopies<kSync, false, Frames>;
        case kMirror: return fm ? renderWarpCopies<kMirror, true, Frames> : renderWarpCopies<kMirror, false, Frames>;
        case kCrush: return fm ? renderWarpCopies<kCrush, true, Frames> : renderWarpCopies<kCrush, false, Frames>;
        default: return fm ? renderWarpCopies<kPlain, true, Frames> : renderWarpCopies<kPlain, false, Frames>;
    }
}

// The kernel for one oscillator variant's chunk: the plain fixed-frame read for any n; the
// four-at-a-time kernels when n is a multiple of 4; else (a chunk cut short by a MIDI event)
// the sample-by-sample one, which needs the frames per sample (frameArrays).
inline OscKernel chooseKernel(int mode, bool fm, bool fixed, int n, bool& needFrameArrays)
{
    needFrameArrays = false;
    if (fixed && mode == kPlain) return plainFixedKernel(fm);
    if ((n & 3) == 0) return fixed ? vectorKernelFor<false>(mode, fm) : vectorKernelFor<true>(mode, fm);
    needFrameArrays = true;
    return oscKernel(mode, fm);
}

// tan(pi fc / sr) against log2(fc), 64 points per octave from 10 Hz, so a moving cutoff costs a
// lookup instead of exp2 + tan (linear interpolation error below 0.01 %). fc stops at 0.45 sr.
struct TanTable
{
    static constexpr int kPerOctave = 64;
    static constexpr int kSize = kPerOctave * 13 + 2;    // 10 Hz .. 81 kHz
    float g[kSize];
    float maxIndex = 0.0f;

    void prepare(float sampleRate)
    {
        const float top = 0.45f * sampleRate;
        maxIndex = std::fmin((float)(kSize - 2), std::log2(top / 10.0f) * kPerOctave);
        for (int i = 0; i < kSize; ++i)
        {
            const double fc = std::fmin(10.0 * std::exp2((double)i / kPerOctave), (double)top);
            g[i] = (float)std::tan(3.14159265358979 * fc / sampleRate);
        }
    }
    // log2 of the cutoff in Hz
    float lookup(float log2Hz) const
    {
        const float x = clampf((log2Hz - 3.32192809f) * kPerOctave, 0.0f, maxIndex);
        const int i = (int)x;
        return g[i] + (x - (float)i) * (g[i + 1] - g[i]);
    }
    // The same for four cutoffs.
    F4 lookup4(F4 log2Hz) const
    {
        const F4 x = vmin(vmax((log2Hz - splat(3.32192809f)) * splat((float)kPerOctave), splat(0.0f)), splat(maxIndex));
        const I4 i = __builtin_convertvector(x, I4);
        const F4 t = x - __builtin_convertvector(i, F4);
        const F4 q0 = loadPairs(g + i[0], g + i[1]), q1 = loadPairs(g + i[2], g + i[3]);
        const F4 a = __builtin_shufflevector(q0, q1, 0, 2, 4, 6), b = __builtin_shufflevector(q0, q1, 1, 3, 5, 7);
        return a + t * (b - a);
    }
};

// ---------------------------------------------------------------------------------------------
// The voice filters: four voices to a vector, two vectors for eight voices. Per lane a TPT
// state-variable filter (stage 1, resonance from the panel) feeding a second one held at
// Q 0.707 (stage 2), so LP 24 is stage 2's low pass and every other type is a mix of stage 1's
// outputs. Drive saturates the input; a soft clip on stage 1's band output bounds it at any
// resonance.
// ---------------------------------------------------------------------------------------------


// u - (4/27) u^3 on [-1.5, 1.5] (slope 0 at the ends, peak 1), scaled to the level c: with
// u = x / c that is x (1 - k x^2), k = 4 / (27 c^2), clamped at lim = 1.5 c. Written without
// the division and rescale it is three steps shorter, and in the filter it sits inside the
// recursion, where every step is latency.
inline F4 softClip(F4 x, F4 lim, F4 k)
{
    x = vmax(vmin(x, lim), -lim);
    return x - (k * x) * (x * x);
}

struct FilterLanes
{
    // Written by the voices for one chunk, per lane ([lane][sample]): the mixer's output (a
    // voice's oscillators add into it directly) and, only when an audio-rate source drives the
    // cutoff or the amp, the cutoff and amp per sample.
    alignas(16) float inL[4][kChunk], inR[4][kChunk];
    alignas(16) float g[4][kChunk], ampL[4][kChunk], ampR[4][kChunk];
    // Otherwise ramps, per lane: value at sample 0 and step per sample. k (stage 1 damping,
    // 1 / Q) always ramps. c1 and c2, the two stages' 1 / (1 + g (g + k)), ramp between their
    // exact values at the chunk ends instead of a division per sample (the cutoff and damping
    // themselves ramp linearly, so the exact values in between are a smooth curve the ramp
    // follows to well under 0.1 % at the fastest filter envelope).
    alignas(16) float g0[4], dg[4], k0[4], dk[4], aL0[4], daL[4], aR0[4], daR[4];
    alignas(16) float c10[4], dc1[4], c20[4], dc2[4];
    bool lane[4] = {false, false, false, false};
    // A lane whose cutoff or damping moves too far in one chunk for the c1/c2 ramps to follow
    // (a ratio past kExactRatio): that chunk computes them exactly per sample instead. A ramped
    // c1 above the exact value is a loop gain above 1, and a jump of octaves in one chunk (a
    // fast envelope, a source stepping at a note) once made the filter run away.
    bool exact[4] = {false, false, false, false};
    // State
    F4 s1L = splat(0), s2L = splat(0), s1R = splat(0), s2R = splat(0);
    F4 t1L = splat(0), t2L = splat(0), t1R = splat(0), t2R = splat(0);

    FilterLanes() { clearInputs(); }

    void clearLane(int l)
    {
        s1L[l] = s2L[l] = s1R[l] = s2R[l] = 0.0f;
        t1L[l] = t2L[l] = t1R[l] = t2R[l] = 0.0f;
    }
    // A lane with no voice: silent input, zero amp, its filter at rest.
    void silenceLane(int l)
    {
        clearLane(l);
        for (int i = 0; i < kChunk; ++i) inL[l][i] = inR[l][i] = g[l][i] = ampL[l][i] = ampR[l][i] = 0.0f;
        g0[l] = dg[l] = dk[l] = aL0[l] = daL[l] = aR0[l] = daR[l] = dc1[l] = dc2[l] = 0.0f;
        k0[l] = 2.0f;
        c10[l] = c20[l] = 1.0f;
        exact[l] = false;
    }
    void clearInputs()
    {
        for (int l = 0; l < 4; ++l) silenceLane(l);
    }
    bool any() const { return lane[0] || lane[1] || lane[2] || lane[3]; }
    bool anyExact() const { return exact[0] || exact[1] || exact[2] || exact[3]; }

    // Stage 1's and stage 2's 1 / (1 + g (g + k)) for one lane's ramp: cutoff g and damping k at
    // the chunk's start (s) and end (e).
    void setRamps(int l, float inv, float gs, float ge, float ks, float ke)   // inv = 1 / chunk length
    {
        const float c1s = 1.0f / (1.0f + gs * (gs + ks)), c1e = 1.0f / (1.0f + ge * (ge + ke));
        const float c2s = 1.0f / (1.0f + gs * (gs + kQ2)), c2e = 1.0f / (1.0f + ge * (ge + kQ2));
        dg[l] = (ge - gs) * inv;
        g0[l] = gs + dg[l];
        dk[l] = (ke - ks) * inv;
        k0[l] = ks + dk[l];
        dc1[l] = (c1e - c1s) * inv;
        c10[l] = c1s + dc1[l];
        dc2[l] = (c2e - c2s) * inv;
        c20[l] = c2s + dc2[l];
        exact[l] = ge > kExactRatio * gs || gs > kExactRatio * ge || std::fabs(ke - ks) > 0.25f;
    }
    static constexpr float kQ2 = 1.41421356f;   // stage 2's damping (Q 0.707)
    static constexpr float kExactRatio = 1.25f; // a quarter more cutoff in a chunk (about a third of an octave)

    // Level at which stage 1's band output is bounded. Far above the band level any normal
    // patch reaches (it is the input times Q at the cutoff), so it only acts near
    // self-oscillation and when Drive pushes a resonant peak.
    static constexpr float kClip = 3.0f;

    // Runs the groups given (1 or 2) over n samples, adding the sum of every lane into outL/outR.
    // The groups go through the same loop so their recursions (a chain of about 25 cycles per
    // sample by instruction latencies, most of it the band clip) overlap instead of queueing.
    // type: one of the five (0 LP24, 1 LP12, 2 BP, 3 HP, 4 Notch) or -1 for a crossfade with the
    // weights w0 (sample 0) and dw (per sample). arrays: per-sample cutoff and amp.
    // Drive gain and the gain after it ramp likewise.
    // mode: 0 ramps, 1 per-sample arrays (arrays), 2 ramped cutoff with exact c1/c2 (exact).
    static void process(FilterLanes* const* groups, int count, int n, int type, bool arrays, bool exact,
                        const float* w0, const float* dw, float drive0, float dDrive, float post0, float dPost,
                        float* outL, float* outR)
    {
        const int mode = arrays ? 1 : (exact ? 2 : 0);
        if (count == 3) dispatch<3>(groups, n, type, mode, w0, dw, drive0, dDrive, post0, dPost, outL, outR);
        else if (count == 2) dispatch<2>(groups, n, type, mode, w0, dw, drive0, dDrive, post0, dPost, outL, outR);
        else if (count == 1) dispatch<1>(groups, n, type, mode, w0, dw, drive0, dDrive, post0, dPost, outL, outR);
    }

private:
    static F4 load(const float* p) { F4 v; std::memcpy(&v, p, 16); return v; }

    template <int Type, int G>
    static void byMode(FilterLanes* const* f, int n, int mode, const float* w0, const float* dw, float d0, float dd,
                       float p0, float dp, float* oL, float* oR)
    {
        if (mode == 1) run<Type, 1, G>(f, n, w0, dw, d0, dd, p0, dp, oL, oR);
        else if (mode == 2) run<Type, 2, G>(f, n, w0, dw, d0, dd, p0, dp, oL, oR);
        else run<Type, 0, G>(f, n, w0, dw, d0, dd, p0, dp, oL, oR);
    }

    template <int G>
    static void dispatch(FilterLanes* const* f, int n, int type, int mode, const float* w0, const float* dw, float d0,
                         float dd, float p0, float dp, float* oL, float* oR)
    {
        switch (type)
        {
            case 0: byMode<0, G>(f, n, mode, w0, dw, d0, dd, p0, dp, oL, oR); break;
            case 1: byMode<1, G>(f, n, mode, w0, dw, d0, dd, p0, dp, oL, oR); break;
            case 2: byMode<2, G>(f, n, mode, w0, dw, d0, dd, p0, dp, oL, oR); break;
            case 3: byMode<3, G>(f, n, mode, w0, dw, d0, dd, p0, dp, oL, oR); break;
            case 4: byMode<4, G>(f, n, mode, w0, dw, d0, dd, p0, dp, oL, oR); break;
            default: byMode<-1, G>(f, n, mode, w0, dw, d0, dd, p0, dp, oL, oR); break;
        }
    }

    template <int Type, int Mode, int G>
    static void run(FilterLanes* const* f, int n, const float* w0, const float* dw, float drive0, float dDrive, float post0,
                    float dPost, float* outL, float* outR)
    {
        constexpr bool Arrays = Mode == 1, Exact = Mode != 0;
        const F4 k2 = splat(kQ2);
        const F4 clipLim = splat(1.5f * kClip), clipK = splat(4.0f / (27.0f * kClip * kClip));
        const F4 driveLim = splat(1.5f), driveK = splat(4.0f / 27.0f);
        const F4 one = splat(1.0f), two = splat(2.0f);
        F4 a1L[G], a2L[G], a1R[G], a2R[G], b1L[G], b2L[G], b1R[G], b2R[G];
        F4 gR[G], kR[G], aLR[G], aRR[G], dgv[G], dkv[G], daLv[G], daRv[G], c1R[G], c2R[G], dc1v[G], dc2v[G];
        // The inputs (and the per-sample cutoff and amps), turned from [lane][sample] to
        // [sample][lane] four samples at a time.
        F4 xinL[G][kChunk], xinR[G][kChunk];
        F4 xg[Arrays ? G : 1][kChunk], xaL[Arrays ? G : 1][kChunk], xaR[Arrays ? G : 1][kChunk];
        for (int q = 0; q < G; ++q)
        {
            const FilterLanes& l = *f[q];
            a1L[q] = l.s1L; a2L[q] = l.s2L; a1R[q] = l.s1R; a2R[q] = l.s2R;
            b1L[q] = l.t1L; b2L[q] = l.t2L; b1R[q] = l.t1R; b2R[q] = l.t2R;
            gR[q] = load(l.g0); kR[q] = load(l.k0); aLR[q] = load(l.aL0); aRR[q] = load(l.aR0);
            dgv[q] = load(l.dg); dkv[q] = load(l.dk); daLv[q] = load(l.daL); daRv[q] = load(l.daR);
            c1R[q] = load(l.c10); c2R[q] = load(l.c20); dc1v[q] = load(l.dc1); dc2v[q] = load(l.dc2);
            transpose(l.inL, xinL[q], n);
            transpose(l.inR, xinR[q], n);
            if (Arrays)
            {
                transpose(l.g, xg[q], n);
                transpose(l.ampL, xaL[q], n);
                transpose(l.ampR, xaR[q], n);
            }
        }
        float m[5] = {w0[0], w0[1], w0[2], w0[3], w0[4]};
        float drive = drive0, post = post0;
        F4 accL[kChunk], accR[kChunk];
        for (int i = 0; i < n; ++i)
        {
            const F4 dgn = splat(drive), pg = splat(post);
            F4 sumL = splat(0.0f), sumR = splat(0.0f);
            // Unrolled: 3 % less CPU on the default program (measured; LP 24 unchanged).
#pragma clang loop unroll(full)
            for (int q = 0; q < G; ++q)
            {
                const F4 gi = Arrays ? xg[q][i] : gR[q];
                const F4 k1 = kR[q];
                const F4 xL = softClip(xinL[q][i] * dgn, driveLim, driveK) * pg;
                const F4 xR = softClip(xinR[q][i] * dgn, driveLim, driveK) * pg;
                const F4 c1 = Exact ? recip(one + gi * (gi + k1)) : c1R[q];
                const F4 gc1 = gi * c1, g2 = gi + gi;

                // stage 1, left and right. The state after the sample is a2 + 2 g v1 (= 2 low -
                // a2) in one step, so the recursion through a2 does not wait for low.
                F4 v3 = xL - a2L[q];
                F4 v1 = softClip(c1 * a1L[q] + gc1 * v3, clipLim, clipK);
                const F4 lowL = a2L[q] + gi * v1;
                a1L[q] = two * v1 - a1L[q];
                a2L[q] = a2L[q] + g2 * v1;
                const F4 bandL = v1, highL = xL - k1 * v1 - lowL;
                v3 = xR - a2R[q];
                v1 = softClip(c1 * a1R[q] + gc1 * v3, clipLim, clipK);
                const F4 lowR = a2R[q] + gi * v1;
                a1R[q] = two * v1 - a1R[q];
                a2R[q] = a2R[q] + g2 * v1;
                const F4 bandR = v1, highR = xR - k1 * v1 - lowR;

                F4 yL, yR;
                if (Type == 0 || Type == -1)
                {
                    // stage 2 on stage 1's low pass
                    const F4 c2 = Exact ? recip(one + gi * (gi + k2)) : c2R[q];
                    const F4 gc2 = gi * c2;
                    F4 u3 = lowL - b2L[q];
                    F4 u1 = c2 * b1L[q] + gc2 * u3;
                    const F4 lp2L = b2L[q] + gi * u1;
                    b1L[q] = two * u1 - b1L[q];
                    b2L[q] = b2L[q] + g2 * u1;
                    u3 = lowR - b2R[q];
                    u1 = c2 * b1R[q] + gc2 * u3;
                    const F4 lp2R = b2R[q] + gi * u1;
                    b1R[q] = two * u1 - b1R[q];
                    b2R[q] = b2R[q] + g2 * u1;
                    if (Type == 0) { yL = lp2L; yR = lp2R; }
                    else
                    {
                        const F4 m0 = splat(m[0]), m1 = splat(m[1]), m2 = splat(m[2]) * k1, m3 = splat(m[3]), m4 = splat(m[4]);
                        yL = m0 * lp2L + m1 * lowL + m2 * bandL + m3 * highL + m4 * (lowL + highL);
                        yR = m0 * lp2R + m1 * lowR + m2 * bandR + m3 * highR + m4 * (lowR + highR);
                    }
                }
                else if (Type == 1) { yL = lowL; yR = lowR; }
                else if (Type == 2) { yL = k1 * bandL; yR = k1 * bandR; }
                else if (Type == 3) { yL = highL; yR = highR; }
                else { yL = lowL + highL; yR = lowR + highR; }
                sumL += yL * (Arrays ? xaL[q][i] : aLR[q]);
                sumR += yR * (Arrays ? xaR[q][i] : aRR[q]);
                if (!Arrays)
                {
                    gR[q] += dgv[q]; aLR[q] += daLv[q]; aRR[q] += daRv[q];
                    c1R[q] += dc1v[q]; c2R[q] += dc2v[q];
                }
                kR[q] += dkv[q];
            }
            accL[i] = sumL;
            accR[i] = sumR;
            if (Type == -1)
                for (int w = 0; w < 5; ++w) m[w] += dw[w];
            drive += dDrive;
            post += dPost;
        }
        // The lanes' sums, four samples at a time: [sample][lane] turned to [lane][sample] and
        // added, instead of a sum across each vector per sample.
        int i = 0;
        for (; i + 4 <= n; i += 4)
        {
            addLanes(accL + i, outL + i);
            addLanes(accR + i, outR + i);
        }
        for (; i < n; ++i)
        {
            outL[i] += (accL[i][0] + accL[i][1]) + (accL[i][2] + accL[i][3]);
            outR[i] += (accR[i][0] + accR[i][1]) + (accR[i][2] + accR[i][3]);
        }
        for (int q = 0; q < G; ++q)
        {
            FilterLanes& l = *f[q];
            l.s1L = flush(a1L[q]); l.s2L = flush(a2L[q]); l.s1R = flush(a1R[q]); l.s2R = flush(a2R[q]);
            if (Type == 0 || Type == -1)
            {
                l.t1L = flush(b1L[q]); l.t2L = flush(b2L[q]); l.t1R = flush(b1R[q]); l.t2R = flush(b2R[q]);
            }
            else
            {
                // Stage 2 rests while it is not heard and restarts from silence (under a crossfade).
                l.t1L = l.t2L = l.t1R = l.t2R = splat(0.0f);
            }
        }
    }

    // in[lane][sample] -> out[sample] = {lane 0..3}, for n samples (the rest of a 4-block is
    // read past n but never used).
    static void transpose(const float (*in)[kChunk], F4* out, int n)
    {
        for (int i = 0; i < n; i += 4)
        {
            const F4 r0 = load(in[0] + i), r1 = load(in[1] + i), r2 = load(in[2] + i), r3 = load(in[3] + i);
            const F4 t0 = __builtin_shufflevector(r0, r1, 0, 4, 1, 5), t1 = __builtin_shufflevector(r2, r3, 0, 4, 1, 5);
            const F4 t2 = __builtin_shufflevector(r0, r1, 2, 6, 3, 7), t3 = __builtin_shufflevector(r2, r3, 2, 6, 3, 7);
            out[i] = __builtin_shufflevector(t0, t1, 0, 1, 4, 5);
            out[i + 1] = __builtin_shufflevector(t0, t1, 2, 3, 6, 7);
            out[i + 2] = __builtin_shufflevector(t2, t3, 0, 1, 4, 5);
            out[i + 3] = __builtin_shufflevector(t2, t3, 2, 3, 6, 7);
        }
    }

    // out[0..3] += the sums of a[0..3]'s four lanes.
    static void addLanes(const F4* a, float* out)
    {
        const F4 t0 = __builtin_shufflevector(a[0], a[1], 0, 4, 1, 5), t1 = __builtin_shufflevector(a[2], a[3], 0, 4, 1, 5);
        const F4 t2 = __builtin_shufflevector(a[0], a[1], 2, 6, 3, 7), t3 = __builtin_shufflevector(a[2], a[3], 2, 6, 3, 7);
        const F4 s = (__builtin_shufflevector(t0, t1, 0, 1, 4, 5) + __builtin_shufflevector(t0, t1, 2, 3, 6, 7)) +
                     (__builtin_shufflevector(t2, t3, 0, 1, 4, 5) + __builtin_shufflevector(t2, t3, 2, 3, 6, 7));
        F4 o = load(out);
        o += s;
        std::memcpy(out, &o, 16);
    }

    static F4 flush(F4 x)
    {
        const F4 a = vmax(x, -x);
        const I4 keep = a > splat(1.0e-20f);
        return (F4)((I4)x & keep);
    }
};

} // namespace strata

#endif // STRATA_DSP_H
