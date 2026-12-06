// ripple_dsp.h - Ripple's engine: a spectral delay whose 24 bands each echo at their own time.
//
// SPDX-License-Identifier: MIT
//
// The loop, per channel, per sample:
//
//   u(t) = x(t) x In + Feedback x clip(w(t))          into a delay line (up to 8 s)
//   s(t) = u(t - (T - L))                              the base delay T, read sample-accurately
//   w(t) = spectral(s) per band b: s(t - L - o_b)      the STFT (latency L) and band b's offset o_b
//
// so band b's n-th repeat lands at n (T + o_b) after the input, and a band with no offset repeats
// exactly on the base delay. The STFT's latency is taken out of the base delay rather than added
// to the dry: the plugin reports no latency at all, and the dry is never delayed. The cost is a
// shortest Time of L = 1280 samples (29 ms).
//
// The spectral part, every hop of 256 samples (5.8 ms), per channel:
//
//   analyse   the last 1024 samples of s, Hann windowed, rotated by half a frame (zero phase),
//             real FFT -> X_m, kept in a ring of 512 frames (2.97 s of history)
//   bands     band b reads its offset o_b = D hops + d samples as two frames, X_{m-D} shifted
//             later by d and X_{m-D-1} shifted earlier by 256 - d, both by a linear phase
//             (a circular shift of the windowed grain), crossfaded by d / 256 and each divided
//             by what the shift does to the overlap-add (1 + cos(2 pi d / N) / 2 over 1.5). The
//             offset is then sample-accurate and moves smoothly, so Drift glides instead of
//             stepping a frame at a time. A change of pattern (Shape, Steps, Seed, a jump in
//             Time) crossfades two sets of offsets over 8 hops (46 ms)
//   colour    Climb: a phase-locked vocoder moves every partial by the Climb ratio (each peak's
//             true frequency from its phase advance, its region of bins moved whole, the bins
//             keeping their phase relative to the peak), crossfaded in and out over 4 hops.
//             Damping: a per-bin gain, the highs (or lows) losing more on every pass. Smear: every
//             bin turned by a random angle up to Smear x pi, each frame, with the power that
//             random frames lose (3.1 dB at full Smear) given back
//   inverse   inverse FFT, rotate back, Hann again, overlap-add
//
// The four steps of the two channels run as eight slices spread over the next hop (one every
// 32 samples), so a 32-frame block on the MPC carries one slice; that is the extra hop in
// L = 1024 + 256.
//
// Freeze closes the input, takes the loop gain to 1 and Damping, Smear and Climb out of it, so the
// pattern goes round as it is, every band at its own period. Pressed while the loop is empty it
// waits for the first echo to come round, so it holds what was played. The clip in the loop is
// linear below 0.6 and bends towards 1.0, so nothing can run away; a slow gain per band makes up
// the little each frozen pass loses (holdLevel), so a held pattern keeps its level. The wet
// passes the set's ceiling (unity to 0.7, never past -1 dBFS) before it meets the dry.

#ifndef RIPPLE_DSP_H
#define RIPPLE_DSP_H

#include "ripple_fft.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace ripple {

constexpr int kN = 1024;                    // frame
constexpr int kHop = 256;                   // 4x overlap
constexpr int kBins = kN / 2;               // bins 0..511 processed; Nyquist always 0
constexpr int kLatency = kN + kHop;         // the STFT's latency, inside the base delay
constexpr int kBands = 24;
constexpr int kRing = 512;                  // frames of history: offsets up to 2.95 s at 44.1 kHz
constexpr int kMaxOffset = (kRing - 4) * kHop;
constexpr int kInRing = 2048, kOutRing = 4096;
constexpr int kRandom = 4096;
constexpr int kSlices = 8;
constexpr int kPatternFade = 8;             // hops a pattern change crossfades over
constexpr int kClimbFade = 4;               // hops Climb fades in and out over
constexpr float kPi = 3.14159265358979f;
constexpr float kHalfPi = 1.57079632679490f;
constexpr float kPeakFloor = 1.0e-4f;       // |X| under this is no partial (about -128 dBFS)
constexpr float kMaxDelaySeconds = 8.0f;

// Band edges in bins (43.07 Hz each): about two bins wide up to 500 Hz, then about 0.27 octave
// per band. Band 0 is the sub (0..129 Hz), band 23 the air above 14.9 kHz.
constexpr int kBandEdge[kBands + 1] = {0, 3, 5, 7, 9, 11, 14, 17, 20, 24, 29, 35, 42, 51, 62, 75, 91, 110, 133,
                                       161, 195, 236, 286, 346, kBins};

enum Shape { kTilt = 0, kScatter, kSteps, kNumShapes };

// ---------------------------------------------------------------------------------------------
// Small maths, four lanes at a time (from Prism)
// ---------------------------------------------------------------------------------------------

inline F4 vmin(F4 a, F4 b) { const I4 m = a < b; return (F4)(((I4)a & m) | ((I4)b & ~m)); }
inline F4 vmax(F4 a, F4 b) { const I4 m = a > b; return (F4)(((I4)a & m) | ((I4)b & ~m)); }
inline F4 vselect(I4 m, F4 a, F4 b) { return (F4)(((I4)a & m) | ((I4)b & ~m)); }
inline I4 splatI(int32_t x) { return I4{x, x, x, x}; }
inline F4 vabs(F4 a) { return (F4)((I4)a & splatI(0x7FFFFFFF)); }
inline F4 toF(I4 a) { return __builtin_convertvector(a, F4); }
inline F4 vfloor(F4 x)   // |x| < 2^31
{
    const I4 t = __builtin_convertvector(x, I4);
    return toF(t + (I4)(toF(t) > x));
}

inline F4 rsqrt4(F4 x)
{
#if defined(__ARM_NEON)
    const float32x4_t v = (float32x4_t)x;
    float32x4_t r = vrsqrteq_f32(v);
    r = vmulq_f32(r, vrsqrtsq_f32(vmulq_f32(v, r), r));
    r = vmulq_f32(r, vrsqrtsq_f32(vmulq_f32(v, r), r));
    return (F4)r;
#else
    return F4{1.0f / std::sqrt(x[0]), 1.0f / std::sqrt(x[1]), 1.0f / std::sqrt(x[2]), 1.0f / std::sqrt(x[3])};
#endif
}

inline F4 recip4(F4 x)
{
#if defined(__ARM_NEON) && !defined(__aarch64__)
    const float32x4_t v = (float32x4_t)x;   // ARMv7 NEON has no vector divide
    float32x4_t r = vrecpeq_f32(v);
    r = vmulq_f32(vrecpsq_f32(v, r), r);
    r = vmulq_f32(vrecpsq_f32(v, r), r);
    return (F4)r;
#else
    return splat(1.0f) / x;
#endif
}

// atan2 to about 1e-5 rad; 0 for (0, 0).
inline F4 atan2v(F4 y, F4 x)
{
    const F4 ax = vabs(x), ay = vabs(y);
    const F4 mx = vmax(ax, ay), mn = vmin(ax, ay);
    const F4 a = mn * recip4(mx + splat(1.0e-30f)), s = a * a;
    F4 r = ((((splat(0.0208351f) * s - splat(0.0851330f)) * s + splat(0.1801410f)) * s - splat(0.3302995f)) * s +
            splat(0.9998660f)) * a;
    r = vselect(ay > ax, splat(kHalfPi) - r, r);
    r = vselect(x < splat(0.0f), splat(kPi) - r, r);
    return (F4)((I4)r ^ ((I4)y & splatI((int32_t)0x80000000)));
}

// sin(t) for t in [-pi/2, pi/2], about 2e-6.
inline F4 sinPoly(F4 t)
{
    const F4 t2 = t * t;
    return t * (splat(1.0f) + t2 * (splat(-0.166666597f) + t2 * (splat(0.00833307f) + t2 * (splat(-0.000198107f) +
                t2 * splat(2.6019e-6f)))));
}
inline F4 foldHalfPi(F4 t)   // t in [-pi, pi) to [-pi/2, pi/2] with the same sine
{
    t = vselect(t > splat(kHalfPi), splat(kPi) - t, t);
    return vselect(t < splat(-kHalfPi), splat(-kPi) - t, t);
}
// sin and cos of x in [0, 2 pi).
inline void sincosv(F4 x, F4& s, F4& c)
{
    const F4 twoPi = splat(2.0f * kPi);
    x = vselect(x >= splat(kPi), x - twoPi, x);
    s = sinPoly(foldHalfPi(x));
    F4 y = splat(kHalfPi) - x;
    y = vselect(y >= splat(kPi), y - twoPi, y);
    c = sinPoly(foldHalfPi(y));
}

struct Rng
{
    uint32_t s = 0x9E3779B9u;
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float bipolar() { return (float)(next() >> 8) * (2.0f / 16777216.0f) - 1.0f; }
    float unit() { return (float)(next() >> 8) * (1.0f / 16777216.0f); }
};

// For each 4-bit mask of peaks among four bins: how many, and which lanes, in order. Built at
// compile time, so the audio thread never runs a static's init guard.
struct LaneTable
{
    int8_t lane[16][4] = {};
    int8_t count[16] = {};
    constexpr LaneTable()
    {
        for (int m = 0; m < 16; ++m)
        {
            int c = 0;
            for (int l = 0; l < 4; ++l)
                if (m & (1 << l)) lane[m][c++] = (int8_t)l;
            count[m] = (int8_t)c;
        }
    }
};

// Exactly linear below `knee`, then a tanh shoulder (C1) that reaches `ceil` and stays there.
inline float shoulder(float x, float knee, float ceil)
{
    const float a = std::fabs(x);
    if (a <= knee) return x;
    float t = (a - knee) / (ceil - knee);
    t = t > 3.0f ? 3.0f : t;
    const float t2 = t * t;
    const float th = t * (27.0f + t2) / (27.0f + 9.0f * t2);   // tanh-like, 1.0 at t = 3
    const float y = knee + (ceil - knee) * (th < 1.0f ? th : 1.0f);
    return x < 0.0f ? -y : y;
}

// The loop's clip: what goes round never passes 1.0.
inline float loopClip(float x) { return shoulder(x, 0.6f, 1.0f); }

// The set's ceiling, on the wet alone: unity to 0.7, never past -1 dBFS (0.891).
inline float wetCeiling(float x) { return shoulder(x, 0.7f, 0.891f); }

// A seeded number in [0, 1) for band b of a Scatter pattern.
inline float scatterValue(int seed, int band)
{
    uint32_t h = (uint32_t)seed * 0x9E3779B1u + (uint32_t)band * 0x85EBCA77u + 0x27D4EB2Fu;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return (float)(h >> 8) * (1.0f / 16777216.0f);
}

// The pattern: band b's share of the spread, 0..1. `rising`: the highs come later (the lows
// first); otherwise the lows are later and every repeat falls. `alt`: the right channel's
// other pattern (the tilt mirrored, the steps reversed, another seed).
inline float patternValue(int shape, bool rising, int steps, int seed, int b, bool alt)
{
    const float pos = (float)b / (float)(kBands - 1);
    switch (shape)
    {
        case kScatter:
        {
            const float r = scatterValue(alt ? seed + 7919 : seed, b);
            return rising ? 1.0f - r : r;
        }
        case kSteps:
        {
            const int s = steps < 2 ? 2 : (steps > 16 ? 16 : steps);
            const int j = (b * s) / kBands;   // stripe 0 the lowest
            const bool up = rising != alt;
            return up ? (float)j / (float)s : (float)(s - 1 - j) / (float)s;
        }
        default:
        {
            const bool up = rising != alt;
            return up ? pos : 1.0f - pos;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Drift: one slow random path per band and channel, smoothstep between random targets, each at
// 0.6x to 1.4x the Drift Rate.
// ---------------------------------------------------------------------------------------------

class DriftPaths
{
public:
    void seed(uint32_t s)
    {
        rng_.s = s ? s : 1u;
        for (int i = 0; i < kBands; ++i)
        {
            a_[i] = rng_.bipolar();
            b_[i] = rng_.bipolar();
            phase_[i] = rng_.unit();
            rate_[i] = 0.6f + 0.8f * rng_.unit();
        }
        update(0.0f);
    }

    // advance: cycles of the base rate since the last hop.
    void update(float advance)
    {
        for (int i = 0; i < kBands; ++i)
        {
            float p = phase_[i] + advance * rate_[i];
            if (p >= 1.0f)
            {
                p -= std::floor(p);
                a_[i] = b_[i];
                b_[i] = rng_.bipolar();
            }
            phase_[i] = p;
            const float s = p * p * (3.0f - 2.0f * p);
            value_[i] = a_[i] + (b_[i] - a_[i]) * s;
        }
    }

    float at(int band) const { return value_[band]; }

private:
    Rng rng_;
    float a_[kBands], b_[kBands], phase_[kBands], rate_[kBands], value_[kBands];
};

// One band's read: D whole hops back plus d samples, as two frames and their weights.
struct BandTap
{
    int hops = 0;
    float c1 = 1.0f, c2 = 0.0f;   // weights of X_{m-D} (shifted later by d) and X_{m-D-1}
    double turns = 0.0;           // d / N: the phase step per bin, in turns

    void set(float offset)
    {
        if (offset < 0.0f) offset = 0.0f;
        if (offset > (float)kMaxOffset) offset = (float)kMaxOffset;
        hops = (int)(offset * (1.0f / (float)kHop));
        if (hops > kRing - 4) hops = kRing - 4;
        float d = offset - (float)(hops * kHop);
        d = d < 0.0f ? 0.0f : (d > (float)kHop ? (float)kHop : d);
        const float a = d * (1.0f / (float)kHop);
        const float w = 2.0f * kPi * d / (float)kN;
        // A circular shift by s samples scales the overlap-add by (1 + cos(2 pi s / N) / 2) / 1.5.
        c1 = (1.0f - a) * 1.5f / (1.0f + 0.5f * std::cos(w));
        c2 = a * 1.5f / (1.0f + 0.5f * std::sin(w));   // shifted by d - 256: cos(w - pi / 2)
        if (a < 1.0e-6f) c2 = 0.0f;
        turns = (double)d / (double)kN;
    }
};

// ---------------------------------------------------------------------------------------------
// What one frame does to the repeats, shared by both channels (set at the start of each hop).
// ---------------------------------------------------------------------------------------------

struct Colour
{
    float ratio = 1.0f;          // Climb, per pass
    float climbMix = 0.0f;       // 0 bypassed .. 1 the vocoder's output
    float smear = 0.0f;          // 0..1: random turn up to smear x pi
    float smearGain = 1.0f;      // what random frames lose, given back
    const float* turnA = nullptr; // this frame's random turns (-1..1 per bin): the left channel's,
    const float* turnB = nullptr; // and the ones the right channel moves towards with Width
    const float* gain = nullptr; // Damping, per bin (Freeze lerps it to 1)
    float keepDc = 0.0f;         // bin 0 kept: Freeze
};

// ---------------------------------------------------------------------------------------------
// One channel's spectral state.
// ---------------------------------------------------------------------------------------------

class Channel
{
public:
    void prepare(RealFFT* fft, const float* anaWinRot, const float* synWinRot)
    {
        fft_ = fft; anaWin_ = anaWinRot; synWin_ = synWinRot;
        const size_t nb = (size_t)kBins + 8;
        for (Buffer* b : {&xr_, &xi_, &zr_, &zi_, &pr_, &pi_, &pa_, &ur_, &ui_, &yr_, &yi_, &vr_, &vi_, &am_, &t0_, &t1_})
            b->allocate(nb);
        frame_.allocate((size_t)kN);
        inRing_.allocate((size_t)kInRing);
        outRing_.allocate((size_t)kOutRing);
        ringRe_.allocate((size_t)kRing * kBins + 8);   // a band's last vector may read past the slot
        ringIm_.allocate((size_t)kRing * kBins + 8);
        peak_.assign(nb, 0);
        peakF_.assign(nb, 0.0f);
        peakQ0_.assign(nb, 0.0f);
        peakQ1_.assign(nb, 0.0f);
        peakD_.assign(nb, 0);
        peakG_.assign(nb, 0.0f);
        clear();
    }

    // Empties every spectrum, the history and the output.
    void clear()
    {
        for (Buffer* b : {&xr_, &xi_, &zr_, &zi_, &pr_, &pi_, &pa_, &yr_, &yi_, &vr_, &vi_, &am_, &t0_, &t1_})
            b->clear();
        for (int k = 0; k < kBins + 8; ++k) { ur_[(size_t)k] = 1.0f; ui_[(size_t)k] = 0.0f; }
        frame_.clear();
        inRing_.clear();
        outRing_.clear();
        ringRe_.clear();
        ringIm_.clear();
        vocoderFresh_ = true;
        for (float& e : bandEnergy_) e = 0.0f;
    }

    void write(uint32_t pos, float x) { inRing_[pos & (kInRing - 1)] = x; }
    float read(uint32_t pos)
    {
        float& o = outRing_[(pos - (uint32_t)kLatency) & (kOutRing - 1)];
        const float v = o;
        o = 0.0f;
        return v;
    }

    // ---- the four slices of one frame; `end` is the hop boundary the frame ends at, `frame`
    // its count ----

    void analyse(uint32_t end, uint32_t frame)
    {
        float* f = frame_.data();
        const uint32_t start = end - (uint32_t)kN;
        ringCopy(f, inRing_.data(), kInRing, start + kN / 2, kN / 2);   // zero phase
        ringCopy(f + kN / 2, inRing_.data(), kInRing, start, kN / 2);
        for (int i = 0; i < kN; i += 4) store4(f + i, load4(f + i) * load4(anaWin_ + i));
        fft_->forward(f, xr_.data(), xi_.data());
        const size_t slot = (size_t)(frame & (uint32_t)(kRing - 1)) * kBins;
        std::memcpy(ringRe_.data() + slot, xr_.data(), sizeof(float) * kBins);
        std::memcpy(ringIm_.data() + slot, xi_.data(), sizeof(float) * kBins);
    }

    // Z: every band read at its offset; while a pattern crossfades, both sets of offsets.
    void bands(uint32_t frame, const BandTap* tap, const BandTap* next, float fade)
    {
        readTaps(frame, tap, zr_.data(), zi_.data());
        if (next && fade > 0.0f)
        {
            readTaps(frame, next, t0_.data(), t1_.data());
            const F4 x = splat(fade);
            for (int k = 0; k < kBins; k += 4)
            {
                const F4 a0 = load4(zr_.data() + k), a1 = load4(zi_.data() + k);
                store4(zr_.data() + k, a0 + x * (load4(t0_.data() + k) - a0));
                store4(zi_.data() + k, a1 + x * (load4(t1_.data() + k) - a1));
            }
        }
    }

    // Y: Climb, Damping and Smear on Z; the band energies for the screen.
    // `width` 0 takes the left channel's random turns, 1 the right's own.
    void colour(const Colour& c, float width)
    {
        float* Y0 = yr_.data(); float* Y1 = yi_.data();
        const float* Z0 = zr_.data(); const float* Z1 = zi_.data();
        if (c.climbMix > 0.0f)
        {
            climb(c.ratio);   // into yr_, yi_
            const F4 x = splat(c.climbMix);
            for (int k = 0; k < kBins; k += 4)
            {
                const F4 z0 = load4(Z0 + k), z1 = load4(Z1 + k);
                store4(Y0 + k, z0 + x * (load4(Y0 + k) - z0));
                store4(Y1 + k, z1 + x * (load4(Y1 + k) - z1));
            }
        }
        else
        {
            std::memcpy(Y0, Z0, sizeof(float) * kBins);
            std::memcpy(Y1, Z1, sizeof(float) * kBins);
            vocoderFresh_ = true;   // the next time Climb comes in, it starts from the input's phase
        }
        // Z becomes the previous frame for the vocoder's phase advance and onsets.
        for (int k = 0; k < kBins; k += 4)
        {
            const F4 z0 = load4(Z0 + k), z1 = load4(Z1 + k);
            store4(pr_.data() + k, z0);
            store4(pi_.data() + k, z1);
            store4(pa_.data() + k, z0 * z0 + z1 * z1);
        }

        const F4 sg = splat(c.smearGain);
        if (c.smear > 1.0e-4f)
        {
            const F4 amt = splat(c.smear * kPi), twoPi = splat(2.0f * kPi), zero = splat(0.0f), w = splat(width);
            for (int k = 0; k < kBins; k += 4)
            {
                const F4 ra = load4(c.turnA + k);
                F4 a = (ra + w * (load4(c.turnB + k) - ra)) * amt;
                a = vselect(a < zero, a + twoPi, a);
                F4 sn, cs;
                sincosv(a, sn, cs);
                const F4 g = load4(c.gain + k) * sg;
                const F4 y0 = load4(Y0 + k), y1 = load4(Y1 + k);
                store4(Y0 + k, g * (y0 * cs - y1 * sn));
                store4(Y1 + k, g * (y0 * sn + y1 * cs));
            }
        }
        else
        {
            for (int k = 0; k < kBins; k += 4)
            {
                const F4 g = load4(c.gain + k) * sg;
                store4(Y0 + k, load4(Y0 + k) * g);
                store4(Y1 + k, load4(Y1 + k) * g);
            }
        }
        // DC does not go round the loop, except a frozen one: there a kick's low skirt would lose
        // its share in bin 0 on every pass.
        Y0[0] *= c.keepDc; Y1[0] = 0.0f;

        // Each band's energy this frame (the screen's pulses).
        for (int b = 0; b < kBands; ++b)
        {
            float e = 0.0f;
            for (int k = kBandEdge[b]; k < kBandEdge[b + 1]; ++k) e += Y0[k] * Y0[k] + Y1[k] * Y1[k];
            bandEnergy_[b] = e;
        }
    }

    void inverse(uint32_t end)
    {
        yr_[(size_t)kBins] = 0.0f; yi_[(size_t)kBins] = 0.0f;
        float* f = frame_.data();
        fft_->inverse(yr_.data(), yi_.data(), f);
        for (int i = 0; i < kN; i += 4) store4(f + i, load4(f + i) * load4(synWin_ + i));
        const uint32_t start = end - (uint32_t)kN;
        ringAdd(outRing_.data(), kOutRing, start + kN / 2, f, kN / 2);   // undo the zero-phase turn
        ringAdd(outRing_.data(), kOutRing, start, f + kN / 2, kN / 2);
    }

    const float* bandEnergy() const { return bandEnergy_; }

private:
    // One set of band taps into (re, im): term 1 is X_{m-D} turned by e^(-i 2 pi k d / N),
    // term 2 is X_{m-D-1} turned by the same and by i^k (e^(i 2 pi k 256 / N)). Four bins at a
    // time; a band's last vector runs past its edge into the next band, which then writes over it.
    void readTaps(uint32_t frame, const BandTap* tap, float* re, float* im)
    {
        // Per band: the phasor of its first four bins and the turn of four bins.
        alignas(16) float startC[kBands][4], startS[kBands][4], stepC[kBands], stepS[kBands];
        for (int b = 0; b < kBands; ++b)
        {
            float a[4];
            for (int j = 0; j < 4; ++j)
            {
                double x = tap[b].turns * (double)(kBandEdge[b] + j);
                x -= std::floor(x);
                a[j] = (float)(2.0 * M_PI * (1.0 - x));   // -x turns, in [0, 2 pi]
            }
            F4 sn, cs;
            sincosv(F4{a[0], a[1], a[2], a[3]}, sn, cs);
            store4(startC[b], cs);
            store4(startS[b], sn);
        }
        for (int b = 0; b < kBands; b += 4)
        {
            float a[4];
            for (int j = 0; j < 4; ++j)
            {
                double x = tap[b + j].turns * 4.0;
                x -= std::floor(x);
                a[j] = (float)(2.0 * M_PI * (1.0 - x));
            }
            F4 sn, cs;
            sincosv(F4{a[0], a[1], a[2], a[3]}, sn, cs);
            store4(stepC + b, cs);
            store4(stepS + b, sn);
        }
        static constexpr float kIr[4] = {1.0f, 0.0f, -1.0f, 0.0f}, kIi[4] = {0.0f, 1.0f, 0.0f, -1.0f};
        for (int b = 0; b < kBands; ++b)
        {
            const BandTap& t = tap[b];
            const int lo = kBandEdge[b], hi = kBandEdge[b + 1];
            const size_t s1 = (size_t)((frame - (uint32_t)t.hops) & (uint32_t)(kRing - 1)) * kBins;
            const size_t s2 = (size_t)((frame - (uint32_t)t.hops - 1u) & (uint32_t)(kRing - 1)) * kBins;
            const float* r1 = ringRe_.data() + s1; const float* i1 = ringIm_.data() + s1;
            const float* r2 = ringRe_.data() + s2; const float* i2 = ringIm_.data() + s2;
            F4 pc = load4(startC[b]), ps = load4(startS[b]);
            const F4 sc = splat(stepC[b]), ss = splat(stepS[b]), c1 = splat(t.c1);
            // c2 i^k for the four lanes; i^4 = 1, so it holds for the whole band.
            const F4 mr = splat(t.c2) * F4{kIr[lo & 3], kIr[(lo + 1) & 3], kIr[(lo + 2) & 3], kIr[(lo + 3) & 3]};
            const F4 mi = splat(t.c2) * F4{kIi[lo & 3], kIi[(lo + 1) & 3], kIi[(lo + 2) & 3], kIi[(lo + 3) & 3]};
            const bool second = t.c2 != 0.0f;
            for (int k = lo; k < hi; k += 4)
            {
                const F4 x0 = load4(r1 + k), x1 = load4(i1 + k);
                F4 zr = c1 * (x0 * pc - x1 * ps);
                F4 zi = c1 * (x0 * ps + x1 * pc);
                if (second)
                {
                    const F4 y0 = load4(r2 + k), y1 = load4(i2 + k);
                    const F4 br = y0 * pc - y1 * ps, bi = y0 * ps + y1 * pc;
                    zr += br * mr - bi * mi;
                    zi += br * mi + bi * mr;
                }
                store4(re + k, zr);
                store4(im + k, zi);
                const F4 npc = pc * sc - ps * ss;
                ps = pc * ss + ps * sc;
                pc = npc;
            }
        }
    }

    // Climb: every partial moved by `ratio`, its region of bins whole, into yr_, yi_.
    void climb(float ratio)
    {
        float* Y0 = yr_.data(); float* Y1 = yi_.data();
        std::memset(Y0, 0, sizeof(float) * (kBins + 8));
        std::memset(Y1, 0, sizeof(float) * (kBins + 8));
        const float* Z0 = zr_.data(); const float* Z1 = zi_.data();
        // Magnitude and unit phasor per bin.
        for (int k = 0; k < kBins; k += 4)
        {
            const F4 z0 = load4(Z0 + k), z1 = load4(Z1 + k);
            const F4 p = z0 * z0 + z1 * z1 + splat(1.0e-30f);
            const F4 inv = rsqrt4(p);
            store4(am_.data() + k, p * inv);
            const I4 silent = p < splat(1.0e-20f);
            store4(vr_.data() + k, vselect(silent, splat(1.0f), z0 * inv));
            store4(vi_.data() + k, vselect(silent, splat(0.0f), z1 * inv));
        }
        am_[(size_t)kBins] = am_[(size_t)kBins + 1] = am_[(size_t)kBins + 2] = am_[(size_t)kBins + 3] = 0.0f;

        // Peaks: louder than both bins on either side.
        static constexpr LaneTable lanes{};
        const float* A = am_.data();
        int n = 0;
        for (int k = 2; k < kBins - 4; k += 4)
        {
            const F4 a = load4(A + k);
            const I4 m = (a > load4(A + k - 1)) & (a >= load4(A + k + 1)) & (a > load4(A + k - 2)) &
                         (a >= load4(A + k + 2)) & (a > splat(kPeakFloor));
            const I4 bitsv = m & I4{1, 2, 4, 8};
            const int nib = bitsv[0] | bitsv[1] | bitsv[2] | bitsv[3];
            const int8_t* l = lanes.lane[nib];
            peak_[(size_t)n] = k + l[0];
            peak_[(size_t)n + 1] = k + l[1];
            peak_[(size_t)n + 2] = k + l[2];
            peak_[(size_t)n + 3] = k + l[3];
            n += lanes.count[nib];
        }
        const bool fresh = vocoderFresh_;
        vocoderFresh_ = false;
        if (n == 0) return;

        // Per peak: true frequency from the phase advance since the last frame (a bin centre
        // advances k pi / 2 per hop), the new frequency, the region's move, the new phasor.
        for (int i = 0; i < n; ++i)
        {
            const int p = peak_[(size_t)i];
            const float zr = Z0[p], zi = Z1[p], qr = pr_[(size_t)p], qi = pi_[(size_t)p];
            const float rr = zr * qr + zi * qi, ri = zi * qr - zr * qi;
            float f = (float)p;
            if (rr != 0.0f || ri != 0.0f)
            {
                float dev = std::atan2(ri, rr) - (float)(p & 3) * kHalfPi;
                dev -= 2.0f * kPi * std::floor(dev * (0.5f / kPi) + 0.5f);
                f += dev * (2.0f / kPi);
            }
            const float g = f * ratio;
            peakF_[(size_t)i] = g;
            peakG_[(size_t)i] = (g >= 0.75f && g <= (float)kBins - 2.0f) ? 1.0f : 0.0f;
            peakD_[(size_t)i] = (int)std::floor(g - (float)p + 0.5f);
            const float vr = vr_[(size_t)p], vi = vi_[(size_t)p];
            // An onset (6 dB up on the last frame), or the vocoder just starting: the partial
            // starts again at the input's phase, so a struck note keeps its attack.
            const float a2 = A[p] * A[p];
            float ur, ui;
            if (fresh || a2 > 4.0f * pa_[(size_t)p])
            {
                ur = vr; ui = vi;
            }
            else
            {
                double turns = (double)(g > 0.0f ? g : 0.0f) * 0.25;
                turns -= std::floor(turns);
                const float cs = (float)std::cos(2.0 * M_PI * turns), sn = (float)std::sin(2.0 * M_PI * turns);
                const float o0 = ur_[(size_t)p], o1 = ui_[(size_t)p];
                ur = o0 * cs - o1 * sn;
                ui = o0 * sn + o1 * cs;
                const float nrm = 1.0f / std::sqrt(ur * ur + ui * ui + 1.0e-30f);
                ur *= nrm; ui *= nrm;
            }
            // Q = U conj(V): the turn from the input's phase to the output's.
            peakQ0_[(size_t)i] = ur * vr + ui * vi;
            peakQ1_[(size_t)i] = ui * vr - ur * vi;
        }

        // Each region (half way to the neighbouring peaks) lands D bins away, every bin turned by
        // its peak's Q (identity phase locking); the phasors are kept for the next frame.
        for (int i = 0; i < n; ++i)
        {
            const int lo = i == 0 ? 0 : (peak_[(size_t)i - 1] + peak_[(size_t)i] + 1) >> 1;
            const int hi = i == n - 1 ? kBins : (peak_[(size_t)i] + peak_[(size_t)i + 1] + 1) >> 1;
            const float q0 = peakQ0_[(size_t)i], q1 = peakQ1_[(size_t)i];
            const int d = peakD_[(size_t)i];
            const bool keep = peakG_[(size_t)i] > 0.0f;
            for (int k = lo; k < hi; ++k)
            {
                const float v0 = vr_[(size_t)k], v1 = vi_[(size_t)k];
                const float u0 = q0 * v0 - q1 * v1, u1 = q0 * v1 + q1 * v0;
                ur_[(size_t)k] = u0;
                ui_[(size_t)k] = u1;
                const int t = k + d;
                if (keep && t >= 1 && t < kBins)
                {
                    Y0[t] += A[k] * u0;
                    Y1[t] += A[k] * u1;
                }
            }
        }
    }

    static void ringCopy(float* dst, const float* ring, int size, uint32_t from, int count)
    {
        const int at = (int)(from & (uint32_t)(size - 1));
        const int first = count < size - at ? count : size - at;
        std::memcpy(dst, ring + at, sizeof(float) * (size_t)first);
        if (first < count) std::memcpy(dst + first, ring, sizeof(float) * (size_t)(count - first));
    }

    static void ringAdd(float* ring, int size, uint32_t to, const float* src, int count)
    {
        int at = (int)(to & (uint32_t)(size - 1)), done = 0;
        while (done < count)
        {
            const int len = (count - done) < (size - at) ? (count - done) : (size - at);
            int i = 0;
            if (((at | done) & 3) == 0)
                for (; i + 4 <= len; i += 4) store4(ring + at + i, load4(ring + at + i) + load4(src + done + i));
            for (; i < len; ++i) ring[at + i] += src[done + i];
            done += len;
            at = 0;
        }
    }

    RealFFT* fft_ = nullptr;
    const float* anaWin_ = nullptr;
    const float* synWin_ = nullptr;
    Buffer xr_, xi_, zr_, zi_, pr_, pi_, pa_, ur_, ui_, yr_, yi_, vr_, vi_, am_, t0_, t1_;
    Buffer frame_, inRing_, outRing_, ringRe_, ringIm_;
    std::vector<int> peak_, peakD_;
    std::vector<float> peakF_, peakQ0_, peakQ1_, peakG_;
    bool vocoderFresh_ = true;
    float bandEnergy_[kBands] = {};
};

// ---------------------------------------------------------------------------------------------
// The plugin's settings, as targets (set once per block).
// ---------------------------------------------------------------------------------------------

struct Settings
{
    float timeSamples = 11025.0f;   // the base delay, before its clamp to [L + 4, 8 s]
    int shape = kTilt;
    float spread = 0.4f;            // -1..1: + the lows later (a falling streak), - the highs
    int steps = 4;
    int seed = 1;
    float feedback = 0.43f;         // loop gain
    float damp = 0.2f;              // -1..1: + the highs fade faster per pass, - the lows
    bool freeze = false;
    float climbSt = 0.0f;
    float smear = 0.0f;             // 0..1
    float drift = 0.15f;            // 0..1
    float driftHz = 0.2f;
    float width = 0.3f;             // 0..1
    float lowCutHz = 40.0f, highCutHz = 20000.0f;
    float mix = 0.35f, gain = 1.0f;
};

// ---------------------------------------------------------------------------------------------
// The wet's Low Cut and High Cut: two-pole TPT state-variable filters, Q 0.707, cut-off set per
// call.
// ---------------------------------------------------------------------------------------------

struct Svf
{
    float ic1 = 0.0f, ic2 = 0.0f;
    // g = tan(pi f / fs), k = 1 / Q; once per call.
    struct Coef
    {
        float a1, a2, a3, k;
        Coef(float g, float kq) : k(kq) { a1 = 1.0f / (1.0f + g * (g + kq)); a2 = g * a1; a3 = g * a2; }
    };
    float low(float v0, const Coef& c)
    {
        const float v3 = v0 - ic2;
        const float v1 = c.a1 * ic1 + c.a2 * v3;
        const float v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        return v2;
    }
    float high(float v0, const Coef& c)
    {
        const float v3 = v0 - ic2;
        const float v1 = c.a1 * ic1 + c.a2 * v3;
        const float v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        return v0 - c.k * v1 - v2;
    }
    void reset() { ic1 = ic2 = 0.0f; }
};

// ---------------------------------------------------------------------------------------------
// The engine.
// ---------------------------------------------------------------------------------------------

class Engine
{
public:
    void prepare(double sampleRate)
    {
        sr_ = (float)sampleRate;
        fft_.prepare(kN);
        anaWin_.allocate((size_t)kN);
        synWin_.allocate((size_t)kN);
        for (int i = 0; i < kN; ++i)
        {
            const int t = (i + kN / 2) & (kN - 1);
            const float w = 0.5f - 0.5f * (float)std::cos(2.0 * M_PI * (double)t / (double)kN);
            anaWin_[(size_t)i] = w;
            synWin_[(size_t)i] = w / (1.5f * (float)kN);   // Hann^2 sums to 1.5 at 4x; the inverse FFT scales by N
        }
        gain_.allocate((size_t)kBins + 8);
        dampTable_.allocate((size_t)kBins + 8);
        binOct_.allocate((size_t)kBins + 8);
        const float binHz = sr_ / (float)kN;
        for (int k = 0; k < kBins + 8; ++k) binOct_[(size_t)k] = std::log2(std::fmax((float)k, 0.5f) * binHz);
        int cap = 1;
        while ((float)cap < kMaxDelaySeconds * sr_ + (float)kLatency + 64.0f) cap <<= 1;
        delayMask_ = (uint32_t)(cap - 1);
        line_[0].allocate((size_t)cap);
        line_[1].allocate((size_t)cap);
        ch_[0].prepare(&fft_, anaWin_.data(), synWin_.data());
        ch_[1].prepare(&fft_, anaWin_.data(), synWin_.data());
        turns_.allocate((size_t)(kRandom + kBins + 8));
        Rng r;
        r.s = 0x2545F491u;
        for (int i = 0; i < kRandom + kBins + 8; ++i) turns_[(size_t)i] = r.bipolar();
        smoothCoef_ = 1.0f - std::exp(-1.0f / (0.01f * sr_));   // two in a row: about 30 ms, no corner
        timeCoef_ = 1.0f - std::exp(-1.0f / (0.08f * sr_));   // Time's glide
        timeFadeLen_ = (int)(0.03f * sr_);
        duckLen_ = (int)(0.01f * sr_);
        inFadeLen_ = (int)(0.01f * sr_);
        frameSec_ = (float)kHop / sr_;
        clear();
        snap();
    }

    void set(const Settings& s) { target_ = s; }

    // Empties the loop, every spectrum and the wet filters; the glides jump to their targets.
    void clear()
    {
        ch_[0].clear();
        ch_[1].clear();
        line_[0].clear();
        line_[1].clear();
        smearRng_.s = 0x68E31DA4u;
        drift_[0].seed(0x1234567u);
        drift_[1].seed(0x7654321u);
        for (Svf& f : hp_) f.reset();
        for (Svf& f : lp_) f.reset();
        freeze_ = 0.0f; freezeWas_ = false; captured_ = false;
        for (int b = 0; b < kBands; ++b) { hold_[b] = 1.0f; holdSum_[b] = passEnergy_[b] = heldEnergy_[b] = 0.0f; }
        frozenFor_ = 0.0f;
        wetEnv_ = 0.0f;
        climbMix_ = 0.0f;
        inFadeLeft_ = inFadeLen_;   // the input comes back into the loop over 10 ms: no step
        timeFadeLeft_ = 0;
        snapSpectral();
    }

    // Jumps every glide to its target (prepare).
    void snap()
    {
        mix_ = mix1_ = target_.mix; gain_v_ = gain1_ = target_.gain;
        snapLoop();
    }

    // Jumps the loop's and the wet's glides to their targets: a program change does this while
    // the wet is ducked to silence. Mix and Output keep gliding: the dry is never ducked, so a
    // jump in either would be a step in what the player hears.
    void snapLoop()
    {
        fb_ = fb1_ = target_.feedback + freeze_ * (1.0f - target_.feedback);
        in_ = in1_ = 1.0f - freeze_;
        lowCut_ = target_.lowCutHz;
        highCut_ = target_.highCutHz;
        tNow_ = tTarget();
        snapSpectral();
    }

    // Fades the wet out over 10 ms, empties the loop at the next hop boundary, fades back in.
    void requestClear()
    {
        if (duckState_ == 0) { duckState_ = 1; duckLeft_ = duckLen_; }
        else if (duckState_ == 2) { duckState_ = 1; duckLeft_ = duckLen_ - duckLeft_; }
    }

    // In place is fine: each sample's inputs are read before its outputs are written.
    void process(const float* inL, const float* inR, float* outL, float* outR, int n)
    {
        int i = 0;
        while (i < n)
        {
            if (hopPos_ >= kHop)
            {
                hopPos_ = 0; slice_ = 0;
                if (duckState_ == 3) { clear(); snapLoop(); duckState_ = 2; duckLeft_ = duckLen_; }
                startHop();
            }
            if (slice_ < kSlices && hopPos_ == sliceAt(slice_)) { runSlice(slice_++); continue; }
            const int next = slice_ < kSlices ? sliceAt(slice_) : kHop;
            const int len = (next - hopPos_) < (n - i) ? (next - hopPos_) : (n - i);
            runSamples(inL + i, inR + i, outL + i, outR + i, len);
            i += len;
            hopPos_ += len;
        }
    }

    // For the screen.
    float bandEnergy(int b) const { return vizEnergy_[b]; }
    float bandOffset(int b) const { return vizOffset_[b]; }   // samples, left channel
    float baseDelay() const { return tNow_; }
    float freezeAmount() const { return freeze_; }
    float takeWetPeak() { const float p = wetPeak_; wetPeak_ = 0.0f; return p; }

private:
    static int sliceAt(int s) { return s * kHop / kSlices; }

    float tTarget() const
    {
        const float lo = (float)kLatency + 4.0f, hi = kMaxDelaySeconds * sr_;
        const float t = target_.timeSamples;
        return t < lo ? lo : (t > hi ? hi : t);
    }

    // Hermite read `d` samples back (d >= 2).
    float tap(const Buffer& b, uint32_t pos, float d) const
    {
        const float fl = std::floor(d);
        const float f = d - fl;
        const uint32_t i = pos - (uint32_t)fl;
        const float* p = b.data();
        const float y0 = p[(i + 1u) & delayMask_], y1 = p[i & delayMask_];
        const float y2 = p[(i - 1u) & delayMask_], y3 = p[(i - 2u) & delayMask_];
        const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * f + c2) * f + c1) * f + y1;
    }

    void runSamples(const float* inL, const float* inR, float* outL, float* outR, int len)
    {
        const float tm = target_.mix, tg = target_.gain, c = smoothCoef_;
        const float tf = target_.feedback + freeze_ * (1.0f - target_.feedback);
        const float inTarget = 1.0f - freeze_;
        const float tt = tTarget();
        // A jump of more than 15 % crossfades from the old delay to the new one over 30 ms; less
        // glides, as a tape does when its speed changes.
        if (timeFadeLeft_ == 0 && std::fabs(tt - tNow_) > 0.15f * tNow_)
        {
            tOld_ = tNow_;
            tNow_ = tt;
            timeFadeLeft_ = timeFadeLen_;
        }
        const Svf::Coef cLow(std::tan(kPi * std::fmin(lowCut_, 0.45f * sr_) / sr_), 1.41421356f);
        const Svf::Coef cHigh(std::tan(kPi * std::fmin(highCut_, 0.45f * sr_) / sr_), 1.41421356f);
        for (int j = 0; j < len; ++j)
        {
            const float xl = inL[j], xr = inR[j];
            mix1_ += c * (tm - mix1_); gain1_ += c * (tg - gain1_); fb1_ += c * (tf - fb1_); in1_ += c * (inTarget - in1_);
            mix_ += c * (mix1_ - mix_); gain_v_ += c * (gain1_ - gain_v_); fb_ += c * (fb1_ - fb_); in_ += c * (in1_ - in_);
            if (timeFadeLeft_ == 0) tNow_ += timeCoef_ * (tt - tNow_);

            float duck = 1.0f;
            if (duckState_ == 3) duck = 0.0f;
            else if (duckState_ != 0)
            {
                const float t = (float)duckLeft_ / (float)duckLen_;
                duck = duckState_ == 1 ? t * t * (3.0f - 2.0f * t) : 1.0f - t * t * (3.0f - 2.0f * t);
                if (--duckLeft_ <= 0) duckState_ = duckState_ == 1 ? 3 : 0;
            }
            float inFade = 1.0f;
            if (inFadeLeft_ > 0)
            {
                const float t = 1.0f - (float)inFadeLeft_ / (float)inFadeLen_;
                inFade = t * t * (3.0f - 2.0f * t);
                --inFadeLeft_;
            }

            const float wl = ch_[0].read(pos_), wr = ch_[1].read(pos_);
            const float g = in_ * inFade;
            line_[0][pos_ & delayMask_] = xl * g + fb_ * loopClip(wl);
            line_[1][pos_ & delayMask_] = xr * g + fb_ * loopClip(wr);
            const float d = tNow_ - (float)kLatency;
            float sl = tap(line_[0], pos_, d), sr = tap(line_[1], pos_, d);
            if (timeFadeLeft_ > 0)
            {
                const float t = (float)timeFadeLeft_ / (float)timeFadeLen_;
                const float w = t * t * (3.0f - 2.0f * t);   // the old delay's share
                const float od = tOld_ - (float)kLatency;
                sl += w * (tap(line_[0], pos_, od) - sl);
                sr += w * (tap(line_[1], pos_, od) - sr);
                --timeFadeLeft_;
            }
            ch_[0].write(pos_, sl);
            ch_[1].write(pos_, sr);

            const float el = wetCeiling(lp_[0].low(hp_[0].high(wl, cLow), cHigh)) * duck;
            const float er = wetCeiling(lp_[1].low(hp_[1].high(wr, cLow), cHigh)) * duck;
            const float a = std::fabs(wl) > std::fabs(wr) ? std::fabs(wl) : std::fabs(wr);
            if (a > wetPeak_) wetPeak_ = a;
            wetEnv_ = a > wetEnv_ ? a : wetEnv_ * 0.9998f;
            outL[j] = (xl + (el - xl) * mix_) * gain_v_;
            outR[j] = (xr + (er - xr) * mix_) * gain_v_;
            ++pos_;
        }
        // The cut-offs glide once per call (at most 32 samples on the MPC), in log frequency, over
        // about 60 ms: opening the High Cut uncovers whatever the wet holds up there as a fade.
        const float gc = 1.0f - std::exp(-(float)len / (0.06f * sr_));
        lowCut_ *= std::exp2(gc * std::log2(target_.lowCutHz / lowCut_));
        highCut_ *= std::exp2(gc * std::log2(target_.highCutHz / highCut_));
    }

    void runSlice(int s)
    {
        Channel& c = ch_[s & 1];
        switch (s >> 1)
        {
            case 0: c.analyse(hopEnd_, frame_); break;
            case 1: c.bands(frame_, tap_[s & 1], fade_ > 0.0f ? next_[s & 1] : nullptr, fade_); break;
            case 2: c.colour(colour_, (s & 1) ? now_.width : 0.0f); break;
            default:
                c.inverse(hopEnd_);
                if (s == kSlices - 1) publish();
                break;
        }
    }

    // The offsets a set of settings asks for, per channel and band, in samples.
    void targetOffsets(float tBase, float spread, float drift, float width, int shape, int steps, int seed,
                       float out[2][kBands]) const
    {
        const bool rising = spread < 0.0f;
        const float span = std::fabs(spread) * tBase;
        // Drift wanders each band up to 8 ms + 10 % of the base delay later, at its own pace.
        const float wander = drift * (0.008f * sr_ + 0.10f * tBase);
        for (int b = 0; b < kBands; ++b)
        {
            const float fl = patternValue(shape, rising, steps, seed, b, false);
            const float fa = patternValue(shape, rising, steps, seed, b, true);
            const float dl = 0.5f + 0.5f * drift_[0].at(b), dr = 0.5f + 0.5f * drift_[1].at(b);
            out[0][b] = span * fl + wander * dl;
            out[1][b] = span * (fl + width * (fa - fl)) + wander * (dl + width * (dr - dl));
        }
    }

    int patternId(const Settings& s) const
    {
        return s.shape * 100000 + (s.shape == kSteps ? s.steps : 0) * 1000 + (s.shape == kScatter ? s.seed : 0);
    }

    void snapSpectral()
    {
        now_ = target_;
        tNow_ = tTarget();
        patternNow_ = patternId(target_);
        float o[2][kBands];
        targetOffsets(tNow_, now_.spread, now_.drift, now_.width, now_.shape, now_.steps, now_.seed, o);
        for (int c = 0; c < 2; ++c)
            for (int b = 0; b < kBands; ++b)
            {
                off_[c][b] = o[c][b];
                tap_[c][b].set(o[c][b]);
            }
        fade_ = 0.0f;
        fadeStep_ = 0;
        ratio_ = std::exp2(target_.climbSt * (1.0f / 12.0f));
        climbMix_ = std::fabs(target_.climbSt) > 1.0e-3f ? 1.0f : 0.0f;
        dampNow_ = 1.0e9f;
        updateDamp(target_.damp, 0.0f);
    }

    // Damping's per-pass gain: +: highs lose 4 dB per octave above 800 Hz at 100 %; -: lows lose
    // 4 dB per octave below 400 Hz. Freeze takes it to 1.
    void updateDamp(float damp, float freeze)
    {
        if (std::fabs(damp - dampNow_) > 1.0e-4f)
        {
            dampNow_ = damp;
            const float hiRef = std::log2(800.0f), loRef = std::log2(400.0f);
            for (int k = 0; k < kBins + 8; ++k)
            {
                const float o = binOct_[(size_t)k];
                const float oct = damp >= 0.0f ? std::fmax(o - hiRef, 0.0f) : std::fmax(loRef - o, 0.0f);
                dampTable_[(size_t)k] = std::exp2(-std::fabs(damp) * 4.0f * oct * (1.0f / 6.0206f));
            }
        }
        const F4 z = splat(freeze);
        for (int k = 0; k < kBins; k += 4)
        {
            const F4 d = load4(dampTable_.data() + k);
            store4(gain_.data() + k, d + z * (splat(1.0f) - d));
        }
        for (int b = 0; b < kBands; ++b)
            if (hold_[b] != 1.0f)
                for (int k = kBandEdge[b]; k < kBandEdge[b + 1]; ++k) gain_[(size_t)k] *= hold_[b];
    }

    // Freeze's level hold. A frozen loop is not a perfect copy: where neighbouring bands sit at
    // different delays, and in the in-between frames of a fractional delay, a little is lost on
    // every pass (0.2 dB on a drum loop, 1 dB on a lone partial split across two bands). Once
    // the loop has gone round three passes frozen (the press and the input fading out are long
    // gone from the average), each band's energy (both channels, averaged over a pass) is held
    // where it was then. The band's gain is proportional, (held / now)^0.15, closing 30 % of the
    // gap in energy per pass, times a slow integral (5 % per pass) that takes out what is left;
    // a gain that only accumulated would be a second integrator around the loop, and it swings.
    void holdLevel()
    {
        float most = 0.0f;
        for (int c = 0; c < 2; ++c)
            for (int b = 0; b < kBands; ++b) most = std::fmax(most, off_[c][b]);
        float pass = (tNow_ + most) / sr_;
        pass = pass < 0.25f ? 0.25f : (pass > 6.0f ? 6.0f : pass);
        const float a = frameSec_ / pass;
        for (int b = 0; b < kBands; ++b)
            passEnergy_[b] += a * (ch_[0].bandEnergy()[b] + ch_[1].bandEnergy()[b] - passEnergy_[b]);
        float want[kBands];
        for (float& w : want) w = 1.0f;
        if (freeze_ < 0.999f)
        {
            frozenFor_ = 0.0f;
            for (float& in : holdSum_) in = 0.0f;
        }
        else if ((frozenFor_ += frameSec_) < 3.0f * pass)
            for (int b = 0; b < kBands; ++b) heldEnergy_[b] = passEnergy_[b];
        else
        {
            float loudest = 0.0f;
            for (float e : heldEnergy_) loudest = std::fmax(loudest, e);
            for (int b = 0; b < kBands; ++b)
            {
                if (heldEnergy_[b] < 1.0e-6f * loudest || passEnergy_[b] <= 0.0f) continue;
                const float gap = std::log2(heldEnergy_[b] / passEnergy_[b]);   // energy, in octaves
                float& in = holdSum_[b];
                in += 0.05f * a * gap;
                in = in < -2.0f ? -2.0f : (in > 2.0f ? 2.0f : in);
                const float g = std::exp2(0.15f * gap + 0.5f * in);
                want[b] = g < 0.5f ? 0.5f : (g > 2.0f ? 2.0f : g);
            }
        }
        const float glide = frameSec_ / 0.1f;
        for (int b = 0; b < kBands; ++b) hold_[b] += glide * (want[b] - hold_[b]);
    }

    // Once per hop: glide the settings one frame, run Freeze, set the frame's offsets and colour.
    void startHop()
    {
        hopEnd_ = pos_;
        ++frame_;
        const Settings& t = target_;
        Settings& s = now_;
        const float g = 1.0f - std::exp(-frameSec_ / 0.06f);   // 60 ms glides
        s.spread += g * (t.spread - s.spread);
        s.drift += g * (t.drift - s.drift);
        s.width += g * (t.width - s.width);
        s.damp += g * (t.damp - s.damp);
        s.smear += g * (t.smear - s.smear);
        s.climbSt += g * (t.climbSt - s.climbSt);
        s.shape = t.shape; s.steps = t.steps; s.seed = t.seed;
        drift_[0].update(t.driftHz * frameSec_);
        drift_[1].update(t.driftHz * frameSec_);

        // Freeze: the crossfade rises (80 ms) once the loop holds something, so a press in
        // silence waits for the first echo; it falls over 300 ms.
        const bool sounding = wetEnv_ > 0.001f;
        if (t.freeze && !freezeWas_) captured_ = false;
        if (t.freeze && sounding) captured_ = true;
        freezeWas_ = t.freeze;
        const float zTarget = (t.freeze && captured_) ? 1.0f : 0.0f;
        const float up = frameSec_ / 0.08f, down = frameSec_ / 0.3f;
        freeze_ += zTarget > freeze_ ? std::fmin(up, zTarget - freeze_) : -std::fmin(down, freeze_ - zTarget);

        // Offsets. A new pattern, or a target that jumped (Time crossfading to a new length),
        // crossfades to the new set over 8 hops; anything else glides, at most 30 % of a hop per
        // hop (a doppler of about 4.5 semitones at the fastest).
        float o[2][kBands];
        targetOffsets(tNow_, s.spread, s.drift, s.width, s.shape, s.steps, s.seed, o);
        const int pid = patternId(s);
        if (fadeStep_ > 0)
        {
            ++fadeStep_;
            fade_ = (float)fadeStep_ / (float)(kPatternFade + 1);
            if (fadeStep_ > kPatternFade)
            {
                for (int c = 0; c < 2; ++c)
                    for (int b = 0; b < kBands; ++b) { off_[c][b] = nextOff_[c][b]; tap_[c][b] = next_[c][b]; }
                fadeStep_ = 0;
                fade_ = 0.0f;
            }
        }
        if (fadeStep_ == 0)
        {
            float jump = 0.0f;
            for (int c = 0; c < 2; ++c)
                for (int b = 0; b < kBands; ++b)
                    jump = std::fmax(jump, std::fabs(o[c][b] - off_[c][b]) / (0.15f * off_[c][b] + 1024.0f));
            if (pid != patternNow_ || jump > 1.0f)
            {
                patternNow_ = pid;
                for (int c = 0; c < 2; ++c)
                    for (int b = 0; b < kBands; ++b) { nextOff_[c][b] = o[c][b]; next_[c][b].set(o[c][b]); }
                fadeStep_ = 1;
                fade_ = 1.0f / (float)(kPatternFade + 1);
            }
            else
            {
                const float most = 0.3f * (float)kHop, k = 1.0f - std::exp(-frameSec_ / 0.05f);
                for (int c = 0; c < 2; ++c)
                    for (int b = 0; b < kBands; ++b)
                    {
                        float d = k * (o[c][b] - off_[c][b]);
                        d = d > most ? most : (d < -most ? -most : d);
                        off_[c][b] += d;
                        tap_[c][b].set(off_[c][b]);
                    }
            }
        }
        for (int b = 0; b < kBands; ++b)
            vizOffset_[b] = fadeStep_ > 0 ? nextOff_[0][b] : off_[0][b];

        // Climb: the ratio glides with the semitones; the vocoder fades in while Climb is away
        // from 0 and out when it comes back or Freeze holds the loop.
        ratio_ = std::exp2(s.climbSt * (1.0f / 12.0f));
        const bool climbing = (std::fabs(t.climbSt) > 1.0e-3f || std::fabs(s.climbSt) > 1.0e-3f) && freeze_ < 0.5f;
        climbMix_ += climbing ? std::fmin(1.0f / kClimbFade, 1.0f - climbMix_) : -std::fmin(1.0f / kClimbFade, climbMix_);
        colour_.ratio = ratio_;
        colour_.climbMix = climbMix_;

        // Smear, less of it as Freeze holds the loop. Frames of random phase add in power: at
        // full Smear 3.1 dB lower with these windows; the correlation left between frames is
        // sinc^2 of the turn, so the gain back follows it.
        const float sm = s.smear * (1.0f - freeze_);
        colour_.smear = sm;
        colour_.turnA = turns_.data() + (smearRng_.next() & (uint32_t)(kRandom - 1));
        colour_.turnB = turns_.data() + (smearRng_.next() & (uint32_t)(kRandom - 1));
        {
            const float x = kPi * sm;
            const float c = x > 1.0e-4f ? std::sin(x) / x : 1.0f;
            const float p = 0.486f + (1.0f - 0.486f) * c * c;
            colour_.smearGain = 1.0f / std::sqrt(p);
        }
        updateDamp(s.damp, freeze_);
        colour_.gain = gain_.data();
        colour_.keepDc = freeze_;
    }

    void publish()
    {
        holdLevel();
        for (int b = 0; b < kBands; ++b)
            vizEnergy_[b] = std::fmax(ch_[0].bandEnergy()[b], ch_[1].bandEnergy()[b]);
    }

    float sr_ = 44100.0f, frameSec_ = 0.0058f, smoothCoef_ = 0.001f, timeCoef_ = 0.0003f;
    RealFFT fft_;
    Buffer anaWin_, synWin_, gain_, dampTable_, binOct_, line_[2], turns_;
    Rng smearRng_;
    uint32_t delayMask_ = 0;
    Channel ch_[2];
    DriftPaths drift_[2];
    Settings target_, now_;
    Colour colour_;
    BandTap tap_[2][kBands], next_[2][kBands];
    float off_[2][kBands] = {}, nextOff_[2][kBands] = {};
    float fade_ = 0.0f;
    int fadeStep_ = 0, patternNow_ = 0;
    float ratio_ = 1.0f, climbMix_ = 0.0f, dampNow_ = 1.0e9f;
    float mix_ = 0.35f, gain_v_ = 1.0f, fb_ = 0.0f, mix1_ = 0.35f, gain1_ = 1.0f, fb1_ = 0.0f, in_ = 1.0f, in1_ = 1.0f;
    float tNow_ = 11025.0f, tOld_ = 11025.0f;
    int timeFadeLeft_ = 0, timeFadeLen_ = 1323;
    float lowCut_ = 40.0f, highCut_ = 20000.0f;
    Svf hp_[2], lp_[2];
    float freeze_ = 0.0f, wetEnv_ = 0.0f, wetPeak_ = 0.0f;
    bool freezeWas_ = false, captured_ = false;
    int duckState_ = 0, duckLeft_ = 0, duckLen_ = 441, inFadeLeft_ = 0, inFadeLen_ = 441;
    uint32_t pos_ = 0, hopEnd_ = 0, frame_ = 0;
    int hopPos_ = kHop, slice_ = kSlices;
    float vizEnergy_[kBands] = {}, vizOffset_[kBands] = {};
    float hold_[kBands], holdSum_[kBands] = {}, passEnergy_[kBands] = {}, heldEnergy_[kBands] = {};
    float frozenFor_ = 0.0f;
};

} // namespace ripple

#endif // RIPPLE_DSP_H
