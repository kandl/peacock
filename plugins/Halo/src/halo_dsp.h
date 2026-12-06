// halo_dsp.h - the building blocks of Halo: FDN tank, input diffusers, filters, pre-delay.
//
// SPDX-License-Identifier: MIT
//
// Everything here allocates only in prepare() and is allocation-free afterwards.
// No transcendental function runs per sample: coefficients are computed per block in
// Halo.cpp (updateControls), the LFOs are phase accumulators with a parabolic sine.
//
// Tank data shape (sizes at 44.1 kHz; other rates scale every length by fs / 44100):
//
//   8 delay lines, one power-of-two buffer each (8192 floats), one shared write index.
//   Each line's last kApLen samples (113..331, 2.6..7.5 ms, fixed) are a Schroeder allpass
//   with its own small buffer and a gain set by Diffusion. An allpass's mean delay is its
//   length, so the loop length stays len and the Decay maths is unchanged.
//   Base lengths at Size 100 %, all prime, no pair near a ratio of small integers:
//       2851 3299 3637 4211 4691 5309 6151 6911 samples  (64.6 .. 156.7 ms, sum 37060)
//   Size s (0..1) scales them by 0.2 * 5^s: 13..31 ms at 0 %, 40..97 ms at 70 %.
//   Per line:
//       len       current length in samples; glides per sample toward an integer target, so a
//                 settled line reads at an exact integer delay (no interpolation loss)
//       gain      loop gain, ramped per sample to the per-block value exp(lambda * len / fs) / sqrt 8
//       dampA/Z   one-pole low pass (DC gain 1): high damping
//       hpP/B/X/Y one-pole high pass (Nyquist gain 1): low cut inside the loop
//   Lines 1, 3, 5, 7 are modulated: len + depth * lfo (lfo evaluated every 16 frames and
//   interpolated linearly, so no per-sample sine), read with 4-point Catmull-Rom
//   interpolation. Each has its own LFO phase (offsets 0, .25, .5, .75) and rate multiplier
//   (1.00, 0.83, 1.19, 0.71) so the four never line up.
//   Static lines (0, 2, 4, 6) read with linear interpolation, exact once the length settles.
//
//   Per sample:  y_i = AP_i(line_i(len_i - ap_i))     read, then the line's allpass
//                tapL = sum hL_i y_i, tapR = sum hR_i y_i   (two orthogonal Walsh rows) / sqrt 8
//                v_i = gain_i * HP_i(LP_i(y_i))       damping, low cut, decay
//                v = FWHT(v)                          8-point Walsh-Hadamard, in place, 24 add/sub
//                v_i = guard(v_i) + 0.5 * in(i even ? L : R)
//                line_i.write(v_i)

#ifndef HALO_DSP_H
#define HALO_DSP_H

#include <cmath>
#include <cstring>
#include <vector>

namespace halo {

constexpr int kLines = 8;
constexpr int kBaseLen[kLines] = {2851, 3299, 3637, 4211, 4691, 5309, 6151, 6911};
constexpr float kLfoRateMul[4] = {1.00f, 0.83f, 1.19f, 0.71f};
constexpr float kLfoPhase[4] = {0.00f, 0.25f, 0.50f, 0.75f};
constexpr int kApLen[kLines] = {113, 151, 173, 197, 229, 263, 293, 331};   // in-loop allpasses
constexpr float kInvSqrt8 = 0.35355339059f;
constexpr float kMaxModDepth = 40.0f;   // samples at 44.1 kHz, Mod Depth 100 %
constexpr int kModSegment = 16;         // LFOs are evaluated every 16 frames, linear in between

inline int nextPow2(int n)
{
    int s = 16;
    while (s < n) s <<= 1;
    return s;
}

// Sine-shaped bipolar wave for a phase in [0, 1): parabola, peak +1 at 0.25.
inline float parabolicSine(float phase)
{
    const float x = 1.0f - 2.0f * phase;
    return 4.0f * x * (1.0f - std::fabs(x));
}

// Bounds a line's feedback value (and turns NaN into a number). Never reached in normal
// use: the loop gains are below 1 and the tank input is soft clipped.
inline float guard(float x) { return std::fmin(std::fmax(x, -8.0f), 8.0f); }

// A control value that glides per block: one-pole toward the target at block rate,
// linear per sample in between (one add per sample, no branch).
struct Ramp
{
    float value = 0.0f, step = 0.0f, end = 0.0f;

    void snap(float v) { value = end = v; step = 0.0f; }
    void plan(float target, float coeff, int n)
    {
        end = value + coeff * (target - value);
        if (std::fabs(end - target) < 1.0e-6f) end = target;
        step = (end - value) / (float)n;
    }
    float next() { value += step; return value; }
    void finish() { value = end; step = 0.0f; }
};

// 2-pole Butterworth low pass, topology-preserving SVF (safe to retune while running).
struct Lowpass2
{
    float a1 = 1.0f, a2 = 0.0f, a3 = 0.0f, ic1 = 0.0f, ic2 = 0.0f;

    void set(float hz, float sampleRate)
    {
        const float nyq = 0.49f * sampleRate;
        hz = hz < 10.0f ? 10.0f : (hz > nyq ? nyq : hz);
        const float g = std::tan(3.14159265f * hz / sampleRate);
        const float k = 1.41421356f;
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    void reset() { ic1 = ic2 = 0.0f; }
    float process(float x)
    {
        const float v3 = x - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        return v2;
    }
};

// A third-order Butterworth low pass or high pass for a stereo pair (one set of coefficients),
// for a shimmer voice's input: a 2-pole SVF at Q 1 and a TPT one-pole at the same cutoff, which
// together are exactly the third-order Butterworth (18 dB per octave). It runs a sample at a time
// inside the grain shifter's loop (GrainShifterT::run), so its recursion overlaps the shifter's
// work. A new mode or cutoff is reached over the next run: the output blends (x, band, low; the
// one-pole's low or high) ramp per sample, so a voice that turns from up (low pass) to down (high
// pass) never steps.
struct Butter3
{
    float a1 = 1.0f, a2 = 0.0f, a3 = 0.0f, G = 0.0f, ic1[2] = {}, ic2[2] = {}, z[2] = {};
    float mx = 0.0f, mb = 0.0f, ml = 1.0f, mh = 0.0f;   // svf = mx x + mb band + ml low; out = lp1 + mh (svf - 2 lp1)
    float tx = 0.0f, tb = 0.0f, tl = 1.0f, th = 0.0f;   // the blend begin() ramps to
    float dx = 0.0f, db = 0.0f, dl = 0.0f, dh = 0.0f;

    void setLowpass(float hz, float sampleRate) { tune(hz, sampleRate); tx = 0.0f; tb = 0.0f; tl = 1.0f; th = 0.0f; }
    void setHighpass(float hz, float sampleRate) { tune(hz, sampleRate); tx = 1.0f; tb = -1.0f; tl = -1.0f; th = 1.0f; }
    void snap() { mx = tx; mb = tb; ml = tl; mh = th; dx = db = dl = dh = 0.0f; }
    void reset() { ic1[0] = ic1[1] = ic2[0] = ic2[1] = z[0] = z[1] = 0.0f; }

    // n samples of tick() follow; the blend arrives at its target with the last one.
    void begin(int n)
    {
        const float inv = 1.0f / (float)n;
        dx = (tx - mx) * inv;
        db = (tb - mb) * inv;
        dl = (tl - ml) * inv;
        dh = (th - mh) * inv;
    }
    void tick(float& l, float& r)
    {
        const float u3 = l - ic2[0], w3 = r - ic2[1];
        const float u1 = a1 * ic1[0] + a2 * u3, w1 = a1 * ic1[1] + a2 * w3;
        const float u2 = ic2[0] + a2 * ic1[0] + a3 * u3, w2 = ic2[1] + a2 * ic1[1] + a3 * w3;
        ic1[0] = 2.0f * u1 - ic1[0]; ic1[1] = 2.0f * w1 - ic1[1];
        ic2[0] = 2.0f * u2 - ic2[0]; ic2[1] = 2.0f * w2 - ic2[1];
        mx += dx; mb += db; ml += dl; mh += dh;
        const float sl = mx * l + mb * u1 + ml * u2;
        const float sr = mx * r + mb * w1 + ml * w2;
        const float vl = (sl - z[0]) * G, vr = (sr - z[1]) * G;
        const float pl = vl + z[0], pr = vr + z[1];
        z[0] = pl + vl; z[1] = pr + vr;
        l = pl + mh * (sl - 2.0f * pl);
        r = pr + mh * (sr - 2.0f * pr);
    }
    void end() { snap(); }

private:
    void tune(float hz, float sampleRate)
    {
        const float nyq = 0.49f * sampleRate;
        hz = hz < 10.0f ? 10.0f : (hz > nyq ? nyq : hz);
        const float g = std::tan(3.14159265f * hz / sampleRate);
        a1 = 1.0f / (1.0f + g * (g + 1.0f));    // damping k = 1 (Q 1)
        a2 = g * a1;
        a3 = g * a2;
        G = g / (1.0f + g);
    }
};

// Stereo pre-delay, interleaved (L, R) so one read fetches both sides.
struct PreDelay
{
    std::vector<float> buf;
    int mask = 0, write = 0;

    void prepare(int maxSamples)
    {
        const int size = nextPow2(maxSamples + 4);
        buf.assign((size_t)size * 2, 0.0f);
        mask = size - 1;
        write = 0;
    }
    void clear()
    {
        std::memset(buf.data(), 0, sizeof(float) * buf.size());
        write = 0;
    }
    void push(float inL, float inR)
    {
        buf[(size_t)write * 2] = inL;
        buf[(size_t)write * 2 + 1] = inR;
        write = (write + 1) & mask;
    }
    // Reads `delay` samples behind the newest frame (0 = newest), linear interpolation.
    void read(float delay, float& outL, float& outR) const
    {
        const int d = (int)delay;
        const float f = delay - (float)d;
        const float* a = buf.data() + (size_t)((write - 1 - d) & mask) * 2;
        const float* b = buf.data() + (size_t)((write - 2 - d) & mask) * 2;
        outL = a[0] + f * (b[0] - a[0]);
        outR = a[1] + f * (b[1] - a[1]);
    }
};

// Four series Schroeder allpasses per channel: v = x - g v[n-D], y = g v + v[n-D].
// Lengths are primes, different per channel so the two sides decorrelate.
struct Diffuser
{
    static constexpr int kStages = 4;
    static constexpr int kBase[2][kStages] = {{157, 233, 331, 419}, {167, 241, 347, 401}};

    std::vector<float> storage;
    float* buf[2][kStages] = {};
    int len[2][kStages] = {};
    int mask = 0, pos = 0;

    void prepare(double sampleRate)
    {
        const double scale = sampleRate / 44100.0;
        int maxLen = 0;
        for (int c = 0; c < 2; ++c)
            for (int s = 0; s < kStages; ++s)
            {
                len[c][s] = (int)std::lround(kBase[c][s] * scale);
                if (len[c][s] < 1) len[c][s] = 1;
                if (len[c][s] > maxLen) maxLen = len[c][s];
            }
        const int size = nextPow2(maxLen + 2);
        const int stride = size + 48;
        storage.assign((size_t)stride * 2 * kStages, 0.0f);
        for (int c = 0; c < 2; ++c)
            for (int s = 0; s < kStages; ++s) buf[c][s] = storage.data() + (size_t)(c * kStages + s) * (size_t)stride;
        mask = size - 1;
        pos = 0;
    }
    void clear()
    {
        std::memset(storage.data(), 0, sizeof(float) * storage.size());
        pos = 0;
    }
    void process(float& xL, float& xR, float g)
    {
        float l = xL, r = xR;
        for (int s = 0; s < kStages; ++s)
        {
            float* bl = buf[0][s];
            float* br = buf[1][s];
            const float dl = bl[(pos - len[0][s]) & mask];
            const float dr = br[(pos - len[1][s]) & mask];
            const float vl = l - g * dl;
            const float vr = r - g * dr;
            bl[pos] = vl;
            br[pos] = vr;
            l = g * vl + dl;
            r = g * vr + dr;
        }
        pos = (pos + 1) & mask;
        xL = l;
        xR = r;
    }
};

struct Tank
{
    // One allocation; line i starts at i * stride. stride = size + 80 floats so the 8 write
    // positions (and the 8 reads near them) fall in different cache sets.
    std::vector<float> storage;
    float* line[kLines] = {};
    int mask = 0, pos = 0;

    float len[kLines] = {}, lenStep[kLines] = {};
    float gain[kLines] = {}, gainStep[kLines] = {};
    float dampA[kLines] = {}, dampZ[kLines] = {};
    float hpP[kLines] = {}, hpB[kLines] = {}, hpX1[kLines] = {}, hpY1[kLines] = {};
    float lfoPhase[4] = {}, lfoInc[4] = {};
    float modDepth = 0.0f, modDepthStep = 0.0f;
    float modOffset[4] = {};   // depth * lfo, updated every kModSegment frames, linear in between

    // In-loop allpass per line (the last kApLen samples of the line's delay): every trip round
    // smears each echo into a short train, so the echo density builds in one or two trips.
    std::vector<float> apStorage;
    float* ap[kLines] = {};
    int apMask = 0;
    int apLen[kLines] = {};
    float apG = 0.0f, apGStep = 0.0f;

    float energy = 0.0f;    // sum of squares of all 8 line reads since the last takeEnergy()

    void prepare(double sampleRate)
    {
        const double scale = sampleRate / 44100.0;
        const int maxLen = (int)std::ceil((kBaseLen[kLines - 1] + kMaxModDepth) * scale) + 8;
        const int size = nextPow2(maxLen);
        const int stride = size + 80;
        storage.assign((size_t)stride * kLines, 0.0f);
        for (int i = 0; i < kLines; ++i) line[i] = storage.data() + (size_t)i * (size_t)stride;
        mask = size - 1;
        int apMax = 0;
        for (int i = 0; i < kLines; ++i)
        {
            apLen[i] = (int)std::lround(kApLen[i] * scale);
            if (apLen[i] > apMax) apMax = apLen[i];
        }
        const int apSize = nextPow2(apMax + 1);
        const int apStride = apSize + 16;
        apStorage.assign((size_t)apStride * kLines, 0.0f);
        for (int i = 0; i < kLines; ++i) ap[i] = apStorage.data() + (size_t)i * (size_t)apStride;
        apMask = apSize - 1;
        clear();
    }

    void clear()
    {
        std::memset(storage.data(), 0, sizeof(float) * storage.size());
        std::memset(apStorage.data(), 0, sizeof(float) * apStorage.size());
        for (int i = 0; i < kLines; ++i) dampZ[i] = hpX1[i] = hpY1[i] = 0.0f;
        for (int k = 0; k < 4; ++k) { lfoPhase[k] = kLfoPhase[k]; modOffset[k] = 0.0f; }
        pos = 0;
        energy = 0.0f;
    }

    // Runs n frames: inL/inR are the tank inputs (already soft clipped), tapL/tapR receive the
    // wet taps. The state lives in locals for the loop so nothing aliases the line buffers.
    void run(const float* inL, const float* inR, float* tapL, float* tapR, int n)
    {
        float* ln[kLines];
        float l[kLines], ls[kLines], g[kLines], gs[kLines], da[kLines], dz[kLines];
        float hb[kLines], hpp[kLines], hx[kLines], hy[kLines];
        for (int i = 0; i < kLines; ++i)
        {
            ln[i] = line[i];
            l[i] = len[i]; ls[i] = lenStep[i]; g[i] = gain[i]; gs[i] = gainStep[i];
            da[i] = dampA[i]; dz[i] = dampZ[i];
            hb[i] = hpB[i]; hpp[i] = hpP[i]; hx[i] = hpX1[i]; hy[i] = hpY1[i];
        }
        float ph[4], off[4], offStep[4] = {};
        for (int k = 0; k < 4; ++k) { ph[k] = lfoPhase[k]; off[k] = modOffset[k]; }
        float md = modDepth;
        float ag = apG;
        const float ags = apGStep;
        const int am = apMask;
        float* apb[kLines];
        float apd[kLines];
        int apl[kLines];
        for (int i = 0; i < kLines; ++i) { apb[i] = ap[i]; apl[i] = apLen[i]; apd[i] = (float)apLen[i]; }
        const float mds = modDepthStep;
        const int msk = mask;
        int p = pos;
        float e = energy;
        int segLeft = 0;

        for (int s = 0; s < n; ++s)
        {
            if (segLeft == 0)                                     // LFOs at control rate
            {
                segLeft = n - s < kModSegment ? n - s : kModSegment;
                md += mds * (float)segLeft;
                for (int k = 0; k < 4; ++k)
                {
                    float q = ph[k] + lfoInc[k] * (float)segLeft;
                    if (q >= 1.0f) q -= 1.0f;
                    ph[k] = q;
                    offStep[k] = (md * parabolicSine(q) - off[k]) / (float)segLeft;
                }
            }
            --segLeft;

            float y[kLines];
            for (int i = 0; i < kLines; i += 2)                   // static lines: linear read
            {
                l[i] += ls[i];
                const float* b = ln[i];
                const float d = l[i] - apd[i];
                const int di = (int)d;
                const float f = d - (float)di;
                const int i1 = (p - di) & msk;
                const float x1 = b[i1];
                y[i] = x1 + f * (b[(i1 - 1) & msk] - x1);
            }
            for (int k = 0; k < 4; ++k)                           // modulated lines: Catmull-Rom
            {
                const int i = 2 * k + 1;
                l[i] += ls[i];
                off[k] += offStep[k];
                const float* b = ln[i];
                const float d = l[i] - apd[i] + off[k];
                const int di = (int)d;
                const float f = d - (float)di;
                const int i1 = (p - di) & msk;
                const float x0 = b[(i1 + 1) & msk];
                const float x1 = b[i1];
                const float x2 = b[(i1 - 1) & msk];
                const float x3 = b[(i1 - 2) & msk];
                const float c1 = 0.5f * (x2 - x0);
                const float c2 = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3;
                const float c3 = 0.5f * (x3 - x0) + 1.5f * (x1 - x2);
                y[i] = x1 + f * (c1 + f * (c2 + f * c3));
            }
            ag += ags;
            const int pa = p & am;
            for (int i = 0; i < kLines; ++i)                      // in-loop allpass
            {
                const float z = apb[i][(p - apl[i]) & am];
                const float w = y[i] - ag * z;
                apb[i][pa] = w;
                y[i] = ag * w + z;
            }
            // Taps: Walsh rows + - + - + - + - (L) and + + - - + + - - (R). They are orthogonal,
            // so the two sides of the wet are decorrelated.
            const float tl = (y[0] - y[1] + y[2] - y[3] + y[4] - y[5] + y[6] - y[7]) * kInvSqrt8;
            const float tr = (y[0] + y[1] - y[2] - y[3] + y[4] + y[5] - y[6] - y[7]) * kInvSqrt8;
            tapL[s] = tl;
            tapR[s] = tr;
            // Energy leaving the lines. Over one round trip this sums every stored sample once,
            // so it tracks the tank's stored energy without the beating the two taps show.
            e += y[0] * y[0] + y[1] * y[1] + y[2] * y[2] + y[3] * y[3]
               + y[4] * y[4] + y[5] * y[5] + y[6] * y[6] + y[7] * y[7];

            float v[kLines];
            for (int i = 0; i < kLines; ++i)
            {
                const float z = y[i] + da[i] * (dz[i] - y[i]);     // damping: z = (1 - a) y + a z
                dz[i] = z;
                const float h = hb[i] * (z - hx[i]) + hpp[i] * hy[i];   // low cut
                hx[i] = z;
                hy[i] = h;
                g[i] += gs[i];
                v[i] = h * g[i];
            }
            // Fast Walsh-Hadamard transform: 3 stages of in-place butterflies (distance 1, 2, 4).
            butterfly(v[0], v[1]); butterfly(v[2], v[3]); butterfly(v[4], v[5]); butterfly(v[6], v[7]);
            butterfly(v[0], v[2]); butterfly(v[1], v[3]); butterfly(v[4], v[6]); butterfly(v[5], v[7]);
            butterfly(v[0], v[4]); butterfly(v[1], v[5]); butterfly(v[2], v[6]); butterfly(v[3], v[7]);
            const float hl = 0.5f * inL[s], hr = 0.5f * inR[s];
            for (int i = 0; i < kLines; i += 2)
            {
                ln[i][p] = guard(v[i]) + hl;
                ln[i + 1][p] = guard(v[i + 1]) + hr;
            }
            p = (p + 1) & msk;
        }

        for (int i = 0; i < kLines; ++i)
        {
            len[i] = l[i]; gain[i] = g[i]; dampZ[i] = dz[i]; hpX1[i] = hx[i]; hpY1[i] = hy[i];
        }
        for (int k = 0; k < 4; ++k) { lfoPhase[k] = ph[k]; modOffset[k] = off[k]; }
        modDepth = md;
        apG = ag;
        pos = p;
        energy = e;
    }

    float takeEnergy()
    {
        const float e = energy;
        energy = 0.0f;
        return e;
    }

private:
    static void butterfly(float& a, float& b)
    {
        const float s = a + b;
        b = a - b;
        a = s;
    }
};

} // namespace halo

#endif // HALO_DSP_H
