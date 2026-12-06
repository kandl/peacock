// veil_dsp.h - Veil's building blocks: the modulation ring, the six-voice bank and the
// character stage.
//
// SPDX-License-Identifier: MIT
//
// Everything here allocates only in prepare() and is safe on the audio thread otherwise.
//
//   Ring          stereo modulation memory with an absolute write counter and cubic reads
//   VoiceBank     six voices on a fixed twelve-slot phase wheel, their LFOs, drift and pans
//   Character     Clean / Warm / BBD as four crossfade weights over always-running filters
//   kneeClip, smooth: small helpers
//
// Why a *fixed* phase wheel (see VoiceBank): the MPC user turns Voices while the plugin is
// making sound. If the LFO phase offsets were recomputed from the new voice count, every
// voice's read position would jump by milliseconds, which is a click per voice. Instead each
// of the six voices owns a free-running phase that never changes, and a voice count picks a
// subset of them whose offsets are already spread. Only gains move, and gains are smoothed.

#ifndef VEIL_DSP_H
#define VEIL_DSP_H

#include "dsp/biquad.h"
#include "dsp/math.h"
#include "dsp/noise.h"
#include "dsp/onepole.h"
#include "dsp/smoother.h"

#include <cmath>
#include <cstdint>
#include <vector>

namespace veil {

constexpr int kMaxVoices = 6;

// Smoothstep: a fade position with zero slope at both ends, so a fade in or out never leaves
// the kink that a linear fade does (the same reasoning as Cryo's cryo::smooth).
inline float smooth(float t) { return t * t * (3.0f - 2.0f * t); }

// Transparent below 0.7, then bends smoothly towards +-0.97. Bounds the feedback loop without
// colouring the voices at normal levels.
inline float kneeClip(float x)
{
    const float kKnee = 0.7f, kCeil = 0.97f;
    const float a = std::fabs(x);
    if (a <= kKnee) return x;
    const float y = kKnee + (kCeil - kKnee) * mpc::dsp::fastTanh((a - kKnee) * (1.0f / (kCeil - kKnee)));
    return x < 0.0f ? -y : y;
}

// Sine for a phase already inside [0, 1): peak +-1 at 0.25 and 0.75.
//
// The parabola 4x(1 - |x|) alone is the usual cheap LFO, but it crosses zero 27 % steeper
// than a sine does, and the steepest part of the sweep is exactly what sets the chorus's
// pitch deviation: the parabola alone modulated 27 % wider than the stated figures. The
// second term is the standard refinement; it keeps the peaks at +-1, brings the zero-crossing
// slope within 1.3 % of 2 pi and the whole shape within 0.2 % of a sine, for three more
// operations. mpc::dsp::fastSin01 is the unrefined one and wraps the phase with a floor()
// first; the voices keep their phases wrapped themselves, and this runs twice per voice per
// sample.
inline float sine01(float p)
{
    const float x = 1.0f - 2.0f * p;
    const float y = 4.0f * x * (1.0f - std::fabs(x));
    return 0.775f * y + 0.225f * y * std::fabs(y);
}

// Triangle for a phase inside [0, 1): +1 at 0, -1 at 0.5. A half-cycle offset negates it
// exactly, which is what Dimension's antiphase pairs rely on.
inline float tri01(float p) { return 4.0f * std::fabs(p - 0.5f) - 1.0f; }

// ---------------------------------------------------------------------------------------------
// Ring: the stereo modulation memory (about 190 ms, far more than Delay + depth + drift).
//
// `write` counts samples ever written; a buffer index is `pos & mask`. `validFrom` makes a
// clear free: positions before it read as silence, so a program change empties the ring
// without touching the buffer on the audio thread.
// ---------------------------------------------------------------------------------------------
struct Ring
{
    std::vector<float> ch[2];
    int64_t mask = 0;
    int64_t write = 0;
    int64_t validFrom = 0;

    void prepare(int capacityPow2)
    {
        ch[0].assign((size_t)capacityPow2, 0.0f);
        ch[1].assign((size_t)capacityPow2, 0.0f);
        mask = capacityPow2 - 1;
        write = 0;
        validFrom = 0;
    }
    int64_t capacity() const { return mask + 1; }
    void clear() { validFrom = write; }

    float at(int c, int64_t p) const { return p >= validFrom ? ch[c][(size_t)(p & mask)] : 0.0f; }
    void put(int c, int64_t p, float v) { ch[c][(size_t)(p & mask)] = v; }

    // Both channels at the same fractional delay (>= 3 samples, so all four taps are written).
    // 4-point, 3rd-order Hermite: a cubic through the two neighbours with Catmull-Rom slopes.
    // The four basis weights depend only on the fraction, so they are built once and applied
    // to both channels, which is a third off the cost of interpolating the two separately.
    void readStereo(float delay, float& outL, float& outR) const
    {
        const int di = (int)delay;
        const float f = 1.0f - (delay - (float)di);
        const float f2 = f * f, f3 = f2 * f;
        const float w0 = -0.5f * f + f2 - 0.5f * f3;
        const float w1 = 1.0f - 2.5f * f2 + 1.5f * f3;
        const float w2 = 0.5f * f + 2.0f * f2 - 1.5f * f3;
        const float w3 = 0.5f * (f3 - f2);
        const int64_t base = write - di - 2;        // the first of the four taps
        if (base >= validFrom)
        {
            const size_t i0 = (size_t)(base & mask), i1 = (size_t)((base + 1) & mask);
            const size_t i2 = (size_t)((base + 2) & mask), i3 = (size_t)((base + 3) & mask);
            const float* a = ch[0].data();
            const float* b = ch[1].data();
            outL = w0 * a[i0] + w1 * a[i1] + w2 * a[i2] + w3 * a[i3];
            outR = w0 * b[i0] + w1 * b[i1] + w2 * b[i2] + w3 * b[i3];
        }
        else
        {
            const float w[4] = {w0, w1, w2, w3};
            outL = outR = 0.0f;
            for (int k = 0; k < 4; ++k)
            {
                outL += w[k] * at(0, base + k);
                outR += w[k] * at(1, base + k);
            }
        }
    }
};

// ---------------------------------------------------------------------------------------------
// VoiceBank: six voices, their LFOs, their drift and their pans.
//
// Phase wheel. Voice v sits at a fixed offset v / 6 of a cycle and its phase runs from the
// first prepare() to the last block, whatever Voices, Mode or Rate do. A voice count picks a
// subset:
//
//   2 voices   slots 0, 3          offsets 0, 1/2            evenly spread
//   3 voices   slots 0, 2, 4       offsets 0, 1/3, 2/3       evenly spread
//   4 voices   slots 0, 1, 3, 4    offsets 0, 1/6, 1/2, 2/3  two antiphase pairs 60 deg apart
//   6 voices   slots 0..5          offsets 0 .. 5/6          evenly spread
//
// Slot v and slot v + 3 are always half a cycle apart, which is exactly the antiphase pair
// Dimension wants, for every voice count that is even.
//
// Modulation. Each voice reads the ring at
//
//   delay = base + depth * (1 + m) / 2 + drift        (samples; m in [-1, 1])
//
// so the read sweeps from `base` to `base + depth` and never goes shorter than Delay. m is a
// weighted sum of the three modes' shapes, and the weights are smoothed, so a Mode change
// morphs the movement over 40 ms instead of jumping it:
//
//   Chorus     sine
//   Ensemble   0.8 x sine at Rate + 0.2 x sine at Rate x 7.3   (peak still 1)
//   Dimension  triangle
//
// Drift is a slow random walk per voice: a fresh random target every ~0.6 s, reached through
// the voice's own delay smoother, plus a fixed per-voice rate offset of a few percent.
// ---------------------------------------------------------------------------------------------

// Active slots per Voices choice, then the pan position of each active voice.
constexpr int kVoiceCounts[4] = {2, 3, 4, 6};
constexpr int kSlots[4][kMaxVoices] = {{0, 3}, {0, 2, 4}, {0, 1, 3, 4}, {0, 1, 2, 3, 4, 5}};
// Chorus and Ensemble spread the voices evenly from hard left to hard right.
constexpr float kSpreadPan[4][kMaxVoices] = {{-1.0f, 1.0f},
                                             {-1.0f, 0.0f, 1.0f},
                                             {-1.0f, -1.0f / 3.0f, 1.0f / 3.0f, 1.0f},
                                             {-1.0f, -0.6f, -0.2f, 0.2f, 0.6f, 1.0f}};
// Dimension puts each antiphase pair (slot v, slot v + 3) on opposite sides; the odd voice of
// a three-voice set has no partner and sits in the middle.
constexpr float kDimPan[4][kMaxVoices] = {{-1.0f, 1.0f},
                                          {-1.0f, 0.0f, 1.0f},
                                          {-1.0f, -1.0f, 1.0f, 1.0f},
                                          {-1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f}};

// Per-voice rate offset at Drift 100 %: a few percent, so the voices slide apart instead of
// marching in step for ever.
constexpr float kRateOffset[kMaxVoices] = {0.0f, 0.031f, -0.024f, 0.017f, -0.035f, 0.027f};

// The wet gain each voice is given, by voice count.
//
// 1 / sqrt(voices) is the right scaling for voices that do not correlate, and with the
// equal-power pans above it is exact: the pan gains square-sum to half the ring's power in
// each channel for every count. Above a few hundred hertz the voices really are that
// independent. Below it their reads are only milliseconds apart, so they add coherently
// instead and six voices came out 3 dB louder than two (measured on drums across all three
// modes and both Width extremes). These are 1 / sqrt(voices) with that measured difference
// taken out, referred to three voices (the default before Init) so the programs of that time
// kept their level.
// plugins/Veil/tests/check.py, check "level", holds them to 1.5 dB.
constexpr float kVoiceNorm[4] = {0.782f, 0.577f, 0.447f, 0.318f};

struct Voice
{
    float phase = 0.0f, fastPhase = 0.0f;       // free running, always inside [0, 1)
    float driftTarget = 0.0f;                    // -1..1, a fresh value every drift period
    mpc::dsp::Smoother delay;                    // base delay + drift, in samples
    mpc::dsp::Smoother gainL, gainR;             // pan x on/off x kVoiceNorm
};

struct VoiceBank
{
    Voice v[kMaxVoices];
    mpc::dsp::Smoother depth;                    // modulation span in samples
    mpc::dsp::Smoother wChorus, wEnsemble, wDimension;
    mpc::dsp::Xorshift32 rng{0x5EEDBEEFu};
    int driftLeft = 0, driftPeriod = 26460;      // samples between new drift targets (~0.6 s)

    void prepare(double sampleRate)
    {
        driftPeriod = (int)(0.6 * sampleRate);
        driftLeft = 0;
        for (int k = 0; k < kMaxVoices; ++k)
        {
            v[k].phase = (float)k / (float)kMaxVoices;
            v[k].fastPhase = v[k].phase;
            v[k].driftTarget = 0.0f;
            // 40 ms: a Delay or Mode move glides instead of stepping, and the drift walk that
            // this smoother also carries stays in its 0.1 .. 0.4 Hz band.
            v[k].delay.setTime(40.0f, sampleRate);
            v[k].gainL.setTime(30.0f, sampleRate);
            v[k].gainR.setTime(30.0f, sampleRate);
        }
        depth.setTime(40.0f, sampleRate);
        wChorus.setTime(40.0f, sampleRate);
        wEnsemble.setTime(40.0f, sampleRate);
        wDimension.setTime(40.0f, sampleRate);
    }

    // New random drift targets, at most once per driftPeriod samples. Called per block.
    void tickDrift(int numFrames)
    {
        driftLeft -= numFrames;
        if (driftLeft > 0) return;
        driftLeft += driftPeriod;
        for (int k = 0; k < kMaxVoices; ++k) v[k].driftTarget = rng.nextBipolar();
    }
};

// ---------------------------------------------------------------------------------------------
// Character: Clean, Warm and BBD as four crossfade weights.
//
// Every filter runs on every sample whatever the choice is, and the choice only moves the
// weights (over 40 ms). A filter that is switched in would otherwise start from an empty
// state against a signal that is mid-cycle, which writes a step into the ring.
//
//   pre    BBD: 5.5 kHz 2-pole low pass and soft saturation on what is written to the ring
//   warm   Warm: 9 kHz 1-pole low pass and a gentle saturation on the wet sum
//   post   BBD: 5.5 kHz 2-pole low pass on the wet sum, plus the bucket hiss it filters
//          (white noise, about -78 dBFS at the output)
// ---------------------------------------------------------------------------------------------
constexpr float kBbdHz = 5500.0f;
constexpr float kWarmHz = 9000.0f;
// White noise amplitude that leaves about -78 dBFS at the output after the 5.5 kHz 2-pole low
// pass. Xorshift32::nextBipolar is uniform, so its RMS is 1 / sqrt(3), and the filter passes
// 0.277 of white power (its noise bandwidth is 6.1 kHz of the 22.05 kHz band):
// 10^(-78/20) / 0.526 / 0.577 = 4.1e-4. Measured in plugins/Veil/tests/check.py, check "hiss".
constexpr float kHissGain = 4.14e-4f;

enum class Character { Clean = 0, Warm, Bbd };

struct CharacterStage
{
    mpc::dsp::Biquad pre[2], post[2];
    mpc::dsp::OnePoleLP warmLp[2];
    mpc::dsp::WhiteNoise hiss[2]{mpc::dsp::WhiteNoise(0x13579BDFu), mpc::dsp::WhiteNoise(0x2468ACE1u)};
    mpc::dsp::Smoother wPre, wWarm, wPost;

    void prepare(double sampleRate)
    {
        const mpc::dsp::BiquadCoeffs bbd = mpc::dsp::BiquadCoeffs::lowpass(sampleRate, kBbdHz);
        for (int c = 0; c < 2; ++c)
        {
            pre[c].setCoeffs(bbd);
            post[c].setCoeffs(bbd);
            warmLp[c].setCutoff(kWarmHz, sampleRate);
        }
        for (mpc::dsp::Smoother* s : {&wPre, &wWarm, &wPost}) s->setTime(40.0f, sampleRate);
    }

    void reset()
    {
        for (int c = 0; c < 2; ++c)
        {
            pre[c].reset();
            post[c].reset();
            warmLp[c].reset();
        }
    }

    // A path whose weight is 0 and has stopped moving is skipped sample by sample, which is
    // where most of Clean's cheapness comes from. Its filters are therefore stale when the
    // weight leaves 0, so they are reset at that moment; they converge in well under a
    // millisecond, against a crossfade that takes 40, so the switch is still silent.
    void select(Character ch, bool snap)
    {
        const float bbd = ch == Character::Bbd ? 1.0f : 0.0f;
        const float warm = ch == Character::Warm ? 1.0f : 0.0f;
        if (snap)
        {
            wPre.snap(bbd); wPost.snap(bbd); wWarm.snap(warm);
            return;
        }
        if (bbd > 0.0f && wPre.value() == 0.0f)
            for (int c = 0; c < 2; ++c) { pre[c].reset(); post[c].reset(); }
        if (warm > 0.0f && wWarm.value() == 0.0f)
            for (int c = 0; c < 2; ++c) warmLp[c].reset();
        wPre.setTarget(bbd); wPost.setTarget(bbd); wWarm.setTarget(warm);
    }

    // What goes into the ring. The BBD path saturates a little hotter than Warm does, and both
    // compensate their gain so small signals pass at unity: switching character never jumps
    // the level.
    void processPre(float x[2])
    {
        if (!wPre.isSmoothing() && wPre.value() == 0.0f) return;
        const float w = wPre.process();
        for (int c = 0; c < 2; ++c)
        {
            const float bbd = mpc::dsp::softClip(1.6f * pre[c].process(x[c])) * (1.0f / 1.6f);
            x[c] += (bbd - x[c]) * w;
        }
    }

    // What the wet sum becomes.
    void processPost(float x[2])
    {
        if (wWarm.isSmoothing() || wWarm.value() > 0.0f)
        {
            const float warm = wWarm.process();
            for (int c = 0; c < 2; ++c)
            {
                const float soft = mpc::dsp::softClip(1.3f * warmLp[c].process(x[c])) * (1.0f / 1.3f);
                x[c] += (soft - x[c]) * warm;
            }
        }
        if (!wPost.isSmoothing() && wPost.value() == 0.0f) return;
        const float w = wPost.process();
        for (int c = 0; c < 2; ++c)
        {
            const float bbd = post[c].process(x[c] + kHissGain * hiss[c].process());
            x[c] += (bbd - x[c]) * w;
        }
    }
};

} // namespace veil

#endif // VEIL_DSP_H
