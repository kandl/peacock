// mirage_dsp.h - Mirage's small building blocks around the shared analog core: an envelope
// whose lanes keep their own times, the LFOs, the smooth random sources and the ensemble.
//
// SPDX-License-Identifier: MIT
//
// The oscillators, filters, high pass and drift are peacock::analog's (shared/peacock/
// analog.h). What is here is what the core lacks:
//
//   LaneEnv     the core's RC ADSR (attack toward 1.3, decay toward Sustain - 0.1, release
//               toward -0.1, each arriving in its time), but with a time per lane, so Vintage can
//               give every voice card its own envelope speed. Stepped a chunk at a time.
//   Lfo         a control-rate LFO: Sine, Triangle, Saw, Square, S&H and Drift (Orbit's).
//   SmoothRand  Wander and Jitter: random targets after random holds through two one-poles
//               (Strata's).
//   Ensemble    the BBD chorus after the voices: I, II, I+II (the two-line chorus of the 80s
//               polys) and Drift (three slow, wandering lines, wide).
//
// Nothing here allocates outside prepare().

#ifndef MIRAGE_DSP_H
#define MIRAGE_DSP_H

#include "../../../shared/peacock/analog.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace mirage {

using peacock::analog::f8;
using peacock::analog::i8;
using peacock::analog::u8;
typedef f8 fv;
typedef i8 iv;
typedef u8 uv;

constexpr int kLanes = 8;
constexpr int kChunk = 16;

inline fv vf(float x) { return fv{} + x; }
inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
inline float hsum(fv v)
{
    typedef float f4 __attribute__((vector_size(16)));
    const f4 h = __builtin_shufflevector(v, v, 0, 1, 2, 3) + __builtin_shufflevector(v, v, 4, 5, 6, 7);
    return (h[0] + h[1]) + (h[2] + h[3]);
}

// ---------------------------------------------------------------------------------- LaneEnv

// One ADSR per lane. Times are per lane (a base time times each lane's factor); Sustain is one
// level for all. Advanced n samples per call: the pull toward the segment's target over n
// samples is 2^(L n), L = log2(left) / (time in samples), the core's segment() in log form.
struct LaneEnv
{
    static constexpr int32_t kIdle = 0, kAttack = 1, kDecay = 2, kSustain = 3, kRelease = 4;
    fv y{};
    iv stage{};

    void trigger(int l) { stage[l] = kAttack; }           // from wherever it is: no jump
    void release(int l) { if (stage[l] != kIdle) stage[l] = kRelease; }
    void clear(int l) { y[l] = 0.0f; stage[l] = kIdle; }
    bool idle(int l) const { return stage[l] == kIdle; }

    // Times in ms, sustain 0..1, scale: each lane's time factor, sr: samples per second.
    void set(float aMs, float dMs, float sus, float rMs, fv scale, float sr)
    {
        sus_ = sus;
        const fv inv = peacock::analog::rcp(scale * (0.001f * sr));
        la_ = seg(std::log2(0.3f / 1.3f) / aMs, inv);
        ld_ = seg(std::log2(0.1f / (1.1f - sus)) / dMs, inv);
        lr_ = seg(std::log2(0.1f / 1.1f) / rMs, inv);
        a16_ = pull(la_, kChunk);
        d16_ = pull(ld_, kChunk);
        r16_ = pull(lr_, kChunk);
    }

    void advance(int n)
    {
        const bool full = n == kChunk;
        const fv ca = full ? a16_ : pull(la_, n), cd = full ? d16_ : pull(ld_, n), cr = full ? r16_ : pull(lr_, n);
        const iv atk = stage == kAttack, dec = stage == kDecay, sus = stage == kSustain, rel = stage == kRelease;
        const fv target = atk != 0 ? vf(1.3f) : (dec != 0 ? vf(sus_ - 0.1f) : (sus != 0 ? vf(sus_) : vf(-0.1f)));
        const fv c = atk != 0 ? ca : ((dec | sus) != 0 ? cd : cr);
        fv ny = target + (y - target) * c;
        ny = stage == kIdle ? y : ny;
        const iv aDone = atk & (ny >= 1.0f), dDone = dec & (ny <= sus_), rDone = rel & (ny <= 0.0f);
        // Decay lands on Sustain only when it came down to it; raised above the level, the
        // sustain stage glides up from where it is.
        ny = aDone != 0 ? vf(1.0f) : (dDone != 0 ? (y >= sus_ ? vf(sus_) : ny) : (rDone != 0 ? vf(0.0f) : ny));
        stage = (aDone | dDone) != 0 ? (iv)(stage + 1) : (rDone != 0 ? iv{} : stage);
        y = ny;
    }

private:
    // log2 of the per-sample pull for each lane (a time under one sample is instant).
    static fv seg(float perMs, fv inv) { return peacock::analog::vmax(vf(perMs) * inv, vf(-60.0f)); }
    static fv pull(fv l, int n) { return peacock::analog::fastExp2(l * (float)n); }

    float sus_ = 1.0f;
    fv la_{}, ld_{}, lr_{}, a16_{}, d16_{}, r16_{};
};

// ---------------------------------------------------------------------------------- Lfo

enum LfoShape { kLfoSine = 0, kLfoTriangle, kLfoSaw, kLfoSquare, kLfoSH, kLfoDrift };

// sin(2 pi x) for x in [0, 1).
inline float sineTurns(float x)
{
    const float y = x < 0.25f ? 4.0f * x : (x < 0.75f ? 2.0f - 4.0f * x : 4.0f * x - 4.0f);
    const float y2 = y * y;
    return y * (1.5707910060882568f + y2 * (-0.645892858505249f + y2 * (0.0794343426823616f + y2 * -0.004333094693720341f)));
}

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

    float advance(double cycles, int shape)
    {
        phase += cycles;
        if (phase >= 1.0)
        {
            const double whole = std::floor(phase);
            phase -= whole;
            const int steps = whole > 4.0 ? 4 : (int)whole;
            for (int i = 0; i < steps; ++i) shift();
        }
        return value(shape);
    }

    // Lock to a phase computed elsewhere (tempo sync). A new cycle still draws a new point.
    float setPhase(double ph, int shape)
    {
        if (ph < phase - 0.5) shift();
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
                return clampf(v, -1.0f, 1.0f);
            }
        }
    }

private:
    void shift() { pts[0] = pts[1]; pts[1] = pts[2]; pts[2] = pts[3]; pts[3] = random(); }
};

// ---------------------------------------------------------------------------------- SmoothRand

// A new random target (-1..1) after a random hold, followed through two one-poles. Stepped once
// per chunk. Wander: 0.5..1.5 s holds, 250 ms poles; Jitter: 40..120 ms, 20 ms poles.
struct SmoothRand
{
    float target = 0.0f, y1 = 0.0f, y2 = 0.0f;
    int left = 0;

    template <typename Rand>
    float step(int n, int hold, int spread, float a, Rand&& rand01)
    {
        left -= n;
        if (left <= 0)
        {
            target = 2.0f * rand01() - 1.0f;
            left += hold + (int)(rand01() * (float)spread);
        }
        y1 += a * (target - y1);
        y2 += a * (y1 - y2);
        return y2;
    }
    // A note starts somewhere on the path, not at 0.
    template <typename Rand>
    void start(int hold, Rand&& rand01)
    {
        target = y1 = y2 = 2.0f * rand01() - 1.0f;
        left = (int)(rand01() * (float)hold);
    }
};

// ---------------------------------------------------------------------------------- Ensemble

enum EnsembleMode { kEnsOff = 0, kEnsI, kEnsII, kEnsI2, kEnsDrift, kNumEnsModes };

// The BBD ensemble after the voice sum, stereo in, stereo out.
//
//   I, II   one delay line per side, swept by one triangle LFO in antiphase (left rising while
//           right falls), 1.66 to 5.35 ms, at 0.513 Hz (I) or 0.863 Hz (II): the two-line chorus
//           of the early-80s polys, which is what makes one oscillator sound like a string pad.
//   I+II    both pressed: the same lines swept fast and shallow (9.75 Hz sine, 3.3 +-0.15 ms),
//           a warble more than a chorus.
//   Drift   three lines, 8 to 14 ms, each swept by a slow sine (0.11, 0.17, 0.23 Hz) plus its own
//           random wander; left from the left input, right from the right, the third from both
//           into the middle. Slow, wide and never the same twice.
//
// Wet: dry + wet as the old machines sum them, the wet darkened by two one-poles (the BBD's
// anti-image filters) at 7.5 kHz (6 kHz in Drift) and softly saturated where it is written.
// Ens Mix scales the wet and takes a little of the dry back so the level holds.
//
// Mode changes: the outgoing and incoming modes both run for 60 ms and crossfade on an S-curve,
// so no line jumps. The delay modulation is computed every 16 samples and interpolated.
class Ensemble
{
public:
    static constexpr int kSize = 4096;          // 93 ms: Drift's deepest read is 21 ms
    static constexpr int kMask = kSize - 1;

    void prepare(float sr)
    {
        sr_ = sr;
        bufL_.assign(kSize, 0.0f);
        bufR_.assign(kSize, 0.0f);
        fadeStep_ = (float)kChunk / (0.060f * sr);
        mixC_ = 1.0f - std::exp(-(float)kChunk / (0.030f * sr));
        lpBbd_ = 1.0f - std::exp(-6.2831853f * 7500.0f / sr);
        lpDrift_ = 1.0f - std::exp(-6.2831853f * 6000.0f / sr);
        wanderC_ = 1.0f - std::exp(-(float)kChunk / (0.4f * sr));
        for (int k = 0; k < 3; ++k) wander_[k].start((int)(0.7f * sr), [this] { return rand01(); });
        reset();
    }

    void reset()
    {
        std::fill(bufL_.begin(), bufL_.end(), 0.0f);
        std::fill(bufR_.begin(), bufR_.end(), 0.0f);
        w_ = 0;
        lpL1_ = lpL2_ = lpR1_ = lpR2_ = 0.0f;
        cur_ = old_ = mode_;
        fade_ = 1.0f;
        mix_ = mixTarget_;
        for (int k = 0; k < 3; ++k) dNow_[0][k] = dNow_[1][k] = 0.0f;
        primed_ = false;
    }

    // Once per block. snap: no fades (prepare, or nothing sounding).
    void set(int mode, float mix01, bool snap)
    {
        mode_ = mode < 0 || mode >= kNumEnsModes ? kEnsOff : mode;
        mixTarget_ = mode_ == kEnsOff ? 0.0f : mix01;
        if (snap)
        {
            cur_ = old_ = mode_;
            fade_ = 1.0f;
            mix_ = mixTarget_;
            return;
        }
        if (mode_ != cur_ && fade_ >= 1.0f)
        {
            old_ = cur_;
            cur_ = mode_;
            fade_ = 0.0f;
            for (int k = 0; k < 3; ++k) dNow_[0][k] = dNow_[1][k];   // the outgoing lines carry on
            primedNew_ = false;
        }
    }

    // True while it changes the signal (worth running).
    bool active() const { return mix_ > 1.0e-5f || mixTarget_ > 0.0f; }

    void process(float* L, float* R, int n)
    {
        for (int at = 0; at < n; at += kChunk)
            chunk(L + at, R + at, n - at < kChunk ? n - at : kChunk);
    }

    // Writes without reading (Off): the lines stay filled, so switching on has history.
    void feed(const float* L, const float* R, int n)
    {
        for (int i = 0; i < n; ++i)
        {
            bufL_[(size_t)w_] = L[i];
            bufR_[(size_t)w_] = R[i];
            w_ = (w_ + 1) & kMask;
        }
        primed_ = false;
    }

private:
    struct Shape
    {
        float hz, base, depth;      // LFO rate, centre delay and sweep (ms)
        bool sine;
    };
    static Shape shapeOf(int m)
    {
        switch (m)
        {
            case kEnsI: return {0.513f, 3.505f, 1.845f, false};
            case kEnsII: return {0.863f, 3.505f, 1.845f, false};
            case kEnsI2: return {9.75f, 3.3f, 0.15f, true};
            default: return {0.0f, 0.0f, 0.0f, false};
        }
    }

    // Each mode's line delays (samples) at the end of this chunk: [0] left, [1] right, [2] mid.
    void delays(int m, int n, float* d)
    {
        if (m == kEnsDrift)
        {
            static const float base[3] = {8.0f, 11.0f, 14.0f}, hz[3] = {0.11f, 0.17f, 0.23f};
            for (int k = 0; k < 3; ++k)
            {
                float& p = ph_[kEnsDrift + k];
                p += hz[k] * (float)n / sr_;
                p -= std::floor(p);
                const float wv = wander_[k].step(n, (int)(0.7f * sr_), (int)(1.3f * sr_), wanderC_, [this] { return rand01(); });
                d[k] = (base[k] + 3.5f * (0.65f * sineTurns(p) + 0.35f * wv)) * 0.001f * sr_;
            }
            return;
        }
        const Shape s = shapeOf(m);
        float& p = ph_[m];
        p += s.hz * (float)n / sr_;
        p -= std::floor(p);
        const float a = s.sine ? sineTurns(p) : (p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p);
        d[0] = (s.base + s.depth * a) * 0.001f * sr_;
        d[1] = (s.base - s.depth * a) * 0.001f * sr_;
        d[2] = 0.0f;
    }

    float rand01()
    {
        rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
        return (float)(rng_ >> 8) * (1.0f / 16777216.0f);
    }

    // 4-point Hermite read, delay >= 2 samples behind the newest write.
    float read(const std::vector<float>& b, float delay) const
    {
        const int di = (int)delay;
        const float f = 1.0f - (delay - (float)di);
        const int base = (w_ - di - 3) & kMask;
        const float x0 = b[(size_t)base], x1 = b[(size_t)((base + 1) & kMask)];
        const float x2 = b[(size_t)((base + 2) & kMask)], x3 = b[(size_t)((base + 3) & kMask)];
        const float c1 = 0.5f * (x2 - x0), c2 = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3;
        const float c3 = 0.5f * (x3 - x0) + 1.5f * (x1 - x2);
        return ((c3 * f + c2) * f + c1) * f + x1;
    }

    void chunk(float* L, float* R, int n)
    {
        // The two configurations' delays at the chunk's start and end.
        const int modes[2] = {old_, cur_};
        const bool both = fade_ < 1.0f && old_ != cur_;
        float dEnd[2][3] = {};
        for (int c = both ? 0 : 1; c < 2; ++c)
            if (modes[c] != kEnsOff) delays(modes[c], n, dEnd[c]);
        // A line that starts (first block, or the incoming mode of a fade) starts where it is.
        if (!primed_)
        {
            for (int c = 0; c < 2; ++c)
                for (int k = 0; k < 3; ++k) dNow_[c][k] = dEnd[c][k];
            primed_ = primedNew_ = true;
        }
        if (!primedNew_)
        {
            for (int k = 0; k < 3; ++k) dNow_[1][k] = dEnd[1][k];
            primedNew_ = true;
        }
        const float f0 = fade_, f1 = fade_ >= 1.0f ? 1.0f : std::fmin(1.0f, fade_ + fadeStep_ * (float)n / kChunk);
        const float m0 = mix_;
        mix_ += (mixTarget_ - mix_) * (n == kChunk ? mixC_ : 1.0f - std::pow(1.0f - mixC_, (float)n / kChunk));
        if (std::fabs(mix_ - mixTarget_) < 1.0e-5f) mix_ = mixTarget_;
        const float inv = 1.0f / (float)n;
        const float lpA = cur_ == kEnsDrift ? lpDrift_ : lpBbd_;

        for (int i = 0; i < n; ++i)
        {
            const float t = (float)(i + 1) * inv;
            const float xl = L[i], xr = R[i];
            // Written softly saturated: a BBD's input stage clips gently.
            bufL_[(size_t)w_] = peacock::analog::knee(xl, 2.0f);
            bufR_[(size_t)w_] = peacock::analog::knee(xr, 2.0f);
            w_ = (w_ + 1) & kMask;
            float wl = 0.0f, wr = 0.0f;
            for (int c = both ? 0 : 1; c < 2; ++c)
            {
                const int m = modes[c];
                if (m == kEnsOff) continue;
                float g = 1.0f;
                if (both)
                {
                    const float u = f0 + (f1 - f0) * t, s = u * u * (3.0f - 2.0f * u);
                    g = c == 1 ? s : 1.0f - s;
                }
                const float d0 = dNow_[c][0] + (dEnd[c][0] - dNow_[c][0]) * t;
                const float d1 = dNow_[c][1] + (dEnd[c][1] - dNow_[c][1]) * t;
                float l = read(bufL_, d0), r = read(bufR_, d1);
                if (m == kEnsDrift)
                {
                    const float d2 = dNow_[c][2] + (dEnd[c][2] - dNow_[c][2]) * t;
                    const float mid = 0.5f * (read(bufL_, d2) + read(bufR_, d2));
                    l = 0.62f * l + 0.45f * mid;
                    r = 0.62f * r + 0.45f * mid;
                }
                wl += g * l;
                wr += g * r;
            }
            lpL1_ += lpA * (wl - lpL1_); lpL2_ += lpA * (lpL1_ - lpL2_);
            lpR1_ += lpA * (wr - lpR1_); lpR2_ += lpA * (lpR1_ - lpR2_);
            const float m = m0 + (mix_ - m0) * t;
            const float dry = 1.0f - 0.3f * m, wet = 0.9f * m;
            L[i] = xl * dry + lpL2_ * wet;
            R[i] = xr * dry + lpR2_ * wet;
        }
        for (int c = 0; c < 2; ++c)
            for (int k = 0; k < 3; ++k) dNow_[c][k] = dEnd[c][k];
        fade_ = f1;
        if (fade_ >= 1.0f) old_ = cur_;
        if (std::fabs(lpL2_) < 1.0e-15f) lpL1_ = lpL2_ = 0.0f;
        if (std::fabs(lpR2_) < 1.0e-15f) lpR1_ = lpR2_ = 0.0f;
    }

    std::vector<float> bufL_, bufR_;
    int w_ = 0;
    float sr_ = 44100.0f;
    int mode_ = kEnsOff, cur_ = kEnsOff, old_ = kEnsOff;
    float fade_ = 1.0f, fadeStep_ = 0.0f;
    float mix_ = 0.0f, mixTarget_ = 0.0f, mixC_ = 0.0f;
    float ph_[kEnsDrift + 3] = {0.0f, 0.0f, 0.0f, 0.0f, 0.13f, 0.47f, 0.81f};   // I, II, I+II; Drift's three lines
    float dNow_[2][3] = {};
    bool primed_ = false, primedNew_ = true;
    SmoothRand wander_[3];
    float wanderC_ = 0.0f;
    uint32_t rng_ = 0x6A09E667u;
    float lpBbd_ = 0.65f, lpDrift_ = 0.57f;
    float lpL1_ = 0.0f, lpL2_ = 0.0f, lpR1_ = 0.0f, lpR2_ = 0.0f;
};

} // namespace mirage

#endif // MIRAGE_DSP_H
