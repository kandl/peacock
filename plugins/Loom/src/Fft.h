// Fft.h - a small radix-2 FFT for Loom's analysis threads (Mosaic features, Smear frames).
//
// SPDX-License-Identifier: MIT
//
// Never runs on the audio thread: the tables allocate. Real transforms of N points go through
// one complex transform of N/2 points (the even samples as the real part, the odd ones as the
// imaginary part), so a forward and an inverse cost about one N/2 complex FFT each.
//
//   loom::RealFft fft(16384);
//   fft.forward(x, re, im);   // x: N reals -> bins 0..N/2 (re, im: N/2 + 1 each), unscaled
//   fft.inverse(re, im, x);   // bins 0..N/2 -> N reals, the exact inverse of forward()

#ifndef LOOM_FFT_H
#define LOOM_FFT_H

#include <cmath>
#include <vector>

namespace loom {

class RealFft
{
public:
    explicit RealFft(int n) : n_(n), m_(n / 2)
    {
        const double pi = 3.14159265358979323846;
        cosM_.resize((size_t)m_ / 2);
        sinM_.resize((size_t)m_ / 2);
        for (int k = 0; k < m_ / 2; ++k)
        {
            cosM_[(size_t)k] = (float)std::cos(2.0 * pi * k / m_);
            sinM_[(size_t)k] = (float)std::sin(2.0 * pi * k / m_);
        }
        cosN_.resize((size_t)m_ + 1);
        sinN_.resize((size_t)m_ + 1);
        for (int k = 0; k <= m_; ++k)
        {
            cosN_[(size_t)k] = (float)std::cos(2.0 * pi * k / n_);
            sinN_[(size_t)k] = (float)std::sin(2.0 * pi * k / n_);
        }
        rev_.resize((size_t)m_);
        int bits = 0;
        while ((1 << bits) < m_) ++bits;
        for (int i = 0; i < m_; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b) r |= ((i >> b) & 1) << (bits - 1 - b);
            rev_[(size_t)i] = r;
        }
        zr_.resize((size_t)m_);
        zi_.resize((size_t)m_);
    }

    int size() const { return n_; }

    void forward(const float* x, float* re, float* im)
    {
        for (int i = 0; i < m_; ++i)
        {
            zr_[(size_t)rev_[(size_t)i]] = x[2 * i];
            zi_[(size_t)rev_[(size_t)i]] = x[2 * i + 1];
        }
        complexPass(+1);
        // X[k] = E[k] + W^k O[k], E = (Z[k] + conj Z[M-k]) / 2, O = (Z[k] - conj Z[M-k]) / 2i
        for (int k = 0; k <= m_; ++k)
        {
            const int a = k % m_, b = (m_ - k) % m_;
            const float er = 0.5f * (zr_[(size_t)a] + zr_[(size_t)b]), ei = 0.5f * (zi_[(size_t)a] - zi_[(size_t)b]);
            const float or_ = 0.5f * (zi_[(size_t)a] + zi_[(size_t)b]), oi = -0.5f * (zr_[(size_t)a] - zr_[(size_t)b]);
            const float c = cosN_[(size_t)k], s = -sinN_[(size_t)k];   // W^k = e^{-2 pi i k / N}
            re[k] = er + (c * or_ - s * oi);
            im[k] = ei + (c * oi + s * or_);
        }
    }

    void inverse(const float* re, const float* im, float* x)
    {
        // E[k] = (X[k] + conj X[M-k]) / 2, O[k] = (X[k] - conj X[M-k]) e^{+2 pi i k / N} / 2, Z = E + i O
        for (int k = 0; k < m_; ++k)
        {
            const int b = m_ - k;
            const float er = 0.5f * (re[k] + re[b]), ei = 0.5f * (im[k] - im[b]);
            const float dr = 0.5f * (re[k] - re[b]), di = 0.5f * (im[k] + im[b]);
            const float c = cosN_[(size_t)k], s = sinN_[(size_t)k];
            const float or_ = dr * c - di * s, oi = dr * s + di * c;
            // Z = E + i O, conjugated for the inverse through the forward pass
            zr_[(size_t)rev_[(size_t)k]] = er - oi;
            zi_[(size_t)rev_[(size_t)k]] = -(ei + or_);
        }
        complexPass(+1);
        const float g = 1.0f / (float)m_;
        for (int i = 0; i < m_; ++i)
        {
            x[2 * i] = zr_[(size_t)i] * g;
            x[2 * i + 1] = -zi_[(size_t)i] * g;
        }
    }

private:
    // In-place decimation-in-time butterflies on zr_/zi_ (already bit-reversed), e^{-i...}.
    void complexPass(int)
    {
        for (int len = 2; len <= m_; len <<= 1)
        {
            const int half = len >> 1, step = m_ / len;
            for (int i = 0; i < m_; i += len)
                for (int j = 0; j < half; ++j)
                {
                    const float c = cosM_[(size_t)(j * step)], s = -sinM_[(size_t)(j * step)];
                    const int a = i + j, b = a + half;
                    const float tr = zr_[(size_t)b] * c - zi_[(size_t)b] * s;
                    const float ti = zr_[(size_t)b] * s + zi_[(size_t)b] * c;
                    zr_[(size_t)b] = zr_[(size_t)a] - tr;
                    zi_[(size_t)b] = zi_[(size_t)a] - ti;
                    zr_[(size_t)a] += tr;
                    zi_[(size_t)a] += ti;
                }
        }
    }

    int n_, m_;
    std::vector<float> cosM_, sinM_, cosN_, sinN_, zr_, zi_;
    std::vector<int> rev_;
};

} // namespace loom

#endif // LOOM_FFT_H
