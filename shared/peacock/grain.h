// peacock/grain.h - shared grain engine pieces for Plume (granular synth) and Iris (live granular).
//
// SPDX-License-Identifier: MIT
//
// Header-only. Nothing here allocates or calls a transcendental function per sample;
// the tables are built once (constructor) and everything else runs at grain-spawn rate
// or is a few multiply-adds per grain per sample.
//
// Data shapes (one owner per piece of state):
//
//   WindowTables     4 window shapes x 513 points (512 + the closing zero) and each shape's
//                    mean and mean square. Built once per plugin instance; read-only afterwards.
//                    Smooth = Hann, Soft = Tukey 50 %, Perc = 2 % rise + exponential tail,
//                    Gate = trapezoid with 5 % linear ramps.
//
//   Grain            One running grain. The plugin decides what `pos` indexes (Plume: a
//                    source level in samples, Iris: the capture ring in frames).
//                      pos, inc   read position and step per output sample, 32.32 fixed point:
//                                 exact over a 30 s source, an integer add per sample, and the
//                                 index and fraction come out without a float->int conversion
//                                 (cheap on the A17); a negative inc plays the grain reversed
//                      phase      window phase as a 32-bit integer, 2^32 = the whole window
//                      phaseInc   2^32 / grain length in output samples
//                      left       output samples until the window closes (the active test)
//                      gainL/R    equal-power pan x level, fixed at spawn
//                      window     the shape's table, fixed at spawn (a Window change never
//                                 reshapes a grain that is already sounding)
//                      delay      output samples to wait before the first sample, so a grain
//                                 spawned mid-chunk starts on its exact sample
//
//   GrainPool<T, N>  The active set. Grains live packed in items[0, count): a grain is
//                    active exactly when its index is below count (and it leaves the pool
//                    when `left` reaches 0), so there is no separate active flag to keep in step. spawn() refuses when full; remove(i)
//                    swaps the last grain into slot i (iterate backwards when removing).
//
//   Scheduler        When the next grain starts: `countdown` (samples until the next grain)
//                    and its own random generator. run() reports the start offsets that fall
//                    inside a chunk; intervals are jittered so a cloud never buzzes at the
//                    density rate. Plume keeps one per voice (plus the voice's playhead);
//                    Iris keeps one for the whole cloud.
//
//   overlapGain()    Level normalisation from the expected overlap (density x size, capped at
//                    what the pool can hold) and the window's mean square: grains add up
//                    incoherently, so the cloud's power is overlap x meanSquare x source power.
//                    coherentGain() is the other extreme: grains that all read the same audio
//                    (Iris with no spray and no pitch change) add in amplitude, overlap x mean.

#ifndef PEACOCK_GRAIN_H
#define PEACOCK_GRAIN_H

#include "dsp/noise.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace peacock {

constexpr int kWindowPoints = 512;

enum WindowShape { kWindowSmooth = 0, kWindowSoft, kWindowPerc, kWindowGate, kNumWindowShapes };

// Choice labels in WindowShape order. Allocates: constructor only.
inline std::vector<std::string> windowNames() { return {"Smooth", "Soft", "Perc", "Gate"}; }

struct WindowTables
{
    // Per shape, 513 (value, slope to the next point) pairs; pair [512] is the closing 0.
    // One 8-byte load and one multiply-add per lookup.
    float table[kNumWindowShapes][2 * (kWindowPoints + 1)];
    float mean[kNumWindowShapes];
    float meanSquare[kNumWindowShapes];

    void build()
    {
        const double pi = 3.14159265358979323846;
        for (int s = 0; s < kNumWindowShapes; ++s)
        {
            double sum = 0.0, sumSq = 0.0;
            for (int i = 0; i <= kWindowPoints; ++i)
            {
                const double x = (double)i / kWindowPoints;
                double w = 0.0;
                switch (s)
                {
                    case kWindowSmooth:
                        w = 0.5 - 0.5 * std::cos(2.0 * pi * x);
                        break;
                    case kWindowSoft:   // Tukey, 50 % of the length in cosine tapers
                        if (x < 0.25)       w = 0.5 - 0.5 * std::cos(4.0 * pi * x);
                        else if (x > 0.75)  w = 0.5 - 0.5 * std::cos(4.0 * pi * (1.0 - x));
                        else                w = 1.0;
                        break;
                    case kWindowPerc:   // 2 % raised-cosine rise, exponential fall that lands on 0
                    {
                        const double a = 0.02, k = 5.0;
                        if (x < a) w = 0.5 - 0.5 * std::cos(pi * x / a);
                        else
                        {
                            const double t = (x - a) / (1.0 - a);
                            w = (std::exp(-k * t) - std::exp(-k)) / (1.0 - std::exp(-k));
                        }
                        break;
                    }
                    case kWindowGate:   // trapezoid, 5 % linear ramps
                        w = x < 0.05 ? x / 0.05 : (x > 0.95 ? (1.0 - x) / 0.05 : 1.0);
                        break;
                    default: break;
                }
                if (i == 0 || i == kWindowPoints) w = 0.0;
                table[s][2 * i] = (float)w;
                if (i > 0) table[s][2 * i - 1] = (float)w - table[s][2 * i - 2];
                if (i < kWindowPoints) { sum += w; sumSq += w * w; }
            }
            table[s][2 * kWindowPoints + 1] = 0.0f;
            mean[s] = (float)(sum / kWindowPoints);
            meanSquare[s] = (float)(sumSq / kWindowPoints);
        }
    }

    const float* shape(int s) const { return table[s < 0 ? 0 : (s >= kNumWindowShapes ? kNumWindowShapes - 1 : s)]; }
};

struct Grain
{
    int64_t pos = 0;          // read position, 32.32 fixed point
    int64_t inc = 0;          // read step per output sample, 32.32; negative = reversed
    uint32_t phase = 0;       // window phase, 2^32 = the whole window
    uint32_t phaseInc = 0;
    int left = 0;             // output samples until the window closes
    int delay = 0;            // output samples to wait before the first one (within this chunk)
    float gainL = 0.0f, gainR = 0.0f;
    const float* window = nullptr;

    static int64_t toFixed(double samples) { return (int64_t)std::llround(samples * 4294967296.0); }

    // Starts the grain `startDelay` samples into the current chunk. readPos and readInc are in
    // samples of whatever the plugin reads, lengthSamples in output samples, pan -1..1.
    void start(double readPos, double readInc, float lengthSamples, const float* windowTable, float pan, float level,
               int startDelay)
    {
        pos = toFixed(readPos);
        inc = toFixed(readInc);
        delay = startDelay;
        if (lengthSamples < 4.0f) lengthSamples = 4.0f;
        phase = 0;
        phaseInc = (uint32_t)(4294967296.0 / (double)lengthSamples);
        left = (int)(4294967295.0 / (double)phaseInc);   // the last step stays below 2^32
        window = windowTable;
        // Equal power, unity at the centre: the cloud keeps its level at any Spread.
        const float t = (pan < -1.0f ? -1.0f : (pan > 1.0f ? 1.0f : pan)) * 0.78539816f + 0.78539816f;
        gainL = level * 1.41421356f * std::cos(t);
        gainR = level * 1.41421356f * std::sin(t);
    }

    int index() const { return (int)(pos >> 32); }
    float frac() const { return (float)(uint32_t)pos * 2.3283064e-10f; }

    // Window value at the current phase, then one step on (integer phase: no float->int
    // conversion and no end test per sample; `left` counts the samples instead).
    static float windowAt(const float* w, uint32_t ph)
    {
        const float* e = w + 2 * (ph >> 23);
        const float f = (float)(ph & 0x7FFFFFu) * 1.1920929e-7f;
        return e[0] + f * e[1];
    }

    // Brings pos back into [0, lengthFixed) after a run that crossed an end.
    void wrap(int64_t lengthFixed)
    {
        while (pos >= lengthFixed) pos -= lengthFixed;
        while (pos < 0) pos += lengthFixed;
    }

    // How many samples can be read from here, stepping by inc, before pos leaves
    // [0, lengthFixed). Lets the inner loop run without a wrap test. Call after wrap().
    int stepsInRange(int64_t lengthFixed) const
    {
        if (inc == 0) return 1 << 30;
        const int64_t room = inc > 0 ? lengthFixed - 1 - pos : pos;
        const int64_t step = inc > 0 ? inc : -inc;
        int64_t m = (int64_t)((double)room / (double)step) + 1;   // double: no 64-bit divide on ARM32
        while (m > 1 && (m - 1) * step > room) --m;                // fix a rounding overshoot exactly
        return m > (1 << 30) ? (1 << 30) : (int)m;
    }
};

template <typename T, int N>
struct GrainPool
{
    static constexpr int kCapacity = N;
    T items[N];
    int count = 0;

    T* spawn() { return count < N ? &items[count++] : nullptr; }
    void remove(int i) { if (i >= 0 && i < count) items[i] = items[--count]; }
    void clear() { count = 0; }
};

// 4-point, 3rd-order Hermite interpolation between x[0] and x[1] (t in 0..1), written as a
// dot product of the four samples with weights that are cubics in t. With the GCC/Clang
// vector extensions this is a handful of NEON instructions on the MPC (one load, one widen,
// one convert, three multiply-adds for the weights, a multiply and a horizontal add).
typedef float Float4 __attribute__((vector_size(16)));
typedef int16_t Int16x4 __attribute__((vector_size(8)));

inline Float4 hermiteWeights(float t)
{
    const Float4 a = {-0.5f, 1.5f, -1.5f, 0.5f};
    const Float4 b = {1.0f, -2.5f, 2.0f, -0.5f};
    const Float4 c = {-0.5f, 0.0f, 0.5f, 0.0f};
    const Float4 d = {0.0f, 1.0f, 0.0f, 0.0f};
    return ((a * t + b) * t + c) * t + d;
}

// x points at sample -1 of the four (x[-1], x[0], x[1], x[2]).
inline float hermiteInt16(const int16_t* x, float t)
{
    Int16x4 raw;
    std::memcpy(&raw, x, sizeof(raw));
    const Float4 p = __builtin_convertvector(raw, Float4) * hermiteWeights(t);
    return (p[0] + p[2]) + (p[1] + p[3]);
}

// Interleaved stereo frames: x points at frame -1 (L, R, L, R, ...); writes both channels.
inline void hermiteStereo(const float* x, float t, float& outL, float& outR)
{
    Float4 lo, hi;   // frames -1, 0 and frames 1, 2
    std::memcpy(&lo, x, sizeof(lo));
    std::memcpy(&hi, x + 4, sizeof(hi));
    const Float4 w = hermiteWeights(t);
    const Float4 s = lo * __builtin_shufflevector(w, w, 0, 0, 1, 1) + hi * __builtin_shufflevector(w, w, 2, 2, 3, 3);
    outL = s[0] + s[2];
    outR = s[1] + s[3];
}

struct Scheduler
{
    float countdown = 0.0f;
    mpc::dsp::Xorshift32 rng;

    void reset(uint32_t seed) { countdown = 0.0f; rng.reseed(seed); }

    // Calls spawnAt(offset) for every grain start in [0, n). intervalSamples is the mean
    // spacing, jitter (0..1) the +- fraction it is randomised by.
    template <typename F>
    void run(int n, float intervalSamples, float jitter, F&& spawnAt)
    {
        if (intervalSamples < 1.0f) intervalSamples = 1.0f;
        const float longest = intervalSamples * (1.0f + jitter);
        if (countdown > longest) countdown = longest;   // a density change takes effect at once
        while (countdown < (float)n)
        {
            spawnAt(countdown > 0.0f ? (int)countdown : 0);
            countdown += intervalSamples * (1.0f + jitter * rng.nextBipolar());
        }
        countdown -= (float)n;
    }
};

// Gain that keeps a cloud's loudness close to its source's across density, size and window.
// `overlap` is grains per second x grain seconds (the mean number sounding at once).
inline float overlapGain(float overlap, float maxOverlap, float windowMeanSquare)
{
    if (overlap > maxOverlap) overlap = maxOverlap;
    float power = overlap * windowMeanSquare;
    if (power < 0.5f) power = 0.5f;   // sparse grains play near unity instead of being boosted
    return 1.0f / std::sqrt(power);
}

// Gain for grains that add coherently (identical audio under overlapping windows): the windows
// sum to about overlap x mean; below 1 the cloud has gaps and plays at unity.
inline float coherentGain(float overlap, float maxOverlap, float windowMean)
{
    if (overlap > maxOverlap) overlap = maxOverlap;
    const float sum = overlap * windowMean;
    return sum > 1.0f ? 1.0f / sum : 1.0f;
}

} // namespace peacock

#endif // PEACOCK_GRAIN_H
