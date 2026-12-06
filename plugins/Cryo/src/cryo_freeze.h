// cryo_freeze.h - Cryo's stateful readers: the freeze machine with its loop player, and the
// reverse-delay chunk reader.
//
// SPDX-License-Identifier: MIT
//
// Positions: the Ring counts samples ever written (`Ring::write`). Every head below stores an
// absolute position or a position relative to a fixed absolute anchor, so the ring's masking
// never leaks into the logic.
//
// ---------------------------------------------------------------------------------------------
// Freeze state machine (FreezeMachine)
//
//   g = the loop's share of the wet signal, ramping over 20 ms (read through smooth(): every
//   fade in this file uses the S curve, so no fade starts or ends with a kink).
//
//   Live --Freeze on: capture--> FadingIntoFreeze --g reaches 1: writes pause--> Frozen
//     ^                             |      ^                                        |
//     |                     Freeze off      Freeze on (same loop, no new capture)   Freeze off:
//     |                             v      |                                        rewind + blend
//     +--g reaches 0, loop stops-- FadingOutOfFreeze <---------------------------------+
//
//   Capture: the loop ends at the write head (loopEnd) and is one delay period long, so it
//   holds exactly what the delay was about to play. The loop head starts where the live read
//   head is, so at Speed 1x and Slice 1/1 freezing is seamless.
//   FadingIntoFreeze keeps writing for the 20 ms fade (the "continuation" past loopEnd).
//   Frozen: nothing is written and the live path is paused (write head, read heads, effects).
//   Leaving Frozen rewinds the write head by up to 20 ms (never before loopEnd) and rewrites
//   that stretch as an equal-power blend from the old continuation into fresh audio, so the
//   seam where writing paused never reaches the read head as a step. The write path's own
//   memories (diffusers, filters, shifter) are restarted from silence with their input faded
//   in, because they still hold audio from before the pause.
//
// Loop player (LoopPlayer), inside the machine while it is not Live:
//
//   geometry   loop = [loopEnd - len, loopEnd), slice = [loop start, loop start + slice)
//   heads      `main` plays; `old` only exists during a crossfade and fades out
//   pass       [passLo, passHi] offsets where the current pass ends (normally [0, slice])
//
//   Events, taken only when no crossfade is running (a crossfade lasts at most 8 ms):
//     Speed changed            old = main, main keeps its position with the new rate (amplitude fade)
//     forward pass end         main reaches passHi - fade: old plays on to passHi while the new
//                              main pre-rolls from just before the slice start and reaches it at
//                              full gain (the slice's first transient is never faded)
//     reverse pass end         main reaches passLo: old plays on into older audio while the new
//                              main starts at the top of the slice
//   Geometry requests (per block): Slice grows apply at once (the pass just gets longer, no
//   jump). Slice shrinks move the pass end to the next grid line of the new slice, so the
//   stutter stays in time and starts within one new slice. Loop length changes (Division,
//   Time or tempo while frozen) apply at the next pass end.
//
// ---------------------------------------------------------------------------------------------
// Reverse reader (ReverseReader)
//
//   A chunk is one delay period of written audio, [start - len, start), played backwards
//   (start - 1 - elapsed) while the writer moves through the next period. When a chunk ends
//   the next one starts at the write head; `prev` keeps reading backwards into older audio and
//   fades out over 5 ms while `cur` fades in. `mix` crossfades forward <-> reversed reading
//   over 20 ms when Reverse is toggled; the reader idles once the forward side owns it fully.
// ---------------------------------------------------------------------------------------------

#ifndef CRYO_FREEZE_H
#define CRYO_FREEZE_H

#include "cryo_dsp.h"

#include <cmath>
#include <cstdint>

namespace cryo {

struct LoopPlayer
{
    struct Head
    {
        double rel = 0.0;    // position relative to `end` (negative = inside the loop)
        float rate = 1.0f;   // samples per output sample, negative plays backwards
    };

    int64_t end = 0;
    int len = 1, slice = 1;
    int nextLen = 1, nextSlice = 1;
    double passLo = 0.0, passHi = 1.0;
    Head main, old;
    float wantRate = 1.0f;
    int xfLeft = 0, xfLen = 1;
    bool xfPower = true;
    int maxXf = 353;

    void prepare(double sampleRate) { maxXf = (int)(0.008 * sampleRate); }

    double offset(const Head& h) const { return h.rel + (double)len; }
    float position01() const
    {
        const float p = (float)(offset(main) / (double)len);
        return p < 0.0f ? 0.0f : (p > 1.0f ? 1.0f : p);
    }

    void start(int64_t loopEnd, int loopLen, int sliceLen, float rate, double startRel)
    {
        end = loopEnd;
        len = nextLen = loopLen;
        slice = nextSlice = clampSlice(sliceLen, loopLen);
        passLo = 0.0;
        passHi = (double)slice;
        wantRate = rate;
        main.rate = rate;
        xfLeft = 0;
        if (rate < 0.0f)
        {
            main.rel = (double)(slice - len);   // reverse starts at the top of the slice
        }
        else
        {
            double off = startRel + (double)len;
            if (off < 0.0 || off >= passHi - fadeFor(slice, rate) * rate) off = 0.0;
            main.rel = off - (double)len;
        }
    }

    // Per block: the geometry and rate the parameters ask for.
    void setTargets(int loopLen, int sliceLen, float rate)
    {
        wantRate = rate;
        sliceLen = clampSlice(sliceLen, loopLen);
        if (loopLen == nextLen && sliceLen == nextSlice) return;
        nextLen = loopLen;
        nextSlice = sliceLen;
        if (loopLen != len) return;   // a new length waits for the end of this pass
        if (sliceLen >= slice)
        {
            slice = sliceLen;          // grow (or undo a pending shrink): just play further
            passLo = 0.0;
            passHi = (double)slice;
            return;
        }
        // Shrink: end this pass on the next grid line of the new slice.
        const double s = (double)sliceLen, off = offset(main);
        if (main.rate > 0.0f)
        {
            const double margin = fadeFor(slice, main.rate) * main.rate;
            const double k = std::floor((off + margin) / s) + 1.0;
            passHi = std::fmin((double)slice, k * s);
            passLo = 0.0;
        }
        else
        {
            const double k = std::floor(off / s);
            passLo = std::fmax(0.0, k * s);
            passHi = (double)slice;
        }
    }

    // Per sample. `limitRel` is the newest readable position relative to `end`.
    void process(const Ring& ring, double limitRel, float out[2])
    {
        read(ring, main, limitRel, out);
        if (xfLeft > 0)
        {
            float b[2];
            read(ring, old, limitRel, b);
            const float t = smooth((float)(xfLen - xfLeft + 1) / (float)xfLen);   // 1 on the last fade sample
            const float gin = xfPower ? sinQuarter(t) : t;
            const float gout = xfPower ? sinQuarter(1.0f - t) : 1.0f - t;
            out[0] = out[0] * gin + b[0] * gout;
            out[1] = out[1] * gin + b[1] * gout;
            old.rel += (double)old.rate;
            --xfLeft;
        }
        main.rel += (double)main.rate;
        if (xfLeft == 0) takeEvents();
    }

private:
    static int clampSlice(int sliceLen, int loopLen)
    {
        if (sliceLen > loopLen) sliceLen = loopLen;
        return sliceLen < 16 ? 16 : sliceLen;
    }
    int fadeFor(int sliceLen, float rate) const
    {
        int n = (int)((float)sliceLen / (2.0f * std::fabs(rate)));
        if (n > maxXf) n = maxXf;
        return n < 2 ? 2 : n;
    }
    void startFade(int n, bool power) { xfLen = xfLeft = n; xfPower = power; }
    void applyGeometry()
    {
        len = nextLen;
        slice = clampSlice(nextSlice, len);
        passLo = 0.0;
        passHi = (double)slice;
    }

    void takeEvents()
    {
        if (wantRate != main.rate)
        {
            old = main;
            main.rate = wantRate;
            startFade(fadeFor(slice, wantRate), false);
            return;
        }
        const double off = offset(main);
        if (main.rate > 0.0f)
        {
            const int n = fadeFor(slice, main.rate);
            if (off < passHi - (double)n * main.rate) return;
            old = main;
            applyGeometry();
            main.rel = -(double)len - (double)n * main.rate;   // pre-roll into the slice start
            startFade(n, true);
        }
        else
        {
            if (off > passLo) return;
            const double overshoot = off - passLo;
            old = main;
            applyGeometry();
            main.rel = (double)(slice - len) + overshoot;      // top of the slice
            startFade(fadeFor(slice, main.rate), true);
        }
    }

    void read(const Ring& ring, const Head& h, double limitRel, float out[2]) const
    {
        const double rel = h.rel < limitRel ? h.rel : limitRel;
        const int i = floorInt(rel);
        const float f = (float)(rel - (double)i);
        const int64_t base = end + i;
        if (std::fabs(h.rate) > 1.5f)
        {
            // Double speed: a [1 2 1]/4 smoothing before linear interpolation keeps the octave
            // jump from folding the top octave back down as aliasing.
            float a[4], b[4];
            for (int k = 0; k < 4; ++k) { a[k] = ring.at(0, base - 1 + k); b[k] = ring.at(1, base - 1 + k); }
            out[0] = smooth2x(a, f);
            out[1] = smooth2x(b, f);
        }
        else
        {
            ring.hermite2(base, f, out[0], out[1]);
        }
    }
    static float smooth2x(const float* x, float f)
    {
        const float s0 = 0.25f * x[0] + 0.5f * x[1] + 0.25f * x[2];
        const float s1 = 0.25f * x[1] + 0.5f * x[2] + 0.25f * x[3];
        return s0 + (s1 - s0) * f;
    }
};

enum class FreezeState { Live, FadingIntoFreeze, Frozen, FadingOutOfFreeze };

struct FreezeMachine
{
    FreezeState state = FreezeState::Live;
    float g = 0.0f, step = 0.0f;
    int fadeLen = 882;
    int64_t pausedAt = 0;
    int blendLeft = 0, blendLen = 1;
    int rewind = 0;
    LoopPlayer loop;

    struct Capture
    {
        int len, slice;      // samples
        float rate;
        double liveRel;      // the live read head relative to the write head (negative)
    };

    void prepare(double sampleRate)
    {
        fadeLen = (int)(0.02 * sampleRate);
        step = 1.0f / (float)fadeLen;
        loop.prepare(sampleRate);
        reset();
    }
    void reset() { state = FreezeState::Live; g = 0.0f; blendLeft = 0; }

    bool liveRuns() const { return state != FreezeState::Frozen; }
    bool loopRuns() const { return state != FreezeState::Live; }

    enum class Transition { None, Captured, Resumed };

    // Block rate, from the Freeze parameter. On Resumed the write head has moved back by
    // `rewind` samples; the caller moves its other absolute-position readers with it and
    // restarts the write path (its filters still hold audio from before the pause).
    Transition request(bool on, Ring& ring, const Capture& cap)
    {
        switch (state)
        {
            case FreezeState::Live:
                if (!on) return Transition::None;
                loop.start(ring.write, cap.len, cap.slice, cap.rate, cap.liveRel);
                state = FreezeState::FadingIntoFreeze;
                return Transition::Captured;
            case FreezeState::FadingIntoFreeze:
                if (!on) state = FreezeState::FadingOutOfFreeze;
                return Transition::None;
            case FreezeState::Frozen:
            {
                if (on) return Transition::None;
                int64_t back = pausedAt - loop.end;
                if (back > fadeLen) back = fadeLen;
                rewind = (int)back;
                ring.write = pausedAt - back;
                blendLeft = blendLen = rewind;
                state = FreezeState::FadingOutOfFreeze;
                return Transition::Resumed;
            }
            case FreezeState::FadingOutOfFreeze:
                if (on) state = FreezeState::FadingIntoFreeze;
                return Transition::None;
        }
        return Transition::None;
    }

    // Per sample, after this sample's write.
    void advance(const Ring& ring)
    {
        if (state == FreezeState::FadingIntoFreeze)
        {
            g += step;
            if (g >= 1.0f) { g = 1.0f; state = FreezeState::Frozen; pausedAt = ring.write; }
        }
        else if (state == FreezeState::FadingOutOfFreeze)
        {
            g -= step;
            if (g <= 0.0f) { g = 0.0f; state = FreezeState::Live; }
        }
    }

    // Per live write: blends `fresh` over what is already in the ring while a rewind is being
    // rewritten.
    float blendWrite(float existing, float fresh) const
    {
        const float t = smooth((float)(blendLen - blendLeft + 1) / (float)blendLen);
        return existing * sinQuarter(1.0f - t) + fresh * sinQuarter(t);
    }
};

struct ReverseReader
{
    struct Head
    {
        int64_t start = 0;   // the chunk is [start - len, start)
        int len = 1, elapsed = 0;
        int64_t pos() const { return start - 1 - (int64_t)elapsed; }
    };

    Head cur, prev;
    int nextLen = 1, maxLen = 1;
    int xfLeft = 0, xfLen = 1, maxXf = 220;
    bool want = false, on = false;
    float mix = 0.0f, mixStep = 0.0f;

    void prepare(double sampleRate, int64_t ringCapacity)
    {
        maxXf = (int)(0.005 * sampleRate);
        maxLen = (int)((ringCapacity - 8 * maxXf - 64) / 2);
        mixStep = 1.0f / (0.02f * (float)sampleRate);
        reset();
    }
    void reset() { on = false; mix = 0.0f; xfLeft = 0; }
    void shift(int64_t delta) { cur.start += delta; prev.start += delta; }

    // Per block.
    void setWanted(bool w, int64_t writePos, int periodLen)
    {
        want = w;
        nextLen = periodLen < 32 ? 32 : (periodLen > maxLen ? maxLen : periodLen);
        if (want && !on)
        {
            on = true;
            cur.start = writePos;
            cur.len = nextLen;
            cur.elapsed = 0;
            xfLeft = 0;
        }
    }

    // Per sample while the live path runs: io holds the forward read and becomes the mix.
    void process(const Ring& ring, float io[2])
    {
        if (!on) return;
        if (cur.elapsed >= cur.len && xfLeft == 0)
        {
            prev = cur;
            cur.start = ring.write;
            cur.len = nextLen;
            cur.elapsed = 0;
            xfLen = xfLeft = (nextLen / 2 < maxXf) ? nextLen / 2 : maxXf;
        }
        const int64_t p = cur.pos();
        float r0 = ring.at(0, p), r1 = ring.at(1, p);
        if (xfLeft > 0)
        {
            const float t = smooth((float)(xfLen - xfLeft + 1) / (float)xfLen);
            const float gin = sinQuarter(t), gout = sinQuarter(1.0f - t);
            const int64_t q = prev.pos();
            r0 = r0 * gin + ring.at(0, q) * gout;
            r1 = r1 * gin + ring.at(1, q) * gout;
            ++prev.elapsed;
            --xfLeft;
        }
        ++cur.elapsed;

        mix += want ? mixStep : -mixStep;
        if (mix > 1.0f) mix = 1.0f;
        if (mix < 0.0f) mix = 0.0f;
        const float m = smooth(mix);
        const float gr = sinQuarter(m), gf = sinQuarter(1.0f - m);
        io[0] = io[0] * gf + r0 * gr;
        io[1] = io[1] * gf + r1 * gr;
        if (!want && mix <= 0.0f) on = false;
    }
};

} // namespace cryo

#endif // CRYO_FREEZE_H
