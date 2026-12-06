// ember_dsp.h - the small pieces Ember adds around the shared analog core
// (shared/peacock/analog.h): the wave morph, the LFO, pink noise, the tape wobble, the
// envelope ramps and the output safety clip.
//
// SPDX-License-Identifier: MIT

#ifndef EMBER_DSP_H
#define EMBER_DSP_H

#include "../../../shared/peacock/analog.h"

#include <cmath>
#include <cstdint>

namespace ember {

namespace an = peacock::analog;

constexpr int kTick = 16;                 // control rate: one tick every 16 samples (2756 Hz)

inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

// ---------------------------------------------------------------------------------- wave

// The Wave knob (0..100) to a morph position 0..3: Sine 0, Tri 1, Saw 2, Pulse 3. Each anchor
// holds a flat zone 1.5 % either side, so a knob that reads "Saw" plays a pure saw.
constexpr float kWaveStep = 100.0f / 3.0f;
constexpr float kWaveZone = 1.5f / kWaveStep;
inline float wavePos(float knob)
{
    const float t = clampf(knob, 0.0f, 100.0f) * (1.0f / kWaveStep);
    const int seg = t >= 2.0f ? 2 : (int)t;
    const float u = clampf((t - (float)seg - kWaveZone) * (1.0f / (1.0f - 2.0f * kWaveZone)), 0.0f, 1.0f);
    return (float)seg + u;
}

// Each wave's level against the saw's RMS (sine 0.707 and a square 1.0 against 0.577), so a
// morph keeps its loudness. The saw is read falling (1 - 2p): its fundamental is then in phase
// with the sine's and the square's, and a Saw-Pulse blend never cancels it. The triangle's is a
// quarter cycle off both; the 1/sqrt((1-f)^2 + f^2) on its two segments fills the dip that
// leaves halfway (3 dB on the fundamental).
constexpr float kSineGain = 0.8165f, kPulseGain = 0.5774f;

// Audio weights for morph position p (0..3) at level `level`.
inline void waveMix(float p, float level, an::Mix<float>& m)
{
    m.sine = m.tri = m.saw = m.pulse = 0.0f;
    m.sub = 0.0f;
    if (p < 1.0f)
    {
        const float f = p, c = level * an::rcpFast(std::sqrt((1.0f - f) * (1.0f - f) + f * f));
        m.sine = (1.0f - f) * kSineGain * c;
        m.tri = f * c;
    }
    else if (p < 2.0f)
    {
        const float f = p - 1.0f, c = level * an::rcpFast(std::sqrt((1.0f - f) * (1.0f - f) + f * f));
        m.tri = (1.0f - f) * c;
        m.saw = -f * c;
    }
    else
    {
        const float f = p - 2.0f;
        m.saw = -(1.0f - f) * level;
        m.pulse = f * kPulseGain * level;
    }
}

// Unit weights (a modulation source peaks at 1 whatever the wave), and the gain that brings
// that output to the level waveMix would have given it.
inline float waveUnit(float p, an::Mix<float>& m)
{
    m.sine = m.tri = m.saw = m.pulse = 0.0f;
    m.sub = 0.0f;
    if (p < 1.0f)
    {
        m.sine = 1.0f - p;
        m.tri = p;
        return ((1.0f - p) * kSineGain + p) * an::rcpFast(std::sqrt((1.0f - p) * (1.0f - p) + p * p));
    }
    if (p < 2.0f)
    {
        const float f = p - 1.0f;
        m.tri = 1.0f - f;
        m.saw = -f;
        return an::rcpFast(std::sqrt((1.0f - f) * (1.0f - f) + f * f));
    }
    const float f = p - 2.0f;
    m.saw = f - 1.0f;
    m.pulse = f;
    return (1.0f - f) + f * kPulseGain;
}

// ---------------------------------------------------------------------------------- LFO

// One LFO: Sine, Triangle, Saw, Square, S&H, Drift (smooth random between random points).
// Stepped once per tick; its output passes a 1.5 ms one-pole so a square or a shape change
// never steps a destination.
struct Lfo
{
    enum Shape { Sine = 0, Triangle, Saw, Square, SampleHold, Drift };

    float phase = 0.0f, out = 0.0f;
    float pts[4] = {0, 0, 0, 0};
    float held = 0.0f;
    uint32_t rng = 0x9E3779B9u;

    float random()
    {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return (float)(rng >> 8) * (2.0f / 16777216.0f) - 1.0f;
    }
    void seed(uint32_t s)
    {
        rng = s ? s : 1u;
        held = random();
        for (float& p : pts) p = random();
    }
    void newCycle()
    {
        held = random();
        pts[0] = pts[1]; pts[1] = pts[2]; pts[2] = pts[3]; pts[3] = random();
    }
    // Follow the host's position: a phase that went backwards started a new cycle.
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
            case Sine: return an::sinTurns(p);
            case Triangle: return p < 0.25f ? 4.0f * p : (p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f);
            case Saw: return 2.0f * p - 1.0f;
            case Square: return p < 0.5f ? 1.0f : -1.0f;
            case SampleHold: return held;
            default:
            {
                // Catmull-Rom through pts[0..3], between pts[1] and pts[2].
                const float t = p, p0 = pts[0], p1 = pts[1], p2 = pts[2], p3 = pts[3];
                const float y = 0.5f * ((2.0f * p1) + (-p0 + p2) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t * t +
                                        (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t * t * t);
                return clampf(y, -1.0f, 1.0f);
            }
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

// ---------------------------------------------------------------------------------- noise

// White noise (xorshift) and pink noise from it (Paul Kellet's three-pole economy filter,
// within 0.5 dB of -3 dB/octave from 30 Hz to 18 kHz at 44.1 kHz). Both about 0.33 RMS.
struct Noise
{
    uint32_t s = 0x6C8E9CF5u;
    float b0 = 0.0f, b1 = 0.0f, b2 = 0.0f;

    float white()
    {
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        return (float)(int32_t)s * (0.5774f / 2147483648.0f);
    }
    // One white sample in, the pink sample of the same step out.
    float pink(float w)
    {
        b0 = 0.99765f * b0 + w * 0.0990460f;
        b1 = 0.96300f * b1 + w * 0.2965164f;
        b2 = 0.57000f * b2 + w * 1.0526913f;
        return (b0 + b1 + b2 + w * 0.1848f) * 0.248f;
    }
};

// ---------------------------------------------------------------------------------- wobble

// A slow pitch wobble shared by the three oscillators: worn tape, a warped record. Not an LFO
// wave: a sine whose speed wanders 30 % and whose depth breathes 25 % on two slow drifts, so
// no two cycles are the same. Stepped once per tick; returns -1..1 (times the depth).
struct Wobble
{
    float phase = 0.0f;
    an::Drift<float> speed, depth;

    void prepare(float tickHz)
    {
        speed.seed(0, 0x5EEDu);
        depth.seed(0, 0xB0B0u);
        speed.setRate(0.13f, tickHz);
        depth.setRate(0.09f, tickHz);
    }
    float step(float hz, float invTickHz)
    {
        const float sp = 1.0f + 0.3f * speed.next(), dp = 1.0f + 0.25f * depth.next();
        phase += hz * sp * invTickHz;
        phase -= std::floor(phase);
        return an::sinTurns(phase) * dp;
    }
};

// ---------------------------------------------------------------------------------- output

// Transparent below 0.8, a knee towards 1.0 above (as the other Peacock synths).
inline float safetyClip(float x)
{
    const float a = std::fabs(x);
    if (a <= 0.8f) return x;
    const float y = 0.8f + 0.2f * an::fastTanh((a - 0.8f) * 5.0f);
    return x < 0.0f ? -y : y;
}

} // namespace ember

#endif // EMBER_DSP_H
