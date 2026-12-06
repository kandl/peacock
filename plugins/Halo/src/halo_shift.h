// halo_shift.h - Halo's shimmer pitch shifter: overlapping grains at random read offsets.
//
// SPDX-License-Identifier: MIT
//
// Why not peacock::PitchShifter (shared/peacock/pitch_shifter.h, 2 Hann taps, 70 ms): its two
// taps sit a fixed half window apart and swap on a fixed period, so a held note comes out as a
// pair of lines either side of the true pitch, beating at 2 / period (28.6 Hz at +12), and
// comb filtered with teeth 1 / (half a window) apart. Round Halo's loop every climb adds the
// same modulation again, and the tail grows a comb of sidebands that sounds metallic and
// grainy (tests: halo_checks.py artifacts).
//
// This shifter keeps the delay-line principle (no FFT, no latency beyond the grains) and
// changes three things:
//   - kGrains (3) grains overlap, each a Hann window a third of a period after the last. Three
//     Hann windows sum to a constant in amplitude (3/2) and in power (9/8), so the level is
//     steady whether the grains add in phase or at random.
//   - every grain starts at a random read offset (0..jitter samples further back), so
//     neighbouring grains have unrelated phases: what is left is a slow, noise-like level
//     change around the true pitch instead of a periodic buzz beside it, and nothing builds
//     into a comb over many climbs. It also keeps the voices incoherent with the tank, so an
//     up and a down voice in the loop add energy, not amplitude, at the tank's resonances.
//   - the grains are long (Halo uses 180 ms), so the left-over modulation is slow and narrow.
// Each grain keeps the ratio and extra offset it started with, so a new ratio or offset
// crossfades in over one grain length: no click, and a grain never reads past the newest sample.
//
// A silent voice is not run at all. wake() brings it back without clearing the rings: every
// grain under way is muted, and a new grain sounds only if all it will read was written since
// the wake (a grain's oldest read is its first one, up or down), so nothing from before the
// silence plays, and the voice fades in on the first sounding grain's window.
//
// Data shape: one instance per voice, both channels (they share the grain schedule; each side
// has its own ring, ratio, offsets and random sequence, so the two sides are uncorrelated):
//   buf[c]       power-of-two ring of past input, one write per sample
//   count        position in the grain period (0..len-1); grain k starts at count == k len / K
//   c, s         cos and sin of 2 pi count / len, rotated per sample (reset to 1, 0 at count 0):
//                grain k's window is h0[k] - (c wc[k] + s ws[k]), with h0 = 1/2,
//                wc = cos(2 pi k / K) / 2, ws = sin(2 pi k / K) / 2 for a sounding grain, all 0
//                for a muted one
//   delay[c][k]  read delay of grain k, moving by slope[c][k] = 1 - ratio per sample
//   valid        samples written since wake() (a large number after reset())
// Per sample: 2 writes, 2 K linear-interpolated reads, one phasor rotation.

#ifndef HALO_SHIFT_H
#define HALO_SHIFT_H

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace halo {

template <int K>
class GrainShifterT
{
public:
    static constexpr int kGrains = K;
    static constexpr float kMinDelay = 2.0f;
    static constexpr int kValidMax = 1 << 30;
    static constexpr int kWarm = 64;     // a woken voice's filter settles for this long before it is read

    // capacity: the longest delay any grain may read, in samples. len: grain length in samples.
    void prepare(int capacity, int len, uint32_t seed, float schedulePhase01)
    {
        int size = 64;
        while (size < capacity + 8) size <<= 1;
        for (int c = 0; c < 2; ++c) buf_[c].assign((size_t)size, 0.0f);
        mask_ = size - 1;
        capacity_ = (float)capacity;
        len_ = (len / K) * K;
        if (len_ < K * 8) len_ = K * 8;
        const double w = 6.283185307179586 / (double)len_;
        rc_ = (float)std::cos(w);
        rs_ = (float)std::sin(w);
        for (int k = 0; k < K; ++k)
        {
            wc_[k] = (float)(0.5 * std::cos(6.283185307179586 * k / K));
            ws_[k] = (float)(0.5 * std::sin(6.283185307179586 * k / K));
        }
        norm_ = std::sqrt(8.0f / (3.0f * (float)K));
        seed_[0] = seed ? seed : 0x9E3779B9u;
        seed_[1] = seed_[0] * 1664525u + 1013904223u;
        phase0_ = (int)std::lround(schedulePhase01 * (float)len_) % len_;
        reset();
    }

    void reset()
    {
        for (int c = 0; c < 2; ++c)
        {
            if (!buf_[c].empty()) std::memset(buf_[c].data(), 0, sizeof(float) * buf_[c].size());
            rng_[c] = seed_[c];
        }
        write_ = 0;
        valid_ = kValidMax;
        for (int k = 0; k < K; ++k) gate(k, 1.0f);
        count_ = phase0_;
        const double a = 6.283185307179586 * count_ / (double)len_;
        c_ = (float)std::cos(a);
        s_ = (float)std::sin(a);
        // Grains already under way start at the current settings, with their age in the period.
        for (int k = 0; k < K; ++k)
        {
            const int age = (count_ - k * len_ / K + len_) % len_;
            for (int c = 0; c < 2; ++c)
            {
                startGrain(c, k);
                delay_[c][k] += slope_[c][k] * (float)age;
            }
        }
    }

    // After a stretch of not being run: mutes the grains under way (see the header).
    void wake()
    {
        valid_ = 0;
        for (int k = 0; k < K; ++k) gate(k, 0.0f);
    }

    void setRatio(int channel, float r) { ratio_[channel] = r; }
    void setOffset(int channel, float samples) { offset_[channel] = samples > 0.0f ? samples : 0.0f; }
    void setJitter(float samples) { jitter_ = samples > 0.0f ? samples : 0.0f; }

    int grainLength() const { return len_; }
    // Mean delay of a channel's shifted signal behind its input, without the extra offset.
    float latency(int channel) const
    {
        return kMinDelay + 0.5f * jitter_ + 0.5f * std::fabs(1.0f - ratio_[channel]) * (float)len_;
    }
    // The delay capacity a ratio range, jitter and offset need.
    static int capacityFor(int len, float maxRatio, float minRatio, float jitter, float maxOffset)
    {
        const float up = (maxRatio > 1.0f ? maxRatio - 1.0f : 0.0f) * (float)len;
        const float down = (minRatio < 1.0f ? 1.0f - minRatio : 0.0f) * (float)len;
        return (int)std::ceil(kMinDelay + jitter + maxOffset + (up > down ? up : down)) + 4;
    }

    // Writes n samples of each side's input, through pre (begin(n), tick(l, r) per sample,
    // end()), and the shifted signals to outL and outR.
    template <class Filter>
    void run(const float* inL, const float* inR, Filter& filter, float* outL, float* outR, int n)
    {
        Filter pre = filter;            // a local copy stays in registers: the ring writes cannot alias it
        pre.begin(n);
        float* bl = buf_[0].data();
        float* br = buf_[1].data();
        const int mask = mask_;
        int w = write_, cnt = count_;
        float c = c_, s = s_;
        const float rc = rc_, rs = rs_, norm = norm_;
        const int valid = valid_ - kWarm;
        float h0[K], wc[K], ws[K];
        for (int k = 0; k < K; ++k) { h0[k] = h0_[k]; wc[k] = wcg_[k]; ws[k] = wsg_[k]; }
        const int seg = len_ / K, len = len_;
        int nextStart = ((cnt + seg - 1) / seg) * seg;
        if (nextStart == len_) nextStart = 0;
        float dl[K], dr[K], sll[K], slr[K];
        for (int k = 0; k < K; ++k)
        {
            dl[k] = delay_[0][k]; dr[k] = delay_[1][k];
            sll[k] = slope_[0][k]; slr[k] = slope_[1][k];
        }
        for (int i = 0; i < n; ++i)
        {
            float xl = inL[i], xr = inR[i];
            pre.tick(xl, xr);
            bl[w] = xl;
            br[w] = xr;
            if (cnt == nextStart)
            {
                const int k = nextStart / seg;
                startGrain(0, k);
                startGrain(1, k);
                dl[k] = delay_[0][k]; dr[k] = delay_[1][k];
                sll[k] = slope_[0][k]; slr[k] = slope_[1][k];
                gate(k, std::fmax(dl[k], dr[k]) <= (float)(valid + i) ? 1.0f : 0.0f);
                h0[k] = h0_[k]; wc[k] = wcg_[k]; ws[k] = wsg_[k];
                nextStart = k + 1 == K ? 0 : nextStart + seg;
            }
            float al = 0.0f, ar = 0.0f;
            for (int k = 0; k < K; ++k)
            {
                const float win = h0[k] - (c * wc[k] + s * ws[k]);
                const int il = (int)dl[k], ir = (int)dr[k];
                const float fl = dl[k] - (float)il, fr = dr[k] - (float)ir;
                const int jl = (w - il) & mask, jr = (w - ir) & mask;
                const float xl = bl[jl], xr = br[jr];
                al += win * (xl + fl * (bl[(jl - 1) & mask] - xl));
                ar += win * (xr + fr * (br[(jr - 1) & mask] - xr));
            }
            outL[i] = al * norm;
            outR[i] = ar * norm;
            for (int k = 0; k < K; ++k) { dl[k] += sll[k]; dr[k] += slr[k]; }
            w = (w + 1) & mask;
            if (++cnt == len)
            {
                cnt = 0;
                c = 1.0f;
                s = 0.0f;
            }
            else
            {
                const float cn = c * rc - s * rs;
                s = s * rc + c * rs;
                c = cn;
            }
        }
        pre.end();
        filter = pre;
        valid_ = valid_ < kValidMax - n ? valid_ + n : kValidMax;
        for (int k = 0; k < K; ++k) { delay_[0][k] = dl[k]; delay_[1][k] = dr[k]; }
        write_ = w;
        count_ = cnt;
        c_ = c;
        s_ = s;
    }

private:
    void gate(int k, float g)
    {
        h0_[k] = 0.5f * g;
        wcg_[k] = wc_[k] * g;
        wsg_[k] = ws_[k] * g;
    }

    float uniform(int c)
    {
        uint32_t x = rng_[c];
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        rng_[c] = x;
        return (float)(x >> 8) * (1.0f / 16777216.0f);
    }

    void startGrain(int c, int k)
    {
        const float r = ratio_[c];
        const float travel = (r > 1.0f ? r - 1.0f : 0.0f) * (float)len_;
        float d = kMinDelay + offset_[c] + jitter_ * uniform(c) + travel;
        const float reach = d + (r < 1.0f ? (1.0f - r) * (float)len_ : 0.0f);   // not "far": a macro in <windows.h>
        if (reach > capacity_) d -= reach - capacity_;    // only if an offset asks for more than prepared
        if (d - travel < kMinDelay) d = kMinDelay + travel;
        delay_[c][k] = d;
        slope_[c][k] = 1.0f - r;
    }

    std::vector<float> buf_[2];
    int mask_ = 0, write_ = 0;
    float capacity_ = 0.0f;
    int len_ = 3 * 1024, count_ = 0, phase0_ = 0;
    float c_ = 1.0f, s_ = 0.0f, rc_ = 1.0f, rs_ = 0.0f;
    float wc_[K] = {}, ws_[K] = {}, h0_[K] = {}, wcg_[K] = {}, wsg_[K] = {};
    int valid_ = kValidMax;
    float delay_[2][K] = {}, slope_[2][K] = {};
    float ratio_[2] = {1.0f, 1.0f}, offset_[2] = {}, jitter_ = 0.0f, norm_ = 1.0f;
    uint32_t rng_[2] = {1, 2}, seed_[2] = {1, 2};
};

using GrainShifter = GrainShifterT<3>;

} // namespace halo

#endif // HALO_SHIFT_H
