// Match.h - Patina's Match: the input's spectral shape laid onto the texture, a vocoder-lite.
//
// SPDX-License-Identifier: MIT
//
// Sixteen band passes, log spaced from 80 Hz to 12 kHz (about half an octave apart, Q 2.2), run
// twice: on the input (mono, analysis) and on the texture (stereo, synthesis). Each band keeps
// a power envelope on both sides: the input's follows its notes (25 ms), the texture's its
// average colour (200 ms), so the texture's own drops and crackles survive the transfer.
//
// Every chunk the band gains become
//
//   g_b = sqrt( (in_b / sum in) / (tex_b / sum tex) ),  clamped to -30..+18 dB,
//
// the input's share of the energy over the texture's share, then scaled so the gains leave the
// texture's power where it was (Match moves the colour, not the level), and divided by the
// bank's own gain (its bands overlap: the sum of the sixteen band passes is about 1.9, flat to
// +-0.6 dB from 200 Hz to 8 kHz, measured in prepare()). Each gain ramps to its new value over
// the chunk. While the input is silent (under -75 dBFS) the gains hold. The output is the band
// sum with those gains; Patina crossfades it with the plain texture by Match.
//
// Data shape: structure of arrays, four bands per Float4, so a band pass per sample is a few
// vector multiply-adds for four bands at once (NEON on the MPC). Allocation free.

#ifndef PATINA_MATCH_H
#define PATINA_MATCH_H

#include <cmath>
#include <cstring>
#include <initializer_list>

namespace patina {

class MatchBank
{
public:
    static constexpr int kBands = 16;
    static constexpr float kLowHz = 80.0f, kHighHz = 12000.0f, kQ = 2.2f;
    typedef float F4 __attribute__((vector_size(16)));

    void prepare(float sr)
    {
        const float ratio = std::pow(kHighHz / kLowHz, 1.0f / (float)(kBands - 1));
        float fb0[kBands], fa1[kBands], fa2[kBands];
        for (int b = 0; b < kBands; ++b)
        {
            const double w0 = 2.0 * 3.14159265358979 * kLowHz * std::pow(ratio, (float)b) / sr;
            const double alpha = std::sin(w0) / (2.0 * kQ), a0 = 1.0 + alpha;
            fb0[b] = (float)(alpha / a0);
            fa1[b] = (float)(-2.0 * std::cos(w0) / a0);
            fa2[b] = (float)((1.0 - alpha) / a0);
        }
        for (int v = 0; v < kVec; ++v)
            for (int k = 0; k < 4; ++k)
            {
                b0_[v][k] = fb0[4 * v + k];
                a1_[v][k] = fa1[4 * v + k];
                a2_[v][k] = fa2[4 * v + k];
            }
        // The bank's summed gain, averaged in dB over 200 Hz .. 8 kHz. Each band is
        // b0 (1 - z2) / (1 + a1 z1 + a2 z2) with z1 = e^-jw, z2 = z1^2, in plain doubles: complex
        // arithmetic calls compiler-rt (__muldc3, __divdc3), which in the SDK's zig build brings
        // zig's own sinf, expf, ... in place of the system's, and the VST3 build would no longer
        // match it sample for sample (docs/VST3.md).
        double sumDb = 0.0;
        const int points = 64;
        for (int i = 0; i < points; ++i)
        {
            const double f = 200.0 * std::pow(40.0, (double)i / (points - 1));
            const double w = 2.0 * 3.14159265358979 * f / sr;
            const double c1 = std::cos(w), s1 = -std::sin(w), c2 = c1 * c1 - s1 * s1, s2 = 2.0 * c1 * s1;
            const double nr = 1.0 - c2, ni = -s2;
            double hr = 0.0, hi = 0.0;
            for (int b = 0; b < kBands; ++b)
            {
                const double dr = 1.0 + (double)fa1[b] * c1 + (double)fa2[b] * c2;
                const double di = (double)fa1[b] * s1 + (double)fa2[b] * s2;
                const double g = (double)fb0[b] / (dr * dr + di * di);   // num / den = num conj(den) / |den|^2
                hr += g * (nr * dr + ni * di);
                hi += g * (ni * dr - nr * di);
            }
            sumDb += 20.0 * std::log10(std::hypot(hr, hi));
        }
        bankGain_ = (float)std::pow(10.0, sumDb / points / 20.0);
        inA_ = 1.0f - std::exp(-1.0f / (0.025f * sr));
        texA_ = 1.0f - std::exp(-1.0f / (0.2f * sr));
        clear();
    }

    // Filters, envelopes and gains back to rest: the gains flat, the envelopes empty.
    void clear()
    {
        const F4 zero = {0, 0, 0, 0};
        for (int v = 0; v < kVec; ++v)
        {
            inS1_[v] = inS2_[v] = lS1_[v] = lS2_[v] = rS1_[v] = rS2_[v] = zero;
            inPow_[v] = texPow_[v] = zero;
            gain_[v] = F4{1, 1, 1, 1} * (1.0f / bankGain_);
            step_[v] = zero;
        }
    }

    // One sample: the input (mono) is analysed, the texture (l, r) replaced by the band sum.
    inline void tick(float in, float& l, float& r)
    {
        F4 sumL = {0, 0, 0, 0}, sumR = {0, 0, 0, 0};
        for (int v = 0; v < kVec; ++v)
        {
            const F4 b0 = b0_[v], a1 = a1_[v], a2 = a2_[v];
            const F4 yi = b0 * in + inS1_[v];
            inS1_[v] = inS2_[v] - a1 * yi;
            inS2_[v] = -b0 * in - a2 * yi;
            inPow_[v] += inA_ * (yi * yi - inPow_[v]);

            const F4 yl = b0 * l + lS1_[v];
            lS1_[v] = lS2_[v] - a1 * yl;
            lS2_[v] = -b0 * l - a2 * yl;
            const F4 yr = b0 * r + rS1_[v];
            rS1_[v] = rS2_[v] - a1 * yr;
            rS2_[v] = -b0 * r - a2 * yr;
            texPow_[v] += texA_ * ((yl * yl + yr * yr) * 0.5f - texPow_[v]);

            const F4 g = gain_[v];
            sumL += yl * g;
            sumR += yr * g;
            gain_[v] = g + step_[v];
        }
        l = (sumL[0] + sumL[1]) + (sumL[2] + sumL[3]);
        r = (sumR[0] + sumR[1]) + (sumR[2] + sumR[3]);
    }

    // Once per chunk, before its samples: new targets, reached over the chunk's n samples.
    void update(int n)
    {
        // Filter states and envelopes that decayed under 1e-20 (silence) go to 0, not denormals.
        for (int v = 0; v < kVec; ++v)
            for (F4* x : {&inS1_[v], &inS2_[v], &lS1_[v], &lS2_[v], &rS1_[v], &rS2_[v], &inPow_[v], &texPow_[v]})
                *x = flush(*x);
        float in[kBands], tex[kBands];
        float sumIn = 0.0f, sumTex = 0.0f;
        for (int b = 0; b < kBands; ++b)
        {
            in[b] = inPow_[b >> 2][b & 3];
            tex[b] = texPow_[b >> 2][b & 3] + 1.0e-14f;
            sumIn += in[b];
            sumTex += tex[b];
        }
        const F4 zero = {0, 0, 0, 0};
        if (sumIn < kSilentPower || n <= 0)
        {
            for (int v = 0; v < kVec; ++v) step_[v] = zero;
            return;
        }
        float g[kBands];
        float shaped = 0.0f;
        for (int b = 0; b < kBands; ++b)
        {
            float q = (in[b] / sumIn) / (tex[b] / sumTex);
            q = q < kMinPowerRatio ? kMinPowerRatio : (q > kMaxPowerRatio ? kMaxPowerRatio : q);
            g[b] = std::sqrt(q);
            shaped += tex[b] * q;
        }
        const float norm = std::sqrt(sumTex / shaped) / bankGain_;
        const float inv = 1.0f / (float)n;
        for (int v = 0; v < kVec; ++v)
        {
            const F4 target = {g[4 * v] * norm, g[4 * v + 1] * norm, g[4 * v + 2] * norm, g[4 * v + 3] * norm};
            step_[v] = (target - gain_[v]) * inv;
        }
    }

    float bankGain() const { return bankGain_; }

private:
    typedef int I4 __attribute__((vector_size(16)));
    static F4 flush(F4 x)
    {
        const F4 eps = {1.0e-20f, 1.0e-20f, 1.0e-20f, 1.0e-20f};
        const I4 keep = (x > eps) | (x < -eps);
        return (F4)((I4)x & keep);
    }

    static constexpr int kVec = kBands / 4;
    static constexpr float kSilentPower = 3.0e-8f;      // the bands' total under about -75 dBFS
    static constexpr float kMinPowerRatio = 1.0e-3f;    // -30 dB
    static constexpr float kMaxPowerRatio = 63.1f;      // +18 dB

    F4 b0_[kVec], a1_[kVec], a2_[kVec];                 // RBJ band pass, 0 dB peak: b1 = 0, b2 = -b0
    F4 inS1_[kVec], inS2_[kVec], lS1_[kVec], lS2_[kVec], rS1_[kVec], rS2_[kVec];
    F4 inPow_[kVec], texPow_[kVec];
    F4 gain_[kVec], step_[kVec];
    float inA_ = 0.001f, texA_ = 0.0001f, bankGain_ = 1.9f;
};

} // namespace patina

#endif // PATINA_MATCH_H
