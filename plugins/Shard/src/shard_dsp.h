// shard_dsp.h - Shard's engine: the history ring, one edit (a Plan), the voice that
// plays it and the smear cloud.
//
// SPDX-License-Identifier: MIT
//
// Data shapes (one owner each):
//
//   History   the input as it was played, interleaved stereo at full, 1/2 and 1/4 rate. Frames
//             are addressed by an absolute 64-bit count (the plugin's written_), masked into a
//             power-of-two ring with 4 guard frames mirrored after its end, so a 4-point Hermite
//             read never tests for the wrap. Levels 1 and 2 are written by half-band decimators
//             (Iris's 47-tap Kaiser design, copied here), delay-compensated so level-l frame j
//             holds absolute time j << l. A repeat pitched up by more than ~4.5 st reads a lower
//             level, so nothing folds back above Nyquist. Allocated in prepare().
//
//   Plan      one edit, decided at a grid boundary B (the absolute frame of the boundary):
//             its kind, the slice [src, src + len) it plays, how many repeats fit the step and
//             where each starts (Drift moves them), the pitch per repeat, Decay, the Filter
//             sweep, Gate. Built by the plugin, which makes sure (Plan::lead) that no read ever
//             reaches audio that is not written yet.
//
//   Voice     plays one Plan, sample by sample: repeat k plays the slice from its start (or end,
//             reversed) at rate r_k from start[k] frames after B. Each repeat starts `fade`
//             frames early, reading the audio just before its slice, and crossfades with the one
//             before (two read heads), so the slice's first frame (a drum hit) lands on its slot
//             at full level and repeats of a pad join without a dip. Gate ends a repeat early; a
//             pitched-up repeat ends when its slice does (a sampler retrigger). The last repeat
//             of an event reads on past the slice end at rate <= 1, so the plugin's crossfade to
//             the next edit is between two continuous signals. Two voices exist during it.
//
//   Cloud     the grains a Smear edit dissolves into: up to 16 peacock::Grain reading the
//             slice, Hann windowed, scattered in time, pan and a little pitch. The cloud belongs
//             to the plugin, not the voice: at the next boundary it fades out with the same
//             crossfade as the voice, so grains never pile onto the next edit or the dry signal.

#ifndef SHARD_DSP_H
#define SHARD_DSP_H

#include "dsp/math.h"
#include "dsp/noise.h"

#include "../../../shared/peacock/grain.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace shard {

constexpr int kMaxRepeats = 8;
constexpr float kPitchTop = 24.0f;      // a repeat never goes above +24 st ...
constexpr float kPitchBottom = -36.0f;  // ... or below -36 st
constexpr int kLevelMargin[3] = {2, 48, 120};   // frames a read at level l must stay behind the head

struct Stereo { float l = 0.0f, r = 0.0f; };

// --------------------------------------------------------------------------------- history

// Streaming 47-tap half-band lowpass for interleaved stereo (Kaiser, beta 6: flat to 9 kHz,
// -62 dB from 13 kHz at 44.1 kHz), from Iris. push() one frame; centre() returns the filtered
// frame kDelay frames before the newest.
struct HalfBand
{
    static constexpr int kPairs = 12, kDelay = 23, kHist = 64;
    float coef[kPairs] = {};
    float hist[2 * 2 * kHist] = {};   // stereo frames, stored twice so a read never wraps
    int pos = 0;

    void design()
    {
        auto bessel0 = [](double x) {
            double sum = 1.0, term = 1.0;
            for (int k = 1; k < 30; ++k) { term *= (x / (2.0 * k)) * (x / (2.0 * k)); sum += term; }
            return sum;
        };
        const double beta = 6.0, pi = 3.14159265358979323846, n1 = 2.0 * kDelay;
        double sum = 0.0;
        double h[kPairs];
        for (int k = 0; k < kPairs; ++k)
        {
            const int m = 2 * k + 1;
            const double r = (double)(m + kDelay) / n1 * 2.0 - 1.0;
            h[k] = std::sin(pi * m / 2.0) / (pi * m) * bessel0(beta * std::sqrt(1.0 - r * r)) / bessel0(beta);
            sum += h[k];
        }
        for (int k = 0; k < kPairs; ++k) coef[k] = (float)(h[k] * 0.25 / sum);   // DC gain exactly 1
    }
    void clear() { std::memset(hist, 0, sizeof(hist)); pos = 0; }
    void push(float l, float r)
    {
        hist[2 * pos] = hist[2 * (pos + kHist)] = l;
        hist[2 * pos + 1] = hist[2 * (pos + kHist) + 1] = r;
        pos = (pos + 1) & (kHist - 1);
    }
    void centre(float& l, float& r) const
    {
        const int newest = (pos - 1) & (kHist - 1);
        const float* c = hist + 2 * (newest - kDelay + kHist);
        float al = 0.5f * c[0], ar = 0.5f * c[1];
        for (int k = 0; k < kPairs; ++k)
        {
            const int m = 2 * (2 * k + 1);
            al += coef[k] * (c[-m] + c[m]);
            ar += coef[k] * (c[-m + 1] + c[m + 1]);
        }
        l = al;
        r = ar;
    }
};

class History
{
public:
    static constexpr int kLevels = 3;

    // Allocates at least `seconds` of level-0 frames (a power of two). UI thread.
    void prepare(double sampleRate, double seconds)
    {
        int64_t cap = 1 << 16;
        while ((double)cap < sampleRate * seconds) cap <<= 1;
        cap_ = cap;
        for (int l = 0; l < kLevels; ++l) level_[l].allocate(cap >> l);
        for (HalfBand& h : half_) { h.design(); h.clear(); }
    }

    int64_t capacity() const { return cap_; }

    // Frame `frame` (absolute; consecutive calls write consecutive frames).
    void write(int64_t frame, float l, float r)
    {
        level_[0].write(frame, l, r);
        half_[0].push(l, r);
        const int64_t c = frame - HalfBand::kDelay;   // the time level 1's centre tap sits on
        if ((c & 1) == 0)
        {
            float l1, r1;
            half_[0].centre(l1, r1);
            const int64_t j = c >> 1;
            level_[1].write(j, l1, r1);
            half_[1].push(l1, r1);
            const int64_t c2 = j - HalfBand::kDelay;
            if ((c2 & 1) == 0)
            {
                float l2, r2;
                half_[1].centre(l2, r2);
                level_[2].write(c2 >> 1, l2, r2);
            }
        }
    }

    // The frame at absolute time base + offset (level-0 frames; offset fractional, any sign),
    // 4-point Hermite, from level `lvl`. At a whole offset on level 0 the read is exact.
    void read(int lvl, int64_t base, double offset, float& l, float& r) const
    {
        const int64_t b = base >> lvl;
        double x = offset;
        if (lvl > 0) x = ((double)(base - (b << lvl)) + offset) * (lvl == 1 ? 0.5 : 0.25);
        int i = (int)x;
        if ((double)i > x) --i;
        const float t = (float)(x - (double)i);
        peacock::hermiteStereo(level_[lvl].frame(b + i - 1), t, l, r);
    }

private:
    struct Level
    {
        std::vector<float> buf;
        int64_t frames = 0, mask = 0;

        void allocate(int64_t n)
        {
            frames = n;
            mask = n - 1;
            buf.assign((size_t)(n + 4) * 2, 0.0f);
        }
        void write(int64_t f, float l, float r)
        {
            const int64_t i = f & mask;
            buf[(size_t)(2 * i)] = l;
            buf[(size_t)(2 * i + 1)] = r;
            if (i < 4) { buf[(size_t)(2 * (frames + i))] = l; buf[(size_t)(2 * (frames + i) + 1)] = r; }
        }
        const float* frame(int64_t f) const { return buf.data() + 2 * (f & mask); }
    };

    Level level_[kLevels];
    HalfBand half_[kLevels - 1];
    int64_t cap_ = 0;
};

// ------------------------------------------------------------------------------------ plan

enum class Kind : uint8_t { Dry = 0, Repeat, Smear, Stop, Spin, Frozen };

inline float semitoneRatio(float st) { return std::exp2(st * (1.0f / 12.0f)); }

// 0..1 -> 0..1 with zero slope at both ends; s(u) + s(1 - u) = 1, so a crossfade of two equal
// signals stays level, and its corners put no step in the slope (a linear ramp's corners are
// audible as a soft tick on a pad).
inline float smooth(float u)
{
    u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
    return u * u * (3.0f - 2.0f * u);
}

struct Plan
{
    Kind kind = Kind::Dry;
    bool reverse = false;
    bool glide = false;
    int64_t boundary = 0;          // B: the absolute frame the edit starts on (the grid line)
    int64_t src = 0;               // the slice's first frame
    int len = 1;                   // slice frames, also one repeat's slot
    int repeats = 1;               // N (Frozen: 1, looped)
    int total = 1;                 // frames in the grid step: Decay and Filter run over it
    int fade = 1;                  // seam fade between repeats, frames (at most len / 4)
    int edge = 1;                  // the plugin's crossfade into and out of the edit, frames
    int pre = 0;                   // frames the first repeat plays before B (its crossfade in)
    int start[kMaxRepeats] = {};   // repeat k starts this many frames after B (start[0] = 0)
    float detune[kMaxRepeats] = {1, 1, 1, 1, 1, 1, 1, 1};   // Drift's pitch ratio per repeat
    float pitch = 0.0f;            // st per repeat (Step) or per slot length (Glide)
    float decay = 0.0f;            // 0..1: -30 dB over the step at 1
    float filter = 0.0f;           // -1..1: low-pass closing (-) or high-pass opening (+) over the step
    float gate = 1.0f;             // 0.1..1 of the slot a repeat sounds (Frozen reads Gate live)
    float sweepFrames = 1.0f;      // Stop and Spin: frames to stop or to reach full speed
    float drift = 0.0f;            // 0..1: Drift, which also detunes the smear cloud's grains
    uint32_t seed = 1;             // the smear cloud's grain draws

    bool active() const { return kind != Kind::Dry; }

    // Whether the edit can start crossfading in before B, reading the audio just before its
    // slice: then the slice's first frame (a drum hit) lands on the grid line at full level. A
    // reversed slice would need audio after the boundary, and a spin-up starts from rest.
    bool canPreroll() const { return !reverse && kind != Kind::Spin; }

    // Pitch of repeat k at its start (Step: k steps; Glide: where the glide is at start[k]).
    float rateAt(int k) const
    {
        const float st = glide ? pitch * (float)start[k] / (float)len : pitch * (float)k;
        return semitoneRatio(mpc::clamp(st, kPitchBottom, kPitchTop)) * detune[k];
    }
    // Frames repeat k sounds from its slot start (the last one to the end of the step and the
    // crossfade out of it).
    int slotFrames(int k) const { return (k + 1 < repeats ? start[k + 1] : total + edge) - start[k]; }
    float rateEnd(int k) const
    {
        if (!glide) return rateAt(k);
        const float st = pitch * (float)(start[k] + slotFrames(k)) / (float)len;
        return semitoneRatio(mpc::clamp(st, kPitchBottom, kPitchTop)) * detune[k];
    }
    float rateMax(int k) const { return std::fmax(rateAt(k), rateEnd(k)); }
    // The history level repeat k reads: pitched up past ~4.5 st it reads a decimated copy.
    int levelOf(int k) const
    {
        const float r = rateMax(k);
        return r <= 1.3f ? 0 : (r <= 2.6f ? 1 : 2);
    }
    // Repeat k stops at the end of its slice (and is silent after it), rather than reading on.
    bool bounded(int k) const { return k + 1 < repeats || kind == Kind::Frozen || rateMax(k) > 1.0f + 1.0e-6f; }
    // A repeat at unshifted pitch reads whole frames, exactly: the frames after the one read
    // weigh 0 in the interpolator, so it may read up to the newest frame.
    bool exact(int k) const { return !glide && rateAt(k) == 1.0f; }
    // Frames repeat k reads before its slot start, crossfading with the one before.
    int prerollOf(int k) const { return k == 0 ? pre : fade; }

    // The furthest any read of this plan reaches past what will be written by then, in frames
    // (positive: it would read the future), the interpolator's and decimators' look-ahead
    // included. The plugin moves src back until this is <= 0.
    double lead() const
    {
        const double b = (double)boundary, s = (double)src;
        if (kind == Kind::Stop || kind == Kind::Spin) return s - b + kLevelMargin[0];   // never faster than the tape
        double worst = -1.0e300;
        for (int k = 0; k < repeats; ++k)
        {
            const double head = b + (double)start[k], q = (double)prerollOf(k);
            const double margin = exact(k) ? 0.0 : (double)kLevelMargin[levelOf(k)];
            const double r0 = k == 0 ? 1.0 : (double)rateAt(k), rmax = rateMax(k), end = (double)(len - 1);
            double ahead;
            if (reverse) ahead = s + end + q * r0 - (head - q);         // its first frame read is the newest
            else if (rmax <= 1.0) ahead = s - head + q * (1.0 - r0);    // falls behind from its first read
            else ahead = s + end - (head + end / rmax);                 // gains most by the slice's end
            worst = std::fmax(worst, ahead + margin);
        }
        return worst;
    }
    // The earliest frame this plan reads: the crossfades before the slice, Smear's grains half
    // a slice back, a reversed last repeat reading on past the slice start; and the frame the
    // interpolator touches before each.
    double earliest() const
    {
        double lo = (double)src - 2.0;
        if (!reverse)
        {
            double q = (double)pre;
            for (int k = 1; k < repeats; ++k) q = std::fmax(q, (double)fade * rateAt(k));
            if (kind == Kind::Frozen) q = std::fmax(q, (double)fade);
            lo -= q;
        }
        if (kind == Kind::Smear) lo -= len / 2;
        if (reverse && !bounded(repeats - 1))
            lo = std::fmin(lo, (double)src + len - 1 - rateMax(repeats - 1) * slotFrames(repeats - 1) - 2.0);
        return lo;
    }
};

// --------------------------------------------------------------------------------- cloud

class Cloud
{
public:
    static constexpr int kGrains = 16;

    void prepare(const peacock::WindowTables* windows) { windows_ = windows; clear(); }
    void clear() { pool_.clear(); fadeLeft_ = 0; }
    // Fades every sounding grain out over `frames`, then drops them (a seek or a reset).
    void release(int frames)
    {
        if (pool_.count == 0) return;
        fadeLen_ = fadeLeft_ = frames < 1 ? 1 : frames;
    }

    // A grain reading `lengthFrames` from absolute frame `at` (level 0), at `rate` (negative:
    // reversed), panned -1..1, at `level`.
    void spawn(double at, double rate, float lengthFrames, float pan, float level, int64_t mask)
    {
        if (fadeLeft_ > 0) return;
        peacock::Grain* g = pool_.spawn();
        if (!g) return;
        const double m = (double)(mask + 1);
        double ring = at - std::floor(at / m) * m;
        g->start(ring, rate, lengthFrames, windows_->shape(peacock::kWindowSmooth), pan, level, 0);
    }

    bool idle() const { return pool_.count == 0; }

    Stereo render(const History& h, int64_t mask)
    {
        Stereo out;
        float fade = 1.0f;
        if (fadeLeft_ > 0)
        {
            fade = smooth((float)fadeLeft_ / (float)fadeLen_);
            if (--fadeLeft_ == 0) { pool_.clear(); return out; }
        }
        for (int i = pool_.count - 1; i >= 0; --i)
        {
            peacock::Grain& g = pool_.items[i];
            const int64_t idx = g.pos >> 32;
            float l, r;
            h.read(0, idx & mask, (double)g.frac(), l, r);
            const float w = peacock::Grain::windowAt(g.window, g.phase) * fade;
            out.l += l * w * g.gainL;
            out.r += r * w * g.gainR;
            g.pos += g.inc;
            g.phase += g.phaseInc;
            if (--g.left <= 0) pool_.remove(i);
        }
        return out;
    }

private:
    const peacock::WindowTables* windows_ = nullptr;
    peacock::GrainPool<peacock::Grain, kGrains> pool_;
    int fadeLeft_ = 0, fadeLen_ = 1;
};

// ---------------------------------------------------------------------------- sweep filter

// The Filter sweep: a stereo state-variable filter (trapezoidal, Q 1) whose cutoff glides. The
// tan() is taken every 16 frames and g is interpolated between, so the sweep has no steps (a
// stepped cutoff is a zipper you can hear on a pad).
class SweepFilter
{
public:
    void reset(float sampleRate)
    {
        sr_ = sampleRate;
        ic1_[0] = ic1_[1] = ic2_[0] = ic2_[1] = 0.0f;
        left_ = 0;
        primed_ = settled_ = false;
    }

    // hz: where the cutoff should be 16 frames from now.
    bool due() const { return left_ <= 0; }
    void target(float hz)
    {
        const float g = std::tan(3.14159265f * mpc::clamp(hz, 10.0f, 0.45f * sr_) / sr_);
        if (!primed_) { g_ = g; primed_ = true; }
        step_ = (g - g_) * (1.0f / 16.0f);
        left_ = 16;
    }
    void process(Stereo& x, bool highPass)
    {
        if (!settled_)
        {
            // Start as if it had been running on this signal: a low-pass at its open cutoff
            // passes it, so its state holds the input (from rest it would ring at 18 kHz).
            if (!highPass) { ic2_[0] = x.l; ic2_[1] = x.r; }
            settled_ = true;
        }
        g_ += step_;
        --left_;
        const float a1 = 1.0f / (1.0f + g_ * (g_ + kK)), a2 = g_ * a1, a3 = g_ * a2;
        float* io[2] = {&x.l, &x.r};
        for (int c = 0; c < 2; ++c)
        {
            const float in = *io[c];
            const float v3 = in - ic2_[c];
            const float v1 = a1 * ic1_[c] + a2 * v3;
            const float v2 = ic2_[c] + a2 * ic1_[c] + a3 * v3;
            ic1_[c] = 2.0f * v1 - ic1_[c];
            ic2_[c] = 2.0f * v2 - ic2_[c];
            *io[c] = highPass ? in - kK * v1 - v2 : v2;
        }
    }

private:
    static constexpr float kK = 1.0f;   // 1 / Q
    float sr_ = 44100.0f, g_ = 0.0f, step_ = 0.0f;
    float ic1_[2] = {0, 0}, ic2_[2] = {0, 0};
    int left_ = 0;
    bool primed_ = false, settled_ = false;
};

// --------------------------------------------------------------------------------- voice

class Voice
{
public:
    Plan p;

    bool active() const { return p.active(); }
    void clear() { p = Plan{}; }

    // Starts the plan with its first frame at t0 (<= 0: -p.pre while the crossfade into it
    // runs before the grid line).
    void begin(const Plan& plan, double sampleRate, int t0)
    {
        p = plan;
        t_ = t0;
        k_ = -1;
        gain_ = 1.0f;
        gainMul_ = p.decay > 0.0f ? std::exp(-p.decay * 3.4538776f / (float)std::max(1, p.total)) : 1.0f;
        lp_[0] = lp_[1] = 0.0f;
        sweep_.reset((float)sampleRate);
        sweepPhase_ = (double)t0;   // Stop: the pre-roll plays at full speed
        cloudLeft_ = 0.0f;
        rng_.reseed(p.seed);
        head_ = Head{};
        tail_ = Head{};
        if (p.kind == Kind::Repeat || p.kind == Kind::Smear || p.kind == Kind::Frozen) nextRepeat(1.0f);
    }

    // One frame. toneCoeff: the one-pole Tone coefficient (1 = open); gate: the live Gate
    // fraction (a Frozen loop follows it); cloud: where a Smear edit spawns its grains (null for
    // a voice fading out). mask: the history's level-0 mask.
    Stereo render(const History& h, float toneCoeff, float gate, Cloud* cloud, int64_t mask, float sampleRate)
    {
        Stereo out;
        switch (p.kind)
        {
            case Kind::Dry: return out;
            case Kind::Stop:
            case Kind::Spin: out = renderSweep(h); break;
            default:
                if (t_ >= head_.handover) nextRepeat(gate);
                renderHead(head_, h, out);
                if (tail_.on) renderHead(tail_, h, out);
                break;
        }
        if (p.kind == Kind::Smear && t_ >= 0)
        {
            // The slice gives way to the cloud over the first half of the step: slice 1 - c^2,
            // cloud c, between equal gain (right where the grains are in phase with the slice)
            // and equal power (right where they are not): -1.2 dB at the middle on a noise,
            // +2.5 dB at worst on a sine.
            const float c = smooth((float)t_ / (0.5f * (float)p.total));
            out.l *= 1.0f - c * c;
            out.r *= 1.0f - c * c;
            if (cloud && t_ < p.total) spawnGrains(*cloud, mask, sampleRate);
        }
        if (p.kind != Kind::Frozen && t_ >= 0)
        {
            out.l *= gain_;
            out.r *= gain_;
            gain_ *= gainMul_;
        }
        if (p.kind != Kind::Frozen && p.filter != 0.0f) filter(out);
        if (toneCoeff < 1.0f)
        {
            lp_[0] += toneCoeff * (out.l - lp_[0]);
            lp_[1] += toneCoeff * (out.r - lp_[1]);
            out.l = lp_[0];
            out.r = lp_[1];
        }
        ++t_;
        return out;
    }

private:
    // One read head: a repeat (or a Frozen loop pass) playing, or the one before it finishing
    // its seam crossfade (the tail). The next head starts `fade` frames before its slot, reading
    // the audio before the slice, so each repeat's first frame lands on its slot at full level.
    struct Head
    {
        bool on = false, first = true, bounded = true;
        int level = 0, slotStart = 0, handover = INT_MAX, gateEnd = INT_MAX, stopAt = INT_MAX;
        double phase = 0.0, rate = 1.0, rateMul = 1.0, rateLo = 0.125, rateHi = 4.0;
    };

    void nextRepeat(float gate)
    {
        ++k_;
        tail_ = head_;   // the repeat that ends fades out over the new one's pre-roll
        tail_.stopAt = t_ + (k_ == 0 ? 0 : p.fade);
        Head& n = head_;
        n = Head{};
        n.on = true;
        n.first = k_ == 0;
        double r0;
        if (p.kind == Kind::Frozen)
        {
            n.slotStart = k_ == 0 ? 0 : t_ + p.fade;
            n.handover = n.slotStart + p.len - p.fade;
            n.gateEnd = gate < 0.999f ? n.slotStart + std::max(2 * p.fade, (int)std::lround(gate * (float)p.len)) : INT_MAX;
            r0 = 1.0;
        }
        else
        {
            n.slotStart = p.start[k_];
            n.handover = k_ + 1 < p.repeats ? p.start[k_ + 1] - p.fade : INT_MAX;
            n.rate = p.rateAt(k_);
            // Glide: the pitch moves `pitch` st per slot length, so each frame multiplies by this.
            n.rateMul = p.glide ? (double)semitoneRatio(p.pitch / (float)p.len) : 1.0;
            n.rateLo = (double)(semitoneRatio(kPitchBottom) * p.detune[k_]);
            n.rateHi = (double)(semitoneRatio(kPitchTop) * p.detune[k_]);
            n.level = p.levelOf(k_);
            n.bounded = p.bounded(k_);
            n.gateEnd = p.gate < 0.999f ? n.slotStart + std::max(2 * p.fade, (int)std::lround(p.gate * (float)p.len))
                                        : INT_MAX;
            r0 = n.rate;   // 1 for the first repeat: no step or glide yet, no Drift
        }
        n.phase = -(double)(n.slotStart - t_) * r0;   // so the slice's first frame plays on slotStart
    }

    void renderHead(Head& hd, const History& h, Stereo& out)
    {
        const double end = (double)(p.len - 1);
        if ((hd.bounded && hd.phase >= end) || t_ >= hd.gateEnd || t_ >= hd.stopAt)
        {
            hd.on = false;
            return;
        }
        const float fade = (float)p.fade;
        float env = 1.0f;
        if (!hd.first) env = (float)(t_ - (hd.slotStart - p.fade)) / fade;   // the first: the plugin's crossfade
        if (hd.stopAt != INT_MAX) env = std::fmin(env, (float)(hd.stopAt - t_) / fade);
        if (hd.gateEnd != INT_MAX) env = std::fmin(env, (float)(hd.gateEnd - t_) / fade);
        if (hd.bounded) env = std::fmin(env, (float)((end - hd.phase) / hd.rate) / fade);
        env = smooth(env);
        const double offset = p.reverse ? end - hd.phase : hd.phase;
        float l, r;
        h.read(hd.level, p.src, offset, l, r);
        out.l += l * env;
        out.r += r * env;
        hd.phase += hd.rate;
        if (hd.rateMul != 1.0 && t_ >= hd.slotStart)   // the glide starts on the slot
        {
            hd.rate *= hd.rateMul;
            hd.rate = hd.rate < hd.rateLo ? hd.rateLo : (hd.rate > hd.rateHi ? hd.rateHi : hd.rate);
        }
    }

    // Tape stop (speed falls linearly to 0) or spin-up (speed rises to 1, fast at first), both
    // of the step's own audio. A stop's pre-roll plays at full speed.
    Stereo renderSweep(const History& h)
    {
        Stereo out;
        const float u = (float)t_ / p.sweepFrames;
        float rate;
        if (p.kind == Kind::Stop) rate = u <= 0.0f ? 1.0f : (u >= 1.0f ? 0.0f : 1.0f - u);
        else rate = u >= 1.0f ? 1.0f : 1.0f - (1.0f - u) * (1.0f - u);
        if (rate > 0.0f)
        {
            float l, r;
            h.read(0, p.src, sweepPhase_, l, r);
            // Below about a seventh of the speed the tape is a rumble: let it go quiet.
            const float env = rate >= 0.15f ? 1.0f : smooth(rate * (1.0f / 0.15f));
            out.l = l * env;
            out.r = r * env;
        }
        sweepPhase_ += (double)rate;
        return out;
    }

    // Filter: the cutoff moves with the edit's progress. Low-pass from 18 kHz down six octaves
    // at -100 %, high-pass from 20 Hz up seven octaves at +100 %.
    void filter(Stereo& x)
    {
        if (sweep_.due())
        {
            const float u = mpc::clamp((float)(t_ + 16) / (float)p.total, 0.0f, 1.0f);
            sweep_.target(p.filter < 0.0f ? 18000.0f * std::exp2(p.filter * 6.0f * u) : 20.0f * std::exp2(p.filter * 7.0f * u));
        }
        sweep_.process(x, p.filter > 0.0f);
    }

    // Smear: grains of 30..100 ms from the slice (and up to half a slice before it), a new one
    // every half grain (two overlap), a little detuned, spread across the field, one in four
    // reversed (all of them on a reversed edit). Each grain's level is the cloud's share at the
    // grain's centre, so the cloud rises as the slice fades rather than after it.
    void spawnGrains(Cloud& cloud, int64_t mask, float sampleRate)
    {
        cloudLeft_ -= 1.0f;
        if (cloudLeft_ > 0.0f) return;
        const float length = mpc::clamp(0.6f * (float)p.len, 0.030f * sampleRate, 0.100f * sampleRate);
        cloudLeft_ += length * 0.5f * (1.0f + 0.05f * rng_.nextBipolar());
        const float level = smooth(((float)t_ + 0.5f * length) / (0.5f * (float)p.total));
        if (level < 0.02f) return;
        const double span = std::fmax(1.0, 1.5 * (double)p.len - (double)length);
        const double at = (double)p.src - 0.5 * (double)p.len + span * (double)rng_.nextFloat();
        const float cents = (15.0f + 45.0f * p.drift) * rng_.nextBipolar();
        double rate = (double)std::exp2(cents * (1.0f / 1200.0f));
        const bool back = p.reverse || rng_.nextFloat() < 0.25f;
        const double from = back ? at + rate * (double)length : at;
        if (back) rate = -rate;
        // Hann grains every half length add up to 1 where they are in phase and to about 0.87
        // in power where they are not; at 0.85, with the pan law's lift off centre, the cloud
        // sits a little under the slice's level and its peaks near the slice's.
        cloud.spawn(from, rate, length, 0.4f * rng_.nextBipolar(), 0.85f * level, mask);
    }

    Head head_, tail_;
    int t_ = 0, k_ = -1;
    double sweepPhase_ = 0.0;
    float gain_ = 1.0f, gainMul_ = 1.0f, cloudLeft_ = 0.0f;
    float lp_[2] = {0.0f, 0.0f};
    SweepFilter sweep_;
    mpc::dsp::Xorshift32 rng_{1};
};

} // namespace shard

#endif // SHARD_DSP_H
