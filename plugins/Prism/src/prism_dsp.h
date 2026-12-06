// prism_dsp.h - Prism's spectral engine: a phase-locked phase vocoder, 2048 points, 4x overlap.
//
// SPDX-License-Identifier: MIT
//
// Per channel, every hop of 512 samples (11.6 ms):
//
//   analyse   the last 2048 input samples, Hann windowed, rotated by half a frame so the window's
//             centre is time 0 ("zero phase": a steady partial then has the same phase in every
//             bin of its main lobe), real FFT -> X[k]
//   bins      per bin, four at a time: magnitude M and unit phasor V = X / M; the phase advance
//             since the last frame as a complex number R = X conj(Xprev); Blur smooths M and R
//             (S, Rs: a quick rise, a Blur-time fall); Freeze crossfades S towards a captured
//             spectrum F (and Rs towards its captured advance). The result is the source
//             magnitude A[k], plus how much of it is the live input (w = M / A)
//   peaks     the partials: bins louder than the two on either side. Each peak owns the bins
//             half way to its neighbours: its main lobe and whatever noise sits around it. Per
//             peak, four at a time: its true frequency f from the phase of R (one atan2), the new
//             frequency g = drift(stretch(f) x Pitch + Shift), the whole bins D = round(g - f)
//             its region moves by, and its synthesis phasor U advanced by g (one sin/cos)
//   synth     every bin of a region takes the peak's phasor, keeping its own phase relative to
//             the peak where the input is live (identity phase locking) and the peak's alone
//             where the sound is a blur tail or a freeze (rigid locking, exact for zero-phase
//             lobes). Bins whose phase advance is unlike their neighbours' (noise, not a
//             partial) take a random phase each frame in a tail or a freeze instead, so a held
//             noise stays a noise rather than buzzing at the hop rate. The region lands D bins
//             away, so each partial's lobe moves whole. Thin gates regions by their peak, Tilt
//             weights bins (with a gain, averaged over 250 ms, that keeps the wet's loudness).
//             The phasors are written back, so a partial that moves to a neighbouring bin keeps
//             its phase
//   inverse   inverse FFT, rotate back, Hann window again, overlap-add (window^2 sums to 1.5 at
//             4x overlap, folded into the synthesis window)
//
// Only peaks need a frequency and a phase, so the transcendental work is per partial (100 to 300
// a frame), not per bin. With no transform, no blur and no freeze the output is the input
// exactly (identity locking), delayed by the latency.
//
// Latency and the spread of work. The six steps of each channel run as twelve slices spread
// across the next hop (left and right alternating, one slice every 43 samples), so a block of 32
// frames on the MPC carries one slice and never a whole frame. That costs one hop of latency:
// kLatency = 2048 + 512 = 2560 samples (58 ms). The dry path is delayed by the same amount and the
// plugin reports it, so wet and dry stay aligned.

#ifndef PRISM_DSP_H
#define PRISM_DSP_H

#include "prism_fft.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace prism {

constexpr int kN = 2048;                 // frame
constexpr int kHop = 512;                // 4x overlap
constexpr int kBins = kN / 2;            // bins 0..1023 processed; Nyquist always 0
constexpr int kLatency = kN + kHop;      // samples
constexpr int kNodeStep = 4;             // drift field: one random path every 4 bins (86 Hz)
constexpr int kNodes = kBins / kNodeStep + 2;
constexpr int kInRing = 4096, kOutRing = 8192;
constexpr int kVizBands = 24;
constexpr float kPi = 3.14159265358979f;
constexpr float kHalfPi = 1.57079632679490f;
constexpr float kPeakFloor = 1.0e-4f;    // |X| under this is no partial (about -134 dBFS)

// ---------------------------------------------------------------------------------------------
// Small maths, four lanes at a time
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

// 1 / sqrt(x) for x > 0, about 1e-7 relative.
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

// 2^x for four lanes (|x| < 60), about 3e-6 relative.
inline F4 exp2v(F4 x)
{
    x = vmin(vmax(x, splat(-60.0f)), splat(60.0f));
    const F4 fl = vfloor(x), f = x - fl;
    const F4 p = splat(1.0f) + f * (splat(0.693147182f) + f * (splat(0.240226507f) + f * (splat(0.0555041087f) +
                 f * (splat(0.00961812911f) + f * splat(0.00133335581f)))));
    return (F4)((I4)p + (__builtin_convertvector(fl, I4) << 23));
}

// log2(x) for x > 0, about 1e-5.
inline F4 log2v(F4 x)
{
    const I4 bits = (I4)x;
    const F4 e = toF(((bits >> 23) & splatI(0xFF)) - splatI(127));
    const F4 m = (F4)((bits & splatI(0x007FFFFF)) | splatI(0x3F800000));   // 1..2
    const F4 t = (m - splat(1.0f)) * recip4(m + splat(1.0f)), t2 = t * t;
    return e + t * (splat(2.88539008f) + t2 * (splat(0.961796694f) + t2 * (splat(0.577078016f) + t2 * splat(0.412198021f))));
}

inline float fastLog2(float x) { return log2v(splat(x))[0]; }
inline float fastExp2(float x) { return exp2v(splat(x))[0]; }

struct Rng
{
    uint32_t s = 0x9E3779B9u;
    float bipolar() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(s >> 8) * (2.0f / 16777216.0f) - 1.0f; }
    float unit() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(s >> 8) * (1.0f / 16777216.0f); }
};

// For each 4-bit mask of peaks among four bins: how many, and which lanes, in order (unused
// lanes 0). Built at compile time, so the audio thread never runs a static's init guard.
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

// ---------------------------------------------------------------------------------------------
// Drift: one slow random path per 4 bins, smoothstep between random targets, each path at its own
// rate (0.6x to 1.4x the Drift Rate). Bins between paths interpolate, so the bins of one partial's
// lobe share a path and a partial that moves a bin bends smoothly.
// ---------------------------------------------------------------------------------------------

class DriftField
{
public:
    void seed(uint32_t s)
    {
        rng_.s = s ? s : 1u;
        for (int i = 0; i < kNodes; ++i)
        {
            a_[i] = rng_.bipolar();
            b_[i] = rng_.bipolar();
            phase_[i] = rng_.unit();
            rate_[i] = 0.6f + 0.8f * rng_.unit();
        }
        update(0.0f);
    }

    // advance: cycles of the base rate since the last frame.
    void update(float advance)
    {
        for (int i = 0; i < kNodes; ++i)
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

    // -1..1 at a fractional bin.
    float at(float bin) const
    {
        float x = bin * (1.0f / (float)kNodeStep);
        if (x < 0.0f) x = 0.0f;
        int i = (int)x;
        if (i > kNodes - 2) i = kNodes - 2;
        float t = x - (float)i;
        if (t > 1.0f) t = 1.0f;
        return value_[i] + (value_[i + 1] - value_[i]) * t;
    }

private:
    Rng rng_;
    float a_[kNodes], b_[kNodes], phase_[kNodes], rate_[kNodes], value_[kNodes];
};

// ---------------------------------------------------------------------------------------------
// What one frame does, shared by both channels (set by the engine at the start of each hop).
// ---------------------------------------------------------------------------------------------

struct FrameControl
{
    float cAtt = 1.0f, cRel = 1.0f;   // Blur: per-frame one-pole coefficients, rising and falling
    float level = 1.0f;               // Blur's loudness compensation (a long Blur piles up energy)
    float tiltGain = 1.0f;            // Tilt's loudness compensation
    float freeze = 0.0f;              // 0 live .. 1 frozen
    bool release = false;             // Freeze just let go: the frozen spectrum becomes Blur's tail
    float slot = 0.0f;                // 0 slot A .. 1 slot B (a retrigger crossfades between them)
    int capture = -1;                 // capture into this slot during this frame (-1: none)
    float ratio = 1.0f;               // Pitch
    float shiftBins = 0.0f;           // Shift in bins
    float stretch = 0.0f;             // exponent: g = f (f / root)^stretch
    float thinDb = 0.0f;              // Thin: regions this far under the loudest peak fade; 0 = off
    float driftCents = 0.0f;
    float spread = 0.0f;              // right channel's share of its own drift paths
};

// ---------------------------------------------------------------------------------------------
// One channel's spectral state.
// ---------------------------------------------------------------------------------------------

class Channel
{
public:
    void prepare(RealFFT* fft, const float* anaWinRot, const float* synWinRot, const float* tilt)
    {
        fft_ = fft; anaWin_ = anaWinRot; synWin_ = synWinRot; tilt_ = tilt;
        const size_t nb = (size_t)kBins + 8;
        forBins([](Buffer& b) { b.allocate((size_t)kBins + 8); });
        frame_.allocate((size_t)kN);
        inRing_.allocate((size_t)kInRing);
        outRing_.allocate((size_t)kOutRing);
        for (Buffer* b : {&pf_, &pa_, &p0_, &p1_, &pv0_, &pv1_, &pu0_, &pu1_, &pk_, &pdv_, &pg_, &pq0_, &pq1_, &pr0_, &pr1_, &pon_})
            b->allocate(nb);
        peak_.assign(nb, 0);
        shift_.assign(nb, 0);
        br_.allocate((size_t)kBins + 16);
        bi_.allocate((size_t)kBins + 16);
        // Random unit phasors, read from a random offset each frame.
        rnd0_.allocate((size_t)(kRandom + kBins + 8));
        rnd1_.allocate((size_t)(kRandom + kBins + 8));
        Rng r;   // the same table and draws on both sides: with Spread at 0 a mono input stays mono
        r.s = 0x2545F491u;
        for (int i = 0; i < kRandom + kBins + 8; ++i)
        {
            const float a = 2.0f * kPi * r.unit();
            rnd0_[(size_t)i] = std::cos(a);
            rnd1_[(size_t)i] = std::sin(a);
        }
        inRing_.clear();
        clear();
    }

    // Empties the spectra and the output. The input history stays: a frame analysed after a
    // clear sees the sound as it was, not a step from silence, which would come out a click.
    void clear()
    {
        forBins([](Buffer& b) { b.clear(); });
        br_.clear();
        bi_.clear();
        rng_.s = 0xB5297A4Du;
        for (int k = 0; k < kBins + 8; ++k) ur_[(size_t)k] = 1.0f;
        frame_.clear();
        outRing_.clear();
        numPeaks_ = 0;
        rootLog_ = 3.0f;
        liveEnergy_ = 0.0f;
        lastEnergy_ = 0.0f;
    }

    // Per sample: the input (with feedback) in, the overlap-added output for `latency` ago out.
    void write(uint32_t pos, float x) { inRing_[pos & (kInRing - 1)] = x; }
    float read(uint32_t pos)
    {
        float& o = outRing_[(pos - (uint32_t)kLatency) & (kOutRing - 1)];
        const float v = o;
        o = 0.0f;
        return v;
    }

    // ---- the six slices of one frame; `end` is the hop boundary the frame ends at ----

    void analyse(uint32_t end)
    {
        float* f = frame_.data();
        const uint32_t start = end - (uint32_t)kN;
        // Zero phase: the frame's second half first.
        ringCopy(f, inRing_.data(), kInRing, start + kN / 2, kN / 2);
        ringCopy(f + kN / 2, inRing_.data(), kInRing, start, kN / 2);
        for (int i = 0; i < kN; i += 4) store4(f + i, load4(f + i) * load4(anaWin_ + i));
        fft_->forward(f, xr_.data(), xi_.data());
    }

    void bins(int from, int to, const FrameControl& c)
    {
        if (c.release) releaseFreeze(from, to, c);
        const F4 cAtt = splat(c.cAtt), cRel = splat(c.cRel), z = splat(c.freeze), y = splat(c.slot);
        const F4 tiny = splat(1.0e-20f), live = splat(1.0f - c.freeze), level = splat(c.level);
        const bool frozen = c.freeze > 0.0f;
        F4 energy = splat(0.0f);
        for (int k = from; k < to; k += 4)
        {
            const F4 xr = load4(xr_.data() + k), xi = load4(xi_.data() + k);
            const F4 p = xr * xr + xi * xi + tiny;
            const F4 inv = rsqrt4(p);
            const F4 m = p * inv;
            // A silent bin's phase is 0, so a tail or a freeze over silence keeps its phasor.
            const I4 silent = p < splat(1.0e-18f);
            store4(vr_.data() + k, vselect(silent, splat(1.0f), xr * inv));
            store4(vi_.data() + k, vselect(silent, splat(0.0f), xi * inv));
            const F4 pr = load4(pr_.data() + k), pi = load4(pi_.data() + k);
            const F4 rr = xr * pr + xi * pi, ri = xi * pr - xr * pi;
            // An onset: 6 dB or more louder than a hop ago (from silence, anything is one).
            store4(on_.data() + k, (F4)((p > splat(4.0f) * (pr * pr + pi * pi)) & (I4)splat(1.0f)));
            store4(pr_.data() + k, xr);
            store4(pi_.data() + k, xi);
            F4 s = load4(s_.data() + k);
            const F4 coef = vselect(m > s, cAtt, cRel);
            s += coef * (m - s);
            store4(s_.data() + k, s);
            F4 srr = load4(rr_.data() + k), sri = load4(ri_.data() + k);
            srr += coef * (rr - srr);
            sri += coef * (ri - sri);
            store4(rr_.data() + k, srr);
            store4(ri_.data() + k, sri);
            // The phase advance heard (Freeze's where frozen), as a unit phasor, for synth's
            // tonality: the bins of one partial's lobe all advance alike.
            F4 b0 = srr, b1 = sri;
            if (frozen)
            {
                const F4 ra = load4(fr_[0].data() + k), ia = load4(fi_[0].data() + k);
                b0 += z * (ra + y * (load4(fr_[1].data() + k) - ra) - srr);
                b1 += z * (ia + y * (load4(fi_[1].data() + k) - ia) - sri);
            }
            const F4 nb = rsqrt4(b0 * b0 + b1 * b1 + tiny);
            store4(br_.data() + 4 + k, b0 * nb);
            store4(bi_.data() + 4 + k, b1 * nb);
            energy += s * s;
            const F4 fa = load4(f_[0].data() + k), fb = load4(f_[1].data() + k), sc = s * level;
            const F4 a = sc + z * (fa + y * (fb - fa) - sc);
            store4(a_.data() + k, a);
            store4(w_.data() + k, vmin(m, a) * recip4(a + tiny) * live);
        }
        liveEnergy_ += energy[0] + energy[1] + energy[2] + energy[3];
    }

    void peaks(const FrameControl& c, const DriftField& d0, const DriftField& d1, bool right)
    {
        if (c.capture >= 0) captureInto(c.capture, c.level);
        lastEnergy_ = liveEnergy_;
        liveEnergy_ = 0.0f;

        // Partials: louder than both bins on either side, from bin 2 (43 Hz) to bin 1019.
        static constexpr LaneTable lanes{};
        const float* A = a_.data();
        int n = 0;
        F4 maxA = splat(0.0f);
        for (int k = 2; k < kBins - 4; k += 4)
        {
            const F4 a = load4(A + k);
            const I4 m = (a > load4(A + k - 1)) & (a >= load4(A + k + 1)) & (a > load4(A + k - 2)) &
                         (a >= load4(A + k + 2)) & (a > splat(kPeakFloor));
            maxA = vmax(maxA, vselect(m, a, splat(0.0f)));
            const I4 bitsv = m & I4{1, 2, 4, 8};
            const int nib = bitsv[0] | bitsv[1] | bitsv[2] | bitsv[3];
            const int8_t* l = lanes.lane[nib];
            peak_[(size_t)n] = k + l[0];
            peak_[(size_t)n + 1] = k + l[1];
            peak_[(size_t)n + 2] = k + l[2];
            peak_[(size_t)n + 3] = k + l[3];
            n += lanes.count[nib];
        }
        numPeaks_ = n;
        if (n == 0) return;
        const float loudest = std::fmax(std::fmax(maxA[0], maxA[1]), std::fmax(maxA[2], maxA[3]));

        // Gather what each peak needs, padded to a whole vector with copies of the last peak.
        const float z = c.freeze, y = c.slot;
        const int padded = (n + 3) & ~3;
        for (int i = 0; i < padded; ++i)
        {
            const size_t k = (size_t)peak_[(size_t)(i < n ? i : n - 1)];
            float r0 = rr_[k], r1 = ri_[k];
            if (z > 0.0f)
            {
                const float f0 = fr_[0][k] + y * (fr_[1][k] - fr_[0][k]), f1 = fi_[0][k] + y * (fi_[1][k] - fi_[0][k]);
                r0 += z * (f0 - r0);
                r1 += z * (f1 - r1);
            }
            p0_[(size_t)i] = r0; p1_[(size_t)i] = r1;
            pa_[(size_t)i] = A[k];
            pv0_[(size_t)i] = vr_[k]; pv1_[(size_t)i] = vi_[k];
            pu0_[(size_t)i] = ur_[k]; pu1_[(size_t)i] = ui_[k];
            pk_[(size_t)i] = (float)k;
            pon_[(size_t)i] = on_[k] * w_[k];   // a live onset restarts the partial at the input's phase
        }

        // True frequencies in bins: a bin centre advances k pi / 2 per hop; the rest is the
        // deviation, within +-2 bins.
        for (int i = 0; i < padded; i += 4)
        {
            const F4 r0 = load4(p0_.data() + i), r1 = load4(p1_.data() + i), k = load4(pk_.data() + i);
            const I4 lane = __builtin_convertvector(k, I4) & splatI(3);
            F4 dev = atan2v(r1, r0) - toF(lane) * splat(kHalfPi);
            dev -= splat(2.0f * kPi) * vfloor(dev * splat(0.5f / kPi) + splat(0.5f));
            const I4 none = (r0 == splat(0.0f)) & (r1 == splat(0.0f));
            store4(pf_.data() + i, vselect(none, k, k + dev * splat(2.0f / kPi)));
        }

        // Stretch's root: the lowest peak within 30 dB of the loudest, gliding in log frequency.
        if (c.stretch != 0.0f)
            for (int i = 0; i < n; ++i)
                if (pa_[(size_t)i] >= loudest * 0.0316f)
                {
                    rootLog_ += 0.15f * (fastLog2(std::fmax(pf_[(size_t)i], 1.5f)) - rootLog_);
                    break;
                }

        // Drift: each peak reads its own path (the right channel blends in its own field).
        const bool drift = c.driftCents != 0.0f;
        if (drift)
            for (int i = 0; i < padded; ++i)
            {
                const float f = pf_[(size_t)i];
                float dv = d0.at(f);
                if (right) dv += c.spread * (d1.at(f) - dv);
                pdv_[(size_t)i] = dv;
            }

        // The new frequency, the region's move, its gain, and the advanced phasor.
        const float thinT = c.thinDb > 0.0f ? loudest * fastExp2(-c.thinDb * (1.0f / 6.0206f)) : 0.0f;
        const F4 ratio = splat(c.ratio), shiftB = splat(c.shiftBins), root = splat(rootLog_);
        const F4 stretch = splat(c.stretch), driftScale = splat(c.driftCents * (1.0f / 1200.0f)), thin = splat(thinT);
        for (int i = 0; i < padded; i += 4)
        {
            const F4 f = load4(pf_.data() + i);
            F4 g = f;
            if (c.stretch != 0.0f) g = f * exp2v(stretch * (log2v(vmax(f, splat(0.5f))) - root));
            g = g * ratio + shiftB;
            if (drift) g = g * exp2v(driftScale * load4(pdv_.data() + i));
            const I4 inside = (g >= splat(0.75f)) & (g <= splat((float)kBins - 2.0f));
            F4 gain = vselect(inside, splat(1.0f), splat(0.0f));
            if (thinT > 0.0f)
            {
                const F4 q = thin * recip4(load4(pa_.data() + i) + splat(1.0e-20f)), q2 = q * q;
                gain = gain * recip4(splat(1.0f) + q2 * q2);
            }
            store4(pg_.data() + i, gain);
            const I4 d = __builtin_convertvector(vfloor(g - f + splat(0.5f)), I4);
            shift_[(size_t)i] = d[0]; shift_[(size_t)i + 1] = d[1]; shift_[(size_t)i + 2] = d[2]; shift_[(size_t)i + 3] = d[3];

            // g bins of phase per hop: g x pi / 2, taken in turns so large g keeps its precision.
            const F4 turns = vmax(g, splat(0.0f)) * splat(0.25f);
            F4 sn, cs;
            sincosv((turns - vfloor(turns)) * splat(2.0f * kPi), sn, cs);
            const F4 u0 = load4(pu0_.data() + i), u1 = load4(pu1_.data() + i);
            F4 n0 = u0 * cs - u1 * sn, n1 = u0 * sn + u1 * cs;
            const F4 norm = rsqrt4(n0 * n0 + n1 * n1 + splat(1.0e-30f));
            const F4 v0 = load4(pv0_.data() + i), v1 = load4(pv1_.data() + i);
            const I4 onset = load4(pon_.data() + i) > splat(0.5f);
            n0 = vselect(onset, v0, n0 * norm);
            n1 = vselect(onset, v1, n1 * norm);
            store4(pu0_.data() + i, n0);
            store4(pu1_.data() + i, n1);
            // The peak's turn since the last frame, for the bins that are not live.
            store4(pr0_.data() + i, n0 * u0 + n1 * u1);
            store4(pr1_.data() + i, n1 * u0 - n0 * u1);
            // Q = U conj(V_peak): the rotation from the input's phase to the output's.
            store4(pq0_.data() + i, n0 * v0 + n1 * v1);
            store4(pq1_.data() + i, n1 * v0 - n0 * v1);
        }
    }

    // Adds the frame's loudest bin per band into `bands` when `viz` (one channel per hop).
    void synth(bool viz, float* bands, const int* bandEdge, float tiltGainNow, bool ownRandom)
    {
        yr_.clear();
        yi_.clear();
        powPre_ = powPost_ = 0.0f;
        const int n = numPeaks_;
        if (n == 0) return;
        // Each region's values over its bins: from half way to the previous peak to half way to
        // the next (bin 0 and the top bins join the first and last regions). Whole vectors from
        // each region's first bin: the last one runs into the next region, which then writes
        // over it (the arrays have room for the overrun past the top).
        float* E0 = e0_.data(); float* E1 = e1_.data(); float* EG = eg_.data();
        float* ER0 = er0_.data(); float* ER1 = er1_.data();
        for (int i = 0; i < n; ++i)
        {
            const int lo = i == 0 ? 0 : (peak_[(size_t)i - 1] + peak_[(size_t)i] + 1) >> 1;
            const int hi = i == n - 1 ? kBins : (peak_[(size_t)i] + peak_[(size_t)i + 1] + 1) >> 1;
            const F4 q0 = splat(pq0_[(size_t)i]), q1 = splat(pq1_[(size_t)i]), g = splat(pg_[(size_t)i]);
            const F4 r0 = splat(pr0_[(size_t)i]), r1 = splat(pr1_[(size_t)i]);
            for (int k = lo; k < hi; k += 4)
            {
                store4(E0 + k, q0); store4(E1 + k, q1); store4(EG + k, g); store4(ER0 + k, r0); store4(ER1 + k, r1);
            }
        }
        // Every bin's phasor. Where live, the input's phase turned by the peak's rotation from
        // input to output (identity locking: the input comes back exactly). Where not (a Blur
        // tail, a freeze), a tonal bin (one that advances like a neighbour: a partial's lobe)
        // keeps its last phasor turned as far as its peak turned, so the partial stays whole;
        // a noisy one takes a new random phase every frame. Holding a noisy region's shape
        // would replay the same grain every hop, and a frozen drum hit would buzz at 86 Hz.
        const float* B0 = br_.data() + 4; const float* B1 = bi_.data() + 4;
        // The right side reads its own stretch of the table once Spread is up.
        const int off = ((int)(rng_.unit() * (float)kRandom) + (ownRandom ? kRandom / 2 : 0)) & (kRandom - 1);
        const float* RN0 = rnd0_.data() + off; const float* RN1 = rnd1_.data() + off;
        const F4 tiltGain = splat(tiltGainNow), one = splat(1.0f);
        F4 sumPre = splat(0.0f), sumPost = splat(0.0f);
        for (int k = 0; k < kBins; k += 4)
        {
            const F4 w = load4(w_.data() + k), q0 = load4(E0 + k), q1 = load4(E1 + k);
            const F4 v0 = load4(vr_.data() + k), v1 = load4(vi_.data() + k);
            F4 u0 = q0 * v0 - q1 * v1, u1 = q0 * v1 + q1 * v0;
            F4 pre = load4(a_.data() + k) * load4(EG + k);
            if (std::fmin(std::fmin(w[0], w[1]), std::fmin(w[2], w[3])) < 0.9999f)
            {
                const F4 o0 = load4(ur_.data() + k), o1 = load4(ui_.data() + k);
                const F4 r0 = load4(ER0 + k), r1 = load4(ER1 + k);
                F4 g0 = r0 * o0 - r1 * o1, g1 = r0 * o1 + r1 * o0;
                const F4 b0 = load4(B0 + k), b1 = load4(B1 + k);
                const F4 up = b0 * load4(B0 + k + 1) + b1 * load4(B1 + k + 1);
                const F4 dn = b0 * load4(B0 + k - 1) + b1 * load4(B1 + k - 1);
                F4 ton = vmax(vmax(up, dn), splat(0.0f));
                ton = ton * ton;
                const F4 n0 = load4(RN0 + k), n1 = load4(RN1 + k);
                g0 = n0 + ton * (g0 - n0);
                g1 = n1 + ton * (g1 - n1);
                const F4 l0 = u0, l1 = u1;
                u0 = g0 + w * (l0 - g0);
                u1 = g1 + w * (l1 - g1);
                const F4 n2 = u0 * u0 + u1 * u1;
                const I4 small = n2 < splat(1.0e-6f);
                const F4 inv = rsqrt4(vmax(n2, splat(1.0e-6f)));
                u0 = vselect(small, l0, u0 * inv);
                u1 = vselect(small, l1, u1 * inv);
                // Frames of random phase add in power, not in amplitude: 3.1 dB lower with
                // these windows, made up by as much as the bin is random.
                pre = pre * (one + splat(0.434f) * (one - ton) * (one - w));
            }
            store4(ur_.data() + k, u0);
            store4(ui_.data() + k, u1);
            const F4 tilted = pre * load4(tilt_ + k), amp = tilted * tiltGain;
            sumPre += pre * pre;
            sumPost += tilted * tilted;
            store4(t0_.data() + k, amp * u0);
            store4(t1_.data() + k, amp * u1);
        }
        // Each region lands D bins away, onto Y (cleared above): whole vectors, the lanes past
        // the region's end adding nothing.
        float* Y0 = yr_.data(); float* Y1 = yi_.data();
        const float* T0 = t0_.data(); const float* T1 = t1_.data();
        const F4 lanes = {0.0f, 1.0f, 2.0f, 3.0f}, zero = splat(0.0f);
        for (int i = 0; i < n; ++i)
        {
            if (pg_[(size_t)i] == 0.0f) continue;
            const int d = shift_[(size_t)i];
            const int lo = i == 0 ? 0 : (peak_[(size_t)i - 1] + peak_[(size_t)i] + 1) >> 1;
            const int hi = i == n - 1 ? kBins : (peak_[(size_t)i] + peak_[(size_t)i + 1] + 1) >> 1;
            const int from = lo + d < 1 ? 1 - d : lo, to = hi + d > kBins ? kBins - d : hi;
            const F4 end = splat((float)to);
            for (int k = from; k < to; k += 4)
            {
                const I4 in = (splat((float)k) + lanes) < end;
                store4(Y0 + k + d, load4(Y0 + k + d) + vselect(in, load4(T0 + k), zero));
                store4(Y1 + k + d, load4(Y1 + k + d) + vselect(in, load4(T1 + k), zero));
            }
        }
        powPre_ = sumPre[0] + sumPre[1] + sumPre[2] + sumPre[3];
        powPost_ = sumPost[0] + sumPost[1] + sumPost[2] + sumPost[3];
        if (!viz) return;
        for (int b = 0; b < kVizBands; ++b)
        {
            float m = 0.0f;
            for (int k = bandEdge[b]; k < bandEdge[b + 1]; ++k)
            {
                const float v = Y0[k] * Y0[k] + Y1[k] * Y1[k];
                m = v > m ? v : m;
            }
            if (m > bands[b]) bands[b] = m;
        }
    }

    void inverse(uint32_t end)
    {
        yr_[0] = 0.0f; yi_[0] = 0.0f;
        yr_[(size_t)kBins] = 0.0f; yi_[(size_t)kBins] = 0.0f;
        float* f = frame_.data();
        fft_->inverse(yr_.data(), yi_.data(), f);
        for (int i = 0; i < kN; i += 4) store4(f + i, load4(f + i) * load4(synWin_ + i));
        const uint32_t start = end - (uint32_t)kN;
        ringAdd(outRing_.data(), kOutRing, start + kN / 2, f, kN / 2);   // undo the zero-phase turn
        ringAdd(outRing_.data(), kOutRing, start, f + kN / 2, kN / 2);
    }

    float lastEnergy() const { return lastEnergy_; }
    float powerPre() const { return powPre_; }     // the last frame's power before Tilt and after
    float powerPost() const { return powPost_; }

private:
    template <typename F>
    void forBins(F f)
    {
        for (Buffer* b : {&xr_, &xi_, &pr_, &pi_, &rr_, &ri_, &s_, &a_, &vr_, &vi_, &w_, &ur_, &ui_, &yr_, &yi_,
                          &f_[0], &f_[1], &fr_[0], &fr_[1], &fi_[0], &fi_[1], &e0_, &e1_, &eg_, &er0_, &er1_, &t0_, &t1_, &on_})
            f(*b);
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

    // Where the frozen spectrum is louder than Blur's, Blur takes it over and lets it fall.
    void releaseFreeze(int from, int to, const FrameControl& c)
    {
        const F4 level = splat(c.level), inv = splat(1.0f / c.level), y = splat(c.slot);
        for (int k = from; k < to; k += 4)
        {
            const F4 fa = load4(f_[0].data() + k), fz = fa + y * (load4(f_[1].data() + k) - fa);
            const F4 s = load4(s_.data() + k);
            const I4 louder = fz > s * level;
            store4(s_.data() + k, vselect(louder, fz * inv, s));
            const F4 ra = load4(fr_[0].data() + k), ia = load4(fi_[0].data() + k);
            const F4 r = ra + y * (load4(fr_[1].data() + k) - ra), i = ia + y * (load4(fi_[1].data() + k) - ia);
            store4(rr_.data() + k, vselect(louder, r, load4(rr_.data() + k)));
            store4(ri_.data() + k, vselect(louder, i, load4(ri_.data() + k)));
        }
    }

    void captureInto(int slot, float level)
    {
        // The frozen spectrum keeps the loudness it was captured at, whatever Blur does later.
        float* f = f_[slot].data();
        for (int k = 0; k < kBins; k += 4) store4(f + k, load4(s_.data() + k) * splat(level));
        std::memcpy(fr_[slot].data(), rr_.data(), sizeof(float) * (size_t)kBins);
        std::memcpy(fi_[slot].data(), ri_.data(), sizeof(float) * (size_t)kBins);
    }

    RealFFT* fft_ = nullptr;
    const float* anaWin_ = nullptr;
    const float* synWin_ = nullptr;
    const float* tilt_ = nullptr;
    Buffer frame_, inRing_, outRing_;
    Buffer xr_, xi_, pr_, pi_, rr_, ri_, s_, a_, vr_, vi_, w_, ur_, ui_, yr_, yi_;
    Buffer f_[2], fr_[2], fi_[2];                    // freeze slots: magnitude and phase advance
    Buffer e0_, e1_, eg_, er0_, er1_, t0_, t1_;      // synth: each bin's region values, its output
    Buffer on_;                                      // 1 where a bin has an onset this frame
    Buffer br_, bi_;                                 // the phase advance heard, unit, from index 4
    Buffer rnd0_, rnd1_;                             // random unit phasors
    Rng rng_;
    static constexpr int kRandom = 4096;
    Buffer pf_, pa_, p0_, p1_, pv0_, pv1_, pu0_, pu1_, pk_, pdv_, pg_, pq0_, pq1_, pr0_, pr1_, pon_;   // per peak
    std::vector<int> peak_, shift_;
    int numPeaks_ = 0;
    float rootLog_ = 3.0f, liveEnergy_ = 0.0f, lastEnergy_ = 0.0f, powPre_ = 0.0f, powPost_ = 0.0f;
};

// ---------------------------------------------------------------------------------------------
// The engine: two channels, the dry delay, the slice scheduler, Freeze and the frame-rate glides.
// ---------------------------------------------------------------------------------------------

struct Settings   // targets, from the plugin once per block
{
    float blurMs = 800.0f, swell = 0.0f;           // Blur: falling time to -60 dB; Swell: rising time / Blur
    float pitchSt = 0.0f, shiftHz = 0.0f, stretch = 0.0f;
    float thin = 0.0f, tilt = 0.0f;                // 0..1, -1..1
    float driftCents = 0.0f, driftHz = 0.3f, spread = 0.0f;
    float feedback = 0.0f, mix = 0.5f, gain = 1.0f;
    bool freeze = false;
};

inline float knee(float x)   // tanh-like, bounded to +-1
{
    x = x < -3.0f ? -3.0f : (x > 3.0f ? 3.0f : x);
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

class Engine
{
public:
    void prepare(double sampleRate)
    {
        sr_ = (float)sampleRate;
        fft_.prepare(kN);
        anaWin_.allocate((size_t)kN);
        synWin_.allocate((size_t)kN);
        tilt_.allocate((size_t)kBins + 8);
        tiltLog_.allocate((size_t)kBins + 8);
        // Both windows turned by half a frame, the way the zero-phase frames are laid out.
        for (int i = 0; i < kN; ++i)
        {
            const int t = (i + kN / 2) & (kN - 1);
            const float w = 0.5f - 0.5f * (float)std::cos(2.0 * M_PI * (double)t / (double)kN);
            anaWin_[(size_t)i] = w;
            synWin_[(size_t)i] = w / (1.5f * (float)kN);   // Hann^2 sums to 1.5 at 4x; the inverse FFT scales by N
        }
        const float binHz = sr_ / (float)kN;
        for (int k = 0; k < kBins + 8; ++k)
            tiltLog_[(size_t)k] = std::log2(std::fmax((float)k, 0.5f) * binHz / 1000.0f);
        for (int b = 0; b <= kVizBands; ++b)
        {
            int e = (int)std::lround(2.0 * std::pow(930.0 / 2.0, (double)b / kVizBands));
            if (b > 0 && e <= bandEdge_[b - 1]) e = bandEdge_[b - 1] + 1;
            bandEdge_[b] = e;
        }
        dry_[0].allocate((size_t)kInRing);
        dry_[1].allocate((size_t)kInRing);
        ch_[0].prepare(&fft_, anaWin_.data(), synWin_.data(), tilt_.data());
        ch_[1].prepare(&fft_, anaWin_.data(), synWin_.data(), tilt_.data());
        smoothCoef_ = 1.0f - std::exp(-1.0f / (0.01f * sr_));   // two in a row: about 30 ms, no corner
        duckLen_ = (int)(0.01f * sr_);
        duckState_ = 0;
        frameSec_ = (float)kHop / sr_;
        clear();
        snap();
    }

    // Empties every spectrum and the wet path (the dry delay keeps playing).
    void clear()
    {
        ch_[0].clear();
        ch_[1].clear();
        drift_[0].seed(0x1234567u);
        drift_[1].seed(0x7654321u);
        freeze_ = 0.0f; slot_ = 0.0f; targetSlot_ = 0;
        armed_ = 0; wake_ = -1; captured_ = false; freezeWas_ = false; retrigIn_ = -1;
        for (float& b : bands_) b = 0.0f;
        tiltNow_ = 1.0e9f;
        powPre_ = powPost_ = 0.0f;
        ctl_.tiltGain = 1.0f;
        // The spectral glides start at their targets: the wet is empty, nothing can jump.
        now_ = target_;
        blurLog_ = std::log2(std::fmax(target_.blurMs, 1.0f));
    }

    void clearDry() { dry_[0].clear(); dry_[1].clear(); }

    void set(const Settings& s) { target_ = s; }

    // Jumps every glide to its target (prepare, program load while silent).
    void snap()
    {
        now_ = target_;
        mix_ = mix1_ = target_.mix; gain_ = gain1_ = target_.gain; fb_ = fb1_ = target_.feedback * fbScale_;
        blurLog_ = std::log2(std::fmax(target_.blurMs, 1.0f));
    }

    // A retrigger: capture again `delay` samples from now (Freeze on only).
    void retrigger(int delay) { retrigIn_ = delay; }

    // Fades the wet out over 10 ms, empties every spectrum at the next hop boundary (a frame
    // half made before a clear and finished after it would come out a click), fades it back in
    // (program change, resume). The dry path plays on. A request during the fade back in turns
    // round from the level it has reached.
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
                if (duckState_ == 3) { clear(); duckState_ = 2; duckLeft_ = duckLen_; }
                startHop();
            }
            if (slice_ < kSlices && hopPos_ == sliceAt(slice_)) { runSlice(slice_++); continue; }
            const int next = slice_ < kSlices ? sliceAt(slice_) : kHop;
            const int len = (next - hopPos_) < (n - i) ? (next - hopPos_) : (n - i);
            const float tm = target_.mix, tg = target_.gain, tf = target_.feedback * fbScale_, c = smoothCoef_;
            for (int j = i; j < i + len; ++j)
            {
                const float xl = inL[j], xr = inR[j];
                mix1_ += c * (tm - mix1_); gain1_ += c * (tg - gain1_); fb1_ += c * (tf - fb1_);
                mix_ += c * (mix1_ - mix_); gain_ += c * (gain1_ - gain_); fb_ += c * (fb1_ - fb_);
                const uint32_t dp = (pos_ - (uint32_t)kLatency) & (kInRing - 1), wp = pos_ & (kInRing - 1);
                const float dl = dry_[0][dp], dr = dry_[1][dp];
                dry_[0][wp] = xl;
                dry_[1][wp] = xr;
                float duck = 1.0f;
                if (duckState_ == 3) duck = 0.0f;   // silent, waiting for the hop boundary
                else if (duckState_ != 0)
                {
                    const float t = (float)duckLeft_ / (float)duckLen_;
                    duck = duckState_ == 1 ? t * t * (3.0f - 2.0f * t) : 1.0f - t * t * (3.0f - 2.0f * t);
                    if (--duckLeft_ <= 0) duckState_ = duckState_ == 1 ? 3 : 0;
                }
                const float wl = ch_[0].read(pos_) * duck, wr = ch_[1].read(pos_) * duck;
                ch_[0].write(pos_, xl + fb_ * knee(wl));
                ch_[1].write(pos_, xr + fb_ * knee(wr));
                const float ol = (dl + (wl - dl) * mix_) * gain_, orr = (dr + (wr - dr) * mix_) * gain_;
                const float a = std::fabs(wl) > std::fabs(wr) ? std::fabs(wl) : std::fabs(wr);
                if (a > wetPeak_) wetPeak_ = a;
                outL[j] = ol;
                outR[j] = orr;
                ++pos_;
            }
            i += len;
            hopPos_ += len;
        }
    }

    // For the screen: 0..1 per band (the last frames' loudest bin, -72..0 dBFS), Freeze, wet peak.
    const float* bands() const { return bandsOut_; }
    float freezeAmount() const { return freeze_; }
    float takeWetPeak() { const float p = wetPeak_; wetPeak_ = 0.0f; return p; }

private:
    static constexpr int kSlices = 12;
    static int sliceAt(int s) { return s * kHop / kSlices; }

    void runSlice(int s)
    {
        Channel& c = ch_[s & 1];
        switch (s >> 1)
        {
            case 0: c.analyse(hopEnd_); break;
            case 1: c.bins(0, kBins / 2, ctl_); break;
            case 2: c.bins(kBins / 2, kBins, ctl_); break;
            case 3: c.peaks(ctl_, drift_[0], drift_[1], (s & 1) != 0); break;
            case 4: c.synth((int)(hopEnd_ / kHop & 3) == (s & 1) * 2, bands_, bandEdge_, ctl_.tiltGain, (s & 1) != 0 && ctl_.spread > 0.01f); break;   // the screen: each channel every 4th hop
            default:
                c.inverse(hopEnd_);
                if (s == kSlices - 1) publishBands();
                break;
        }
    }

    // Once per hop: glide the settings one frame, run Freeze, set the frame's controls.
    void startHop()
    {
        hopEnd_ = pos_;
        const float g = 1.0f - std::exp(-frameSec_ / 0.06f);   // 60 ms glides
        Settings& s = now_;
        const Settings& t = target_;
        s.pitchSt += g * (t.pitchSt - s.pitchSt);
        s.shiftHz += g * (t.shiftHz - s.shiftHz);
        s.stretch += g * (t.stretch - s.stretch);
        s.thin += g * (t.thin - s.thin);
        s.tilt += g * (t.tilt - s.tilt);
        s.driftCents += g * (t.driftCents - s.driftCents);
        s.spread += g * (t.spread - s.spread);
        s.driftHz = t.driftHz;
        // Blur glides in log time, over 150 ms.
        const float gb = 1.0f - std::exp(-frameSec_ / 0.15f);
        blurLog_ += gb * (std::log2(std::fmax(t.blurMs, 1.0f)) - blurLog_);
        s.swell += gb * (t.swell - s.swell);

        const float tau = std::exp2(blurLog_) * 0.001f / 6.9078f;   // falls 60 dB in Blur
        ctl_.cRel = 1.0f - std::exp(-frameSec_ / std::fmax(tau, 1.0e-4f));
        // The rise: Swell x Blur, but at least 12 ms (or Blur itself when that is shorter), so a
        // long Blur does not ride the peaks of noise.
        const float tauA = std::fmax(tau * s.swell, std::fmin(0.012f, tau));
        ctl_.cAtt = 1.0f - std::exp(-frameSec_ / tauA);
        if (ctl_.cRel > 0.99f) ctl_.cRel = 1.0f;   // Blur at its shortest is off, exactly
        if (ctl_.cAtt > 0.99f) ctl_.cAtt = 1.0f;
        // A long Blur fills the gaps between hits and rides the peaks of every bin, so its level
        // climbs by about 3 dB a decade of Blur above 300 ms (drums 9 dB at 30 s, a held chord
        // 3 dB); the wet comes down by as much, so turning Blur keeps the loudness about level.
        ctl_.level = std::exp2(-0.15f * std::fmax(blurLog_ - 8.2288f, 0.0f));   // log2(300 ms)

        // Freeze. A press captures the frame at hand if it holds sound; pressed in silence, it
        // waits for sound and captures three frames after it starts, when the sound fills the
        // frame rather than its last few samples. A retrigger captures at once (the plugin
        // already waited for the frame to lie after the boundary), or within 4 frames.
        const float energy = ch_[0].lastEnergy() + ch_[1].lastEnergy();
        const bool sounding = energy > 1.0e-2f;
        if (t.freeze && !freezeWas_) { armed_ = sounding ? 1 : -1; wake_ = -1; captured_ = false; }
        if (!t.freeze) { armed_ = 0; wake_ = -1; retrigIn_ = -1; }
        ctl_.release = !t.freeze && freezeWas_ && freeze_ > 0.0f;
        freezeWas_ = t.freeze;
        if (retrigIn_ >= 0)
        {
            retrigIn_ -= kHop;
            if (retrigIn_ < 0 && t.freeze && captured_) armed_ = 4;
        }
        ctl_.capture = -1;
        if (armed_ == -1 && sounding && wake_ < 0) wake_ = 3;
        bool take = false;
        if (armed_ == -1) take = wake_ >= 0 && --wake_ < 0;
        else if (armed_ > 0) { take = sounding; --armed_; }
        if (take)
        {
            const int slot = slot_ < 0.5f ? 1 : 0;
            ctl_.capture = slot;
            targetSlot_ = slot;
            if (freeze_ <= 0.001f) slot_ = (float)slot;   // nothing frozen is heard: no crossfade
            armed_ = 0;
            wake_ = -1;
            captured_ = true;
        }
        const float zTarget = (t.freeze && captured_) ? 1.0f : 0.0f;
        const float up = frameSec_ / 0.08f, down = frameSec_ / 0.3f;
        freeze_ += zTarget > freeze_ ? std::fmin(up, zTarget - freeze_) : -std::fmin(down, freeze_ - zTarget);
        const float st = (float)targetSlot_;
        slot_ += st > slot_ ? std::fmin(0.25f, st - slot_) : -std::fmin(0.25f, slot_ - st);
        ctl_.freeze = freeze_;
        ctl_.slot = slot_;

        ctl_.ratio = std::exp2(s.pitchSt * (1.0f / 12.0f));
        ctl_.shiftBins = s.shiftHz * (float)kN / sr_;
        ctl_.stretch = 0.5f * s.stretch * std::fabs(s.stretch);
        if (std::fabs(ctl_.stretch) < 1.0e-4f) ctl_.stretch = 0.0f;
        ctl_.thinDb = s.thin > 0.001f ? 3.0f + 60.0f * (1.0f - s.thin) * (1.0f - s.thin) : 0.0f;
        ctl_.driftCents = s.driftCents;
        ctl_.spread = s.spread;
        drift_[0].update(s.driftHz * frameSec_);
        drift_[1].update(s.driftHz * frameSec_);

        if (std::fabs(s.tilt - tiltNow_) > 1.0e-4f)
        {
            tiltNow_ = s.tilt;
            // Tilt: +-6 dB per octave about 1 kHz, held within +-18 dB.
            const F4 k = splat(0.16609640f * 6.0f * s.tilt);
            F4 most = splat(-8.0f);
            for (int b = 0; b < kBins; b += 4)
            {
                F4 e = k * load4(tiltLog_.data() + b);
                e = vmin(vmax(e, splat(-2.99f)), splat(2.99f));
                most = vmax(most, e);
                store4(tilt_.data() + b, exp2v(e));
            }
            tiltTop_ = std::exp2(std::fmax(std::fmax(most[0], most[1]), std::fmax(most[2], most[3])));
        }
        // Tilt keeps the loudness: the wet's power with and without it, each averaged over
        // 250 ms, sets a gain (+-18 dB) that puts it back. A tilt towards the highs would
        // otherwise make noise 12 dB louder and a chord 20 dB quieter.
        if (s.tilt == 0.0f && target_.tilt == 0.0f) { powPre_ = powPost_ = 0.0f; ctl_.tiltGain = 1.0f; }
        else
        {
            const float gp = 1.0f - std::exp(-frameSec_ / 0.25f);
            powPre_ += gp * (ch_[0].powerPre() + ch_[1].powerPre() - powPre_);
            powPost_ += gp * (ch_[0].powerPost() + ch_[1].powerPost() - powPost_);
            const float r = std::sqrt((powPre_ + 1.0e-6f) / (powPost_ + 1.0e-6f));
            ctl_.tiltGain = r < 0.125f ? 0.125f : (r > 8.0f ? 8.0f : r);
        }
        {
            // The loop's gain stays under Feedback's 0.85 at every frequency: whatever Tilt
            // boosts is taken out of what goes round. It moves once a hop, so it goes through
            // Feedback's per-sample glide: a step in what goes round is a step in the input,
            // and the frames would reproduce it as a click.
            const float top = (s.tilt == 0.0f ? 1.0f : tiltTop_) * ctl_.tiltGain;
            fbScale_ = top > 1.0f ? 1.0f / top : 1.0f;
        }
    }

    void publishBands()
    {
        // From power in bins to 0..1 over -72..0 dBFS (a full-scale sine's peak bin is N / 4).
        if ((hopEnd_ / kHop & 3) != 2) return;   // left filled the bands two hops ago, right this hop
        const float scale = 16.0f / ((float)kN * (float)kN);
        for (int b = 0; b < kVizBands; ++b)
        {
            const float p = bands_[b] * scale;
            bands_[b] = 0.0f;
            const float u = p > 1.0e-12f ? 1.0f + (10.0f * std::log10(p)) / 72.0f : 0.0f;
            bandsOut_[b] = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
        }
    }

    float sr_ = 44100.0f, frameSec_ = 0.0116f, smoothCoef_ = 0.001f;
    RealFFT fft_;
    Buffer anaWin_, synWin_, tilt_, tiltLog_, dry_[2];
    Channel ch_[2];
    DriftField drift_[2];
    FrameControl ctl_;
    Settings target_, now_;
    float blurLog_ = 9.6f, tiltNow_ = 1.0e9f;
    float mix_ = 0.5f, gain_ = 1.0f, fb_ = 0.0f, mix1_ = 0.5f, gain1_ = 1.0f, fb1_ = 0.0f;
    float fbScale_ = 1.0f, wetPeak_ = 0.0f;
    float tiltTop_ = 1.0f, powPre_ = 0.0f, powPost_ = 0.0f;
    float freeze_ = 0.0f, slot_ = 0.0f;
    int targetSlot_ = 0, armed_ = 0, wake_ = -1, retrigIn_ = -1;
    bool captured_ = false, freezeWas_ = false;
    int duckState_ = 0, duckLeft_ = 0, duckLen_ = 441;
    uint32_t pos_ = 0, hopEnd_ = 0;
    int hopPos_ = kHop, slice_ = kSlices;
    int bandEdge_[kVizBands + 1] = {};
    float bands_[kVizBands] = {}, bandsOut_[kVizBands] = {};
};

} // namespace prism

#endif // PRISM_DSP_H
