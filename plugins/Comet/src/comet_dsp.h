// comet_dsp.h - the building blocks of Comet: a head, a path, a room.
//
// SPDX-License-Identifier: MIT
//
// Everything here allocates only in prepare() and is safe on the audio thread otherwise.
//
//   V3, toCartesian, toPolar   positions round the listener: x right, y front, z up, metres;
//                              azimuth clockwise from the front (positive right), elevation up
//   noise                      smooth (C1) value noise, so Wander and Drift can be evaluated at
//                              any time, past times included (Doppler needs the emission time)
//   HeadModel                  the spherical head, computed (no measured HRTF): per-ear delay and
//                              head-shadow shelf from the angle to the ear's axis, plus the power
//                              tables that keep a circling source's loudness even
//   Sinc, Ring                 one source's delay memory, read through an 8-tap windowed sinc
//   Bell                       a TPT state-variable band used as a cut (the pinna notch)
//   Room                       early reflections on a fixed pattern and a four-line diffuse tail
//   kneeClip                   the soft clipper on the tail's loop and on the wet output

#ifndef COMET_DSP_H
#define COMET_DSP_H

#include "dsp/math.h"

#include <cmath>
#include <algorithm>
#include <cstdint>
#include <vector>

namespace comet {

constexpr float kPi = 3.14159265358979f;
constexpr float kTwoPi = 6.28318530717959f;
constexpr float kSoundSpeed = 343.0f;     // m/s, air at 20 C
constexpr float kHeadRadius = 0.0875f;    // m, the spherical head's radius (Brown and Duda)
constexpr float kNearest = 0.3f;          // m: no source comes closer to the head's centre than this
constexpr float kFarthest = 80.0f;        // m: nor farther

inline float smooth(float t) { return t <= 0.0f ? 0.0f : (t >= 1.0f ? 1.0f : t * t * (3.0f - 2.0f * t)); }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// ---------------------------------------------------------------------------------------------
// Positions
// ---------------------------------------------------------------------------------------------
struct V3
{
    float x = 0.0f, y = 0.0f, z = 0.0f;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float length(V3 a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }

inline V3 toCartesian(float az, float el, float d)
{
    const float ce = std::cos(el);
    return {d * ce * std::sin(az), d * ce * std::cos(az), d * std::sin(el)};
}

struct Polar
{
    float az = 0.0f, el = 0.0f, d = 0.0f;
};
inline Polar toPolar(V3 p)
{
    const float rxy = std::sqrt(p.x * p.x + p.y * p.y);
    Polar o;
    o.az = rxy > 1.0e-6f ? std::atan2(p.x, p.y) : 0.0f;
    o.el = std::atan2(p.z, rxy);
    o.d = std::sqrt(rxy * rxy + p.z * p.z);
    return o;
}

// ---------------------------------------------------------------------------------------------
// Smooth value noise: Catmull-Rom through hashed knots one unit apart. C1, so a path built from
// it has a continuous velocity and the Doppler it causes never steps. About -1..1 (the spline
// can overshoot a knot by a few percent). A pure function of t, so a past position is as easy to
// compute as the present one.
// ---------------------------------------------------------------------------------------------
inline float knot(int64_t i, uint32_t seed)
{
    uint32_t h = (uint32_t)i * 0x9E3779B1u ^ (seed * 0x85EBCA77u + 0x165667B1u);
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return (float)(h >> 8) * (2.0f / 16777216.0f) - 1.0f;
}

inline float noise(double t, uint32_t seed)
{
    const double fl = std::floor(t);
    const int64_t i = (int64_t)fl;
    const float f = (float)(t - fl);
    const float p0 = knot(i - 1, seed), p1 = knot(i, seed), p2 = knot(i + 1, seed), p3 = knot(i + 2, seed);
    return p1 + 0.5f * f * (p2 - p0 + f * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3 + f * (3.0f * (p1 - p2) + p3 - p0)));
}

// ---------------------------------------------------------------------------------------------
// HeadModel: a rigid sphere of radius a, computed, not measured (Brown and Duda's structural
// model, 1998). Everything is a function of one number per ear: c = cos(angle between the ear's
// axis and the source), +1 with the source on the ear's axis, -1 with it on the far side.
//
//   delay   the extra path to the ear, (a / speed)(1 - c) on the lit side and
//           (a / speed)(1 + theta - pi / 2) round the shadowed side. The difference between the
//           ears is Woodworth's ITD, (a / speed)(theta + sin theta): 0.656 ms at 90 degrees.
//   alpha   the head-shadow shelf H(s) = (alpha s + beta) / (s + beta), beta = 2 speed / a, a
//           corner of 1.25 kHz: low frequencies pass every ear alike, highs are lifted on the lit
//           side (alpha 2, +6 dB) and cut in the shadow (alpha 0.1, -20 dB at 150 degrees).
//           alpha(theta) = 1.05 + 0.95 cos(1.2 theta). It is divided by its value at 90 degrees
//           (0.756), so a source straight ahead comes through flat and only the difference
//           between the ears is coloured.
//   power   the shelf's power over a loudness-weighted pink band, for the gain that keeps a
//           circling source at one loudness.
//
// As H = 1 + (alpha - 1) HP(s) with HP a fixed one-pole high pass at beta, the plugin runs one
// high pass per ear and ramps alpha: the pole never moves, so a moving source cannot zipper it.
// ---------------------------------------------------------------------------------------------
class HeadModel
{
public:
    static constexpr int kN = 129;

    void prepare(double sampleRate)
    {
        const double a = kHeadRadius, c = kSoundSpeed;
        const double front = 1.05 + 0.95 * std::cos(1.2 * 0.5 * 3.14159265358979);
        for (int k = 0; k < kN; ++k)
        {
            const double cs = -1.0 + 2.0 * k / (kN - 1);
            const double th = std::acos(cs < -1.0 ? -1.0 : (cs > 1.0 ? 1.0 : cs));
            const double alpha = (1.05 + 0.95 * std::cos(1.2 * th)) / front;
            const double t = th < 0.5 * 3.14159265358979 ? (a / c) * (1.0 - std::cos(th))
                                                        : (a / c) * (1.0 + th - 0.5 * 3.14159265358979);
            alpha_[k] = (float)alpha;
            delay_[k] = (float)(t * sampleRate);
            power_[k] = (float)shelfPower(alpha, shadowCornerHz(), sampleRate);
        }
        // Speakers: an equal-power pan law on the lateral component, normalised so a centred
        // source gets 1 in each channel (the binaural path's low-frequency level).
        for (int k = 0; k < kN; ++k)
        {
            const double s = -1.0 + 2.0 * k / (kN - 1);
            panL_[k] = (float)(1.41421356 * std::cos((s + 1.0) * 0.25 * 3.14159265358979));
            panR_[k] = (float)(1.41421356 * std::sin((s + 1.0) * 0.25 * 3.14159265358979));
        }
        hpA_ = (float)(1.0 - std::exp(-2.0 * 3.14159265358979 * shadowCornerHz() / sampleRate));
    }

    // c in -1..1 (cosine of the angle from the ear's axis).
    float alpha(float c) const { return lookup(alpha_, c); }
    float delaySamples(float c) const { return lookup(delay_, c); }
    float power(float c) const { return lookup(power_, c); }
    // s in -1..1: the source's lateral component (x / d), -1 hard left.
    float panLeft(float s) const { return lookup(panL_, s); }
    float panRight(float s) const { return lookup(panR_, s); }
    float shadowHpCoeff() const { return hpA_; }

    static double shadowCornerHz() { return kSoundSpeed / (3.14159265358979 * kHeadRadius); }   // beta / 2 pi

    // Power of 1 + (g - 1) HP(f), HP the plugin's digital one-pole high pass at fc (x minus the
    // one-pole low pass y += a (x - y)), averaged over 40 Hz..20 kHz on a log grid (pink) with
    // the weighting below: what the loudness check hears.
    static double shelfPower(double g, double fc, double sampleRate)
    {
        const double a = 1.0 - std::exp(-2.0 * 3.14159265358979 * fc / sampleRate);
        double num = 0.0, den = 0.0;
        for (int i = 0; i < kGrid; ++i)
        {
            const double f = gridHz(i);
            const double w = loudnessWeight(f);
            const double om = 2.0 * 3.14159265358979 * f / sampleRate;
            // LP = a / (1 - (1 - a) e^-jw); H = 1 + (g - 1)(1 - LP).
            const double dre = 1.0 - (1.0 - a) * std::cos(om), dim = (1.0 - a) * std::sin(om);
            const double d2 = dre * dre + dim * dim;
            const double lre = a * dre / d2, lim = -a * dim / d2;
            const double hre = 1.0 + (g - 1.0) * (1.0 - lre), him = -(g - 1.0) * lim;
            num += w * (hre * hre + him * him);
            den += w;
        }
        return num / den;
    }
    static constexpr int kGrid = 108;
    static double gridHz(int i) { return 40.0 * std::pow(500.0, (i + 0.5) / kGrid); }
    // BS.1770's +4 dB pre-filter shelf, times what the rest of the chain leaves of the top: the
    // air at the reference distance (a one-pole at 21.6 kHz) and the sinc reader (-1 dB at
    // 15 kHz, as (f / 15 k)^8). Without the chain the near ear's boosted top was counted at full
    // strength, and a source at the side measured 0.5 dB quiet.
    static double loudnessWeight(double f)
    {
        const double lift = 1.585;
        const double air = 1.0 / (1.0 + (f / 21600.0) * (f / 21600.0));
        const double sinc = std::pow(10.0, -0.106 * std::pow(f / 15000.0, 8.0));
        return (1.0 + (lift * lift - 1.0) * f * f / (f * f + 1700.0 * 1700.0)) * air * sinc;
    }

private:
    static float lookup(const float* t, float c)
    {
        float u = (c + 1.0f) * 0.5f * (float)(kN - 1);
        u = u < 0.0f ? 0.0f : (u > (float)(kN - 1) ? (float)(kN - 1) : u);
        int i = (int)u;
        if (i > kN - 2) i = kN - 2;
        const float f = u - (float)i;
        return t[i] + (t[i + 1] - t[i]) * f;
    }

    float alpha_[kN] = {}, delay_[kN] = {}, power_[kN] = {}, panL_[kN] = {}, panR_[kN] = {};
    float hpA_ = 0.1f;
};

// ---------------------------------------------------------------------------------------------
// Sinc: the fractional-delay reader's taps. Eight taps of a Kaiser-windowed sinc (beta 5, cut at
// 0.9 of Nyquist) for 256 fractional positions plus the next whole sample, each normalised to
// unity at DC. Its response hardly depends on the fraction: -1.04..-1.09 dB at 15 kHz whatever
// the fraction, where a 4-point Hermite loses 0 dB at a whole sample and 3.5 dB half way. That
// matters here because the fraction of every ear's delay changes with the source's direction:
// with the Hermite a circling source's top end, and so its loudness, rippled by about 1 dB in
// 15 degree steps (measured), and a moving source's highs were amplitude-modulated.
// ---------------------------------------------------------------------------------------------
struct Sinc
{
    static constexpr int kTaps = 8, kPhases = 256;
    float h[kPhases + 1][kTaps] = {};

    void build()
    {
        const double beta = 5.0, cut = 0.90, half = 0.5 * kTaps;
        auto i0 = [](double x) {
            double sum = 1.0, term = 1.0;
            for (int k = 1; k < 30; ++k)
            {
                term *= (x / (2.0 * k)) * (x / (2.0 * k));
                sum += term;
            }
            return sum;
        };
        for (int p = 0; p <= kPhases; ++p)
        {
            const double f = (double)p / kPhases;
            double sum = 0.0, v[kTaps];
            for (int k = 0; k < kTaps; ++k)
            {
                const double t = (double)(k - 3) - f;           // taps at -3..4 round the read point
                const double u = t / half;
                // The Kaiser window less its pedestal, so it reaches 0 at the edge: a tap at the
                // edge then fades in and out smoothly as the read point crosses a whole sample,
                // where with the plain window (0.037 at the edge) it stepped (a tick 75 dB down).
                const double win = u * u < 1.0 ? (i0(beta * std::sqrt(1.0 - u * u)) - 1.0) / (i0(beta) - 1.0) : 0.0;
                const double x = 3.14159265358979 * cut * t;
                v[k] = (std::fabs(x) < 1.0e-9 ? cut : cut * std::sin(x) / x) * win;
                sum += v[k];
            }
            for (int k = 0; k < kTaps; ++k) h[p][k] = (float)(v[k] / sum);
        }
    }
};

// ---------------------------------------------------------------------------------------------
// Ring: one source's delay memory. `write` counts samples ever written; the sample just written
// sits at delay 0. read() wants delay >= 4 (the sinc reaches four samples ahead of the point).
// ---------------------------------------------------------------------------------------------
struct Ring
{
    std::vector<float> buf;
    int64_t mask = 0, write = 0;

    void prepare(int capacityPow2)
    {
        buf.assign((size_t)capacityPow2, 0.0f);
        mask = capacityPow2 - 1;
        write = 0;
    }
    void clear() { std::fill(buf.begin(), buf.end(), 0.0f); }
    inline void push(float v)
    {
        ++write;
        buf[(size_t)(write & mask)] = v;
    }
    inline float read(float delay, const Sinc& s) const
    {
        const float fl = std::floor(delay);
        const float frac = delay - fl;                  // the read point sits frac before write - fl
        // Position write - delay = (write - fl - 1) + (1 - frac): taps from there, their phase
        // between two of the table's 256, linearly. Taking the nearest phase instead jitters
        // the read point by up to 1/512 sample, which a moving delay turns into a spray of
        // ticks 55 dB down (measured, tests/check.py clicks).
        const int64_t i = write - (int64_t)fl - 1;
        float pf = (1.0f - frac) * (float)Sinc::kPhases;
        int p = (int)pf;
        if (p > Sinc::kPhases - 1) p = Sinc::kPhases - 1;
        const float w = pf - (float)p;
        const float* h0 = s.h[p];
        const float* h1 = s.h[p + 1];
        float a0 = 0.0f, a1 = 0.0f;
        for (int k = 0; k < Sinc::kTaps; ++k)
        {
            const float x = buf[(size_t)((i - 3 + k) & mask)];
            a0 += h0[k] * x;
            a1 += h1[k] * x;
        }
        return a0 + w * (a1 - a0);
    }
    // Linear read, for the early reflections.
    inline float readLinear(float delay) const
    {
        const float fl = std::floor(delay);
        const int64_t i = write - (int64_t)fl;
        const float f = delay - fl;
        const float a = buf[(size_t)(i & mask)], b = buf[(size_t)((i - 1) & mask)];
        return a + (b - a) * f;
    }
};

// ---------------------------------------------------------------------------------------------
// Bell: a TPT state-variable band (Zavalishin), used as y = x + (gain - 1) k bp. At the centre
// that is gain x, far from it x. Coefficients per control tick.
// ---------------------------------------------------------------------------------------------
struct Bell
{
    float g = 0.1f, k = 1.0f, a1 = 0.9f, ic1 = 0.0f, ic2 = 0.0f;

    void set(float hz, float q, double sampleRate)
    {
        g = std::tan(kPi * clampf(hz, 20.0f, 0.45f * (float)sampleRate) / (float)sampleRate);
        k = 1.0f / q;
        a1 = 1.0f / (1.0f + g * (g + k));
    }
    void reset() { ic1 = ic2 = 0.0f; }
    // The band output, normalised to 1 at the centre.
    inline float band(float x)
    {
        const float v1 = a1 * (ic1 + g * (x - ic2));
        const float v2 = ic2 + g * v1;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        return k * v1;
    }
    // Power of the cut over the same loudness-weighted band as HeadModel::shelfPower.
    static double cutPower(double gain, double f0, double q)
    {
        double num = 0.0, den = 0.0;
        for (int i = 0; i < HeadModel::kGrid; ++i)
        {
            const double f = HeadModel::gridHz(i);
            const double w = HeadModel::loudnessWeight(f);
            // Band-pass normalised to 1 at f0: B = j f / (Q f0) / (1 - (f/f0)^2 + j f / (Q f0)).
            const double re = 1.0 - (f / f0) * (f / f0), im = f / (q * f0);
            const double den2 = re * re + im * im;
            const double bre = im * im / den2, bim = im * re / den2;    // B = (j im)(re - j im) / den2
            const double hre = 1.0 + (gain - 1.0) * bre, him = (gain - 1.0) * bim;
            num += w * (hre * hre + him * him);
            den += w;
        }
        return num / den;
    }
};

// Transparent below 0.8, then bends smoothly towards +-0.891, which is -1.0 dBFS: the wet alone
// can never pass the set's peak rule, whatever the input, Dice roll or pair of sources (the dry
// never goes through it). fastTanh is bounded by 1, so neither can this, and a loop through it
// can never grow.
inline float kneeClip(float x)
{
    const float kKnee = 0.8f, kCeil = 0.891f;
    const float a = std::fabs(x);
    if (a <= kKnee) return x;
    const float y = kKnee + (kCeil - kKnee) * mpc::dsp::fastTanh((a - kKnee) * (1.0f / (kCeil - kKnee)));
    return x < 0.0f ? -y : y;
}

// ---------------------------------------------------------------------------------------------
// Room: the space the source sits in. A mono send (the sources' direct sound, before the head)
// goes through
//
//   a high pass        at 60 Hz on the way in: no mud, no DC in the tail
//   early reflections  eight taps on a fixed pattern, 1.5 to 54 ms after the direct sound
//                      depending on Size, each sent to one ear more than the other, with signs
//                      that keep the two ears uncorrelated
//   a diffuse tail     four delay lines (23 to 42 ms) through a Hadamard matrix, damped above
//                      5 kHz, decay 0.25 s at Size 0 to 2 s at Size 100, a knee clipper in
//                      every line
//
// The direct sound falls with distance and the send does not (much), so far sources sit in the
// room and near ones in front of it.
// ---------------------------------------------------------------------------------------------
class Room
{
public:
    static constexpr int kTaps = 8;
    static constexpr int kLines = 4;

    void prepare(double sampleRate)
    {
        sr_ = sampleRate;
        int cap = 1024;
        while ((double)cap < 0.070 * sampleRate) cap <<= 1;
        er_.prepare(cap);
        for (int l = 0; l < kLines; ++l)
        {
            len_[l] = (int)std::lround(kLineMs[l] * 0.001 * sampleRate);
            int c = 256;
            while (c < len_[l] + 4) c <<= 1;
            line_[l].assign((size_t)c, 0.0f);
            lmask_[l] = c - 1;
            damp_[l] = 0.0f;
        }
        pos_ = 0;
        dampA_ = (float)(1.0 - std::exp(-2.0 * 3.14159265358979 * 5000.0 / sampleRate));
        lowA_ = (float)(1.0 - std::exp(-2.0 * 3.14159265358979 * 60.0 / sampleRate));
        low_ = 0.0f;
        for (int t = 0; t < kTaps; ++t) tap_[t] = tapTarget(t, 0.4f);
        setSize(0.4f, 1);
    }
    void clear()
    {
        er_.clear();
        low_ = 0.0f;
        for (int l = 0; l < kLines; ++l)
        {
            std::fill(line_[l].begin(), line_[l].end(), 0.0f);
            damp_[l] = 0.0f;
        }
    }

    // Per control tick: Size 0..1, the tap delays to reach over the next `n` samples.
    void setSize(float size, int n)
    {
        for (int t = 0; t < kTaps; ++t) tapInc_[t] = (tapTarget(t, size) - tap_[t]) / (float)n;
        const float t60 = 0.25f + 1.75f * size * size;
        for (int l = 0; l < kLines; ++l)
            fb_[l] = std::pow(10.0f, -3.0f * (float)len_[l] / (t60 * (float)sr_));
    }

    // One sample: the mono send in, the room's left and right out.
    inline void process(float in, float& outL, float& outR)
    {
        // The room hears nothing under 60 Hz: a kick's lows (and an asymmetric kick's DC) would
        // otherwise pile up in a two-second tail as mud.
        low_ += lowA_ * (in - low_);
        er_.push(in - low_);
        float l = 0.0f, r = 0.0f;
        for (int t = 0; t < kTaps; ++t)
        {
            const float v = er_.readLinear(tap_[t]);
            tap_[t] += tapInc_[t];
            l += kTapL[t] * v;
            r += kTapR[t] * v;
        }
        // The tail, fed by the reflections so it builds after them.
        const float feed = 0.30f * (l + r);
        float o[kLines];
        for (int k = 0; k < kLines; ++k)
        {
            const int64_t rp = pos_ - len_[k];
            o[k] = line_[k][(size_t)(rp & lmask_[k])];
        }
        // Hadamard 4x4, scaled to stay orthogonal.
        const float h0 = 0.5f * (o[0] + o[1] + o[2] + o[3]);
        const float h1 = 0.5f * (o[0] - o[1] + o[2] - o[3]);
        const float h2 = 0.5f * (o[0] + o[1] - o[2] - o[3]);
        const float h3 = 0.5f * (o[0] - o[1] - o[2] + o[3]);
        const float h[kLines] = {h0, h1, h2, h3};
        const float sign[kLines] = {1.0f, -1.0f, 1.0f, -1.0f};
        ++pos_;
        for (int k = 0; k < kLines; ++k)
        {
            damp_[k] += dampA_ * (h[k] * fb_[k] - damp_[k]);
            line_[k][(size_t)(pos_ & lmask_[k])] = kneeClip(damp_[k] + sign[k] * feed);
        }
        outL = l + 0.55f * (o[0] + o[2]);
        outR = r + 0.55f * (o[1] - o[3]);
    }

private:
    float tapTarget(int t, float size) const
    {
        return (float)(kTapMs[t] * (0.5 + 1.5 * size) * 0.001 * sr_);
    }

    float lowA_ = 0.01f, low_ = 0.0f;
    static constexpr float kTapMs[kTaps] = {3.1f, 5.3f, 7.7f, 10.2f, 13.1f, 16.9f, 21.4f, 27.0f};
    static constexpr float kTapL[kTaps] = {0.62f, -0.18f, 0.44f, 0.30f, -0.16f, 0.30f, 0.21f, -0.12f};
    static constexpr float kTapR[kTaps] = {0.20f, 0.58f, -0.14f, 0.40f, 0.34f, -0.12f, 0.17f, 0.22f};
    static constexpr float kLineMs[kLines] = {23.3f, 29.1f, 34.7f, 41.9f};

    double sr_ = 44100.0;
    Ring er_;
    float tap_[kTaps] = {}, tapInc_[kTaps] = {};
    std::vector<float> line_[kLines];
    int64_t lmask_[kLines] = {};
    int len_[kLines] = {};
    float fb_[kLines] = {}, damp_[kLines] = {};
    float dampA_ = 0.5f;
    int64_t pos_ = 0;
};

} // namespace comet

#endif // COMET_DSP_H
