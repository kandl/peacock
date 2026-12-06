// relic_dsp.h - the tape loop and what happens to it on every pass.
//
// SPDX-License-Identifier: MIT
//
// The domain is one physical thing: a tape moving under a record head and a play head.
//
//   Tape          stereo memory indexed by absolute tape position (cells). The tape moves at
//                 the transport speed (cells per output sample); the record head writes every
//                 cell it crosses, the play head reads one loop length behind it. A clear is free
//                 (positions before `validFrom` read as silence).
//   LoopLength    the loop length in cells: small changes glide (the repeats bend like a tape
//                 changing speed), large ones crossfade between the old and the new read.
//   Spots         the dropouts: places on the loop (a phase 0..1) where the oxide has flaked.
//                 Every pass through a spot loses a little more, so it thins, then vanishes, and
//                 stays at the same place on the tape.
//   Capture       the one-loop recording: Armed waits for input, Recording replaces the loop
//                 for one length plus its seam, then the Record mode takes over again.
//   ReverseHeads  the play head read backwards one loop at a time, crossfaded at every chunk.
//   Wobble        wow and flutter of the transport: slow random drift plus the capstan's
//                 faster, nearly periodic flutter.
//
// Shared with Loom (plugins/Loom/src/Engines.h, LoomDsp.h): tapeSat, the dropout spot shape and
// its per-pass growth, random01/randomBi. Shared with Cryo (plugins/Cryo/src/cryo_dsp.h): the
// Hermite ring with a free clear, DelayTime (here LoopLength), Allpass, kneeClip, smooth and
// sinQuarter. They are copied here, not included, so neither plugin changes.

#ifndef RELIC_DSP_H
#define RELIC_DSP_H

#include "../../../shared/peacock/analog.h"

#include "dsp/math.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace relic {

constexpr float kPi = 3.14159265f;

// sin(x * pi / 2) for x in [0, 1], within 1 %: the equal-power crossfade curve.
inline float sinQuarter(float x) { return x * (1.5707963f - x * x * 0.5707963f); }

// Smoothstep: every fade runs its position through this, so no fade starts or stops on a kink.
inline float smooth(float t) { return t * t * (3.0f - 2.0f * t); }

// Transparent below 0.7, then bends smoothly towards +-0.97: the loop's safety, which no setting
// can get past (Hermite reads of a clipped loop overshoot by about 1 %).
inline float kneeClip(float x)
{
    const float kKnee = 0.7f, kCeil = 0.97f;
    const float a = std::fabs(x);
    if (a <= kKnee) return x;
    const float y = kKnee + (kCeil - kKnee) * mpc::dsp::fastTanh((a - kKnee) * (1.0f / (kCeil - kKnee)));
    return x < 0.0f ? -y : y;
}

// Loom's tape curve: a cubic that flattens at +-1.5 (odd, so it adds no DC). Branch free.
inline float tapeSat(float x)
{
    x = x > 1.5f ? 1.5f : (x < -1.5f ? -1.5f : x);
    return x - (4.0f / 27.0f) * x * x * x;
}

inline uint32_t nextRandom(uint32_t& s)
{
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}
inline float random01(uint32_t& s) { return (float)(nextRandom(s) >> 8) * (1.0f / 16777216.0f); }
inline float randomBi(uint32_t& s) { return 2.0f * random01(s) - 1.0f; }

// floor() for doubles of modest size without a libm call (ARMv7 has no rounding instruction).
inline int64_t floorI(double x)
{
    const int64_t i = (int64_t)x;
    return x < (double)i ? i - 1 : i;
}

inline float hermite(const float* x, float f)
{
    const float c1 = 0.5f * (x[2] - x[0]);
    const float c2 = x[0] - 2.5f * x[1] + 2.0f * x[2] - 0.5f * x[3];
    const float c3 = 0.5f * (x[3] - x[0]) + 1.5f * (x[1] - x[2]);
    return ((c3 * f + c2) * f + c1) * f + x[1];
}

// ---------------------------------------------------------------------------------------------
// Tape: stereo cells at absolute positions. A position only grows; its slot is `pos & mask`.
// ---------------------------------------------------------------------------------------------
struct Tape
{
    std::vector<float> cells;        // interleaved: left, right
    int64_t mask = 0;
    int64_t validFrom = 0;

    void prepare(int64_t capacityPow2)
    {
        cells.assign((size_t)(2 * capacityPow2), 0.0f);
        mask = capacityPow2 - 1;
        validFrom = 0;
    }
    int64_t capacity() const { return mask + 1; }
    void clear(int64_t from) { validFrom = from; }

    void put(int64_t p, float l, float r)
    {
        float* d = &cells[(size_t)(2 * (p & mask))];
        d[0] = l;
        d[1] = r;
    }
    // One whole cell.
    void read(int64_t p, float out[2]) const
    {
        if (p < validFrom) { out[0] = out[1] = 0.0f; return; }
        const float* d = &cells[(size_t)(2 * (p & mask))];
        out[0] = d[0];
        out[1] = d[1];
    }
    // Hermite read of both channels at a fractional position (reads floor(pos)-1 .. +2).
    void read(double pos, float out[2]) const
    {
        const int64_t b = floorI(pos);
        const float f = (float)(pos - (double)b);
        float a[4], c[4];
        for (int k = 0; k < 4; ++k)
        {
            const int64_t p = b - 1 + k;
            const bool ok = p >= validFrom;
            const float* d = &cells[(size_t)(2 * (p & mask))];
            a[k] = ok ? d[0] : 0.0f;
            c[k] = ok ? d[1] : 0.0f;
        }
        out[0] = hermite(a, f);
        out[1] = hermite(c, f);
    }
};

// ---------------------------------------------------------------------------------------------
// LoopLength: the loop in cells (Cryo's DelayTime).
//
//   Gliding   a change of at most kJumpRatio (a tempo change, a slow turn of Time) moves through
//             two 120 ms one-poles and lands exactly on the target: the repeats bend in pitch,
//             like a tape machine changing speed, and the loop ends on a whole cell.
//   Jumping   a larger change (a Length step) snaps, and the caller crossfades the read at
//             `from` into the read at the new length over 30 ms. Targets wait for the jump.
// ---------------------------------------------------------------------------------------------
struct LoopLength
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
    bool jumping() const { return jumpLeft > 0; }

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

    // Per sample. While jumping the caller reads at `from` and at the new length and mixes them
    // with these equal-power weights; otherwise oldWeight = 0 and newWeight = 1.
    double next(float& oldWeight, float& newWeight)
    {
        if (v2 != target)
        {
            v1 += c * (target - v1);
            v2 += c * (v1 - v2);
            if (std::fabs(v2 - target) < 1.0e-3 && std::fabs(v1 - target) < 1.0e-3) v1 = v2 = target;
        }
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
// Allpass: Schroeder allpass, delay fixed at prepare, gain per call (Cryo's). Smear runs two per
// channel on everything the loop carries round; with gain 0 they are a pure delay, which the
// loop's read position takes off so the loop keeps its length.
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
    // What the line holds as if it had been fed `x` k calls ago with gain 0 (k = 1..delay).
    void prime(int k, float x) { buf[(size_t)((pos - k) & mask)] = x; }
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
// Spots: the dropouts. A spot sits at a loop phase and takes `depth` off its centre on every
// pass, so what is there thins pass by pass and then is gone. The shape is a smoothstep bump
// (Loom's raised cosine without the cosine). New spots fade in, and Restore fades them all out,
// over 30 ms, so a spot appearing under the record head never writes a step into the tape.
// ---------------------------------------------------------------------------------------------
struct Spots
{
    static constexpr int kMax = 6;
    struct Spot
    {
        float at = 0.0f;         // loop phase of the centre
        float half = 0.0f;       // half width, loop phase
        float depth = 0.0f;      // fraction lost at the centre on each pass
        float fade = 0.0f;       // 0..1, how much of the spot is there
    };
    Spot s[kMax];
    int n = 0;
    bool clearing = false;
    float fadePerSample = 1.0f / 1323.0f;

    void prepare(double sampleRate) { fadePerSample = 1.0f / (0.03f * (float)sampleRate); }
    void reset() { n = 0; clearing = false; }
    void restore() { if (n > 0) clearing = true; }

    void add(float at, float half, float depth)
    {
        if (n >= kMax || clearing) return;
        s[n++] = {at, half, depth, 0.0f};
    }

    // Per block: the fades move.
    void advance(int frames)
    {
        const float step = fadePerSample * (float)frames;
        bool gone = true;
        for (int k = 0; k < n; ++k)
        {
            Spot& p = s[k];
            p.fade = clearing ? std::fmax(0.0f, p.fade - step) : std::fmin(1.0f, p.fade + step);
            gone = gone && p.fade <= 0.0f;
        }
        if (clearing && gone)
        {
            n = 0;
            clearing = false;
        }
    }

    // What is left of the signal at loop phase `phase` after one pass (1 away from every spot).
    float gain(double phase) const
    {
        float g = 1.0f;
        for (int k = 0; k < n; ++k)
        {
            const Spot& p = s[k];
            float d = std::fabs((float)phase - p.at);
            if (d > 0.5f) d = 1.0f - d;
            if (d < p.half) g *= 1.0f - p.depth * p.fade * (1.0f - smooth(d / p.half));
        }
        return g;
    }
};

// ---------------------------------------------------------------------------------------------
// Capture: one loop recorded over what is on the tape, then the Record mode takes over again.
//
//   Idle --arm()--> Armed --input above the threshold--> Recording --L + 2h cells--> Idle
//
// `blend` (0..1, smoothstepped by the caller) moves the record and keep gains from the mode's
// towards pure recording (keep 0, record 1) over h samples. The first h cells of a capture are
// the crossfade from the old loop; recording runs on h cells past one length into the start
// again, so when blend falls back to 0 over the next h cells it crossfades the input's tail
// into the copy of what was recorded first. The seam is baked into the tape, smooth on both
// sides, and the loop plays back without a click on every pass.
// ---------------------------------------------------------------------------------------------
struct Capture
{
    enum class State { Idle, Armed, Recording };
    State state = State::Idle;
    double cells = 0.0;          // cells recorded so far
    float blend = 0.0f, step = 1.0f / 441.0f;
    int h = 441;

    void prepare(double sampleRate)
    {
        h = (int)(0.01 * sampleRate);
        step = 1.0f / (float)h;
    }
    void reset() { state = State::Idle; cells = 0.0; blend = 0.0f; }
    void arm() { state = State::Armed; }
    void cancel() { if (state == State::Armed) state = State::Idle; }
    bool recording() const { return state == State::Recording; }
    bool armed() const { return state == State::Armed; }

    // Per sample, before the cells: an armed capture starts on input above the threshold.
    void listen(float inputPeak, float threshold)
    {
        if (state == State::Armed && inputPeak > threshold)
        {
            state = State::Recording;
            cells = 0.0;
        }
    }
    // Per sample: how far towards pure recording the gains are, 0..1 (already smoothstepped).
    float advance()
    {
        blend += state == State::Recording ? step : -step;
        blend = blend < 0.0f ? 0.0f : (blend > 1.0f ? 1.0f : blend);
        return smooth(blend);
    }
    // Per cell written. loopCells: the loop length now.
    void onCell(double loopCells)
    {
        if (state != State::Recording) return;
        cells += 1.0;
        if (cells >= loopCells + 2.0 * (double)h) state = State::Idle;
    }
};

// ---------------------------------------------------------------------------------------------
// ReverseHeads: the play head reads backwards, one loop at a time. A chunk starts at the newest
// cell and runs back through one loop length at the tape speed while the tape moves on by the
// same length; then the next chunk starts at the newest cell again. Chunk edges crossfade over
// 5 ms (equal power), and Reverse on or off crossfades with the forward head over 20 ms.
// ---------------------------------------------------------------------------------------------
struct ReverseHeads
{
    static constexpr double kGap = 4.0;   // cells between the newest written cell and the head
    struct Head
    {
        double start = 0.0, len = 1.0;     // the chunk is [start - len, start), read backwards
        double pos(double phi) const { return start - kGap - (phi - start); }
    };
    Head cur, prev;
    int xfLeft = 0, xfLen = 1, maxXf = 220;
    bool want = false, on = false;
    float mix = 0.0f, mixStep = 1.0f / 882.0f;

    void prepare(double sampleRate)
    {
        maxXf = (int)(0.005 * sampleRate);
        mixStep = 1.0f / (0.02f * (float)sampleRate);
        reset();
    }
    void reset() { on = false; want = false; mix = 0.0f; xfLeft = 0; }

    // Per block.
    void setWanted(bool w, double phi, double loopCells)
    {
        want = w;
        if (want && !on)
        {
            on = true;
            cur.start = phi;
            cur.len = loopCells;
            xfLeft = 0;
        }
    }

    // The position the reverse head reads now (for the visualiser).
    double position(double phi) const { return cur.pos(phi); }

    // Per sample: io holds the forward read and becomes the mix of forward and reverse.
    void process(const Tape& tape, double phi, double loopCells, float io[2])
    {
        if (!on) return;
        if (phi - cur.start >= cur.len && xfLeft == 0)
        {
            prev = cur;
            cur.start = phi;
            cur.len = loopCells;
            xfLen = xfLeft = (int)std::fmin((double)maxXf, 0.5 * loopCells);
            if (xfLen < 1) xfLen = xfLeft = 1;
        }
        float r[2];
        tape.read(cur.pos(phi), r);
        if (xfLeft > 0)
        {
            const float t = smooth((float)(xfLen - xfLeft + 1) / (float)xfLen);
            const float gin = sinQuarter(t), gout = sinQuarter(1.0f - t);
            float q[2];
            tape.read(prev.pos(phi), q);
            r[0] = r[0] * gin + q[0] * gout;
            r[1] = r[1] * gin + q[1] * gout;
            --xfLeft;
        }
        mix += want ? mixStep : -mixStep;
        mix = mix < 0.0f ? 0.0f : (mix > 1.0f ? 1.0f : mix);
        const float m = smooth(mix);
        const float gr = sinQuarter(m), gf = sinQuarter(1.0f - m);
        io[0] = io[0] * gf + r[0] * gr;
        io[1] = io[1] * gf + r[1] * gr;
        if (!want && mix <= 0.0f) on = false;
    }
};

// ---------------------------------------------------------------------------------------------
// Wobble: the transport's speed error, as a fraction of the speed. Wow is the slow, aperiodic
// wander of a stretched belt (peacock::analog::Drift at Wow Rate, its restless part at seven
// times that) with a little of the reel's once-round sine; flutter is the capstan: a sine at
// Flutter Rate whose phase and depth a faster drift pulls about. Updated every kStep samples
// and ramped in between, so the speed never steps.
// ---------------------------------------------------------------------------------------------
struct Wobble
{
    static constexpr int kStep = 16;
    peacock::analog::Drift<float> wow, flut;
    float wowPh = 0.0f, flutPh = 0.0f;
    float wowHz = -1.0f, flutHz = -1.0f;
    float now = 0.0f, inc = 0.0f;
    int left = 0;
    float sr = 44100.0f;

    void prepare(double sampleRate, uint32_t seed)
    {
        sr = (float)sampleRate;
        wow.seed(0, seed);
        flut.seed(0, seed * 7919u + 13u);
        wowHz = flutHz = -1.0f;
        now = inc = 0.0f;
        left = 0;
        wowPh = 0.13f;
        flutPh = 0.61f;
    }
    void setRates(float wowRate, float flutRate)
    {
        const float upd = sr / (float)kStep;
        if (wowRate != wowHz) { wowHz = wowRate; wow.setRate(wowRate, upd); }
        if (flutRate != flutHz) { flutHz = flutRate; flut.setRate(0.25f * flutRate, upd); }
    }
    static float sine01(float p)   // sin(2 pi p), p in [0, 1) (Loom's refined parabola)
    {
        const float t = p < 0.5f ? p : p - 1.0f;
        const float par = 8.0f * t - 16.0f * t * (t < 0.0f ? -t : t);
        return 0.775f * par + 0.225f * par * (par < 0.0f ? -par : par);
    }
    // Per sample. wowDepth, flutDepth: peak speed error as a fraction (0.03 = 3 %).
    float next(float wowDepth, float flutDepth)
    {
        if (left == 0)
        {
            const float dt = (float)kStep / sr;
            wowPh += wowHz * dt;
            wowPh -= (float)(int)wowPh;
            const float fd = flut.next();
            flutPh += flutHz * dt * (1.0f + 0.15f * fd);
            flutPh -= (float)(int)flutPh;
            const float w = 0.85f * wow.next() + 0.3f * sine01(wowPh);
            const float f = (0.8f + 0.2f * fd) * sine01(flutPh) + 0.25f * fd;
            const float target = wowDepth * w + flutDepth * f;
            inc = (target - now) / (float)kStep;
            left = kStep;
        }
        now += inc;
        --left;
        return now;
    }
};

} // namespace relic

#endif // RELIC_DSP_H
