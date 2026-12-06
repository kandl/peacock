// helix_dsp.h - the building blocks of Helix's spiral shifter.
//
// SPDX-License-Identifier: MIT
//
// Everything here allocates only in prepare() and is safe on the audio thread otherwise.
//
//   Hilbert     the phase-difference network: two chains of first-order allpasses whose
//               phase responses stay 90 degrees apart across the audio band
//   Rotator     a quadrature oscillator built as a complex rotation (exact sine and cosine
//               with no per-sample transcendental and no table)
//   Ring        the loop's stereo delay memory with a Hermite fractional read
//   DelayGlide  the loop delay in samples: changes glide, they never jump
//   Biquad      one second-order section (and a high-pass designer), plus the loop's fixed
//               stop at the top of the band
//   LoopTone    that stop, the tilt filter and the DC blocker: everything in the loop's path
//   kneeClip    the soft clipper that bounds the loop
//
// Why a phase-difference network and not an FFT or an FIR Hilbert transformer: a single-sideband
// shifter needs the input split into two signals of equal magnitude and 90 degrees apart, and it
// needs it with almost no delay, because the whole thing sits inside a feedback loop whose delay
// can be half a millisecond. Allpass chains have magnitude 1 at every frequency by construction,
// so only their phase error matters, and 7 sections each already push the image sideband about
// 60 dB down (see the table in Helix.cpp's header).

#ifndef HELIX_DSP_H
#define HELIX_DSP_H

#include "dsp/math.h"

#include <cmath>
#include <cstdint>
#include <vector>

namespace helix {

// Smoothstep: a fade position with zero slope at both ends, so a fade never ends in a kink.
inline float smooth(float t) { return t * t * (3.0f - 2.0f * t); }

// sin(x * pi / 2) for x in [0, 1], within 1 %: the equal-power crossfade curve.
inline float sinQuarter(float x) { return x * (1.5707963f - x * x * 0.5707963f); }

// Transparent below 0.7, then bends smoothly (C1) towards +-0.97. This is the one thing that
// bounds the loop: at Feedback 100 % the loop gain is 0.97 and the shifter keeps moving energy
// around, so the loop settles against this knee instead of growing without limit. The ceiling
// sits below 1 so a saturated loop read through the fractional-delay interpolator cannot
// overshoot past full scale.
inline float kneeClip(float x)
{
    const float kKnee = 0.7f, kCeil = 0.97f;
    const float a = std::fabs(x);
    if (a <= kKnee) return x;
    const float y = kKnee + (kCeil - kKnee) * mpc::dsp::fastTanh((a - kKnee) * (1.0f / (kCeil - kKnee)));
    return x < 0.0f ? -y : y;
}

// ---------------------------------------------------------------------------------------------
// Hilbert: the phase-difference network.
//
// Each section is a first-order allpass H(z) = (a - z^-1) / (1 - a z^-1), run as
// y[n] = a * (x[n] + y[n-1]) - x[n-1]: one multiply, two adds, two state words.
//
// The two coefficient sets were fitted here (tools: the optimiser in this plugin's README) so
// that the phase difference between the chains stays within 0.14 degrees of 90 degrees from
// 25 Hz to 17.5 kHz. The chains are allpass, so their magnitudes match exactly and the phase
// error alone sets the image rejection: 20*log10(|tan(err/2)|), which is -58 dB at that error.
// ---------------------------------------------------------------------------------------------
constexpr int kHilbertSections = 7;

constexpr float kHilbertI[kHilbertSections] = {
    0.9958409765f, 0.9823867261f, 0.9368404603f, 0.7905334441f,
    0.4135529756f, -0.1967665097f, -0.8245208646f};
constexpr float kHilbertQ[kHilbertSections] = {
    0.9987937846f, 0.9910461900f, 0.9663647098f, 0.8834783444f,
    0.6385506489f, 0.1234224869f, -0.5114379311f};

class Hilbert
{
public:
    void reset()
    {
        for (int k = 0; k < kHilbertSections; ++k)
        {
            ix_[k] = iy_[k] = qx_[k] = qy_[k] = 0.0f;
        }
    }

    // inPhase and quadrature carry the same magnitude; quadrature lags inPhase by 90 degrees,
    // so (inPhase + j * quadrature) is the analytic signal of x.
    inline void process(float x, float& inPhase, float& quadrature)
    {
        float v = x;
        for (int k = 0; k < kHilbertSections; ++k)
        {
            const float y = kHilbertI[k] * (v + iy_[k]) - ix_[k];
            ix_[k] = v;
            iy_[k] = y;
            v = y;
        }
        inPhase = v;
        v = x;
        for (int k = 0; k < kHilbertSections; ++k)
        {
            const float y = kHilbertQ[k] * (v + qy_[k]) - qx_[k];
            qx_[k] = v;
            qy_[k] = y;
            v = y;
        }
        quadrature = v;
    }

private:
    float ix_[kHilbertSections] = {0}, iy_[kHilbertSections] = {0};
    float qx_[kHilbertSections] = {0}, qy_[kHilbertSections] = {0};
};

// ---------------------------------------------------------------------------------------------
// Rotator: the quadrature oscillator.
//
// A unit complex number multiplied by exp(j * w) once per sample. The phase is always
// continuous, so changing the rate (a Shift move, a tempo change, a Direction flip) can never
// click; only the speed of the sweep changes. One cheap Newton step per sample pulls the
// magnitude back to 1, so it never drifts over a long session.
// ---------------------------------------------------------------------------------------------
class Rotator
{
public:
    void reset(float phase = 0.0f)
    {
        re_ = std::cos(phase);
        im_ = std::sin(phase);
    }

    // Per block: radians per sample, signed (negative sweeps the other way).
    void setRate(double radiansPerSample)
    {
        c_ = (float)std::cos(radiansPerSample);
        s_ = (float)std::sin(radiansPerSample);
    }

    inline void step(float& cosOut, float& sinOut)
    {
        cosOut = re_;
        sinOut = im_;
        const float r = re_ * c_ - im_ * s_;
        const float i = re_ * s_ + im_ * c_;
        const float g = 1.5f - 0.5f * (r * r + i * i);   // Newton step towards |z| = 1
        re_ = r * g;
        im_ = i * g;
    }

private:
    float re_ = 1.0f, im_ = 0.0f, c_ = 1.0f, s_ = 0.0f;
};

// ---------------------------------------------------------------------------------------------
// Ring: the loop's stereo delay memory.
//
// `write` counts samples ever written; a buffer index is `pos & mask`. `validFrom` makes a clear
// free: positions before it read as silence, so a program change empties the delay without
// touching half a megabyte on the audio thread.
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
    void put(int c, float v) { ch[c][(size_t)(write & mask)] = v; }

    // 4-point, 3rd-order Hermite. At a whole number of samples it returns that sample exactly,
    // which is why DelayGlide lands on whole samples: a loop at Feedback 100 % then loses no
    // top end to repeated interpolation.
    float read(int c, double delay) const
    {
        const int di = (int)delay;
        const float f = 1.0f - (float)(delay - (double)di);
        const int64_t base = write - di - 1;
        float x[4];
        for (int k = 0; k < 4; ++k) x[k] = at(c, base - 1 + k);
        const float c1 = 0.5f * (x[2] - x[0]);
        const float c2 = x[0] - 2.5f * x[1] + 2.0f * x[2] - 0.5f * x[3];
        const float c3 = 0.5f * (x[3] - x[0]) + 1.5f * (x[1] - x[2]);
        return ((c3 * f + c2) * f + c1) * f + x[1];
    }
};

// ---------------------------------------------------------------------------------------------
// DelayGlide: the loop delay in samples.
//
//   Gliding   a change of at most kJumpRatio of the current delay (a slow turn of the knob)
//             moves the read position through two one-poles in series, so both the position and
//             its velocity stay continuous: the loop bends in pitch like a tape machine
//             changing speed.
//   Jumping   a bigger change snaps to the new delay and the caller crossfades the read at
//             `from` into the read at the new delay over 30 ms. Gliding a 1 s delay down to
//             6 ms would otherwise drag the read head through the buffer at five times speed,
//             which is a 2.3-octave swoop and measured as a click; the crossfade just lands on
//             the new delay. Targets while jumping wait for the jump to finish.
//
// Targets are whole samples, because Ring::read is exact there (see its comment).
// ---------------------------------------------------------------------------------------------
struct DelayGlide
{
    static constexpr double kJumpRatio = 0.15;
    double v1 = 0.0, v2 = 0.0, target = 0.0, from = 0.0, c = 0.0, lo = 4.0, hi = 44100.0;
    int jumpLeft = 0, jumpLen = 1;

    void prepare(double sampleRate, double minSamples, double maxSamples)
    {
        c = 1.0 - std::exp(-1.0 / (0.06 * sampleRate));
        jumpLen = (int)(0.03 * sampleRate);
        lo = minSamples;
        hi = maxSamples;
    }
    void snap(double v) { target = v1 = v2 = from = clampValue(v); jumpLeft = 0; }
    double current() const { return v2; }

    // Per block.
    void setTarget(double v)
    {
        if (jumpLeft > 0) return;
        const double t = clampValue(std::floor(v + 0.5));
        target = t;
        if (std::fabs(t - v2) > kJumpRatio * v2)
        {
            from = v2;
            v1 = v2 = t;
            jumpLeft = jumpLen;
        }
    }
    // Per sample: the new delay. While jumping, the caller reads at both `from` and the returned
    // delay and mixes them with these equal-power weights (old 1 -> 0, new 0 -> 1, exact on the
    // last sample). Otherwise oldWeight = 0 and newWeight = 1.
    inline double next(float& oldWeight, float& newWeight)
    {
        v1 += c * (target - v1);
        v2 += c * (v1 - v2);
        if (std::fabs(target - v2) < 1.0e-4) { v1 = v2 = target; }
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
    double clampValue(double v) const { return v < lo ? lo : (v > hi ? hi : v); }
};

// ---------------------------------------------------------------------------------------------
// Biquad: one second-order section, transposed direct form 2, a0 normalised to 1.
// ---------------------------------------------------------------------------------------------
struct Biquad
{
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float s1 = 0.0f, s2 = 0.0f;

    void reset() { s1 = s2 = 0.0f; }
    // A Butterworth (Q 0.707) high pass, bilinear transform with the corner prewarped.
    void setHighPass(float hz, double sampleRate)
    {
        const double w = 2.0 * 3.14159265358979 * (double)hz / sampleRate;
        const double c = std::cos(w), alpha = std::sin(w) / (2.0 * 0.70710678118654752);
        const double a0 = 1.0 + alpha;
        b0 = b2 = (float)((1.0 + c) * 0.5 / a0);
        b1 = (float)(-(1.0 + c) / a0);
        a1 = (float)(-2.0 * c / a0);
        a2 = (float)((1.0 - alpha) / a0);
    }
    inline float process(float x)
    {
        const float y = b0 * x + s1;
        s1 = b1 * x - a1 * y + s2;
        s2 = b2 * x - a2 * y;
        return y;
    }
};

// A 4th-order Chebyshev type II low pass with its stopband starting at 0.907 of Nyquist and
// 25 dB of rejection: 20 kHz at 44.1 kHz. Designed normalised to Nyquist, so these coefficients
// hold at any sample rate (the problem they solve scales with Nyquist too).
//
// Why the loop needs it. A frequency shifter marches content out of both ends of the spectrum.
// At the bottom the DC blocker catches it. At the top, content shifted past Nyquist folds back
// and gets shifted up again, so with Direction Up and high feedback it bounces at the top of the
// band and piles up: measured at -32 dBFS of 21.5 kHz and above with Feedback 95 % before this
// filter went in, and nothing in the loop attenuated it. With it, anything that reaches 20 kHz
// loses 25 dB per pass and dies there instead. The cost in the musical band is 0.003 dB at
// worst from 20 Hz to 16 kHz, which matters because the loop can go round 167 times a second.
constexpr float kTopStop[2][5] = {
    {0.679494699429f, 1.350405439979f, 0.679494699429f, 1.497355266782f, 0.575719573733f},
    {1.000000000000f, 1.927476247496f, 1.000000000000f, 1.660706534681f, 0.801976421923f}};

// ---------------------------------------------------------------------------------------------
// LoopTone: the colour of every pass round the loop, and the band it is allowed to use.
//
// Tone < 0 is a one-pole low pass sliding from 20 kHz down to 1.2 kHz (darker with every pass);
// Tone > 0 is a one-pole high pass sliding from 2 Hz up to 1 kHz (thinner with every pass). At
// Tone 0 the low pass is out of circuit and the high pass sits at 2 Hz, so Feedback 100 % keeps
// its low end.
//
// The DC blocker is always in circuit, at 2 Hz. A frequency shifter turns DC into a tone at the
// shift frequency, and content pushed below 0 Hz folds back up, so without it a loop at high
// feedback slowly fills up with subsonic energy. At 2 Hz a 30 Hz tone loses 0.02 dB per pass.
// kTopStop does the same job at the other end of the band.
// ---------------------------------------------------------------------------------------------
struct LoopTone
{
    float lpA = 1.0f, hpA = 0.0f, lp = 0.0f, hp = 0.0f;
    // While Tone moves, lpA and hpA ramp to the block's values over the block, rampLeft samples
    // to go: stepped once per block, a quick turn of Tone clicked at every block boundary.
    float lpTo = 1.0f, hpTo = 0.0f, lpStep = 0.0f, hpStep = 0.0f;
    int rampLeft = 0;
    float dcR = 0.99972f, dcX = 0.0f, dcY = 0.0f;
    Biquad top[2];

    void prepare(double sampleRate)
    {
        dcR = 1.0f - 2.0f * mpc::dsp::kPi * 2.0f / (float)sampleRate;
        for (int k = 0; k < 2; ++k)
        {
            top[k].b0 = kTopStop[k][0];
            top[k].b1 = kTopStop[k][1];
            top[k].b2 = kTopStop[k][2];
            top[k].a1 = kTopStop[k][3];
            top[k].a2 = kTopStop[k][4];
        }
        reset();
    }
    void reset()
    {
        lp = hp = dcX = dcY = 0.0f;
        top[0].reset();
        top[1].reset();
    }

    // Per block, with the block's length; tone is -1..1. numFrames 0 sets the coefficients at once.
    void setTilt(float tone, double sampleRate, int numFrames)
    {
        // At Tone >= 0 the low pass is bypassed outright rather than parked at 20 kHz: a one-pole
        // even that high costs 1 dB at 10 kHz per pass, which a loop going round 167 times a
        // second would turn into a dark loop within a second.
        lpTo = tone < 0.0f ? onePole(20000.0f * std::pow(1200.0f / 20000.0f, -tone), sampleRate) : 1.0f;
        // The high pass never switches off, it only walks down to 2 Hz, where it is transparent
        // for audio and the DC blocker behind it does the same job anyway. Switching it off would
        // freeze its state at whatever it held and then subtract that frozen value from every
        // sample for as long as Tone stayed at or below 0.
        const float hpHz = tone > 0.0f ? 1000.0f * tone * tone : 0.0f;
        hpTo = onePole(hpHz > 2.0f ? hpHz : 2.0f, sampleRate);
        if (numFrames <= 0 || (lpTo == lpA && hpTo == hpA))
        {
            lpA = lpTo;
            hpA = hpTo;
            rampLeft = 0;
            return;
        }
        lpStep = (lpTo - lpA) / (float)numFrames;
        hpStep = (hpTo - hpA) / (float)numFrames;
        rampLeft = numFrames;
    }

    inline float process(float x)
    {
        if (rampLeft > 0)
        {
            lpA += lpStep;
            hpA += hpStep;
            if (--rampLeft == 0)
            {
                lpA = lpTo;
                hpA = hpTo;
            }
        }
        lp += lpA * (top[1].process(top[0].process(x)) - lp);
        float y = lp;
        hp += hpA * (y - hp);
        y -= hp;
        const float blocked = y - dcX + dcR * dcY;
        dcX = y;
        dcY = blocked;
        return blocked;
    }

    static float onePole(float hz, double sampleRate)
    {
        const float a = 1.0f - std::exp(-2.0f * mpc::dsp::kPi * hz / (float)sampleRate);
        return a > 1.0f ? 1.0f : a;
    }
};

} // namespace helix

#endif // HELIX_DSP_H
