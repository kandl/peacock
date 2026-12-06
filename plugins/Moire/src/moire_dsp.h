// moire_dsp.h - the building blocks of Moire's phaser, flanger and tape flange.
//
// SPDX-License-Identifier: MIT
//
// Everything here allocates only in prepare() and is safe on the audio thread otherwise.
//
//   kneeClip    the soft clipper that bounds the feedback node
//   Ring        the delay memory with a Hermite fractional read (one channel)
//   Chain       one phaser voice: 16 first-order allpasses with a tap after every pair, so the
//               notch count can glide instead of stepping
//   Ramp        a value that walks to its target across a control tick
//   lfoShape    the set's seven LFO shapes on a phase in cycles (Tide's shapes, same hash, so a
//               synced S&H plays the same line here as there)
//   Tilt        the wet's tone: one tilt filter, darker one way and thinner the other
//   OnePoleHp   the high pass in the feedback path
//
// Why first-order allpasses and not a biquad notch bank. A phaser is not a notch filter: the
// notches are interference between the dry signal and a phase-shifted copy, so what the stages
// have to be is exactly flat in magnitude and wrong in phase. A cascade of N first-order
// allpasses has magnitude 1 everywhere by construction and phase -2N atan(w/wc), so summed with
// the dry it nulls wherever that phase passes an odd multiple of pi: w = wc tan((2k+1)pi/2N),
// k = 0 .. N/2 - 1. Moving wc moves every notch at once, keeping their ratios: the sound a
// phaser makes. tests/check.py measures those frequencies against that formula.
//
// Why one tap per pair. Two stages make one notch, so the useful outputs of a 16-stage cascade
// are the taps after 2, 4, ... 16 stages. Reading two neighbouring taps and crossfading between
// them turns Notches into a continuous control inside the engine, so a change of notch count
// glides over 30 ms instead of switching a filter in and out under the signal.

#ifndef MOIRE_DSP_H
#define MOIRE_DSP_H

#include "dsp/math.h"

#include "../../../shared/peacock/analog.h"

#include <cmath>
#include <cstdint>
#include <vector>

namespace moire {

constexpr int kMaxNotches = 8;
constexpr int kMaxStages = 2 * kMaxNotches;   // 16 allpasses: 8 notches at most

// Smoothstep: a fade position with zero slope at both ends, so a fade never ends in a kink.
inline float smooth(float t) { return t * t * (3.0f - 2.0f * t); }

// Transparent below 0.7, then bends smoothly towards +-0.97. This is what bounds the feedback
// node: at Feedback +-100 % the loop gain is 0.85 and a comb peak or a resonant notch settles
// against this knee instead of growing. The ceiling sits below 1 so a saturated loop read
// through the fractional-delay interpolator cannot overshoot full scale.
inline float kneeClip(float x)
{
    const float kKnee = 0.7f, kCeil = 0.97f;
    const float a = std::fabs(x);
    if (a <= kKnee) return x;
    const float y = kKnee + (kCeil - kKnee) * peacock::analog::fastTanh((a - kKnee) * (1.0f / (kCeil - kKnee)));
    return x < 0.0f ? -y : y;
}

// ---------------------------------------------------------------------------------------------
// Ring: one channel of delay memory.
//
// `write` counts samples ever written; a buffer index is `pos & mask`. `validFrom` makes a clear
// free: positions before it read as silence, so a program change empties the delay without
// touching the buffer on the audio thread.
// ---------------------------------------------------------------------------------------------
struct Ring
{
    std::vector<float> buf;
    int64_t mask = 0, write = 0, validFrom = 0;

    void prepare(int capacityPow2)
    {
        buf.assign((size_t)capacityPow2, 0.0f);
        mask = capacityPow2 - 1;
        write = 0;
        validFrom = 0;
    }
    void clear() { validFrom = write; }
    void put(float v) { buf[(size_t)(write & mask)] = v; }
    float at(int64_t p) const { return p >= validFrom ? buf[(size_t)(p & mask)] : 0.0f; }

    // 4-point, 3rd-order Hermite. Exact at a whole number of samples, which is what Tape's
    // fixed head reads at, so the two heads cancel exactly where the moving one passes it.
    float read(double delay) const
    {
        const int di = (int)delay;
        const float f = 1.0f - (float)(delay - (double)di);
        const int64_t base = write - di - 1;
        float x[4];
        for (int k = 0; k < 4; ++k) x[k] = at(base - 1 + k);
        const float c1 = 0.5f * (x[2] - x[0]);
        const float c2 = x[0] - 2.5f * x[1] + 2.0f * x[2] - 0.5f * x[3];
        const float c3 = 0.5f * (x[3] - x[0]) + 1.5f * (x[1] - x[2]);
        return ((c3 * f + c2) * f + c1) * f + x[1];
    }
};

// ---------------------------------------------------------------------------------------------
// Chain: every phaser voice of one channel, one lane each.
//
// Each section is y[n] = a (x[n] + y[n-1]) - x[n-1], the first-order allpass with corner fc,
// where a = (1 - tan(pi fc / sr)) / (1 + tan(pi fc / sr)) = 1 - 2 G(fc / sr) and G is the shared
// TPT one-pole gain polynomial (peacock/analog.h): no tan and no divide, 0.74 cent at worst,
// computed once per control tick and ramped per sample.
//
// The cascade is sequential in the stages and independent in the voices, so the voices are the
// lanes: lane 0 is the Phaser's chain and lanes 1..3 the Barber's three, one f4 per stage per
// channel. Every mode then costs the same 16 vector sections per channel instead of up to 96
// scalar ones (Barber at 8 notches measured 0.60 % of a core scalar, 0.24 % as lanes), and the
// 30 ms crossfade between modes needs no voice to be switched on or off.
// ---------------------------------------------------------------------------------------------
struct Chain
{
    peacock::analog::f4 x1[kMaxStages] = {}, y1[kMaxStages] = {}, a[kMaxStages] = {}, d[kMaxStages] = {};

    void reset()
    {
        for (int k = 0; k < kMaxStages; ++k) x1[k] = y1[k] = peacock::analog::f4{};
    }
    void snap(const peacock::analog::f4* target, int needed)
    {
        for (int k = 0; k < needed; ++k) { a[k] = target[k]; d[k] = peacock::analog::f4{}; }
    }
    // Per control tick: every running stage takes a new target to glide to across the tick.
    void to(const peacock::analog::f4* target, int needed)
    {
        for (int k = 0; k < needed; ++k) { a[k] += d[k]; d[k] = target[k] - a[k]; }
    }

    // Per sample. `loStage` is the last stage of the lower tap's pair (1 is the tap after two
    // stages), `frac` the crossfade to the tap two stages later, which is the stage `used` - 1.
    //
    // `needed` is two stages past `used`, and those two run as well. Their output goes nowhere
    // until the notch count rises, and that is the point: an allpass fed a signal it has not
    // been following answers with a transient, so a pair switched on under a sweep steps the
    // output. Running them keeps their state true, and the crossfade then has something
    // continuous to fade towards -- it costs two sections of the sixteen and takes the only
    // click the notch count could make out of the engine.
    inline peacock::analog::f4 process(peacock::analog::f4 x, int used, int needed, int loStage, float frac,
                                       float s)
    {
        peacock::analog::f4 v = x, tap = peacock::analog::f4{}, out = peacock::analog::f4{};
        for (int k = 0; k < needed; ++k)
        {
            const peacock::analog::f4 y = (a[k] + d[k] * s) * (v + y1[k]) - x1[k];
            x1[k] = v;
            y1[k] = y;
            v = y;
            if (k == loStage) tap = y;
            if (k == used - 1) out = y;
        }
        return tap + (out - tap) * frac;
    }
};

// A value that walks to a target across a control tick.
struct Ramp
{
    float v = 0.0f, d = 0.0f;                   // the tick's first value, and what it adds by its end
    void snap(float x) { v = x; d = 0.0f; }
    void to(float target) { v += d; d = target - v; }
    inline float at(float s) const { return v + d * s; }
    float ends() const { return v + d; }
};

// The same in double, for delays in samples (a 20 ms delay at 44.1 kHz is 882 samples and the
// sweep has to hold the fraction: float runs out of resolution for the Tape null).
struct RampD
{
    double v = 0.0, d = 0.0;
    void snap(double x) { v = x; d = 0.0; }
    void to(double target) { v += d; d = target - v; }
    inline double at(float s) const { return v + d * (double)s; }
    double ends() const { return v + d; }
};

// Where every ramp above is between the tick it started and the one it is heading for: 0 at the
// tick's first sample, 1 at its last. One of these for the whole plugin, read by every ramp on
// the same sample.
//
// It is an S-curve and not a straight line because a line is continuous while its slope is not:
// the slope jumps at every tick boundary, and a corner moved fast then rings at the control rate
// and its harmonics. That ring is audible -- the notch count collapsing from 8 to 1 measured a
// band of energy 25 dB under a pad whose own partials stop at 400 Hz, and halving the control
// period only took 7 dB off it. 3s^2 - 2s^3 arrives at the same value on the same sample with
// its slope going to zero at both ends, so the slope is continuous across the join and the ring
// falls with the cube of frequency instead of the square. It costs one multiply-add per ramp,
// which is what the line cost.
struct Glide
{
    float u = 1.0f, inv = 1.0f;
    void start(int ctrlSamples) { inv = 1.0f / (float)ctrlSamples; u = 0.0f; }
    inline float next()
    {
        u += inv;
        const float s = u < 1.0f ? u : 1.0f;
        return s * s * (3.0f - 2.0f * s);
    }
};

// ---------------------------------------------------------------------------------- LFO

enum Shape { kSine = 0, kTri, kSawUp, kSawDown, kSquare, kSampleHold, kDriftShape, kNumShapes };

// -1..1 for cycle number i: the same number always gives the same value, so a synced LFO plays
// the same random line at the same bar (Tide's hash, so the two agree).
inline float cycleRandom(int64_t i)
{
    uint32_t h = (uint32_t)(uint64_t)i * 0x9E3779B1u + 0x632BE5ABu;
    h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
    return (float)(int32_t)h * (1.0f / 2147483648.0f);
}

// One LFO value at `phase` cycles (any real number). Every shape starts its cycle at 0 or at its
// own step, so a synced LFO lines its cycle up with the bar.
inline float lfoShape(int shape, double phase)
{
    const double c = std::floor(phase);
    const float f = (float)(phase - c);
    const int64_t i = (int64_t)c;
    switch (shape)
    {
    default:
    case kSine: return peacock::analog::sinTurns(f);
    case kTri: return f < 0.25f ? 4.0f * f : (f < 0.75f ? 2.0f - 4.0f * f : 4.0f * f - 4.0f);
    case kSawUp: return 2.0f * f - 1.0f;
    case kSawDown: return 1.0f - 2.0f * f;
    case kSquare: return f < 0.5f ? 1.0f : -1.0f;
    case kSampleHold: return cycleRandom(i);
    case kDriftShape:
    {
        // A new random height every cycle, reached along a half cosine: a slow, smooth wander
        // with the LFO's period.
        const float a = cycleRandom(i), b = cycleRandom(i + 1);
        const float s = 0.5f - 0.5f * peacock::analog::sinTurns(f * 0.5f + 0.25f);
        return a + (b - a) * s;
    }
    }
}

// ---------------------------------------------------------------------------------- filters

// One-pole high pass, for the feedback path. A phaser's allpass cascade passes DC with gain +1
// at an even stage count, so positive feedback would stack the bass up by 1 / (1 - g); this
// takes the subsonic part of the recirculating signal out and leaves the direct wet alone.
struct OnePoleHp
{
    float g = 0.0f, s = 0.0f;
    void set(float hz, double sampleRate)
    {
        g = peacock::analog::onePoleG<float>((float)(hz / sampleRate));
    }
    void reset() { s = 0.0f; }
    inline float process(float x)
    {
        const float lp = s + g * (x - s);
        s = lp;
        return x - lp;
    }
};

// Tilt on the wet. Tone < 0 slides a one-pole low pass from 20 kHz down to 900 Hz (darker);
// Tone > 0 slides a one-pole high pass from 2 Hz up to 1.2 kHz (thinner). Both coefficients are
// stepped once per control tick and ramped per sample, so a quick turn of Tone cannot click.
struct Tilt
{
    float lpA = 1.0f, hpA = 0.0f, lp = 0.0f, hp = 0.0f;
    Ramp lpR, hpR;

    void prepare(double sampleRate, float tone)
    {
        reset();
        lpR.snap(coefFor(tone, sampleRate, true));
        hpR.snap(coefFor(tone, sampleRate, false));
    }
    void reset() { lp = hp = 0.0f; }

    static float coefFor(float tone, double sampleRate, bool low)
    {
        if (low) return tone < 0.0f ? onePole(20000.0f * std::pow(900.0f / 20000.0f, -tone), sampleRate) : 1.0f;
        const float hz = tone > 0.0f ? 1200.0f * tone * tone : 0.0f;
        return onePole(hz > 2.0f ? hz : 2.0f, sampleRate);
    }
    void to(float tone, double sampleRate)
    {
        lpR.to(coefFor(tone, sampleRate, true));
        hpR.to(coefFor(tone, sampleRate, false));
    }
    inline float process(float x, float s)
    {
        lp += lpR.at(s) * (x - lp);
        float y = lp;
        hp += hpR.at(s) * (y - hp);
        return y - hp;
    }
    static float onePole(float hz, double sampleRate)
    {
        const float a = 1.0f - std::exp(-2.0f * mpc::dsp::kPi * hz / (float)sampleRate);
        return a > 1.0f ? 1.0f : a;
    }
};

// 0..1 place of a frequency on the visualiser's 20 Hz .. 20 kHz log ruler.
inline float vizHz(float hz)
{
    if (!(hz > 20.0f)) return 0.0f;
    const float u = (std::log2(hz) - 4.321928f) * (1.0f / 9.965784f);
    return u > 1.0f ? 1.0f : u;
}

} // namespace moire

#endif // MOIRE_DSP_H
