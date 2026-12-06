// cryo_dsp.h - the stateless-ish building blocks of Cryo's delay loop.
//
// SPDX-License-Identifier: MIT
//
// Everything here allocates only in prepare() and is safe on the audio thread otherwise.
//
//   Ring          stereo delay memory with an absolute write counter and Hermite reads
//   DelayTime     the live delay time: small changes (tempo) glide, large ones (Division
//                 steps) crossfade between the old and the new read position
//   PitchStage    peacock::PitchShifter pair with a bypass state machine
//   CharacterStage Clean / Tape / Lo-Fi with a crossfade between the old and new character
//   Allpass, kneeClip, sinQuarter, smooth: small helpers

#ifndef CRYO_DSP_H
#define CRYO_DSP_H

#include "../../../shared/peacock/pitch_shifter.h"

#include "dsp/math.h"
#include "dsp/svf.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace cryo {

// sin(x * pi / 2) for x in [0, 1], within 1 %: the equal-power crossfade curve.
inline float sinQuarter(float x) { return x * (1.5707963f - x * x * 0.5707963f); }

// Smoothstep: maps a linear fade position t in [0, 1] onto an S curve with zero slope at both
// ends. Every fade runs its position through this first. A plain linear (or sin) fade starts
// and stops with a kink: between two out-of-phase signals that kink is a slope step of
// |a - b| / fadeLength, which measured as a -52 dB broadband tick at the fade's end.
inline float smooth(float t) { return t * t * (3.0f - 2.0f * t); }

// Transparent below 0.7, then bends smoothly (C1) towards +-0.97. Bounds the feedback loop
// without colouring echoes at normal levels. The ceiling sits below 1 because the Hermite
// read of a saturated loop overshoots by ~1.3 % (measured +0.11 dBFS with a ceiling of 1).
inline float kneeClip(float x)
{
    const float kKnee = 0.7f, kCeil = 0.97f;
    const float a = std::fabs(x);
    if (a <= kKnee) return x;
    const float y = kKnee + (kCeil - kKnee) * mpc::dsp::fastTanh((a - kKnee) * (1.0f / (kCeil - kKnee)));
    return x < 0.0f ? -y : y;
}

// floor() for doubles of modest size without a libm call (ARMv7 has no rounding instruction).
inline int floorInt(double x)
{
    const int i = (int)x;
    return (x < (double)i) ? i - 1 : i;
}

// ---------------------------------------------------------------------------------------------
// Ring: the 8 s stereo delay memory.
//
// `write` counts samples ever written (never wraps in practice); a buffer index is
// `pos & mask`. `validFrom` makes a clear free: positions before it read as silence, so a
// program change empties the delay without touching 4 MB of memory on the audio thread.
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

    // 4-point, 3rd-order Hermite at position base + f (f in [0, 1]); reads base-1 .. base+2.
    void hermite2(int64_t base, float f, float& outL, float& outR) const
    {
        float a[4], b[4];
        if (base - 1 >= validFrom)
        {
            for (int k = 0; k < 4; ++k)
            {
                const size_t i = (size_t)((base - 1 + k) & mask);
                a[k] = ch[0][i];
                b[k] = ch[1][i];
            }
        }
        else
        {
            for (int k = 0; k < 4; ++k) { a[k] = at(0, base - 1 + k); b[k] = at(1, base - 1 + k); }
        }
        outL = interp(a, f);
        outR = interp(b, f);
    }
    float hermite1(int c, int64_t base, float f) const
    {
        float a[4];
        for (int k = 0; k < 4; ++k) a[k] = at(c, base - 1 + k);
        return interp(a, f);
    }

    // Read `delay` samples behind the write head (delay >= 3 so all four taps are written).
    float readDelay(int c, double delay) const
    {
        const int di = (int)delay;
        const float f = (float)(delay - (double)di);
        return hermite1(c, write - di - 1, 1.0f - f);
    }

    static float interp(const float* x, float f)
    {
        const float c1 = 0.5f * (x[2] - x[0]);
        const float c2 = x[0] - 2.5f * x[1] + 2.0f * x[2] - 0.5f * x[3];
        const float c3 = 0.5f * (x[3] - x[0]) + 1.5f * (x[1] - x[2]);
        return ((c3 * f + c2) * f + c1) * f + x[1];
    }
};

// ---------------------------------------------------------------------------------------------
// DelayTime: the live delay time in samples.
//
//   Gliding   a change of at most kJumpRatio of the current time (a tempo change, a slow turn
//             of Time) moves the read head through two 120 ms one-poles: the repeats bend in
//             pitch by a few semitones at most, like a tape machine changing speed.
//   Jumping   a larger change (a Division step) snaps to the new time and the caller
//             crossfades the read at `from` into the read at the new time over 30 ms, so the
//             next repeats are simply on the new grid. Target changes wait for the jump to end.
// ---------------------------------------------------------------------------------------------
struct DelayTime
{
    static constexpr double kJumpRatio = 0.15;
    double v1 = 0.0, v2 = 0.0, c = 0.0, target = 0.0;
    double from = 0.0;
    int jumpLeft = 0, jumpLen = 1;

    void prepare(double sampleRate)
    {
        c = 1.0 - std::exp(-1.0 / (0.12 * sampleRate));
        jumpLen = (int)(0.03 * sampleRate);
    }
    void snap(double v) { target = v1 = v2 = v; jumpLeft = 0; }
    double current() const { return v2; }

    // Per block.
    void setTarget(double t)
    {
        if (jumpLeft > 0) return;
        target = t;
        if (std::fabs(t - v2) > kJumpRatio * v2)
        {
            from = v2;
            v1 = v2 = t;
            jumpLeft = jumpLen;
        }
    }
    // Per sample: the new time. While jumping, the caller reads at both `from` and the new time
    // and mixes them with these equal-power weights (old 1 -> 0, new 0 -> 1, exact on the last
    // sample). Otherwise oldWeight = 0 and newWeight = 1.
    double next(float& oldWeight, float& newWeight)
    {
        v1 += c * (target - v1);
        v2 += c * (v1 - v2);
        oldWeight = 0.0f;
        newWeight = 1.0f;
        if (jumpLeft > 0)
        {
            const float t = smooth((float)(jumpLen - jumpLeft + 1) / (float)jumpLen);
            oldWeight = sinQuarter(1.0f - t);
            newWeight = sinQuarter(t);
            --jumpLeft;
        }
        return v2;
    }
};

// ---------------------------------------------------------------------------------------------
// Allpass: Schroeder allpass in lattice form, delay fixed at prepare, gain set per sample.
// ---------------------------------------------------------------------------------------------
struct Allpass
{
    std::vector<float> buf;
    int mask = 0, pos = 0, delay = 1;

    void prepare(int delaySamples)
    {
        int size = 16;
        while (size < delaySamples + 1) size <<= 1;
        buf.assign((size_t)size, 0.0f);
        mask = size - 1;
        delay = delaySamples;
        pos = 0;
    }
    void reset() { std::fill(buf.begin(), buf.end(), 0.0f); pos = 0; }
    float process(float x, float g)
    {
        const float delayed = buf[(size_t)((pos - delay) & mask)];
        const float w = x + g * delayed;
        buf[(size_t)pos] = w;
        pos = (pos + 1) & mask;
        return delayed - g * w;
    }
};

// ---------------------------------------------------------------------------------------------
// PitchStage: shifts the feedback signal. At 0 st the shifter is bypassed (its two taps would
// comb-filter), so turning Pitch on or off is a small state machine:
//
//   Bypassed --pitch != 0--> WarmingUp --window filled--> Engaged --pitch == 0 and mix at 0--> Bypassed
//   WarmingUp --pitch == 0--> Bypassed;   Engaged (fading out) --pitch != 0--> Engaged (fades back in)
//
// WarmingUp runs the shifter silently for one window so it never plays stale history; mix
// then ramps over 25 ms. A ratio change between non-zero intervals keeps the taps' phase, but
// set instantly it bends each tap's slope at one sample: a kink that measured -46 dB of
// broadband tick (Clean, +12 -> -7). So while Engaged the ratio glides over 30 ms (S curve,
// updated per sample); in the other states it is set directly.
// ---------------------------------------------------------------------------------------------
struct PitchStage
{
    enum class State { Bypassed, WarmingUp, Engaged };

    peacock::PitchShifter shifter[2];
    State state = State::Bypassed;
    bool want = false;
    int warmLeft = 0, warmLen = 0;
    float mix = 0.0f, mixStep = 0.0f;
    float latency = 0.0f;
    int semis = 0;
    float ratioNow = 1.0f, ratioFrom = 1.0f, ratioTo = 1.0f;
    int glideLeft = 0, glideLen = 1;

    void prepare(double sampleRate, float windowMs)
    {
        shifter[0].prepare(sampleRate, windowMs);
        shifter[1].prepare(sampleRate, windowMs);
        shifter[1].setPhase(0.37f);
        latency = shifter[0].latencySamples();
        warmLen = (int)(windowMs * 0.001f * (float)sampleRate) + 8;
        mixStep = 1.0f / (0.025f * (float)sampleRate);
        glideLen = (int)(0.03f * (float)sampleRate);
        reset();
    }
    void reset()
    {
        shifter[0].reset();
        shifter[1].reset();
        state = State::Bypassed;
        mix = 0.0f;
        warmLeft = 0;
        glideLeft = 0;
        semis = 0;
    }
    void applyRatio(float r)
    {
        ratioNow = r;
        shifter[0].setRatio(r);
        shifter[1].setRatio(r);
    }
    // Per block. semitones == 0 means bypass.
    void setSemitones(int semitones)
    {
        want = semitones != 0;
        if (want && semitones != semis)
        {
            semis = semitones;
            const float ratio = mpc::dsp::semitonesToRatio((float)semitones);
            if (state == State::Engaged)
            {
                ratioFrom = ratioNow;
                ratioTo = ratio;
                glideLeft = glideLen;
            }
            else
            {
                glideLeft = 0;
                applyRatio(ratio);
            }
        }
        if (state == State::Bypassed && want) { state = State::WarmingUp; warmLeft = warmLen; }
        else if (state == State::WarmingUp && !want) state = State::Bypassed;
    }
    bool running() const { return state != State::Bypassed; }

    // Per sample while running(): `in` is the signal read latency() samples later than `dry`,
    // so the shifted output lines up with `dry` in time.
    void process(const float in[2], float io[2])
    {
        if (glideLeft > 0)
        {
            const float t = smooth((float)(glideLen - glideLeft + 1) / (float)glideLen);
            applyRatio(ratioFrom + (ratioTo - ratioFrom) * t);
            --glideLeft;
        }
        const float s0 = shifter[0].process(in[0]);
        const float s1 = shifter[1].process(in[1]);
        if (state == State::WarmingUp)
        {
            if (--warmLeft <= 0) state = State::Engaged;
            return;
        }
        mix += want ? mixStep : -mixStep;
        if (mix >= 1.0f) mix = 1.0f;
        if (mix <= 0.0f)
        {
            mix = 0.0f;
            if (!want) { state = State::Bypassed; return; }
        }
        const float g = smooth(mix);
        io[0] += (s0 - io[0]) * g;
        io[1] += (s1 - io[1]) * g;
    }
};

// ---------------------------------------------------------------------------------------------
// CharacterStage: Clean, Tape or Lo-Fi on everything written into the delay. A change of
// Character crossfades old into new over 30 ms (both run meanwhile); a further change waits
// for the fade to finish. Tape's wow is not here: it modulates the read head (see Cryo.cpp).
// ---------------------------------------------------------------------------------------------
enum class Character { Clean = 0, Tape = 1, LoFi = 2 };

struct CharacterStage
{
    struct Tape { float lp = 0.0f; };
    struct LoFi { mpc::dsp::SVF hp, lp; float held = 0.0f; };

    Character cur = Character::Tape, prev = Character::Tape;
    float fade = 1.0f, fadeStep = 0.0f;
    float tapeLpA = 1.0f;
    Tape tape[2];
    LoFi lofi[2];
    int holdPhase = 0;

    void prepare(double sampleRate)
    {
        auto coeff = [&](float hz) { return 1.0f - std::exp(-2.0f * 3.14159265f * hz / (float)sampleRate); };
        tapeLpA = coeff(6000.0f);
        for (int c = 0; c < 2; ++c)
        {
            // Butterworth-ish (Q 0.7) 12 dB/oct edges at 300 Hz and 4 kHz.
            lofi[c].hp.setSampleRate(sampleRate);
            lofi[c].hp.set(300.0f, 0.3f);
            lofi[c].lp.setSampleRate(sampleRate);
            lofi[c].lp.set(4000.0f, 0.3f);
        }
        fadeStep = 1.0f / (0.03f * (float)sampleRate);
        reset();
    }
    void reset()
    {
        for (int c = 0; c < 2; ++c)
        {
            tape[c] = Tape();
            lofi[c].hp.reset();
            lofi[c].lp.reset();
            lofi[c].held = 0.0f;
        }
        holdPhase = 0;
    }
    void snap(Character c) { cur = prev = c; fade = 1.0f; }
    // Per block.
    void select(Character c)
    {
        if (c != cur && fade >= 1.0f) { prev = cur; cur = c; fade = 0.0f; }
    }

    // Per sample, both channels.
    void process(float io[2])
    {
        if (fade >= 1.0f)
        {
            for (int c = 0; c < 2; ++c) io[c] = run(cur, c, io[c]);
        }
        else
        {
            const float g = smooth(fade);
            for (int c = 0; c < 2; ++c)
            {
                const float a = run(prev, c, io[c]);
                const float b = run(cur, c, io[c]);
                io[c] = a + (b - a) * g;
            }
            fade += fadeStep;
            if (fade > 1.0f) fade = 1.0f;
        }
        holdPhase ^= 1;
    }

private:
    float run(Character which, int c, float x)
    {
        switch (which)
        {
            case Character::Tape:
            {
                // Gentle asymmetric saturation with unity small-signal gain (the offset makes
                // even harmonics; the loop's DC blocker removes the DC it leaves), then the
                // machine's 6 kHz roll-off.
                const float kBias = 0.08f, kOffset = 0.0798298f, kNorm = 1.0f / 0.9936276f;
                const float s = (mpc::dsp::fastTanh(x + kBias) - kOffset) * kNorm;
                Tape& t = tape[c];
                t.lp += tapeLpA * (s - t.lp);
                return t.lp;
            }
            case Character::LoFi:
            {
                // 300 Hz..4 kHz band, a little drive, then a 22 kHz sample-and-hold with
                // 12-bit steps.
                LoFi& l = lofi[c];
                const float band = l.lp.process(l.hp.process(x, mpc::dsp::SVF::Mode::Highpass),
                                                mpc::dsp::SVF::Mode::Lowpass);
                const float y = mpc::dsp::fastTanh(1.6f * band) * (1.0f / 1.45f);
                if (holdPhase == 0) l.held = std::floor(y * 2048.0f + 0.5f) * (1.0f / 2048.0f);
                return l.held;
            }
            case Character::Clean:
            default:
                return x;
        }
    }
};

} // namespace cryo

#endif // CRYO_DSP_H
