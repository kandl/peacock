// ripple_fft.h - Ripple's real FFT (a copy of Prism's prism_fft.h): float, split real/imaginary arrays, no allocation after prepare().
//
// SPDX-License-Identifier: MIT
//
// A complex FFT of M = N / 2 points (Stockham autosort, radix 4 with one radix-2 pass when M is
// not a power of 4) carries a real FFT of N points: the even samples go in the real part, the odd
// in the imaginary part, and one pass of post-processing splits the two spectra apart. Four
// lanes at a time through the compiler's generic vectors, which are NEON on the MPC's Cortex-A17
// (and SSE or NEON on a desktop). Clang does not vectorise float loops for ARMv7 by itself,
// because NEON flushes denormals, so the lanes are written out.
//
// Conventions. forward(): N real samples in, bins 0..N/2 out (re[k], im[k]), unscaled:
// X[k] = sum x[n] e^(-2 pi i k n / N). inverse(): bins 0..N/2 in, N real samples out, scaled by
// N (the caller folds 1 / N into its synthesis window). Both overwrite their inputs' work
// arrays only; neither allocates.

#ifndef RIPPLE_FFT_H
#define RIPPLE_FFT_H

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ripple {

typedef float F4 __attribute__((vector_size(16)));
typedef int32_t I4 __attribute__((vector_size(16)));

inline F4 load4(const float* p) { F4 v; std::memcpy(&v, p, sizeof(v)); return v; }
inline void store4(float* p, F4 v) { std::memcpy(p, &v, sizeof(v)); }
inline F4 splat(float x) { return F4{x, x, x, x}; }
inline F4 reverse4(F4 v) { return __builtin_shufflevector(v, v, 3, 2, 1, 0); }

// A float buffer whose data() is 16-byte aligned (32-bit ARM malloc only promises 8).
class Buffer
{
public:
    void allocate(size_t n)
    {
        store_.assign(n + 4, 0.0f);
        const uintptr_t a = (uintptr_t)store_.data();
        data_ = store_.data() + ((16 - (a & 15)) & 15) / sizeof(float);
        size_ = n;
    }
    void clear() { if (size_) std::memset(data_, 0, size_ * sizeof(float)); }
    float* data() { return data_; }
    const float* data() const { return data_; }
    size_t size() const { return size_; }
    float& operator[](size_t i) { return data_[i]; }
    float operator[](size_t i) const { return data_[i]; }

private:
    std::vector<float> store_;
    float* data_ = nullptr;
    size_t size_ = 0;
};

class RealFFT
{
public:
    // n: a power of two, 64 or more. Allocates; call from prepare().
    void prepare(int n)
    {
        n_ = n;
        m_ = n / 2;
        wr_.allocate((size_t)m_);
        wi_.allocate((size_t)m_);
        // Stage twiddles: for each radix-4 stage of sub-length L, w^p, w^2p, w^3p for p < L / 4,
        // w = e^(-2 pi i / L), laid out stage after stage.
        stages_ = 0;
        size_t total = 0;
        for (int len = m_; len >= 4; len /= 4) total += (size_t)(len / 4);
        for (int j = 0; j < 6; ++j) tw_[j].allocate(total < 4 ? 4 : total);
        size_t at = 0;
        for (int len = m_; len >= 4; len /= 4)
        {
            stageAt_[stages_++] = at;
            for (int p = 0; p < len / 4; ++p)
                for (int j = 1; j <= 3; ++j)
                {
                    const double a = -2.0 * M_PI * (double)(p * j) / (double)len;
                    tw_[2 * (j - 1)][at + (size_t)p] = (float)std::cos(a);
                    tw_[2 * (j - 1) + 1][at + (size_t)p] = (float)std::sin(a);
                }
            at += (size_t)(len / 4);
        }
        // Real-split twiddles W_k = e^(-2 pi i k / N), k < M.
        rot_[0].allocate((size_t)m_ + 4);
        rot_[1].allocate((size_t)m_ + 4);
        for (int k = 0; k < m_; ++k)
        {
            const double a = -2.0 * M_PI * (double)k / (double)n;
            rot_[0][(size_t)k] = (float)std::cos(a);
            rot_[1][(size_t)k] = (float)std::sin(a);
        }
    }

    int size() const { return n_; }

    // in: n real samples (read only). re, im: n / 2 + 1 bins each (arrays of at least n / 2 + 4).
    void forward(const float* in, float* re, float* im)
    {
        // Even samples to the real part, odd to the imaginary part.
        for (int i = 0; i < m_; i += 4)
        {
            const F4 a = load4(in + 2 * i), b = load4(in + 2 * i + 4);
            store4(re + i, __builtin_shufflevector(a, b, 0, 2, 4, 6));
            store4(im + i, __builtin_shufflevector(a, b, 1, 3, 5, 7));
        }
        complexFFT<false>(re, im);
        splitForward(re, im);
    }

    // re, im: bins 0..n / 2 (overwritten). out: n real samples, scaled by n.
    void inverse(float* re, float* im, float* out)
    {
        joinInverse(re, im);
        complexFFT<true>(re, im);
        for (int i = 0; i < m_; i += 4)
        {
            const F4 a = load4(re + i), b = load4(im + i);
            store4(out + 2 * i, __builtin_shufflevector(a, b, 0, 4, 1, 5));
            store4(out + 2 * i + 4, __builtin_shufflevector(a, b, 2, 6, 3, 7));
        }
    }

private:
    // In place on (re, im), M points, through the work arrays.
    template <bool Inverse>
    void complexFFT(float* re, float* im)
    {
        float* xr = re; float* xi = im;
        float* yr = wr_.data(); float* yi = wi_.data();
        int len = m_, s = 1, stage = 0;
        while (len >= 4)
        {
            if (s == 1) radix4First<Inverse>(len, xr, xi, yr, yi, stageAt_[stage]);
            else radix4<Inverse>(len, s, xr, xi, yr, yi, stageAt_[stage]);
            std::swap(xr, yr); std::swap(xi, yi);
            len /= 4; s *= 4; ++stage;
        }
        if (len == 2)
        {
            for (int q = 0; q < s; q += 4)
            {
                const F4 ar = load4(xr + q), ai = load4(xi + q), br = load4(xr + q + s), bi = load4(xi + q + s);
                store4(yr + q, ar + br); store4(yi + q, ai + bi);
                store4(yr + q + s, ar - br); store4(yi + q + s, ai - bi);
            }
            std::swap(xr, yr); std::swap(xi, yi);
        }
        if (xr != re)
        {
            std::memcpy(re, xr, sizeof(float) * (size_t)m_);
            std::memcpy(im, xi, sizeof(float) * (size_t)m_);
        }
    }

    // One radix-4 Stockham pass with stride s >= 4: four q lanes per step, one twiddle per p.
    template <bool Inverse>
    void radix4(int len, int s, const float* xr, const float* xi, float* yr, float* yi, size_t at)
    {
        const int n1 = len / 4;
        const float sg = Inverse ? -1.0f : 1.0f;   // conjugate twiddles for the inverse
        for (int p = 0; p < n1; ++p)
        {
            const F4 w1r = splat(tw_[0][at + p]), w1i = splat(sg * tw_[1][at + p]);
            const F4 w2r = splat(tw_[2][at + p]), w2i = splat(sg * tw_[3][at + p]);
            const F4 w3r = splat(tw_[4][at + p]), w3i = splat(sg * tw_[5][at + p]);
            const float* ar_ = xr + s * p; const float* ai_ = xi + s * p;
            float* orr = yr + s * 4 * p; float* oi = yi + s * 4 * p;
            for (int q = 0; q < s; q += 4)
            {
                const F4 ar = load4(ar_ + q), ai = load4(ai_ + q);
                const F4 br = load4(ar_ + q + s * n1), bi = load4(ai_ + q + s * n1);
                const F4 cr = load4(ar_ + q + 2 * s * n1), ci = load4(ai_ + q + 2 * s * n1);
                const F4 dr = load4(ar_ + q + 3 * s * n1), di = load4(ai_ + q + 3 * s * n1);
                butterfly<Inverse>(ar, ai, br, bi, cr, ci, dr, di, w1r, w1i, w2r, w2i, w3r, w3i,
                                   orr + q, oi + q, orr + q + s, oi + q + s, orr + q + 2 * s, oi + q + 2 * s,
                                   orr + q + 3 * s, oi + q + 3 * s);
            }
        }
    }

    // The first pass (s = 1): four p lanes per step, outputs transposed into place.
    template <bool Inverse>
    void radix4First(int len, const float* xr, const float* xi, float* yr, float* yi, size_t at)
    {
        const int n1 = len / 4;
        const float sg = Inverse ? -1.0f : 1.0f;
        for (int p = 0; p < n1; p += 4)
        {
            const F4 w1r = load4(tw_[0].data() + at + p), w1i = splat(sg) * load4(tw_[1].data() + at + p);
            const F4 w2r = load4(tw_[2].data() + at + p), w2i = splat(sg) * load4(tw_[3].data() + at + p);
            const F4 w3r = load4(tw_[4].data() + at + p), w3i = splat(sg) * load4(tw_[5].data() + at + p);
            const F4 ar = load4(xr + p), ai = load4(xi + p);
            const F4 br = load4(xr + p + n1), bi = load4(xi + p + n1);
            const F4 cr = load4(xr + p + 2 * n1), ci = load4(xi + p + 2 * n1);
            const F4 dr = load4(xr + p + 3 * n1), di = load4(xi + p + 3 * n1);
            alignas(16) float o[8][4];
            butterfly<Inverse>(ar, ai, br, bi, cr, ci, dr, di, w1r, w1i, w2r, w2i, w3r, w3i,
                               o[0], o[1], o[2], o[3], o[4], o[5], o[6], o[7]);
            // o[2r] holds output r (real) for the four p lanes; output r of lane p goes to 4p + r.
            transposeStore(yr + 4 * p, load4(o[0]), load4(o[2]), load4(o[4]), load4(o[6]));
            transposeStore(yi + 4 * p, load4(o[1]), load4(o[3]), load4(o[5]), load4(o[7]));
        }
    }

    static void transposeStore(float* dst, F4 a, F4 b, F4 c, F4 d)
    {
        const F4 ab0 = __builtin_shufflevector(a, b, 0, 4, 1, 5), ab1 = __builtin_shufflevector(a, b, 2, 6, 3, 7);
        const F4 cd0 = __builtin_shufflevector(c, d, 0, 4, 1, 5), cd1 = __builtin_shufflevector(c, d, 2, 6, 3, 7);
        store4(dst, __builtin_shufflevector(ab0, cd0, 0, 1, 4, 5));
        store4(dst + 4, __builtin_shufflevector(ab0, cd0, 2, 3, 6, 7));
        store4(dst + 8, __builtin_shufflevector(ab1, cd1, 0, 1, 4, 5));
        store4(dst + 12, __builtin_shufflevector(ab1, cd1, 2, 3, 6, 7));
    }

    template <bool Inverse>
    static inline void butterfly(F4 ar, F4 ai, F4 br, F4 bi, F4 cr, F4 ci, F4 dr, F4 di,
                                 F4 w1r, F4 w1i, F4 w2r, F4 w2i, F4 w3r, F4 w3i,
                                 float* y0r, float* y0i, float* y1r, float* y1i,
                                 float* y2r, float* y2i, float* y3r, float* y3i)
    {
        const F4 apcr = ar + cr, apci = ai + ci, amcr = ar - cr, amci = ai - ci;
        const F4 bpdr = br + dr, bpdi = bi + di;
        // j (b - d) = (-(bi - di), br - dr); the inverse turns the other way.
        F4 jr = di - bi, ji = br - dr;
        if (Inverse) { jr = -jr; ji = -ji; }
        store4(y0r, apcr + bpdr); store4(y0i, apci + bpdi);
        const F4 t1r = amcr - jr, t1i = amci - ji;
        const F4 t2r = apcr - bpdr, t2i = apci - bpdi;
        const F4 t3r = amcr + jr, t3i = amci + ji;
        store4(y1r, t1r * w1r - t1i * w1i); store4(y1i, t1r * w1i + t1i * w1r);
        store4(y2r, t2r * w2r - t2i * w2i); store4(y2i, t2r * w2i + t2i * w2r);
        store4(y3r, t3r * w3r - t3i * w3i); store4(y3i, t3r * w3i + t3i * w3r);
    }

    // Z (the complex FFT of the packed samples) to X[0..M].
    void splitForward(float* re, float* im)
    {
        const int m = m_;
        const float z0r = re[0], z0i = im[0];
        // k and M - k together, four k at a time from k = 1. The last group may reach k = M / 2,
        // where both halves name the same bin and the formula still holds.
        for (int k = 1; k <= m / 2; k += 4)
        {
            const int cnt = (m / 2 - k + 1) < 4 ? (m / 2 - k + 1) : 4;
            if (cnt < 4) { splitScalar(re, im, k, m / 2); break; }
            const F4 zr = load4(re + k), zi = load4(im + k);
            const F4 cr = reverse4(load4(re + m - k - 3)), ci = -reverse4(load4(im + m - k - 3));   // conj Z[M-k]
            const F4 er = (zr + cr) * splat(0.5f), ei = (zi + ci) * splat(0.5f);
            // O = (Z - conj Z[M-k]) / 2i  ->  (d / 2i) = (di / 2, -dr / 2)
            const F4 dr = zr - cr, di = zi - ci;
            const F4 orr = di * splat(0.5f), oi = -dr * splat(0.5f);
            const F4 wr = load4(rot_[0].data() + k), wi = load4(rot_[1].data() + k);
            const F4 pr = wr * orr - wi * oi, pi = wr * oi + wi * orr;   // W O
            store4(re + k, er + pr); store4(im + k, ei + pi);
            store4(re + m - k - 3, reverse4(er - pr));                      // X[M-k] = conj(E - W O)
            store4(im + m - k - 3, reverse4(pi - ei));
            if (k + 3 >= m / 2) break;
        }
        re[0] = z0r + z0i; im[0] = 0.0f;
        re[m] = z0r - z0i; im[m] = 0.0f;
    }

    // The remaining k in [from, last] one at a time (M not a multiple of 8).
    void splitScalar(float* re, float* im, int from, int last)
    {
        const int m = m_;
        for (int k = from; k <= last; ++k)
        {
            const float zr = re[k], zi = im[k], cr = re[m - k], ci = -im[m - k];
            const float er = 0.5f * (zr + cr), ei = 0.5f * (zi + ci);
            const float orr = 0.5f * (zi - ci), oi = -0.5f * (zr - cr);
            const float wr = rot_[0][(size_t)k], wi = rot_[1][(size_t)k];
            const float pr = wr * orr - wi * oi, pi = wr * oi + wi * orr;
            re[k] = er + pr; im[k] = ei + pi;
            if (m - k != k) { re[m - k] = er - pr; im[m - k] = pi - ei; }
        }
    }

    // X[0..M] back to Z, the inverse of splitForward up to a factor of 2.
    void joinInverse(float* re, float* im)
    {
        const int m = m_;
        const float x0 = re[0], xm = re[m];
        for (int k = 1; k <= m / 2; k += 4)
        {
            if (m / 2 - k + 1 < 4) { joinScalar(re, im, k, m / 2); break; }
            const F4 xr = load4(re + k), xi = load4(im + k);
            const F4 cr = reverse4(load4(re + m - k - 3)), ci = -reverse4(load4(im + m - k - 3));   // conj X[M-k]
            const F4 er = xr + cr, ei = xi + ci;          // 2E
            const F4 dr = xr - cr, di = xi - ci;          // 2 W O
            const F4 wr = load4(rot_[0].data() + k), wi = load4(rot_[1].data() + k);
            const F4 orr = wr * dr + wi * di, oi = wr * di - wi * dr;   // 2 O = conj(W) 2 W O
            // Z[k] = E + i O, Z[M-k] = conj(E) + i conj(O)
            store4(re + k, er - oi); store4(im + k, ei + orr);
            store4(re + m - k - 3, reverse4(er + oi));
            store4(im + m - k - 3, reverse4(orr - ei));
            if (k + 3 >= m / 2) break;
        }
        re[0] = x0 + xm; im[0] = x0 - xm;
    }

    void joinScalar(float* re, float* im, int from, int last)
    {
        const int m = m_;
        for (int k = from; k <= last; ++k)
        {
            const float xr = re[k], xi = im[k], cr = re[m - k], ci = -im[m - k];
            const float er = xr + cr, ei = xi + ci, dr = xr - cr, di = xi - ci;
            const float wr = rot_[0][(size_t)k], wi = rot_[1][(size_t)k];
            const float orr = wr * dr + wi * di, oi = wr * di - wi * dr;
            re[k] = er - oi; im[k] = ei + orr;
            if (m - k != k) { re[m - k] = er + oi; im[m - k] = orr - ei; }
        }
    }

    int n_ = 0, m_ = 0, stages_ = 0;
    size_t stageAt_[16] = {};
    Buffer tw_[6], rot_[2], wr_, wi_;
};

} // namespace ripple

#endif // RIPPLE_FFT_H
