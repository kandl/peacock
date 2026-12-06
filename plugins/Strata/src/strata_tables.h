// strata_tables.h - Strata's sixteen wavetables, generated from formulas when the first
// instance is constructed, and shared by every instance after that.
//
// SPDX-License-Identifier: MIT
//
// Shape of the data (one immutable Bank, read by every voice of every instance):
//
//   table t (16) -> mip level k (9) -> frame f (64) -> samples [0, L_tk] (L_tk + 1 floats)
//
// Level k holds the frame band-limited to H_k = 256 >> k harmonics. The oscillators read a
// frame with linear interpolation, which puts an image of harmonic h at L - h samples per
// cycle (and L + h, 2L - h, ...) at (h / (L - h))^2 of the harmonic's amplitude; above the
// Nyquist frequency the images fold back as aliasing. At four samples per cycle of the top
// harmonic (L = 4 H) that is -19 dB for the top harmonic itself: harmless for a saw's weak top,
// plainly audible for a table whose strongest lines sit high (Digital, Pulse, Glass). So each
// table chooses each level's length L_tk from its own spectrum: the shortest power of two, at
// least 4 H and 64, whose images (worst frame) stay 50 dB under the frame's strongest harmonic,
// at most 32 H and 2048. That spends the memory where the images are: 14.6 MB in all, against
// 9.2 MB at 4 H everywhere and 17.3 MB at 8 H everywhere (over the 16 MB budget). Better
// interpolation (cubic) would cost twice the reads in the oscillator loop, which the CPU budget
// does not have. Sample L_tk repeats sample 0, so a read never wraps.
//
// Why 256 harmonics at the bottom and not 512: the level that would hold 512 is only used
// for notes below F1 and would double the largest level. Below F2 a note therefore rolls off
// above 256 x f0 (8.4 kHz at C1, 16.7 kHz at C2), which a bass keeps behind its filter anyway.
//
// Every frame is defined by its harmonic spectrum (a_h cos + b_h sin, h = 1..256), either
// written down directly (additive tables) or measured from a waveform drawn at 2048 samples
// with a real FFT (tables whose formula is in the time domain). Drawing at 2048 and keeping
// 256 harmonics means a harmonic would need to sit above 1792 to fold back onto a kept one.
// Each frame is scaled so its level 0 waveform peaks at 1.

#ifndef STRATA_TABLES_H
#define STRATA_TABLES_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

namespace strata {

constexpr int kNumTables = 16;
constexpr int kFrames = 64;
constexpr int kHarmonics = 256;     // the lowest (fullest) level
constexpr int kLevels = 9;          // 256, 128, 64, 32, 16, 8, 4, 2, 1 harmonics
constexpr int kBaseLen = 1024;      // the length a frame's peak is measured at
constexpr int kMinLen = 64;
constexpr int kDrawLen = 2048;      // time-domain formulas are drawn at this length
constexpr int kMaxLen = 2048;       // the longest level
constexpr float kImageFloor = 0.0031623f;   // -50 dB: the worst interpolation image a level may keep

inline const char* const* tableNames()
{
    static const char* const names[kNumTables] = {
        "Basic", "Pulse", "Reso", "Vowel", "Choir", "Additive", "Organ", "HardSync",
        "Fold", "PhaseDst", "FM", "Bell", "Glass", "Comb", "Digital", "Grit"};
    return names;
}

constexpr int levelHarmonics(int k) { return kHarmonics >> k; }

// A set of frames at every mip level, laid out level after level; each level has its own
// frame length (a power of two).
struct Wavetable
{
    int frames = 0;
    int len[kLevels] = {};
    size_t levelOffset[kLevels] = {};
    std::vector<float> data;

    int stride(int k) const { return len[k] + 1; }
    void allocate(int numFrames, const int* lens)
    {
        frames = numFrames;
        size_t at = 0;
        for (int k = 0; k < kLevels; ++k)
        {
            len[k] = lens[k];
            levelOffset[k] = at;
            at += (size_t)numFrames * (size_t)stride(k);
        }
        // Two spare floats: a read at phase 1.0 of the last frame touches one past its guard
        // (with weight 0), and it must be a real, finite number.
        data.assign(at + 2, 0.0f);
    }
    float* frame(int level, int f) { return data.data() + levelOffset[level] + (size_t)f * (size_t)stride(level); }
    const float* frame(int level, int f) const { return data.data() + levelOffset[level] + (size_t)f * (size_t)stride(level); }
    const float* level(int k) const { return data.data() + levelOffset[k]; }
};

struct Bank
{
    Wavetable table[kNumTables];
    Wavetable sub;               // two frames: sine, square
    double buildMs = 0.0;        // how long the constructor took (for the README's figure)

    size_t bytes() const
    {
        size_t n = sub.data.size();
        for (const Wavetable& t : table) n += t.data.size();
        return n * sizeof(float);
    }
};

namespace detail {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;

// ---------------------------------------------------------------------------------------------
// FFT: iterative radix-2 complex transform, plus real transforms through a half-size complex one.
// ---------------------------------------------------------------------------------------------

class Fft
{
public:
    static constexpr int kMax = kDrawLen;       // largest real length

    Fft()
    {
        for (int k = 0; k < kMax; ++k)
        {
            cosT_[k] = (float)std::cos(kTwoPi * k / kMax);
            sinT_[k] = (float)std::sin(kTwoPi * k / kMax);
        }
    }

    // In place, unnormalised. sign -1: forward (e^-i), +1: inverse (e^+i). n is a power of 2 <= kMax/2.
    void complexFft(float* re, float* im, int n, int sign) const
    {
        for (int i = 1, j = 0; i < n; ++i)
        {
            int bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j)
            {
                float t = re[i]; re[i] = re[j]; re[j] = t;
                t = im[i]; im[i] = im[j]; im[j] = t;
            }
        }
        for (int len = 2; len <= n; len <<= 1)
        {
            const int half = len >> 1, step = kMax / len;
            for (int i = 0; i < n; i += len)
                for (int j = 0; j < half; ++j)
                {
                    const float wr = cosT_[j * step], wi = (float)sign * sinT_[j * step];
                    float* ar = re + i + j; float* ai = im + i + j;
                    float* br = ar + half;  float* bi = ai + half;
                    const float tr = *br * wr - *bi * wi, ti = *br * wi + *bi * wr;
                    *br = *ar - tr; *bi = *ai - ti;
                    *ar += tr;      *ai += ti;
                }
        }
    }

    // x[n] = sum_{h=1}^{H} a_h cos(2 pi h n / N) + b_h sin(2 pi h n / N), n = 0..N-1, H < N/2.
    void synthesise(const float* a, const float* b, int H, float* x, int N)
    {
        const int M = N / 2;
        const int step = kMax / N;
        // X[k] = a_k - i b_k for 1 <= k <= H, else 0. Z[k] = E[k] + i O[k] with
        // E = (X[k] + conj X[M-k]) / 2 and O = (X[k] - conj X[M-k]) e^{2 pi i k / N} / 2.
        for (int k = 0; k < M; ++k)
        {
            const int j = M - k;
            const float xr = (k >= 1 && k <= H) ? a[k] : 0.0f, xi = (k >= 1 && k <= H) ? -b[k] : 0.0f;
            const float yr = (j >= 1 && j <= H && j < M) ? a[j] : 0.0f, yi = (j >= 1 && j <= H && j < M) ? b[j] : 0.0f;   // conj X[M-k]
            const float er = 0.5f * (xr + yr), ei = 0.5f * (xi + yi);
            const float dr = 0.5f * (xr - yr), di = 0.5f * (xi - yi);
            const float wr = cosT_[k * step], wi = sinT_[k * step];
            const float or_ = dr * wr - di * wi, oi = dr * wi + di * wr;
            re_[k] = er - oi;     // E + i O
            im_[k] = ei + or_;
        }
        complexFft(re_, im_, M, +1);
        for (int n = 0; n < M; ++n)
        {
            x[2 * n] = re_[n];
            x[2 * n + 1] = im_[n];
        }
    }

    // The inverse of synthesise for N = kDrawLen: harmonics 1..H of a drawn waveform.
    void analyse(const float* x, float* a, float* b, int H)
    {
        const int N = kMax, M = N / 2;
        for (int n = 0; n < M; ++n) { re_[n] = x[2 * n]; im_[n] = x[2 * n + 1]; }
        complexFft(re_, im_, M, -1);
        const float scale = 2.0f / (float)N;
        for (int k = 1; k <= H; ++k)
        {
            const int j = (M - k) & (M - 1);
            const float zr = re_[k], zi = im_[k], cr = re_[j], ci = -im_[j];   // conj Z[M-k]
            const float er = 0.5f * (zr + cr), ei = 0.5f * (zi + ci);
            const float dr = 0.5f * (zr - cr), di = 0.5f * (zi - ci);          // (Z - conj) / 2
            const float or_ = di, oi = -dr;                                     // divided by i
            const float wr = cosT_[k], wi = -sinT_[k];                          // e^{-2 pi i k / N}
            const float yr = er + (or_ * wr - oi * wi), yi = ei + (or_ * wi + oi * wr);
            a[k] = scale * yr;
            b[k] = -scale * yi;
        }
    }

    float sinCycles(float t) const     // sin(2 pi t), any t
    {
        const float x = (t - std::floor(t)) * (float)kMax;
        const int i = (int)x;
        const float f = x - (float)i;
        const float s0 = sinT_[i & (kMax - 1)], s1 = sinT_[(i + 1) & (kMax - 1)];
        return s0 + f * (s1 - s0);
    }
    float cosCycles(float t) const { return sinCycles(t + 0.25f); }

private:
    float cosT_[kMax], sinT_[kMax];
    float re_[kMax / 2], im_[kMax / 2];
};

struct Rng
{
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed ? seed : 1u) {}
    float next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(s >> 8) * (1.0f / 16777216.0f); }
};

inline float smoothstep(float e0, float e1, float x)
{
    float t = (x - e0) / (e1 - e0);
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return t * t * (3.0f - 2.0f * t);
}

// ---------------------------------------------------------------------------------------------
// The formulas. Each fills a[1..256], b[1..256] for frame u in 0..1 (frame / 63).
// ---------------------------------------------------------------------------------------------

class Generator
{
public:
    float a[kHarmonics + 1], b[kHarmonics + 1];

    void frame(int table, float u)
    {
        std::memset(a, 0, sizeof(a));
        std::memset(b, 0, sizeof(b));
        switch (table)
        {
            case 0: basic(u); break;
            case 1: pulse(u); break;
            case 2: reso(u); break;
            case 3: vowel(u); break;
            case 4: choir(u); break;
            case 5: additive(u); break;
            case 6: organ(u); break;
            case 7: draw(u, &Generator::hardSync); break;
            case 8: draw(u, &Generator::fold); break;
            case 9: draw(u, &Generator::phaseDist); break;
            case 10: draw(u, &Generator::fm); break;
            case 11: bell(u); break;
            case 12: glass(u); break;
            case 13: comb(u); break;
            case 14: draw(u, &Generator::digital); break;
            default: grit(u); break;
        }
    }

    void subFrame(int which)
    {
        std::memset(a, 0, sizeof(a));
        std::memset(b, 0, sizeof(b));
        for (int h = 1; h <= kHarmonics; ++h) b[h] = which == 0 ? (h == 1 ? 1.0f : 0.0f) : basicShape(3, h);
    }

    // Level 0 of the current spectrum, for the peak that scales the frame.
    float peak(Fft& fft)
    {
        fft.synthesise(a, b, kHarmonics, tmp_, kBaseLen);
        float p = 0.0f;
        for (int n = 0; n < kBaseLen; ++n) p = std::fmax(p, std::fabs(tmp_[n]));
        return p;
    }

    Fft* fftPtr = nullptr;

private:
    float tmp_[kDrawLen];

    // Basic: sine (0) -> triangle (0.2) -> saw (0.6) -> square (1). All sine phase with the
    // fundamental in the same phase, so a crossfade between neighbours never cancels it.
    static float basicShape(int which, int h)
    {
        const float hf = (float)h;
        switch (which)
        {
            case 0: return h == 1 ? 1.0f : 0.0f;
            case 1: return (h & 1) ? (float)(8.0 / (kPi * kPi)) * ((((h - 1) / 2) & 1) ? -1.0f : 1.0f) / (hf * hf) : 0.0f;
            case 2: return (float)(2.0 / kPi) * ((h & 1) ? 1.0f : -1.0f) / hf;
            default: return (h & 1) ? (float)(4.0 / kPi) / hf : 0.0f;
        }
    }
    void basic(float u)
    {
        static const float edge[4] = {0.0f, 0.2f, 0.6f, 1.0f};
        int seg = u < edge[1] ? 0 : (u < edge[2] ? 1 : 2);
        const float f = (u - edge[seg]) / (edge[seg + 1] - edge[seg]);
        for (int h = 1; h <= kHarmonics; ++h) b[h] = (1.0f - f) * basicShape(seg, h) + f * basicShape(seg + 1, h);
    }

    // Pulse: width 50 % (square) down to 3 %.
    void pulse(float u)
    {
        const double d = 0.5 - 0.47 * (double)u;
        for (int h = 1; h <= kHarmonics; ++h)
        {
            const double k = 2.0 / (kPi * h);
            a[h] = (float)(k * std::sin(kTwoPi * h * d));
            b[h] = (float)(k * (1.0 - std::cos(kTwoPi * h * d)));
        }
    }

    // Reso: a saw through a resonant low pass (Q 7) whose peak sweeps from harmonic 1.5 to 64.
    void reso(float u)
    {
        const double c = 1.5 * std::pow(64.0 / 1.5, (double)u), q = 7.0;
        for (int h = 1; h <= kHarmonics; ++h)
        {
            const double r = h / c;
            const double dr = 1.0 - r * r, di = r / q;      // H = 1 / (1 - r^2 + i r / q)
            const double den = dr * dr + di * di;
            const double hr = dr / den, hi = -di / den;
            const double s = (2.0 / kPi) * ((h & 1) ? 1.0 : -1.0) / h;   // saw: s sin
            // s sin(x) is the imaginary part of s e^{ix}; times H: s (hr + i hi) e^{ix}
            a[h] = (float)(s * hi);
            b[h] = (float)(s * hr);
        }
    }

    // Formant spectrum: a source falling `tilt` dB per octave through a cascade of resonances
    // fixed in Hz for a reference fundamental, so the vowel is exact at that pitch.
    void formants(const float* F, const float* B, int n, float f0, float tilt, float bright)
    {
        for (int h = 1; h <= kHarmonics; ++h)
        {
            const double f = (double)h * f0;
            double g = std::pow((double)h, -tilt / 6.0206);
            for (int i = 0; i < n; ++i)
            {
                const double F2 = (double)F[i] * F[i];
                const double re = F2 - f * f, im = f * B[i];
                g *= F2 / std::sqrt(re * re + im * im);
            }
            g *= 1.0 + bright * std::fmin(1.0, f / 3000.0);
            b[h] = (float)(g * ((h & 1) ? 1.0 : -1.0));
        }
    }
    static void interpolateVowels(const float (*table)[3], int count, float u, float* F)
    {
        const float s = u * (float)(count - 1);
        const int i = s >= (float)(count - 1) ? count - 2 : (int)s;
        const float f = s - (float)i;
        for (int k = 0; k < 3; ++k) F[k] = table[i][k] * std::pow(table[i + 1][k] / table[i][k], f);
    }

    // Vowel: a bright male voice through A, E, I, O, U, exact at C3.
    void vowel(float u)
    {
        static const float v[5][3] = {{730, 1090, 2440}, {530, 1840, 2480}, {270, 2290, 3010},
                                      {570, 840, 2410}, {300, 870, 2240}};
        float F[4];
        interpolateVowels(v, 5, u, F);
        F[3] = 3400.0f;
        const float B[4] = {90.0f, 110.0f, 160.0f, 220.0f};
        formants(F, B, 4, 130.81f, 6.0f, 0.6f);
    }

    // Choir: softer, wider formants of a higher voice through Oo, Oh, Ah, Eh, exact at G3.
    void choir(float u)
    {
        static const float v[4][3] = {{370, 950, 2670}, {450, 830, 2830}, {850, 1220, 2810}, {610, 1900, 2700}};
        float F[4];
        interpolateVowels(v, 4, u, F);
        F[3] = 3800.0f;
        const float B[4] = {160.0f, 200.0f, 300.0f, 400.0f};
        formants(F, B, 4, 196.0f, 9.0f, 0.0f);
    }

    // Additive: harmonics enter one at a time, each fading in over one frame's step, up to 48.
    void additive(float u)
    {
        const float n = 1.0f + 47.0f * u;
        for (int h = 1; h <= 48; ++h)
        {
            const float w = n - (float)(h - 1);
            if (w <= 0.0f) break;
            b[h] = (w > 1.0f ? 1.0f : w) * std::pow((float)h, -0.75f);
        }
    }

    // Organ: drawbar registrations 8', 4', 2 2/3', 2', 1 3/5', 1 1/3', 1' (harmonics 1..6, 8),
    // morphing through five settings. Each drawbar step is 3 dB. Tonewheel phases are fixed
    // but scattered, as on the real thing.
    void organ(float u)
    {
        static const float reg[5][7] = {{8, 0, 0, 0, 0, 0, 0}, {8, 6, 0, 4, 0, 0, 0}, {8, 8, 6, 0, 0, 0, 0},
                                        {8, 8, 8, 8, 6, 6, 8}, {6, 8, 4, 8, 0, 6, 8}};
        static const int harm[7] = {1, 2, 3, 4, 5, 6, 8};
        const float s = u * 4.0f;
        const int i = s >= 4.0f ? 3 : (int)s;
        const float f = s - (float)i;
        Rng rng(0x0A6A2Cu);
        for (int d = 0; d < 7; ++d)
        {
            const float bar = (1.0f - f) * reg[i][d] + f * reg[i + 1][d];
            const float amp = bar <= 0.0f ? 0.0f : std::pow(10.0f, (bar - 8.0f) * 0.15f) * std::fmin(1.0f, bar);
            const float ph = (float)kTwoPi * rng.next();
            a[harm[d]] = amp * std::sin(ph);
            b[harm[d]] = amp * std::cos(ph);
        }
    }

    // Bell: sparse partials whose weight moves from the low hum to the high strike and shimmer.
    void bell(float u)
    {
        static const int p[12] = {1, 2, 3, 5, 6, 8, 11, 14, 17, 21, 26, 31};
        static const float w[12] = {1.0f, 0.55f, 0.7f, 0.45f, 0.5f, 0.35f, 0.4f, 0.3f, 0.32f, 0.25f, 0.22f, 0.18f};
        const float centre = 1.0f + 30.0f * u * u, width = 4.0f + 10.0f * u;
        for (int i = 0; i < 12; ++i)
        {
            const float d = ((float)p[i] - centre) / width;
            const float g = w[i] * (0.25f + 0.75f * std::exp(-d * d)) * (i == 0 ? 1.0f : 1.0f - 0.4f * (1.0f - u));
            b[p[i]] = g * ((i & 1) ? -1.0f : 1.0f);
        }
    }

    // Glass: fundamental and octave with a narrow cluster of odd partials climbing from 5 to 41.
    void glass(float u)
    {
        b[1] = 1.0f;
        b[2] = 0.25f;
        const float c = 5.0f + 36.0f * u;
        for (int h = 3; h <= 64; ++h)
        {
            const float d = ((float)h - c) / 2.2f;
            const float g = 0.75f * std::exp(-d * d) * ((h & 1) ? 1.0f : 0.35f);
            a[h] = g * (((h >> 1) & 1) ? 1.0f : -1.0f);
        }
    }

    // Comb: a saw through a comb whose notch spacing widens from 2 to 16 harmonics.
    void comb(float u)
    {
        const double s = 2.0 + 14.0 * (double)u;
        for (int h = 1; h <= kHarmonics; ++h)
        {
            const double g = 0.12 + 0.88 * (0.5 + 0.5 * std::cos(kTwoPi * (h - 1) / s));
            b[h] = (float)((2.0 / kPi) * g * ((h & 1) ? 1.0 : -1.0) / h);
        }
    }

    // Grit: a saw-like spectrum whose amplitudes and phases are scattered more and more by fixed
    // random numbers, so neighbouring frames stay neighbours and the far end is a hiss-like buzz.
    void grit(float u)
    {
        Rng rng(0x6A17u);
        for (int h = 1; h <= kHarmonics; ++h)
        {
            const float ra = rng.next(), rp = rng.next(), rk = rng.next();
            float g = std::pow((float)h, -0.55f - 0.25f * (1.0f - u)) * (1.0f + 1.8f * u * (ra - 0.5f));
            if (rk < 0.45f * u) g *= 0.15f;              // drop-outs
            if (g < 0.0f) g = 0.0f;
            const float ph = (float)kTwoPi * u * rp;
            a[h] = g * std::sin(ph);
            b[h] = g * std::cos(ph) * ((h & 1) ? 1.0f : -1.0f);
        }
    }

    // ---- time-domain formulas: draw 2048 samples, then measure the spectrum ----------------

    typedef float (Generator::*Shape)(float t, float u) const;
    void draw(float u, Shape shape)
    {
        for (int n = 0; n < kDrawLen; ++n) tmp_[n] = (this->*shape)((float)n / (float)kDrawLen, u);
        fftPtr->analyse(tmp_, a, b, kHarmonics);
    }

    // HardSync: a saw restarted every cycle while its own rate climbs from 1x to 7.5x. It stops
    // between two whole ratios: at exactly 8x the last frame was a plain saw three octaves up,
    // with no fundamental at all, so the top keys (whose levels keep fewer than 8 harmonics)
    // played silence there.
    float hardSync(float t, float u) const
    {
        const float r = 1.0f + 6.5f * u;
        const float x = t * r;
        return 2.0f * (x - std::floor(x)) - 1.0f;
    }

    // Fold: a sine driven into a triangle wavefolder, gain 1 to 8 with a slight bias that
    // brings in even harmonics as it folds.
    float fold(float t, float u) const
    {
        const float g = 1.0f + 7.0f * std::pow(u, 1.3f), bias = 0.18f * u;
        const float x = g * fftPtr->sinCycles(t) + bias;
        const float v = (x + 1.0f) * 0.25f;
        return 1.0f - 4.0f * std::fabs(v - std::floor(v) - 0.5f);
    }

    // PhaseDst: a cosine read through a bent phase (knee from 0.5 to 0.02, cosine to saw), and
    // in the second half a resonance: the bent cosine at 1x to 6x its rate under a falling window.
    float phaseDist(float t, float u) const
    {
        const float d = 0.5f - 0.48f * std::fmin(1.0f, u * 1.6f);
        const float ph = t < d ? t * 0.5f / d : 0.5f + (t - d) * 0.5f / (1.0f - d);
        const float r = u > 0.5f ? (u - 0.5f) * 2.0f : 0.0f;
        const float m = 1.0f + 5.0f * r;
        const float win = 1.0f - r * t;
        return -fftPtr->cosCycles(ph * m) * win;
    }

    // FM: a sine phase-modulated by itself (ratio 1), index 0 to 6.
    float fm(float t, float u) const
    {
        const float index = 6.0f * u;
        return fftPtr->sinCycles(t + index * 0.159154943f * fftPtr->sinCycles(t));
    }

    // Digital: a saw built from its binary digits. Bit m is a square at 2^(m-1) cycles; the
    // first half adds bits (1 bit is a square, 7 bits a fine staircase), the second half
    // reverses the bit weights so the coarse steps carry the small values: a buzzy, very
    // digital stair that is still periodic.
    float digital(float t, float u) const
    {
        const float bits = 1.0f + 6.0f * std::fmin(1.0f, u * 2.0f);
        const float rev = u > 0.5f ? (u - 0.5f) * 2.0f : 0.0f;
        float y = 0.0f, norm = 0.0f;
        for (int m = 1; m <= 7; ++m)
        {
            const float on = std::fmin(1.0f, std::fmax(0.0f, bits - (float)(m - 1)));
            if (on <= 0.0f) break;
            const float x = t * (float)(1 << (m - 1));
            const float sq = (x - std::floor(x)) < 0.5f ? 1.0f : -1.0f;
            const float wf = std::ldexp(1.0f, -m), wr = std::ldexp(1.0f, -(8 - m));
            const float w = on * ((1.0f - rev) * wf + rev * wr);
            y -= w * sq;
            norm += w;
        }
        return norm > 0.0f ? y / norm : 0.0f;
    }
};

// The worst interpolation image of harmonics 1..H at frame length L, over the frames, against
// each frame's strongest harmonic (amp: |harmonic| per frame, kHarmonics + 1 per frame).
inline float worstImage(const std::vector<float>& amp, int numFrames, int H, int L)
{
    float worst = 0.0f;
    for (int f = 0; f < numFrames; ++f)
    {
        const float* m = amp.data() + (size_t)f * (kHarmonics + 1);
        float top = 0.0f, img = 0.0f;
        for (int h = 1; h <= H; ++h)
        {
            const float r = (float)h / (float)(L - h);
            top = std::fmax(top, m[h]);
            img = std::fmax(img, m[h] * r * r);
        }
        if (top > 0.0f) worst = std::fmax(worst, img / top);
    }
    return worst;
}

inline void buildTable(Wavetable& wt, int numFrames, Generator& gen, Fft& fft, int table)
{
    // Every frame's spectrum first, scaled so its level 0 waveform peaks at 1.
    const size_t per = kHarmonics + 1;
    std::vector<float> a((size_t)numFrames * per), b((size_t)numFrames * per), amp((size_t)numFrames * per);
    for (int f = 0; f < numFrames; ++f)
    {
        if (table >= 0) gen.frame(table, numFrames > 1 ? (float)f / (float)(numFrames - 1) : 0.0f);
        else gen.subFrame(f);
        const float p = gen.peak(fft);
        const float s = p > 1.0e-9f ? 1.0f / p : 0.0f;
        float* fa = a.data() + (size_t)f * per;
        float* fb = b.data() + (size_t)f * per;
        float* fm = amp.data() + (size_t)f * per;
        for (int h = 1; h <= kHarmonics; ++h)
        {
            fa[h] = gen.a[h] * s;
            fb[h] = gen.b[h] * s;
            fm[h] = std::sqrt(fa[h] * fa[h] + fb[h] * fb[h]);
        }
        fa[0] = fb[0] = fm[0] = 0.0f;
    }
    // Then each level's length (see the top of this file), then the levels.
    int lens[kLevels];
    for (int k = 0; k < kLevels; ++k)
    {
        const int H = levelHarmonics(k);
        int L = std::max(4 * H, kMinLen);
        while (L < 32 * H && L < kMaxLen && worstImage(amp, numFrames, H, L) > kImageFloor) L *= 2;
        lens[k] = L;
    }
    wt.allocate(numFrames, lens);
    float x[kMaxLen];
    for (int f = 0; f < numFrames; ++f)
        for (int k = 0; k < kLevels; ++k)
        {
            const int L = lens[k], H = levelHarmonics(k);
            fft.synthesise(a.data() + (size_t)f * per, b.data() + (size_t)f * per, H, x, L);
            float* dst = wt.frame(k, f);
            std::memcpy(dst, x, sizeof(float) * (size_t)L);
            dst[L] = x[0];
        }
}

} // namespace detail

inline void buildBank(Bank& bank)
{
    std::unique_ptr<detail::Fft> fft(new detail::Fft());
    std::unique_ptr<detail::Generator> gen(new detail::Generator());
    gen->fftPtr = fft.get();
    for (int t = 0; t < kNumTables; ++t) detail::buildTable(bank.table[t], kFrames, *gen, *fft, t);
    detail::buildTable(bank.sub, 2, *gen, *fft, -1);
}

// One bank per process, built by the first instance and freed with the last.
inline std::shared_ptr<const Bank> acquireBank();

} // namespace strata

#include <chrono>

inline std::shared_ptr<const strata::Bank> strata::acquireBank()
{
    static std::mutex mutex;
    static std::weak_ptr<const Bank> cache;
    std::lock_guard<std::mutex> lock(mutex);
    if (std::shared_ptr<const Bank> bank = cache.lock()) return bank;
    std::shared_ptr<Bank> bank = std::make_shared<Bank>();
    const auto t0 = std::chrono::steady_clock::now();
    buildBank(*bank);
    bank->buildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    cache = bank;
    return bank;
}

#endif // STRATA_TABLES_H
