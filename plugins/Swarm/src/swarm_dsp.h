// swarm_dsp.h - Swarm's building blocks: the rings, the analysis rings and the voice bank of
// aligned splicing pitch shifters.
//
// SPDX-License-Identifier: MIT
//
// Everything here allocates only in prepare() and is safe on the audio thread otherwise.
//
//   Ring       interleaved stereo history with a guard copy past its end, so a cubic read of
//              four frames is two vector loads and never wraps (the input)
//   LoopRings  four such rings written as one vector, one per lane (the feedback loop's voices)
//   Analysis   the mono sum, averaged over four samples and stored twice over, so any window
//              of it is contiguous: what the splice search correlates. Analysis4 is four of
//              them, one per lane of LoopRings.
//   Bank       24 voices as six f4 vectors of state: 16 in the cloud, 4 in the interval cloud,
//              4 in the feedback loop
//
// The shifter. A voice is a read tap whose delay changes by (1 - ratio) every sample, so it
// plays the input at `ratio` times its speed: a constant pitch offset, not the vibrato a chorus
// makes. A delay cannot change one way for ever, so when the tap is about to leave its range it
// splices: a second tap starts at the far end of the range and the two crossfade. Two things
// make the splice inaudible where the classic overlapped shifter is not:
//
//   - One tap sounds most of the time. The classic shifter always plays two taps half a window
//     apart, a comb filter whose notches sweep with the crossfade (measured on sines: dips down
//     to -20 dB, and a third of all drum hits played twice).
//   - The new tap's delay is chosen by correlation. Among the delays near the far end, the one
//     whose last few milliseconds best match what the sounding tap is playing wins, so the two
//     taps are in phase when they cross. Measured on sines at nine frequencies: no dip at all
//     (0.0 dB), against -6 to -12 dB for the same splicer without the search.
//
// At small detunes a tap crosses its range in seconds, so a voice is almost always a plain
// delayed copy at a new pitch. Grain shortens the life of a tap on purpose and lets a growing
// share of splices land unaligned, from smooth to audibly grainy.

#ifndef SWARM_DSP_H
#define SWARM_DSP_H

#include "../../../shared/peacock/analog.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace swarm {

using peacock::analog::f4;
using peacock::analog::i4;

constexpr int kMainVoices = 16;
constexpr int kIntVoices = 4;
constexpr int kLoopVoices = 4;
constexpr int kSlots = kMainVoices + kIntVoices + kLoopVoices;
constexpr int kVecs = kSlots / 4;
constexpr int kMainVecs = kMainVoices / 4;
constexpr int kIntVec = kMainVecs;           // the interval cloud is the fifth vector
constexpr int kLoopVec = kIntVec + 1;        // the feedback loop the sixth
constexpr int kIntSlot = kIntVec * 4;
constexpr int kLoopSlot = kLoopVec * 4;
constexpr int kSub = 32;                     // control period in samples

inline float hsum(f4 v) { return (v[0] + v[1]) + (v[2] + v[3]); }

// The dot product of n floats at a and b (n a multiple of 8, any alignment).
inline float dot(const float* a, const float* b, int n)
{
    f4 s0{}, s1{};
    for (int i = 0; i < n; i += 8)
    {
        f4 a0, a1, b0, b1;
        std::memcpy(&a0, a + i, sizeof a0);
        std::memcpy(&a1, a + i + 4, sizeof a1);
        std::memcpy(&b0, b + i, sizeof b0);
        std::memcpy(&b1, b + i + 4, sizeof b1);
        s0 += a0 * b0;
        s1 += a1 * b1;
    }
    return hsum(s0 + s1);
}

// ---------------------------------------------------------------------------------------------
// The cubic read. 4-point Hermite, the same kernel as Veil's ring: a delay of 1 reads the newest
// frame. The four basis weights are built as vectors over the lanes; each lane then loads its
// four frames (interleaved L, R) as two vectors and weighs both channels with one multiply-add.
// ---------------------------------------------------------------------------------------------
struct Weights
{
    i4 di;
    f4 W0, W1, W2, W3;
    Weights(f4 D, float maxDelay)
    {
        D = peacock::analog::clampv(D, 3.0f, maxDelay);
        di = __builtin_convertvector(D, i4);
        const f4 f = 1.0f - (D - __builtin_convertvector(di, f4));
        const f4 f2 = f * f, f3 = f2 * f;
        W0 = -0.5f * f + f2 - 0.5f * f3;
        W1 = 1.0f - 2.5f * f2 + 1.5f * f3;
        W2 = 0.5f * f + 2.0f * f2 - 1.5f * f3;
        W3 = 0.5f * (f3 - f2);
    }
};

template <int k>
inline void readLane(const float* buf, int64_t mask, int64_t write, const Weights& w, f4& L, f4& R)
{
    const int64_t base = write - (int64_t)w.di[k] - 2;
    const float* p = buf + 2 * (size_t)(base & mask);
    f4 a, b;
    std::memcpy(&a, p, sizeof a);
    std::memcpy(&b, p + 4, sizeof b);
    const f4 wa = __builtin_shufflevector(w.W0, w.W1, k, k, k + 4, k + 4);
    const f4 wb = __builtin_shufflevector(w.W2, w.W3, k, k, k + 4, k + 4);
    const f4 s = a * wa + b * wb;
    L[k] = s[0] + s[2];
    R[k] = s[1] + s[3];
}

// ---------------------------------------------------------------------------------------------
// Ring: interleaved stereo history. Frame i lives at buf[2i], buf[2i + 1]; frames 0..3 are
// written a second time after the last frame, so frames i..i+3 are contiguous for every i.
// `write` counts frames ever written.
// ---------------------------------------------------------------------------------------------
struct Ring
{
    std::vector<float> buf;
    int64_t mask = 0, write = 0;
    int cap = 0;
    float maxDelay = 0.0f;

    void prepare(int capacityPow2)
    {
        cap = capacityPow2;
        buf.assign((size_t)(2 * (cap + 4)), 0.0f);
        mask = cap - 1;
        write = 0;
        maxDelay = (float)(cap - 16);
    }
    void clear() { std::memset(buf.data(), 0, buf.size() * sizeof(float)); }

    void put(float l, float r)
    {
        const int i = (int)(write & mask);
        buf[(size_t)(2 * i)] = l;
        buf[(size_t)(2 * i + 1)] = r;
        if (i < 4)
        {
            buf[(size_t)(2 * (cap + i))] = l;
            buf[(size_t)(2 * (cap + i) + 1)] = r;
        }
        ++write;
    }

    // The mono sum (L + R) at an absolute frame position.
    float mono(int64_t p) const
    {
        const size_t i = (size_t)(2 * (p & mask));
        return buf[i] + buf[i + 1];
    }

    // Four voices at once: delays D (samples, >= 3) to stereo L, R.
    void read4(f4 D, f4& L, f4& R) const
    {
        const Weights w(D, maxDelay);
        const float* b = buf.data();
        readLane<0>(b, mask, write, w, L, R);
        readLane<1>(b, mask, write, w, L, R);
        readLane<2>(b, mask, write, w, L, R);
        readLane<3>(b, mask, write, w, L, R);
    }
};

// ---------------------------------------------------------------------------------------------
// LoopRings: four Rings that share their write position, one per lane: lane k reads and writes
// ring k. The feedback loop's four voices each have their own history.
// ---------------------------------------------------------------------------------------------
struct LoopRings
{
    std::vector<float> buf[4];
    int64_t mask = 0, write = 0;
    int cap = 0;
    float maxDelay = 0.0f;

    void prepare(int capacityPow2)
    {
        cap = capacityPow2;
        for (auto& b : buf) b.assign((size_t)(2 * (cap + 4)), 0.0f);
        mask = cap - 1;
        write = 0;
        maxDelay = (float)(cap - 16);
    }
    void clear()
    {
        for (auto& b : buf) std::memset(b.data(), 0, b.size() * sizeof(float));
    }

    void put(f4 l, f4 r)
    {
        const int i = (int)(write & mask);
        for (int k = 0; k < 4; ++k)
        {
            float* b = buf[k].data();
            b[2 * i] = l[k];
            b[2 * i + 1] = r[k];
            if (i < 4)
            {
                b[2 * (cap + i)] = l[k];
                b[2 * (cap + i) + 1] = r[k];
            }
        }
        ++write;
    }

    float mono(int k, int64_t p) const
    {
        const size_t i = (size_t)(2 * (p & mask));
        return buf[k][i] + buf[k][i + 1];
    }

    void read4(f4 D, f4& L, f4& R) const
    {
        const Weights w(D, maxDelay);
        readLane<0>(buf[0].data(), mask, write, w, L, R);
        readLane<1>(buf[1].data(), mask, write, w, L, R);
        readLane<2>(buf[2].data(), mask, write, w, L, R);
        readLane<3>(buf[3].data(), mask, write, w, L, R);
    }
};

// ---------------------------------------------------------------------------------------------
// Analysis: the mono sum averaged over four frames (a crude low pass that is enough to keep
// the coarse search from matching aliased highs), group q covering frames 4q .. 4q + 3. Each
// value is stored at q and q + cap, so a window [q - n, q) is one contiguous run.
// ---------------------------------------------------------------------------------------------
struct Analysis
{
    std::vector<float> buf;
    int64_t mask = 0, groups = 0;   // groups ever completed
    int cap = 0;
    float acc = 0.0f;
    int fill = 0;

    void prepare(int capacityPow2)
    {
        cap = capacityPow2;
        buf.assign((size_t)(2 * cap), 0.0f);
        mask = cap - 1;
        groups = 0;
        acc = 0.0f;
        fill = 0;
    }
    void clear() { std::memset(buf.data(), 0, buf.size() * sizeof(float)); acc = 0.0f; }

    void push(float monoSum)
    {
        acc += monoSum;
        if (++fill < 4) return;
        const size_t i = (size_t)(groups & mask);
        buf[i] = buf[i + (size_t)cap] = 0.25f * acc;
        acc = 0.0f;
        fill = 0;
        ++groups;
    }
    // The n groups that end before group q, contiguous.
    const float* window(int64_t q, int n) const { return buf.data() + (size_t)((q - n) & mask); }
};

// Four Analysis rings fed as one vector, lane k for LoopRings' ring k.
struct Analysis4
{
    std::vector<float> buf[4];
    int64_t mask = 0, groups = 0;
    int cap = 0;
    f4 acc{};
    int fill = 0;

    void prepare(int capacityPow2)
    {
        cap = capacityPow2;
        for (auto& b : buf) b.assign((size_t)(2 * cap), 0.0f);
        mask = cap - 1;
        groups = 0;
        acc = f4{};
        fill = 0;
    }
    void clear()
    {
        for (auto& b : buf) std::memset(b.data(), 0, b.size() * sizeof(float));
        acc = f4{};
    }

    void push(f4 monoSum)
    {
        acc += monoSum;
        if (++fill < 4) return;
        const size_t i = (size_t)(groups & mask);
        for (int k = 0; k < 4; ++k) buf[k][i] = buf[k][i + (size_t)cap] = 0.25f * acc[k];
        acc = f4{};
        fill = 0;
        ++groups;
    }
    const float* window(int k, int64_t q, int n) const { return buf[k].data() + (size_t)((q - n) & mask); }
};

// What the splice search reads for one voice: its ring's mono sum and its analysis windows.
struct InputSource
{
    const Ring& ring;
    const Analysis& an;
    int64_t write() const { return ring.write; }
    float mono(int64_t p) const { return ring.mono(p); }
    const float* window(int64_t q, int n) const { return an.window(q, n); }
};

struct LoopSource
{
    const LoopRings& ring;
    const Analysis4& an;
    int lane;
    int64_t write() const { return ring.write; }
    float mono(int64_t p) const { return ring.mono(lane, p); }
    const float* window(int64_t q, int n) const { return an.window(lane, q, n); }
};

// ---------------------------------------------------------------------------------------------
// How one cloud splices: its delay range, crossfade, search span and Grain's scatter. Delays
// are the tap's own part, in samples; the voice's Smear offset comes on top.
// ---------------------------------------------------------------------------------------------
struct SpliceRule
{
    float dmin = 8.0f, dmax = 700.0f;   // the range a tap lives in
    float xfade = 529.0f;               // crossfade length at Grain 0 (shortened to fit a fast tap)
    float span = 350.0f;                // width of the window the search looks in
    float scatter = 0.0f;               // Grain: random spread of where a new tap lands
    float life = 0.0f;                  // Grain: a tap's longest life before it splices anyway (0: never)
    float align = 1.0f;                 // Grain: the chance a splice is aligned (the rest land anywhere)
};

constexpr int kSearchGroups = 96;       // coarse correlation window: 384 frames, 8.7 ms
constexpr int kRefine = 128;            // fine window, full rate
constexpr int kRefineReach = 4;         // the fine search looks this far either side of the coarse pick

// ---------------------------------------------------------------------------------------------
// Bank: every voice's tap state, six vectors of four lanes. Lane k of vector j is slot 4j + k;
// slots 0..15 are the cloud, 16..19 the interval cloud, 20..23 the feedback loop.
// ---------------------------------------------------------------------------------------------
struct Bank
{
    f4 d[kVecs]{}, d2[kVecs]{}, c[kVecs]{}, dc[kVecs]{}, boost[kVecs]{};
    f4 rate[kVecs]{}, rateStep[kVecs]{};
    f4 off[kVecs]{}, offStep[kVecs]{};
    f4 gl[kVecs]{}, glStep[kVecs]{}, gr[kVecs]{}, grStep[kVecs]{};
    f4 peak[kVecs]{};                   // |L| + |R| per voice since the visualiser last read it
    bool xf[kVecs] = {};                // a lane of this vector crossfades during this sub-block
    bool run[kVecs] = {};               // the vector sounds (or fades) during this sub-block
    float life[kSlots] = {}, lifeMax[kSlots] = {};
    // The taps' delays kept in double between sub-blocks. A float delay near 700 samples moves
    // in steps of 6e-5, so adding a rate of 0.03 every sample rounds it by up to 0.1 %, and
    // differently above and below 512: a voice's pitch wobbled by 0.03 ct at its splice rate,
    // -34 dB of sidebands on a 4 kHz tone (measured). advance() integrates in double instead.
    double dHi[kSlots] = {}, d2Hi[kSlots] = {};
    bool synced = false;
    uint32_t rng = 0x5A17C0DEu;
    uint64_t splices = 0;               // for the tests' curiosity, never read by the plugin

    float random01()
    {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return (float)(rng >> 8) * (1.0f / 16777216.0f);
    }

    static float get(const f4* v, int slot) { return v[slot >> 2][slot & 3]; }
    static void set(f4* v, int slot, float x) { v[slot >> 2][slot & 3] = x; }

    // Every tap back to a fresh start, spread through its range so no two splice together.
    void reset(const SpliceRule* rules)
    {
        for (int s = 0; s < kSlots; ++s)
        {
            const SpliceRule& r = rules[s >> 2 < kMainVecs ? 0 : (s < kLoopSlot ? 1 : 2)];
            const float u = std::fmod(0.137f + 0.618034f * (float)s, 1.0f);
            const float start = r.dmin + (r.dmax - r.dmin) * (0.15f + 0.7f * u);
            set(d, s, start);
            set(d2, s, start);
            set(c, s, -1.0f);
            set(dc, s, 0.0f);
            set(boost, s, 0.0f);
            life[s] = 0.0f;
            lifeMax[s] = 0.0f;
        }
        for (int j = 0; j < kVecs; ++j) { xf[j] = false; peak[j] = f4{}; }
        synced = false;
    }

    // At the end of a sub-block of m samples: each running tap's delay moved by the sum of the
    // rates it stepped through (rate ramped by rateStep to its present value), added in double.
    // Call before run, xf, rate or rateStep change for the next sub-block.
    void advance(int m)
    {
        if (!synced)
        {
            for (int s = 0; s < kSlots; ++s) { dHi[s] = get(d, s); d2Hi[s] = get(d2, s); }
            synced = true;
            return;
        }
        const double back = 0.5 * (double)m * (double)(m - 1);
        for (int j = 0; j < kVecs; ++j)
        {
            if (!run[j]) continue;
            for (int l = 0; l < 4; ++l)
            {
                const int s = 4 * j + l;
                const double moved = (double)m * (double)rate[j][l] - back * (double)rateStep[j][l];
                dHi[s] += moved;
                set(d, s, (float)dHi[s]);
                if (xf[j])
                {
                    d2Hi[s] += moved;
                    set(d2, s, (float)d2Hi[s]);
                }
            }
        }
    }

    // One sample of the voices of vector j, read from `ring` (a Ring or the LoopRings), weighed
    // by their gains and added into (aL, aR). `pw` collects each voice's own power as it is
    // heard, for the level estimate (Swarm.cpp).
    template <class R>
    inline void step(int j, const R& ring, f4& aL, f4& aR, f4& pw)
    {
        rate[j] += rateStep[j];
        d[j] += rate[j];
        off[j] += offStep[j];
        gl[j] += glStep[j];
        gr[j] += grStep[j];
        f4 L, R2;
        ring.read4(off[j] + d[j], L, R2);
        f4 Rr = R2;
        if (xf[j])
        {
            d2[j] += rate[j];
            f4 L2, R3;
            ring.read4(off[j] + d2[j], L2, R3);
            const f4 cc = peacock::analog::clampv(c[j], 0.0f, 1.0f);
            const f4 w = cc * cc * (3.0f - 2.0f * cc);
            const f4 g = 1.0f + boost[j] * (4.0f * w * (1.0f - w));
            L = (L + (L2 - L) * w) * g;
            Rr = (Rr + (R3 - Rr) * w) * g;
            c[j] += dc[j];
        }
        peak[j] = peacock::analog::vmax(peak[j], peacock::analog::vabs(L) + peacock::analog::vabs(Rr));
        const f4 yl = gl[j] * L, yr = gr[j] * Rr;
        aL += yl;
        aR += yr;
        pw += yl * yl + yr * yr;
    }

    // The best new tap delay for slot s, in [lo, hi], aligned to what the sounding tap plays:
    // the candidate whose last 8.7 ms (coarse, on the four-sample averages) and then 2.9 ms
    // (fine, every sample, then between samples) correlate best with the sounding tap's. `rho`
    // is the normalised correlation there: 1 when the two match, about 0 for noise.
    template <class Src>
    float align(int s, const Src& src, float lo, float hi, float& rho) const
    {
        const float dd = get(d, s), oo = get(off, s);
        const int64_t P = src.write() - (int64_t)std::floor(oo + dd);   // the sounding tap's frame
        int kLo = (int)std::ceil(lo - dd), kHi = (int)std::floor(hi - dd);
        if (kHi < kLo) kHi = kLo;
        // coarse: one candidate per group
        const float* A = src.window(P >> 2, kSearchGroups);
        int best = kLo;
        float bestScore = -1.0e30f;
        for (int k = kLo; k <= kHi; k += 4)
        {
            const float* B = src.window((P - k) >> 2, kSearchGroups);
            const float yy = dot(B, B, kSearchGroups);
            const float score = dot(A, B, kSearchGroups) / std::sqrt(yy > 1.0e-12f ? yy : 1.0e-12f);
            if (score > bestScore) { bestScore = score; best = k; }
        }
        // fine: every sample around the coarse pick, on the full-rate mono sum
        const int f0 = best - kRefineReach < kLo ? kLo : best - kRefineReach;
        const int f1 = best + kRefineReach > kHi ? kHi : best + kRefineReach;
        float a[kRefine], b[kRefine + 2 * kRefineReach];
        for (int i = 0; i < kRefine; ++i) a[i] = src.mono(P - kRefine + i);
        for (int i = 0; i < kRefine + f1 - f0; ++i) b[i] = src.mono(P - f1 - kRefine + i);
        const float ea = dot(a, a, kRefine);
        float bestRho = 0.0f, scores[2 * kRefineReach + 1];
        bestScore = -1.0e30f;
        for (int k = f0; k <= f1; ++k)
        {
            const float* bk = b + (f1 - k);
            const float xy = dot(a, bk, kRefine), yy = dot(bk, bk, kRefine) + 1.0e-12f;
            const float score = xy / std::sqrt(yy);
            scores[k - f0] = score;
            if (score > bestScore)
            {
                bestScore = score;
                best = k;
                bestRho = xy / std::sqrt((ea + 1.0e-12f) * yy);
            }
        }
        rho = bestRho;
        // Between samples: the peak of a parabola through the best score and its neighbours. A
        // whole-sample match can leave the two taps up to half a sample apart, 4 degrees of
        // phase at 1 kHz, and every splice then nudges the phase (measured as a residual at
        // -44 dB within 5 Hz of a 1 kHz tone at Detune 60).
        float frac = 0.0f;
        if (best > f0 && best < f1)
        {
            const float sm = scores[best - 1 - f0], s0 = scores[best - f0], sp = scores[best + 1 - f0];
            const float den = sm - 2.0f * s0 + sp;
            if (den < -1.0e-12f)
            {
                frac = 0.5f * (sm - sp) / den;
                frac = frac < -0.5f ? -0.5f : (frac > 0.5f ? 0.5f : frac);
            }
        }
        return dd + (float)best + frac;
    }

    // Splice decisions for one sub-block of m samples. `rateEnd` is each slot's delay change per
    // sample at the end of the sub-block (its pitch); a tap that would leave its range before a
    // crossfade could finish starts one now, and so does a tap Grain has kept long enough.
    // rules[0] is the cloud's, rules[1] the interval cloud's, rules[2] the loop's.
    void splice(int m, const float* rateEnd, const bool* active, const SpliceRule* rules, const InputSource& input,
                const LoopRings& loopRing, const Analysis4& loopAn)
    {
        for (int s = 0; s < kSlots; ++s)
        {
            if (!active[s]) continue;
            if (get(c, s) >= 0.0f)
            {
                if (get(c, s) < 1.0f) continue;
                set(d, s, get(d2, s));            // the crossfade is over: the new tap sounds alone
                dHi[s] = d2Hi[s];
                set(c, s, -1.0f);
                set(dc, s, 0.0f);
            }
            const SpliceRule& rule = rules[s < kIntSlot ? 0 : (s < kLoopSlot ? 1 : 2)];
            life[s] += (float)m;
            const float dd = get(d, s), r = rateEnd[s];
            const float speed = std::fabs(r);
            float xs = rule.xfade;
            if (speed > 1.0e-7f)                  // a fast tap gets a crossfade that fits its life
            {
                const float cross = 0.4f * (rule.dmax - rule.dmin) / speed;
                if (xs > cross) xs = cross;
            }
            if (xs < 32.0f) xs = 32.0f;
            int dir = 0;                          // +1: jump to older audio, -1: to newer
            if (r < -1.0e-7f && (dd - rule.dmin) / speed <= xs + (float)kSub) dir = 1;
            else if (r > 1.0e-7f && (rule.dmax - dd) / speed <= xs + (float)kSub) dir = -1;
            const bool forced = dir == 0 && rule.life > 0.0f && life[s] >= lifeMax[s];
            if (dir == 0 && !forced) continue;

            const float half = 0.5f * rule.span;
            float target;
            if (dir > 0) target = rule.dmax - half;
            else if (dir < 0) target = rule.dmin + half;
            else target = rule.dmin + (rule.dmax - rule.dmin) * random01();
            target += (random01() - 0.5f) * rule.scatter;
            const float tLo = rule.dmin + half, tHi = rule.dmax - half;
            target = target < tLo ? tLo : (target > tHi ? tHi : target);

            // An aligned splice is inaudible; Grain lets some land wherever they fall, and those
            // are the grains: a short dip or doubling where the two taps disagree.
            float rho = 0.0f, e = target;
            if (rule.align >= 1.0f || random01() < rule.align)
            {
                if (s < kLoopSlot) e = align(s, input, target - half, target + half, rho);
                else e = align(s, LoopSource{loopRing, loopAn, s - kLoopSlot}, target - half, target + half, rho);
            }
            set(d2, s, e);
            d2Hi[s] = e;
            set(c, s, 0.0f);
            set(dc, s, 1.0f / xs);
            // Gains that sum to one are right for taps that match; for taps that do not (noise,
            // a transient), the middle of the crossfade would sag by up to 3 dB. Lift it by what
            // the correlation says is missing.
            const float rr = rho > 0.0f ? (rho < 1.0f ? rho : 1.0f) : 0.0f;
            set(boost, s, 1.0f / std::sqrt(0.5f + 0.5f * rr) - 1.0f);
            life[s] = 0.0f;
            lifeMax[s] = rule.life > 0.0f ? rule.life * (0.7f + 0.6f * random01()) : 0.0f;
            ++splices;
        }
        for (int j = 0; j < kVecs; ++j)
        {
            const f4 cj = c[j];
            xf[j] = cj[0] >= 0.0f || cj[1] >= 0.0f || cj[2] >= 0.0f || cj[3] >= 0.0f;
        }
    }
};

// Transparent below 0.7, then bends smoothly towards +-0.97: bounds the feedback loop without
// colouring normal levels (Veil's knee).
constexpr float kKnee = 0.7f, kCeil = 0.97f;

inline float kneeClip(float x)
{
    const float a = std::fabs(x);
    if (a <= kKnee) return x;
    const float y = kKnee + (kCeil - kKnee) * peacock::analog::fastTanh((a - kKnee) * (1.0f / (kCeil - kKnee)));
    return x < 0.0f ? -y : y;
}

inline f4 kneeClip(f4 x)
{
    const f4 a = peacock::analog::vabs(x);
    if (a[0] <= kKnee && a[1] <= kKnee && a[2] <= kKnee && a[3] <= kKnee) return x;   // the usual case
    const f4 bent = kKnee + (kCeil - kKnee) * peacock::analog::fastTanh((a - kKnee) * (1.0f / (kCeil - kKnee)));
    const f4 m = a > kKnee ? bent : a;
    return x < 0.0f ? -m : m;
}

inline float smoothstep(float t) { return t * t * (3.0f - 2.0f * t); }

} // namespace swarm

#endif // SWARM_DSP_H
