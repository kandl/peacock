// LoomDsp.h - Loom's small DSP pieces: the reader every engine plays a source or a smear loop
// with, the LFO, the per-voice random wander, the stereo filter and a few tables.
//
// SPDX-License-Identifier: MIT
//
// Nothing here allocates; every table is built in the constructor or prepare().

#ifndef LOOM_DSP_H
#define LOOM_DSP_H

#include "dsp/math.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace loom {

constexpr float kTwoPi = 6.28318530718f;

inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

inline uint32_t nextRandom(uint32_t& s)
{
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return s;
}
inline float random01(uint32_t& s) { return (float)(nextRandom(s) >> 8) * (1.0f / 16777216.0f); }
inline float randomBi(uint32_t& s) { return 2.0f * random01(s) - 1.0f; }

// sin(2 pi p) for p in 0..1, the refined parabola (within 0.1 % of a sine).
inline float sine01(float p)
{
    const float t = p < 0.5f ? p : p - 1.0f;
    const float par = 8.0f * t - 16.0f * t * (t < 0.0f ? -t : t);
    return 0.775f * par + 0.225f * par * (par < 0.0f ? -par : par);
}

// Catmull-Rom spline through pts[0..3], between pts[1] and pts[2], at t in 0..1.
inline float catmull(const float* p, float t)
{
    return 0.5f * ((2.0f * p[1]) + (-p[0] + p[2]) * t + (2.0f * p[0] - 5.0f * p[1] + 4.0f * p[2] - p[3]) * t * t +
                   (-p[0] + 3.0f * p[1] - 3.0f * p[2] + p[3]) * t * t * t);
}

// 4-point Hermite interpolation of int16 samples d[-1..2] at t in 0..1 (unscaled).
inline float hermite16(const int16_t* d, float t)
{
    const float xm1 = d[-1], x0 = d[0], x1 = d[1], x2 = d[2];
    const float c1 = 0.5f * (x1 - xm1);
    const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + x0;
}

// ---------------------------------------------------------------------------------------------
// Reader: a read head on a circular int16 loop (a source level or a smear frame), 32.32 fixed
// point in that loop's samples. The loop has one guard sample before and three after (copies
// across its seam), so a read never tests for the seam inside a run: run() splits the samples
// at the seam instead. inc may be negative (reverse). Out-of-range positions are wrapped.
// ---------------------------------------------------------------------------------------------

struct Reader
{
    const int16_t* d = nullptr;
    int64_t len = 0;        // loop length << 32
    int64_t pos = 0, inc = 0;

    void set(const int16_t* data, int length, double position, double step)
    {
        d = data;
        len = (int64_t)length << 32;
        pos = (int64_t)(position * 4294967296.0);
        inc = (int64_t)(step * 4294967296.0);
        wrap();
    }
    void wrap()
    {
        if (len <= 0) return;
        if (pos >= len || pos < 0)
        {
            pos %= len;
            if (pos < 0) pos += len;
        }
    }
    double position() const { return (double)pos * (1.0 / 4294967296.0); }
    // Samples that stay inside [0, len) from here.
    int stepsInRange() const
    {
        if (inc > 0) return (int)std::min<int64_t>((len - 1 - pos) / inc + 1, 1 << 20);
        if (inc < 0) return (int)std::min<int64_t>(pos / -inc + 1, 1 << 20);
        return 1 << 20;
    }
    // out[i] += sample x (g + i gStep) for n samples, Hermite or linear.
    template <bool kHermite>
    void run(float* out, int n, float g, float gStep)
    {
        int i = 0;
        while (i < n)
        {
            wrap();
            const int seg = std::min(n - i, stepsInRange());
            int64_t p = pos;
            const int64_t step = inc;
            for (const int end = i + seg; i < end; ++i)
            {
                const int i0 = (int)(p >> 32);
                const float t = (float)(uint32_t)p * 2.3283064e-10f;
                const int16_t* s = d + i0;
                const float v = kHermite ? hermite16(s, t) : (float)s[0] + t * (float)(s[1] - s[0]);
                out[i] += v * g;
                g += gStep;
                p += step;
            }
            pos = p;
        }
    }
};

// ---------------------------------------------------------------------------------------------
// LFO: stepped once per chunk (Strata's). Sine, Triangle, Saw (rising), Square, S&H, Drift (a
// cubic through a new random point every cycle), and a 1.5 ms one-pole so an edge or a
// restart never steps a filter or a pitch.
// ---------------------------------------------------------------------------------------------

struct Lfo
{
    enum Shape { Sine = 0, Triangle, Saw, Square, SampleHold, Drift };

    float phase = 0.0f, out = 0.0f;
    float pts[4] = {0, 0, 0, 0};
    float held = 0.0f;
    uint32_t rng = 0x9E3779B9u;

    void seed(uint32_t s)
    {
        rng = s ? s : 1u;
        held = randomBi(rng);
        for (float& p : pts) p = randomBi(rng);
        phase = 0.0f;
        out = 0.0f;
    }
    void newCycle()
    {
        held = randomBi(rng);
        pts[0] = pts[1]; pts[1] = pts[2]; pts[2] = pts[3]; pts[3] = randomBi(rng);
    }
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
            case Sine: return sine01(p);
            case Triangle: return p < 0.25f ? 4.0f * p : (p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f);
            case Saw: return 2.0f * p - 1.0f;
            case Square: return p < 0.5f ? 1.0f : -1.0f;
            case SampleHold: return held;
            default: return clampf(catmull(pts, p), -1.0f, 1.0f);
        }
    }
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

// A slow random wander, -1..1: a Catmull-Rom curve through a new random point every 1.5 to
// 3.5 s (Drift's pitch and time instability, Mosaic's Wander).
struct Wander
{
    float pts[4] = {0, 0, 0, 0};
    float t = 0.0f, rate = 0.4f;   // segments per second
    void start(uint32_t& rng)
    {
        for (float& p : pts) p = randomBi(rng);
        t = random01(rng);
        rate = 1.0f / (1.5f + 2.0f * random01(rng));
    }
    float step(uint32_t& rng, float seconds)
    {
        t += seconds * rate;
        while (t >= 1.0f)
        {
            t -= 1.0f;
            pts[0] = pts[1]; pts[1] = pts[2]; pts[2] = pts[3]; pts[3] = randomBi(rng);
            rate = 1.0f / (1.5f + 2.0f * random01(rng));
        }
        return clampf(catmull(pts, t), -1.0f, 1.0f);
    }
};

// tan(pi fc / sr) against log2(fc / 10 Hz), 64 points per octave (Plume's).
struct CutoffTable
{
    static constexpr int kPerOctave = 64;
    static constexpr int kSize = kPerOctave * 13 + 2;
    float g[kSize];
    float maxIndex = 0.0f;

    void prepare(float sampleRate)
    {
        const float top = 0.45f * sampleRate;
        maxIndex = std::fmin((float)(kSize - 2), std::log2(top / 10.0f) * kPerOctave);
        for (int i = 0; i < kSize; ++i)
        {
            const float fc = std::fmin(10.0f * std::exp2((float)i / kPerOctave), top);
            g[i] = std::tan(3.14159265f * fc / sampleRate);
        }
    }
    float lookup(float log2Hz10) const
    {
        const float x = clampf(log2Hz10 * kPerOctave, 0.0f, maxIndex);
        const int i = (int)x;
        return g[i] + (x - (float)i) * (g[i + 1] - g[i]);
    }
};

// Stereo TPT state variable filter, one set of coefficients for both channels (Plume's).
struct StereoSvf
{
    float g = 0.1f, k = 2.0f, a1 = 1.0f, a2 = 0.0f, a3 = 0.0f;
    float s1[2] = {0, 0}, s2[2] = {0, 0};

    void set(float gain, float reso01)
    {
        g = gain;
        k = 2.0f - 1.9f * reso01;
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    void reset() { s1[0] = s1[1] = s2[0] = s2[1] = 0.0f; }
    void flushTiny()
    {
        for (int c = 0; c < 2; ++c)
        {
            if (std::fabs(s1[c]) < 1.0e-20f) s1[c] = 0.0f;
            if (std::fabs(s2[c]) < 1.0e-20f) s2[c] = 0.0f;
        }
    }
};

// Quarter sine, 0..1 -> sin(pi/2 x), 256 steps: equal-power fades and the smear grains' window.
struct QuarterSine
{
    float v[258];
    void build()
    {
        for (int i = 0; i < 258; ++i) v[i] = std::sin(1.57079632679f * (float)std::min(i, 256) / 256.0f);
    }
    float at(float x) const
    {
        const float u = clampf(x, 0.0f, 1.0f) * 256.0f;
        const int i = (int)u;
        return v[i] + (u - (float)i) * (v[i + 1] - v[i]);
    }
};

// Cubic soft saturation: unity gain for small signals, x - 4x^3/27, flat at +-1 from +-1.5.
inline float tapeSat(float x)
{
    if (x > 1.5f) return 1.0f;
    if (x < -1.5f) return -1.0f;
    return x - (4.0f / 27.0f) * x * x * x;
}

inline float safetyClip(float x)
{
    const float a = std::fabs(x);
    if (a <= 0.8f) return x;
    const float y = 0.8f + 0.2f * mpc::dsp::fastTanh((a - 0.8f) * 5.0f);
    return x < 0.0f ? -y : y;
}

} // namespace loom

#endif // LOOM_DSP_H
