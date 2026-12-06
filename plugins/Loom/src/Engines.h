// Engines.h - Loom's three engines, one voice each: Tape, Smear and Mosaic.
//
// SPDX-License-Identifier: MIT
//
// Every engine adds one voice's stereo signal for one chunk (at most kChunk samples) into the
// buffers it is given. The plugin (Loom.cpp) owns the voices, works out each voice's speed once
// per chunk (the note, Transpose, Tune, Bend, Glide, Drift and LFO>Pitch, as source samples per
// output sample), and filters, envelopes and sums what the engines wrote. Positions are in the
// source's own samples (level 0); every source is circular (SourceBank.h), so a read wraps.
//
//   Tape    a read head moving at the voice's speed (varispeed: pitch and time together), from
//           Start into the voice's own loop: Loop Start..Loop End stretched by the voice's
//           Phase factor (each note's loop a little longer or shorter than the last) and slid
//           by LFO>Pos once per pass. Every jump (the loop's seam, a source or level change, a
//           retrigger) is a crossfade: the head playing goes on as a ghost and fades out while
//           the new one fades in; up to three ghosts fade at once, so a jump during a fade
//           never cuts one. After the heads: overdub (each pass mixed with the pass before,
//           through a delay one loop long), wear (a low pass, saturation and hiss that grow
//           pass by pass, and the dropouts Age leaves on the loop), then Width's pan.
//   Smear   two overlapping grains (sine windows, 186 ms, constant power) read a frame of the
//           smear bank (Smear.h): the frozen spectral loop nearest the voice's position, which
//           moves through the region at 1/Stretch of real time (Blur is in the bank: Smear.h).
//           Shimmer plays grains an octave up, the right channel reads its own offset in the
//           frame. With no bank yet the grains read the source round the position.
//   Mosaic  the region cut into slots of Fragment (snapped to onsets with Slice on Onset); a
//           guide steps through the slots, and each slot plays the fragment Match chooses among
//           the slot itself and twelve others, by the distance of their loudness, brightness
//           and tonality (SourceBank.h's Analysis). Fragments crossfade over up to 12 ms, in
//           gain when one follows on from the last (the same audio), in power otherwise.

#ifndef LOOM_ENGINES_H
#define LOOM_ENGINES_H

#include "LoomDsp.h"
#include "Smear.h"
#include "SourceBank.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace loom {

constexpr int kChunk = 32;
enum Engine { kTape = 0, kSmear, kMosaic, kNumEngines };
enum Slice { kSliceGrid = 0, kSliceOnset };

// The panel, read once per block.
struct Settings
{
    int engine = kTape, source = 0;
    float phase = 0, wear = 0, age = 0, overdub = 0, wow = 0, flutter = 0;
    bool reverse = false;
    float stretch = 10, scan = 0, blur = 0.2f, shimmer = 0;
    float match = 0.25f, fragMs = 120; int slice = kSliceOnset; float shuffle = 0, wander = 0;
    int transpose = 0; float tune = 0; bool keyTrack = true; float drift = 0, width = 0.5f;
    float log2Cutoff = 10.8f, reso = 0, envAmt = 0; int fmode = 0; float velSens = 0.6f;
    int mode = 0; float glideMs = 0; int bend = 2;
    float lfoPitch = 0, lfoCut = 0, lfoPos = 0, lfoHz = 1;
    float region[4] = {0, 1, 0, 1};
    int steal = 0;
};

// Where the engines read, fractions of the source: lo <= loopLo <= loopHi <= hi (Plume's rules:
// End below Start swaps them, at least minWidth wide, the loop clamped into the region and at
// least minLoop long).
struct Region
{
    double lo = 0.0, hi = 1.0, loopLo = 0.0, loopHi = 1.0;
    bool ring = true;   // the whole source, which loops seamlessly

    static Region from(const float* knobs, double minWidth, double minLoop)
    {
        Region r;
        r.lo = std::fmin(knobs[0], knobs[1]);
        r.hi = std::fmax(knobs[0], knobs[1]);
        if (r.hi - r.lo < minWidth)
        {
            r.hi = std::fmin(1.0, r.lo + minWidth);
            r.lo = r.hi - minWidth;
        }
        r.loopLo = mpc::dsp::clamp((double)std::fmin(knobs[2], knobs[3]), r.lo, r.hi);
        r.loopHi = mpc::dsp::clamp((double)std::fmax(knobs[2], knobs[3]), r.lo, r.hi);
        minLoop = std::fmin(minLoop, r.hi - r.lo);
        if (r.loopHi - r.loopLo < minLoop)
        {
            r.loopHi = std::fmin(r.hi, r.loopLo + minLoop);
            r.loopLo = r.loopHi - minLoop;
        }
        r.ring = r.lo <= 0.0 && r.hi >= 1.0;
        return r;
    }

    // Plume's playhead rule: forward a position is caught at Loop End (at End when it is past
    // the loop) and goes on from Loop Start; backward the mirror image.
    double advance(double x, double dx) const
    {
        x = mpc::dsp::clamp(x, lo, hi);
        const double w = loopHi - loopLo;
        if (dx > 0.0)
        {
            const double edge = x <= loopHi ? loopHi : hi;
            x += dx;
            if (x > edge) x = w > 0.0 ? loopLo + std::fmod(x - edge, w) : loopLo;
        }
        else if (dx < 0.0)
        {
            const double edge = x >= loopLo ? loopLo : lo;
            x += dx;
            if (x < edge) x = w > 0.0 ? loopHi - std::fmod(edge - x, w) : loopHi;
        }
        return x;
    }
};

// One-pole steps 1 - exp(-n / (time x sr)) for every chunk length n, built in prepare() so no
// chunk pays for an exp.
struct Rates
{
    float t1_5[kChunk + 1], t20[kChunk + 1], t30[kChunk + 1], t50[kChunk + 1], t300[kChunk + 1];
    void prepare(float sr)
    {
        for (int n = 0; n <= kChunk; ++n)
        {
            t1_5[n] = 1.0f - std::exp(-(float)n / (0.0015f * sr));
            t20[n] = 1.0f - std::exp(-(float)n / (0.020f * sr));
            t30[n] = 1.0f - std::exp(-(float)n / (0.030f * sr));
            t50[n] = 1.0f - std::exp(-(float)n / (0.050f * sr));
            t300[n] = 1.0f - std::exp(-(float)n / (0.300f * sr));
        }
    }
};

// What a chunk's engines share.
struct Ctx
{
    const Settings* s = nullptr;
    const Source* src = nullptr;       // the playing source
    const SmearBank* bank = nullptr;   // the newest smear bank, or null
    const QuarterSine* qs = nullptr;
    const Rates* rates = nullptr;
    Region region;
    float sr = 44100.0f;
    float lfo = 0.0f;                  // this chunk's LFO value
    int n = 0;                         // samples in this chunk
};

// The level a read step plays from (each halves the step): up at kLevelStepMax, back down only
// below 0.9 of it, so a pitch hovering at the edge does not flip between two levels.
inline int levelFor(float speed, int current)
{
    const float a = std::fabs(speed);
    int lvl = a <= kLevelStepMax ? 0 : (a <= 2.0f * kLevelStepMax ? 1 : 2);
    if (lvl < current && a > 0.9f * kLevelStepMax * (float)(1 << (current - 1))) lvl = current;
    return lvl;
}

// Equal-power pan for -1..1.
inline void panGains(float pan, const QuarterSine& qs, float& l, float& r)
{
    const float u = 0.5f * (clampf(pan, -1.0f, 1.0f) + 1.0f);
    l = qs.at(1.0f - u);
    r = qs.at(u);
}

// =============================================================================================
// Tape
// =============================================================================================

struct TapeVoice
{
    static constexpr int kOverdubBits = 19;              // 2^19 samples, 11.9 s at 44.1 kHz
    static constexpr int kOverdubLen = 1 << kOverdubBits;
    static constexpr float kOverdubScale = 16384.0f;     // +-2.0 full scale in the int16 line
    static constexpr int kMaxSpots = 6;
    static constexpr int kHeads = 4;                     // the playing head and three ghosts

    struct Head
    {
        Reader rd;
        const Source* src = nullptr;
        int lvl = 0;
        float u = 0.0f, du = 0.0f;   // fade position 0..1 (gain qs(u)) and its step per sample
        bool on = false;
    };
    Head heads[kHeads];               // heads[0] plays; the others fade out
    double p = 0.0;                   // the playing head, source samples (may run past the end: reads wrap)
    float dir = 1.0f;                 // -1..1: Reverse glides through a stop
    int passes = 0;
    float gen = 0.0f;                 // generation loss from the passes, 0..1
    float wear = 0.0f;                // what the chain plays: gen and Age, gliding
    float lp = 0.0f, lp2 = 0.0f;      // the wear low pass (two one-poles, 12 dB per octave)
    float wearShown = -1.0f, aLp = 1.0f, drive = 1.0f;   // the low pass and drive for wear (recomputed when it moves)
    float wowPh = 0, wowRate = 0.5f, flutPh = 0, flutRate = 7.0f, flutNoise = 0;
    struct Spot { float at, width, depth; } spots[kMaxSpots];   // at: 0..1 of the loop; width: source samples
    int numSpots = 0;
    float drop = 1.0f;
    double shift = 0.0;               // LFO>Pos, latched at each pass (source samples)
    int16_t* buf = nullptr;           // overdub line (Loom.cpp hands each voice its own)
    int w = 0, written = 0;
    float delay = 0.0f;               // one loop in output samples, gliding
    float od = 0.0f;                  // overdub mix playing
    float pan = 0.0f;                 // -1..1 before Width
    float panL = 0.707f, panR = 0.707f;   // the gains playing (they follow Width chunk by chunk)
    uint32_t rng = 1;
    float speedFactor = 1.0f;         // wow x flutter this chunk (Loom.cpp folds it into the speed)

    // A note starts at `from` (source samples). A voice still sounding (stolen, Mono's
    // retrigger, an engine change) crossfades to it instead.
    void start(const Ctx& c, uint32_t seed, float pan, bool sounding, double from)
    {
        rng = seed;
        dir = c.s->reverse ? -1.0f : 1.0f;
        if (sounding && heads[0].on) jump(c, c.src, heads[0].lvl, from, 0.01f);
        else
        {
            for (Head& h : heads) h.on = false;
            Head& m = heads[0];
            m.src = c.src;
            m.lvl = 0;
            m.rd.set(c.src->level[0].data(), c.src->level[0].length, from, 0.0);
            m.u = 1.0f;
            m.du = 0.0f;
            m.on = true;
            p = from;
            lp = lp2 = 0.0f;
            written = 0;
            od = 0.0f;
            delay = 0.0f;
            wear = 0.4f * c.s->age;
            drop = 1.0f;
        }
        passes = 0;
        gen = 0.0f;
        shift = 0.0;
        wowPh = random01(rng);
        wowRate = 0.35f + 0.45f * random01(rng);
        flutPh = random01(rng);
        flutRate = 5.5f + 3.5f * random01(rng);
        flutNoise = 0.0f;
        numSpots = 0;
        this->pan = pan;
        if (!sounding) panGains(pan * c.s->width, *c.qs, panL, panR);
    }

    bool reads(const Source* s) const
    {
        for (const Head& h : heads)
            if (h.on && h.src == s) return true;
        return false;
    }

    // Where the playing head is, 0..1 of the source.
    float position(const Ctx& c) const
    {
        const double x = p / std::fmax(1.0, (double)c.src->level[0].length);
        return (float)(x - std::floor(x));
    }

    // Wow and flutter for this chunk.
    void modulate(const Ctx& c)
    {
        const float dt = (float)c.n / c.sr;
        wowPh += wowRate * dt;
        if (wowPh >= 1.0f) wowPh -= 1.0f;
        flutPh += flutRate * dt;
        if (flutPh >= 1.0f) flutPh -= 1.0f;
        flutNoise += 0.2f * (randomBi(rng) - flutNoise);
        speedFactor = 1.0f + c.s->wow * 0.012f * sine01(wowPh) +
                      c.s->flutter * 0.0025f * (0.75f * sine01(flutPh) + 0.25f * flutNoise);
    }

    // A crossfade: the playing head becomes a ghost fading out from where its fade stands, a
    // new head starts at source sample `to` (on `src`, level lvl) and fades in.
    void jump(const Ctx& c, const Source* src, int lvl, double to, float seconds)
    {
        const float step = 1.0f / std::fmax(16.0f, seconds * c.sr);
        int slot = -1;
        for (int k = 1; k < kHeads; ++k)
            if (!heads[k].on) { slot = k; break; }
        if (slot < 0)   // every ghost busy: the quietest gives way
        {
            slot = 1;
            for (int k = 2; k < kHeads; ++k)
                if (heads[k].u < heads[slot].u) slot = k;
        }
        heads[slot] = heads[0];
        heads[slot].du = -step;
        Head& m = heads[0];
        const Source::Level& L = src->level[lvl];
        const double inc = (double)m.rd.inc * (1.0 / 4294967296.0) * (double)(1 << m.lvl);   // level-0 step
        m.src = src;
        m.lvl = lvl;
        m.rd.set(L.data(), L.length, to / (double)(1 << lvl), inc / (double)(1 << lvl));
        m.u = 0.0f;
        m.du = step;
        m.on = true;
        p = to;
    }

    // A pass ends: the loop wears, Age leaves a new dropout now and then.
    void onPass(const Ctx& c)
    {
        ++passes;
        gen = 1.0f - (1.0f - gen) * (1.0f - 0.3f * c.s->wear);
        const float age = c.s->age;
        for (int k = 0; k < numSpots; ++k) spots[k].depth = std::fmin(0.95f, spots[k].depth + 0.08f * age);
        if (numSpots < kMaxSpots && random01(rng) < age * (0.25f + 0.75f * wear))
            spots[numSpots++] = {random01(rng), (0.008f + 0.03f * random01(rng)) * (float)c.src->rate,
                                 0.3f + 0.5f * age * random01(rng)};   // 8 to 38 ms of tape
    }

    // One chunk. speed: source samples per output sample (wow and flutter in); nominal: the
    // same without them, Drift and the LFO (the overdub's delay follows it). a0..b0: this voice's
    // loop before LFO>Pos, source samples; slide: LFO>Pos now (latched at the next pass).
    void render(const Ctx& c, float speed, float nominal, double a0, double b0, double slide, float* L, float* R)
    {
        const int n = c.n;
        const Settings& s = *c.s;
        const double len = c.src->level[0].length;
        const double lo = c.region.lo * len, hi = c.region.hi * len;
        const float dirTarget = s.reverse ? -1.0f : 1.0f;
        const float dirStep = (float)n / (0.08f * c.sr);
        dir += clampf(dirTarget - dir, -dirStep, dirStep);
        const float v = speed * dir;

        // A new source or a level change is a crossfade at the same place.
        const int lvl = levelFor(nominal, heads[0].lvl);
        if (heads[0].src != c.src)
        {
            const double was = heads[0].src != nullptr ? (double)heads[0].src->level[0].length : len;
            jump(c, c.src, lvl, p / std::fmax(was, 1.0) * len, 0.02f);
        }
        else if (lvl != heads[0].lvl) jump(c, c.src, lvl, p, 0.02f);

        double a = a0 + shift, b = b0 + shift;
        if (!c.region.ring)   // a slid loop stays inside the region
        {
            const double over = std::fmax(0.0, b - hi), under = std::fmax(0.0, lo - a);
            a += under - over;
            b += under - over;
        }
        float mono[kChunk];
        std::memset(mono, 0, sizeof(float) * (size_t)n);
        const bool seamless = c.region.ring && std::fabs(a) < 0.5 && std::fabs(b - len) < 0.5;
        const float loopSeconds = (float)((b - a) / std::fmax(std::fabs((double)v), 1.0e-3) / c.sr);
        const float seam = clampf(0.25f * loopSeconds, 0.002f, 0.015f);
        int i = 0, wraps = 0;
        while (i < n)
        {
            // Where the head is going: forward to b (to End when it is past the loop), backward
            // to a (to Start); there it goes on from the loop's other end.
            const bool fwd = v >= 0.0f;
            double edge = fwd ? (p <= b ? b : std::fmax(hi, p)) : (p >= a ? a : std::fmin(lo, p));
            if (seamless) edge = fwd ? len : 0.0;
            const double dist = fwd ? edge - p : p - edge;
            const double av = std::fabs((double)v);
            int seg = n - i;
            bool hit = dist <= 0.0;
            if (!hit && av > 1.0e-9 && dist < av * (double)seg)
            {
                seg = std::max(1, (int)std::ceil(dist / av));
                hit = true;
            }
            if (!hit || wraps >= 4)
            {
                readHeads(c, mono + i, n - i, v);
                p += (double)v * (n - i);
                break;
            }
            if (dist > 0.0)
            {
                seg = std::min(seg, n - i);
                readHeads(c, mono + i, seg, v);
                p += (double)v * seg;
                i += seg;
            }
            const double over = std::fmin(std::fabs(fwd ? p - edge : edge - p), 0.5 * (b - a));
            ++wraps;
            if (seamless)
            {
                p = fwd ? p - len : p + len;
                onPass(c);
                continue;
            }
            const bool pass = fwd ? edge >= b - 0.5 : edge <= a + 0.5;   // the loop's end, not End
            if (pass)
            {
                onPass(c);
                const double moved = slide - shift;   // the loop slides between passes
                shift = slide;
                a += moved;
                b += moved;
                if (!c.region.ring)
                {
                    const double o = std::fmax(0.0, b - hi), u = std::fmax(0.0, lo - a);
                    a += u - o;
                    b += u - o;
                }
            }
            jump(c, heads[0].src, heads[0].lvl, fwd ? a + over : b - over, seam);
        }
        if (c.region.ring)
        {
            // keep p near the source (reads wrap; the loop bounds are compared with p)
            if (p >= len && b <= len) p -= len;
            if (p < 0.0 && a >= 0.0) p += len;
        }

        // Overdub and wear, per sample.
        const float scale = c.src->scale;
        // Width moves the pan: the gains ramp across the chunk.
        float toL, toR;
        panGains(pan * s.width, *c.qs, toL, toR);
        const float stepL = (toL - panL) / (float)n, stepR = (toR - panR) / (float)n;
        const float wearTarget = 1.0f - (1.0f - 0.4f * s.age) * (1.0f - gen);
        wear += c.rates->t300[n] * (wearTarget - wear);
        if (std::fabs(wear - wearTarget) < 1.0e-5f) wear = wearTarget;
        if (wear != wearShown)
        {
            wearShown = wear;
            const float fc = 18000.0f * std::exp2(-5.0f * wear);   // 18 kHz new, 560 Hz worn out
            aLp = wear < 1.0e-4f ? 1.0f : 1.0f - std::exp(-kTwoPi * fc / c.sr);
            drive = 1.0f + 3.0f * wear;
        }
        const float hiss = 0.0012f * s.age + 0.004f * wear * s.age;
        const float loopOut = (float)((b - a) / std::fmax(std::fabs((double)nominal), 1.0e-3));
        const float dTarget = std::fmin(loopOut, (float)(kOverdubLen - 64));
        // The delay follows a small change of the loop's length (50 ms); a large one (a new note's
        // pitch, a region move) would sweep it and squeal, so the overdub fades out, the delay
        // moves while it is silent, and it fades back in after one fresh pass.
        const bool resync = delay > 0.0f && std::fabs(dTarget - delay) > 0.03f * delay;
        if (delay <= 0.0f) delay = dTarget;
        else if (!resync) delay += c.rates->t50[n] * (dTarget - delay);
        else if (od <= 0.0f)
        {
            delay = dTarget;
            written = 0;
        }
        const float odTarget = (!resync && passes >= 1 && (float)written > delay + 4.0f) ? s.overdub * 0.97f : 0.0f;
        const float odMove = (float)n / (0.02f * c.sr);
        const float odStep = clampf(odTarget - od, -odMove, odMove) / (float)n;
        // Dropouts: Age's spots on the loop, where the head is now.
        float dropTarget = 1.0f;
        if (numSpots > 0 && b > a)
        {
            double rel = (p - a) / (b - a);
            rel -= std::floor(rel);
            const float perSample = (float)(1.0 / (b - a));
            for (int k = 0; k < numSpots; ++k)
            {
                float d = std::fabs((float)rel - spots[k].at);
                d = std::fmin(d, 1.0f - d);
                const float wd = std::fmin(0.25f, spots[k].width * perSample);
                if (d < wd) dropTarget *= 1.0f - spots[k].depth * (0.5f + 0.5f * std::cos(3.14159265f * d / wd));
            }
        }
        const float dropStep = (dropTarget - drop) / (float)n;
        const int mask = kOverdubLen - 1;
        const float di = std::floor(delay);
        const int dInt = (int)di;
        const float dFrac = delay - di;
        const bool chain = wear >= 1.0e-4f || hiss > 0.0f;
        // Nothing worn, nothing recorded, no dropout: the head as it reads.
        const bool recording = s.overdub > 0.0f || od > 0.0f;
        if (!recording) written = 0;   // overdub starts with a fresh pass when it is turned up
        if (!chain && !recording && numSpots == 0 && drop == 1.0f)
        {
            addPanned(mono, n, scale * panL, scale * stepL, scale * panR, scale * stepR, L, R);
            panL = toL;
            panR = toR;
            return;
        }
        for (int k = 0; k < n; ++k)
        {
            float x = mono[k] * scale;
            od += odStep;
            if (od > 1.0e-5f)
            {
                // 4-point Hermite (a linear read would low-pass every pass).
                const float xm1 = buf[(w - dInt + 1) & mask], x0 = buf[(w - dInt) & mask];
                const float x1 = buf[(w - dInt - 1) & mask], x2 = buf[(w - dInt - 2) & mask];
                const float c1 = 0.5f * (x1 - xm1), c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
                const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
                const float y = (((c3 * dFrac + c2) * dFrac + c1) * dFrac + x0) * (1.0f / kOverdubScale);
                x += od * (y - x);
            }
            float y = x;
            if (chain)
            {
                lp += aLp * (x - lp);
                lp2 += aLp * (lp - lp2);
                y = lp2 + wear * (tapeSat(lp2 * drive) / drive - lp2);
                y += hiss * randomBi(rng);
            }
            drop += dropStep;
            y *= drop;
            if (recording)
            {
                buf[w] = (int16_t)(safetyClip(y) * kOverdubScale);   // the feedback's soft clip
                w = (w + 1) & mask;
            }
            mono[k] = y;
        }
        if (recording) written = std::min(written + n, kOverdubLen);
        if (std::fabs(drop - 1.0f) < 1.0e-6f && numSpots == 0) drop = 1.0f;
        if (std::fabs(lp) < 1.0e-20f) lp = 0.0f;
        if (std::fabs(lp2) < 1.0e-20f) lp2 = 0.0f;
        addPanned(mono, n, panL, stepL, panR, stepR, L, R);
        panL = toL;
        panR = toR;
    }

    // L += x (gl + k sl), R += x (gr + k sr): no carried sum, so it vectorises.
    static void addPanned(const float* __restrict x, int n, float gl, float sl, float gr, float sr,
                          float* __restrict L, float* __restrict R)
    {
        for (int k = 0; k < n; ++k)
        {
            const float fk = (float)k;
            L[k] += x[k] * (gl + fk * sl);
            R[k] += x[k] * (gr + fk * sr);
        }
    }

    void readHeads(const Ctx& c, float* out, int n, float v)
    {
        for (int k = 0; k < kHeads; ++k)
        {
            Head& h = heads[k];
            if (!h.on) continue;
            h.rd.inc = (int64_t)((double)v / (double)(1 << h.lvl) * 4294967296.0);
            const float u0 = h.u, u1 = clampf(h.u + h.du * (float)n, 0.0f, 1.0f);
            const float g0 = u0 >= 1.0f ? 1.0f : c.qs->at(u0), g1 = u1 >= 1.0f ? 1.0f : c.qs->at(u1);
            h.rd.run<true>(out, n, g0, (g1 - g0) / (float)n);
            h.u = u1;
            if (k > 0 && u1 <= 0.0f) h.on = false;
        }
    }
};

// =============================================================================================
// Smear
// =============================================================================================

struct SmearVoice
{
    static constexpr int kGrain = 8192;    // samples a grain lasts (186 ms at 44.1 kHz)

    struct Grain
    {
        Reader l, r;
        const void* owner = nullptr;       // the bank or the source it reads
        int t = 0, delay = 0;
        float gain = 0.0f;
        bool on = false;
    };
    Grain g[3];
    double x = 0.0;                        // position, fraction of the source
    int clock = 0;                         // samples until the next grain starts
    float shown = 0.0f;                    // where the newest grain reads, 0..1 of the source
    uint32_t rng = 1;

    // A note starts at `from` (a fraction of the source). A voice still sounding keeps its
    // grains: they finish while the new ones start, the crossfade.
    void start(const Ctx& c, uint32_t seed, double from, bool sounding)
    {
        rng = seed;
        x = from;
        if (!sounding)
            for (Grain& gr : g) gr.on = false;
        const int slot = startGrain(c, 1.0f, 0, 0.0);
        if (!sounding) g[slot].t = kGrain / 2;   // the first grain starts at the top of its window: full level at once
        clock = sounding ? kGrain / 2 : kGrain / 4;
    }

    bool reads(const void* owner) const
    {
        for (const Grain& gr : g)
            if (gr.on && gr.owner == owner) return true;
        return false;
    }

    int startGrain(const Ctx& c, float speed, int delay, double wobble)
    {
        int slot = 0;
        for (int k = 0; k < 3; ++k)
            if (!g[k].on) { slot = k; break; }
        Grain& gr = g[slot];
        const Settings& s = *c.s;
        const Region& r = c.region;
        const double width = r.hi - r.lo;
        const bool up = random01(rng) < s.shimmer;
        const float v = speed * (up ? 2.0f : 1.0f);
        const int lvl = levelFor(v, 0);
        const double step = (double)v / (double)(1 << lvl);
        double at = x + wobble + (double)(s.lfoPos * c.lfo) * 0.5 * width;
        const SmearBank* b = c.bank;
        if (b != nullptr && b->ready())
        {
            double fx = (at - b->lo) / std::fmax(b->hi - b->lo, 1.0e-9) * b->frames - 0.5;
            fx = mpc::dsp::clamp(fx, 0.0, (double)(b->frames - 1));
            int f = (int)std::floor(fx);
            if (f < b->frames - 1 && random01(rng) < (float)(fx - f)) ++f;
            const int n = b->level[lvl].length;
            const int16_t* d = b->data(lvl, f);
            const double off = random01(rng) * n;
            gr.l.set(d, n, off, step);
            gr.r.set(d, n, off + n * (0.25 + 0.5 * random01(rng)), step);
            gr.gain = b->gain[(size_t)f];
            gr.owner = b;
            shown = (float)(b->lo + (f + 0.5) / b->frames * (b->hi - b->lo));
        }
        else
        {
            // No bank yet: grains of the source itself round the position.
            const Source::Level& L = c.src->level[lvl];
            const double len = c.src->level[0].length;
            at = mpc::dsp::clamp(at, r.lo, r.hi);
            const double centre = at * len - 0.5 * kGrain * std::fabs(v);
            const double spread = (0.02 + 0.06 * random01(rng)) * c.src->rate;
            gr.l.set(L.data(), L.length, centre / (double)(1 << lvl), step);
            gr.r.set(L.data(), L.length, (centre + spread) / (double)(1 << lvl), step);
            gr.gain = c.src->scale;
            gr.owner = c.src;
            shown = (float)at;
        }
        gr.t = 0;
        gr.delay = delay;
        gr.on = true;
        return slot;
    }

    // One chunk. speed: source samples per output sample; wobble: Drift's position offset.
    void render(const Ctx& c, float speed, double wobble, float* L, float* R)
    {
        const int n = c.n;
        const Settings& s = *c.s;
        // The position moves at 1/Stretch of real time, into the loop and round it.
        const double len = c.src->level[0].length;
        const double dx = (double)n * c.src->rate / c.sr / std::fmax(s.stretch, 1.0f) / len;
        x = c.region.advance(x, s.reverse ? -dx : dx);

        while (clock < n)
        {
            startGrain(c, speed, clock, wobble);
            clock += kGrain / 2;
        }
        clock -= n;

        float bl[kChunk], br[kChunk];
        std::memset(bl, 0, sizeof(float) * (size_t)n);
        std::memset(br, 0, sizeof(float) * (size_t)n);
        for (Grain& gr : g)
        {
            if (!gr.on) continue;
            const int skip = std::min(gr.delay, n);
            gr.delay -= skip;
            const int m = std::min(n - skip, kGrain - gr.t);
            if (m > 0)
            {
                // The window sin(pi t / kGrain), linear across the chunk.
                const float u0 = (float)gr.t / kGrain, u1 = (float)(gr.t + m) / kGrain;
                const float w0 = c.qs->at(u0 < 0.5f ? 2.0f * u0 : 2.0f - 2.0f * u0) * gr.gain;
                const float w1 = c.qs->at(u1 < 0.5f ? 2.0f * u1 : 2.0f - 2.0f * u1) * gr.gain;
                const float st = (w1 - w0) / (float)m;
                gr.l.run<false>(bl + skip, m, w0, st);
                gr.r.run<false>(br + skip, m, w0, st);
                gr.t += m;
            }
            if (gr.t >= kGrain) gr.on = false;
        }
        // Width: mid and side of the two reads.
        const float wid = s.width;
        for (int k = 0; k < n; ++k)
        {
            const float mid = 0.5f * (bl[k] + br[k]), side = 0.5f * (bl[k] - br[k]) * wid;
            L[k] += 0.95f * (mid + side);
            R[k] += 0.95f * (mid - side);
        }
    }
};

// =============================================================================================
// Mosaic
// =============================================================================================

struct MosaicVoice
{
    static constexpr int kCandidates = 12;
    static constexpr int kFrags = 3;

    struct Frag
    {
        Reader rd;
        const Source* src = nullptr;
        int t = 0, dur = 0, fadeIn = 16, fadeOut = 16, delay = 0;
        float gL = 0.7f, gR = 0.7f;
        bool on = false, linear = false;
    };
    Frag f[kFrags];
    double guide = 0.0;               // where the next slot starts, source samples
    int until = 0;                    // samples until the next fragment starts
    int lastPick = -2;                // the last slot played (a fragment following on from it fades in gain)
    float shown = 0.0f;               // where the newest fragment reads, 0..1 of the source
    float distance = 0.0f;            // the last pick's distance from its slot, 0..1 of the candidates'
    uint32_t rng = 1;
    Wander wander;

    void start(const Ctx& c, uint32_t seed, double from, bool sounding)
    {
        rng = seed;
        wander.start(rng);
        guide = from * c.src->level[0].length;
        if (!sounding)
            for (Frag& fr : f) fr.on = false;
        until = 0;
        lastPick = -2;
    }

    bool reads(const Source* s) const
    {
        for (const Frag& fr : f)
            if (fr.on && fr.src == s) return true;
        return false;
    }

    // Force a new fragment now (a source change): the one playing fades out.
    void cutNow() { until = 0; lastPick = -2; }

    // Slot k's start: the grid from lo every `size` samples, snapped to the nearest onset within
    // 0.4 of a slot with Slice on Onset (so boundaries stay in order).
    static double boundary(const Source& src, int k, int slots, double lo, double hi, double size, bool onset)
    {
        if (k <= 0) return lo;
        if (k >= slots) return hi;
        const double g = lo + k * size;
        if (!onset || !src.mosaic.ready()) return g;
        const int hop = Analysis::kHop;
        const int h = (int)(std::lround(g / hop) % src.mosaic.hops);
        const int o = src.mosaic.nearestOnset(h, (int)(0.4 * size / hop));
        if (o < 0) return g;
        double at = (double)o * hop;
        const double ring = (double)src.mosaic.hops * hop;
        while (at < g - 0.5 * ring) at += ring;
        while (at > g + 0.5 * ring) at -= ring;
        return mpc::dsp::clamp(at, std::fmax(lo, g - 0.4 * size), std::fmin(hi, g + 0.4 * size));
    }

    // Starts the next fragment `delay` samples into the chunk. shift: LFO>Pos, source samples.
    void nextFragment(const Ctx& c, float speed, int delay, double shift)
    {
        const Settings& s = *c.s;
        const Source& src = *c.src;
        const double len = src.level[0].length;
        const Region& r = c.region;
        const double lo = r.lo * len, hi = r.hi * len, loopLo = r.loopLo * len, loopHi = r.loopHi * len;
        const double size = std::fmax(64.0, s.fragMs * 0.001 * src.rate);
        const int slots = std::max(1, (int)std::ceil((hi - lo) / size - 1.0e-9));
        const bool onset = s.slice == kSliceOnset;
        double at = guide + shift;
        if (r.ring) at -= std::floor(at / len) * len;
        int k = (int)std::floor((at - lo) / size + 1.0e-6);
        k = std::max(0, std::min(slots - 1, k));
        // With Slice on Onset a boundary sits up to 0.4 of a slot off the grid: the slot is the one
        // whose boundaries hold the guide.
        if (onset)
        {
            if (k + 1 < slots && at + 0.5 >= boundary(src, k + 1, slots, lo, hi, size, onset)) ++k;
            else if (k > 0 && at + 0.5 < boundary(src, k, slots, lo, hi, size, onset)) --k;
        }

        // The candidates: the slot itself, then twelve from anywhere in the region.
        const Analysis& an = src.mosaic;
        int pick = k;
        distance = 0.0f;
        if (an.ready() && slots > 1)
        {
            auto feat = [&](int j) {
                const double b0 = boundary(src, j, slots, lo, hi, size, onset), b1 = boundary(src, j + 1, slots, lo, hi, size, onset);
                const int h0 = (int)std::floor(b0 / Analysis::kHop), h1 = (int)std::ceil(b1 / Analysis::kHop);
                return an.feature(h0, std::max(h0 + 1, h1));
            };
            const Analysis::Feature t = feat(k);
            int cand[kCandidates + 1];
            float dist[kCandidates + 1];
            cand[0] = k;
            dist[0] = 0.0f;
            float dmax = 0.0f;
            for (int q = 1; q <= kCandidates; ++q)
            {
                cand[q] = std::min(slots - 1, (int)(random01(rng) * (float)slots));
                const Analysis::Feature f2 = feat(cand[q]);
                const float dl = f2.loud - t.loud, db = f2.bright - t.bright, dt = f2.tonal - t.tonal;
                dist[q] = cand[q] == k ? 0.0f : std::sqrt(dl * dl + db * db + dt * dt);
                dmax = std::fmax(dmax, dist[q]);
            }
            const float roam = s.wander * 0.5f * wander.step(rng, (float)(size / src.rate));
            // Wander moves the aim both ways from Match, folded back at the ends (so it moves at 0 too).
            float aim = s.match + roam;
            aim = aim < 0.0f ? -aim : (aim > 1.0f ? 2.0f - aim : aim);
            const float want = aim * dmax;
            int best = 0;
            for (int q = 1; q <= kCandidates; ++q)
                if (std::fabs(dist[q] - want) < std::fabs(dist[best] - want)) best = q;
            if (random01(rng) < s.shuffle) best = std::min(kCandidates, (int)(random01(rng) * (float)(kCandidates + 1)));
            pick = cand[best];
            distance = dmax > 0.0f ? dist[best] / dmax : 0.0f;
        }
        const double b0 = boundary(src, pick, slots, lo, hi, size, onset), b1 = boundary(src, pick + 1, slots, lo, hi, size, onset);
        const double flen = std::fmax(32.0, b1 - b0);
        const double from = b0 + (double)(s.drift * 0.012f * randomBi(rng)) * src.rate;   // Drift: timing slop
        shown = (float)(b0 / len);

        // The one playing fades out over this one's fade in.
        const float av = std::fmax(std::fabs(speed), 1.0e-3f);
        const int dur = std::max(48, (int)(flen / av));
        const int fadeLen = std::max(16, std::min((int)(0.012f * c.sr), dur / 3));
        const bool follows = pick == lastPick + 1 && s.drift <= 0.0f;
        // A note's first fragment (or the first after a cut) starts on its slot with no pre-roll,
        // so the mosaic keeps the source's timing; every later one pre-rolls one fade.
        const bool first = lastPick == -2;
        bool sounding = false;
        for (Frag& old : f)
        {
            if (!old.on) continue;
            sounding = true;
            const int end = old.t + std::max(0, delay - old.delay) + fadeLen;
            if (old.dur > end)
            {
                old.dur = end;
                old.fadeOut = fadeLen;
                old.linear = follows;
            }
        }
        int slot = -1;
        for (int k2 = 0; k2 < kFrags; ++k2)
            if (!f[k2].on) { slot = k2; break; }
        if (slot < 0)   // all three busy: the one nearest its end gives way
        {
            slot = 0;
            for (int k2 = 1; k2 < kFrags; ++k2)
                if (f[k2].dur - f[k2].t < f[slot].dur - f[slot].t) slot = k2;
        }
        Frag& fr = f[slot];
        const int lvl = levelFor(speed, 0);
        const Source::Level& Lv = src.level[lvl];
        // Pre-roll: the fade in reads the audio just before the fragment, so a fragment that
        // follows on from the last one overlaps it with the same samples.
        const double readFrom = first ? from : from - (double)fadeLen * av;
        fr.rd.set(Lv.data(), Lv.length, readFrom / (double)(1 << lvl), (double)av / (double)(1 << lvl));
        fr.src = c.src;
        fr.t = 0;
        fr.dur = first ? dur : dur + fadeLen;
        fr.fadeIn = first && !sounding ? std::min(fadeLen, 64) : fadeLen;
        fr.fadeOut = fadeLen;
        fr.delay = delay;
        fr.on = true;
        fr.linear = follows;
        panGains(s.width * 0.85f * randomBi(rng), *c.qs, fr.gL, fr.gR);
        until = delay + fr.dur - fadeLen;   // the next one's pre-roll overlaps this one's fade out
        lastPick = pick;

        // The guide steps to the next slot, round the loop (to End first when it started past it).
        const double nextAt = boundary(src, k + 1, slots, lo, hi, size, onset) - shift;
        const bool beforeLoopEnd = guide < loopHi - 0.25 * size;
        if (nextAt >= hi - 0.25 * size || (beforeLoopEnd && nextAt >= loopHi - 0.25 * size)) guide = loopLo;
        else guide = nextAt;
    }

    void render(const Ctx& c, float speed, double shift, float* L, float* R)
    {
        const int n = c.n;
        while (until < n) nextFragment(c, speed, std::max(0, until), shift);
        until -= n;
        for (Frag& fr : f)
        {
            if (!fr.on) continue;
            const float scale = fr.src->scale;
            const int skip = std::min(fr.delay, n);
            fr.delay -= skip;
            const int m = std::min(n - skip, fr.dur - fr.t);
            if (m > 0)
            {
                auto env = [&](int t) {
                    float g = 1.0f;
                    if (t < fr.fadeIn) g = c.qs->at((float)t / (float)fr.fadeIn);
                    const int left = fr.dur - t;
                    if (left < fr.fadeOut) g = std::fmin(g, c.qs->at((float)left / (float)fr.fadeOut));
                    return fr.linear ? g * g : g;
                };
                float tmp[kChunk];
                std::memset(tmp, 0, sizeof(float) * (size_t)m);
                const float e0 = env(fr.t), e1 = env(fr.t + m);
                fr.rd.run<true>(tmp, m, e0 * scale, (e1 - e0) * scale / (float)m);
                for (int k = 0; k < m; ++k)
                {
                    L[skip + k] += tmp[k] * fr.gL;
                    R[skip + k] += tmp[k] * fr.gR;
                }
                fr.t += m;
            }
            if (fr.t >= fr.dur) fr.on = false;
        }
    }
};

} // namespace loom

#endif // LOOM_ENGINES_H
