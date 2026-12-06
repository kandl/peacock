// aura_engine.h - Aura's voices: twenty-four sine partials per voice, four voices to a SIMD
// vector, three vectors (twelve lanes: eight sounding notes and room for the ones fading out
// after giving way).
//
// SPDX-License-Identifier: MIT
//
// One partial is a sine oscillator in coupled (rotation) form:
//     u' = c u - s v        c = cos(2 pi f / sr)
//     v' = s u + c v        s = sin(2 pi f / sr)
// (u, v) walks the unit circle, so u is a sine of constant amplitude whatever f does: pitch,
// glide, bend, vibrato and Drift move a partial without a step in level. The pair (c, s) is
// scaled to unit length when it is computed, so no systematic magnitude bias can build up over
// a thirty-second pad, and the state is renormalised every 64 ticks against rounding.
//
// A partial's level is a chain, every link a documented law (tests/check.py re-implements each):
//
//   shape      Spectrum A and B are tables over the harmonic number h = k + 1 (shapeAmp below);
//              Morph interpolates them linearly, partial by partial.
//   Odd/Even   h >= 2 odd partials x (1 + oe), even x (1 - oe); h = 1 is the pitch and is left.
//   Tilt       x 2^(0.75 Tilt log2 h), so Tilt is a straight line in a log-log spectrum plot;
//              velocity adds Vel Sens x (vel - 0.7) x 0.5 to it, so a hard key is brighter.
//   Cutoff     a soft low pass across the partials: x 2^(-4 hinge(x)), x = log2(f / Cutoff),
//              hinge(x) = (x + sqrt(x^2 + 0.3)) / 2, so 24 dB per octave above the corner and
//              -6.6 dB at it. Low Cut is the same hinge mirrored.
//   Emphasis   a peak at the Cutoff: x 2^(2.6 Emphasis / (1 + 5 x^2)), half-width 0.45 octaves.
//   Damping    x 2^(-1.1 Damping^2 h^0.75 t): the higher the partial the faster it fades, like
//              a real object. t is the note's age.
//   Bloom      partials enter one after another over 6 s x Bloom^2, low to high (Bloom > 0) or
//              high to low (Bloom < 0), each over a sixth of that time, smoothstepped.
//   Shimmer    x (1 + d sin(2 pi phase)), d = 0.6 Shimmer (0.3 + 0.7 k / (kParts - 1)), each
//              partial at its own rate (Shim Rate x 0.45..1.7) and its own starting phase.
//   norm       the whole voice is divided by the root of the summed power of the audible
//              partials after the shape, Odd/Even, Tilt, Cutoff and Emphasis links, so colour
//              changes colour and not level. Damping, Bloom and Shimmer are outside it: they are
//              meant to be heard as the sound fading, arriving and twinkling.
//
// Detune is two partial sets a few cents apart. Two equal sines at f1 and f2 are exactly one
// sine at their mean times a cosine at half their difference, so the pair is rendered as one
// partial with that envelope on its left and right gains (the right a little behind, which is
// what spreads it). Above a beat of 20 Hz the envelope would need more than the control rate
// can carry, so the partial takes a fixed +-Detune / 2 offset instead, alternating by partial.
//
// Partials fade out between 0.41 and 0.45 of the sample rate and below 18 Hz, so no note
// aliases; the Partials count fades the one at its edge, so turning the count does not step the
// power normaliser. The highest sounding partial sets how many blocks of four the audio loop
// runs, so a high note and a dark patch cost less.

#ifndef AURA_ENGINE_H
#define AURA_ENGINE_H

#include "../../../shared/peacock/analog.h"

#include <cmath>
#include <cstdint>
#include <cstring>

namespace aura {

namespace an = peacock::analog;
using an::f4;
using an::i4;
using an::u4;

constexpr int kLanes = 4;
constexpr int kGroups = 3;
constexpr int kVoices = kGroups * kLanes;   // twelve lanes
constexpr int kPolyphony = 8;               // notes that sound at once
// Twenty-four partials: eight voices of them, each with its own drift, shimmer, bloom and
// stereo place, measure 0.27 % on the render harness against the set's 0.30 % budget (32 cost
// 0.33 %, 48 cost 0.48 %). The oscillator bank is the whole cost and it already runs at about
// four fifths of this machine's SIMD throughput, so the count is what the budget buys.
constexpr int kParts = 24;                  // sine partials per voice
constexpr int kBands = 16;                  // visualiser bands: the first eight partials alone,
                                            // then the other sixteen in pairs
constexpr int kChunk = 16;                  // samples per inner loop
constexpr int kTick = 32;                   // control period
constexpr int kShapes = 11;
constexpr int kSeeds = 32;                  // Random spectra, one per Seed

enum Shape { kSaw = 0, kSquare, kOrgan, kBellSh, kGlassSh, kOddSh, kEvenSh, kSubSh, kComb, kHollow, kRandomSh };
enum LfoShape { kLfoSine = 0, kLfoTriangle, kLfoSaw, kLfoSquare, kLfoSH, kLfoDrift };

// ---------------------------------------------------------------------------------- spectra

// The level of harmonic h (1..kParts) in each shape. Laws, not hand-drawn tables, so the
// checks can compare the rendered spectrum with the definition.
inline float shapeAmp(int shape, int h)
{
    const float f = (float)h;
    switch (shape)
    {
        case kSaw: return 1.0f / f;
        case kSquare: return (h & 1) ? 1.0f / f : 0.0f;
        case kOrgan:
        {
            // A drawbar registration: the harmonics a tonewheel organ's nine drawbars reach.
            static const int hh[9] = {1, 2, 3, 4, 6, 8, 10, 12, 16};
            static const float w[9] = {1.0f, 0.78f, 0.50f, 0.62f, 0.33f, 0.42f, 0.20f, 0.14f, 0.22f};
            for (int i = 0; i < 9; ++i)
                if (hh[i] == h) return w[i];
            return 0.02f / f;
        }
        case kBellSh:
        {
            // A struck bell's radiated partials: hum, prime, tierce, quint, nominal and up.
            static const float b[8] = {1.0f, 0.85f, 0.55f, 0.30f, 0.60f, 0.18f, 0.28f, 0.12f};
            return h <= 8 ? b[h - 1] : 0.12f * std::pow(8.0f / f, 1.8f);
        }
        case kGlassSh: return std::pow(f, -0.55f) * ((h & 1) ? 1.0f : 0.30f);
        case kOddSh: return (h & 1) ? std::pow(f, -0.85f) : 0.0f;
        case kEvenSh: return h == 1 ? 1.0f : ((h & 1) ? 0.0f : 1.1f / f);
        case kSubSh: return std::pow(f, -2.6f);
        case kComb:
        {
            const float c = std::cos(3.14159265f * (float)(h - 1) / 8.0f);
            return std::pow(f, -0.8f) * (0.06f + 0.94f * c * c);
        }
        case kHollow: return std::pow(f, -0.75f) * ((h & 1) ? 1.0f : 0.08f) * ((h >= 4 && h <= 9) ? 0.18f : 1.0f);
        default: return 0.0f;   // Random: one table per Seed
    }
}

struct ShapeTables
{
    float a[kShapes][kParts];        // the ten laws, each scaled so its loudest partial is 1
    float rnd[kSeeds][kParts];       // Random, one spectrum per Seed
    float log2h[kParts];             // log2 of the harmonic number
    float h075[kParts];              // h^0.75: Damping's law
    float oeSign[kParts];            // Odd/Even: +1 odd, -1 even, 0 for the pitch itself

    ShapeTables()
    {
        for (int s = 0; s < kShapes; ++s)
        {
            float peak = 1e-9f;
            for (int k = 0; k < kParts; ++k)
            {
                a[s][k] = shapeAmp(s, k + 1);
                peak = a[s][k] > peak ? a[s][k] : peak;
            }
            for (int k = 0; k < kParts; ++k) a[s][k] /= peak;
        }
        for (int s = 0; s < kSeeds; ++s)
        {
            float peak = 1e-9f;
            for (int k = 0; k < kParts; ++k)
            {
                const uint32_t u = an::hashSeed(0x9E3779B9u * (uint32_t)(s + 1) + 2654435761u * (uint32_t)(k + 1));
                const float r = (float)(u >> 8) * (1.0f / 16777216.0f);
                rnd[s][k] = std::pow((float)(k + 1), -0.9f) * (0.1f + 0.9f * r);
                peak = rnd[s][k] > peak ? rnd[s][k] : peak;
            }
            for (int k = 0; k < kParts; ++k) rnd[s][k] /= peak;
        }
        for (int k = 0; k < kParts; ++k)
        {
            const int h = k + 1;
            log2h[k] = std::log2((float)h);
            h075[k] = std::pow((float)h, 0.75f);
            oeSign[k] = h == 1 ? 0.0f : ((h & 1) ? 1.0f : -1.0f);
        }
    }
};

inline const ShapeTables& shapes()
{
    static const ShapeTables t;
    return t;
}

// The spectrum a shape index names, Random reading the Seed's own table.
inline const float* shapeTable(int shape, int seed)
{
    const ShapeTables& T = shapes();
    if (shape == kRandomSh)
    {
        const int s = seed < 1 ? 0 : (seed > kSeeds ? kSeeds - 1 : seed - 1);
        return T.rnd[s];
    }
    const int s = shape < 0 ? 0 : (shape >= kShapes ? kShapes - 1 : shape);
    return T.a[s];
}

// ---------------------------------------------------------------------------------- small maths

inline f4 vf(float x) { return f4{x, x, x, x}; }
inline float hsum(f4 x) { return (x[0] + x[1]) + (x[2] + x[3]); }
inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

// 1 / sqrt(x) for x > 0: a bit-level guess and two Newton steps (5e-6 relative).
inline f4 rsqrtv(f4 x)
{
    f4 y = an::fromBits<f4>((i4{} + 0x5F3759DF) - (an::bitsOf(x) >> 1));
    y = y * (1.5f - 0.5f * x * y * y);
    y = y * (1.5f - 0.5f * x * y * y);
    return y;
}

inline f4 sqrtv(f4 x) { return x * rsqrtv(x); }

// The fractional part of x >= 0.
inline f4 fracv(f4 x) { return x - an::toFloat<f4>(an::toInt(x)); }

// A smooth hinge: 0 well below zero, x well above, (x + sqrt(x^2 + q)) / 2 between.
inline f4 hinge(f4 x) { return 0.5f * (x + sqrtv(x * x + 0.3f)); }

// ---------------------------------------------------------------------------------- LFO

// One LFO per voice: Sine, Triangle, Saw, Square, S&H and Drift (a Catmull-Rom curve through a
// new random point every cycle). Restarts at phase 0 on every note on (key sync).
struct Lfo
{
    double phase = 0.0;
    float pts[4] = {0, 0, 0, 0};
    uint32_t rng = 0x2545F491u;

    float random()
    {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return (float)(int32_t)rng * (1.0f / 2147483648.0f);
    }

    void restart()
    {
        phase = 0.0;
        for (float& p : pts) p = random();
        pts[1] = 0.0f;
    }

    float advance(double cycles, int shape)
    {
        phase += cycles;
        if (phase >= 1.0)
        {
            const double whole = std::floor(phase);
            phase -= whole;
            const int steps = whole > 4.0 ? 4 : (int)whole;
            for (int i = 0; i < steps; ++i)
            {
                pts[0] = pts[1]; pts[1] = pts[2]; pts[2] = pts[3]; pts[3] = random();
            }
        }
        return value(shape);
    }

    float value(int shape) const
    {
        const float p = (float)phase;
        switch (shape)
        {
            case kLfoSine: return an::sinTurns(p);
            case kLfoTriangle: return p < 0.25f ? 4.0f * p : (p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f);
            case kLfoSaw: return p < 0.5f ? 2.0f * p : 2.0f * p - 2.0f;
            case kLfoSquare: return p < 0.5f ? 1.0f : -1.0f;
            case kLfoSH: return pts[1];
            default:
            {
                const float t = p, t2 = t * t, t3 = t2 * t;
                const float v = 0.5f * ((2.0f * pts[1]) + (-pts[0] + pts[2]) * t
                              + (2.0f * pts[0] - 5.0f * pts[1] + 4.0f * pts[2] - pts[3]) * t2
                              + (-pts[0] + 3.0f * pts[1] - 3.0f * pts[2] + pts[3]) * t3);
                return v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v);
            }
        }
    }
};

// ---------------------------------------------------------------------------------- settings

struct Settings
{
    int shapeA = kSaw, shapeB = kOrgan, seed = 1;
    float morph = 0.0f, tilt = 0.0f, oddEven = 0.0f, stretch = 0.0f;
    float cutHz = 20000.0f, emph = 0.0f, lowCutHz = 20.0f, noise = 0.0f;
    int parts = kParts;
    float drift = 0.0f, driftHz = 0.3f, shimmer = 0.0f, shimHz = 4.0f;
    float bloom = 0.0f, damp = 0.4f, detuneCt = 0.0f, width = 0.5f;
    float atkMs = 20.0f, decMs = 800.0f, sus = 1.0f, relMs = 600.0f;
    float mAtkMs = 200.0f, mDecMs = 1500.0f, mSus = 0.0f, mRelMs = 800.0f;
    float envCut = 0.0f, envEmph = 0.0f, envMorph = 0.0f;
    bool lsync = false;
    float lrateHz = 3.0f, lbeats = 1.0f;
    int lshape = kLfoSine;
    float lmorph = 0.0f, lcut = 0.0f, lpitch = 0.0f;
    float velSens = 0.6f, glideMs = 0.0f, transpose = 0.0f, bendRange = 2.0f;
};

struct Transport
{
    double bpm = 120.0, ppq = 0.0;
    bool playing = false;
};

// ---------------------------------------------------------------------------------- engine

class Engine
{
public:
    // A voice's normalised partials into the mix. Set by measurement: at this gain Init plays
    // the set audit's shared instrument phrase at -18.1 LUFS, the median of the set's eight
    // instruments, so Aura sits beside them at the same fader.
    static constexpr float kOutGain = 0.161f;
    static constexpr float kNoiseGain = 0.30f;    // the air layer at Noise 100 %
    static constexpr float kBeatCapHz = 20.0f;    // above this a detuned pair is offset, not beaten
    static constexpr float kDriftCents = 50.0f;   // Drift 100 %: +-50 cents per partial
    static constexpr float kBloomSec = 6.0f;      // Bloom 100 %: the last partial arrives this late

    void prepare(double sr)
    {
        sr_ = (float)sr;
        invSr_ = 1.0f / sr_;
        shapes();
        for (int g = 0; g < kGroups; ++g)
        {
            Group& G = groups_[g];
            G = Group();
            for (int l = 0; l < kLanes; ++l)
                an::setLane(G.rng, l, an::hashSeed(0x51ED27u + 977u * (uint32_t)(g * kLanes + l)));
            for (int k = 0; k < kParts; ++k) G.drift[k].setRate(0.3f, sr_ / (4 * kTick));
            G.amp.reset();
            G.menv.reset();
        }
        for (int v = 0; v < kVoices; ++v)
        {
            lanes_[v] = Lane();
            lanes_[v].lfo.rng = 0x2545F491u + 0x9E3779B9u * (uint32_t)(v + 1);
        }
        driftRate_ = -1.0f;
        tableA_ = tableB_ = nullptr;
        firstSettings_ = true;
        sinceTick_ = kTick;
        finished_ = 0;
        counter_ = 0;
        renorm_ = 0;
        dcXL_ = dcYL_ = dcXR_ = dcYR_ = 0.0f;
        dcR_ = 1.0f - 6.2831853f * 5.0f * invSr_;
    }

    void setSettings(const Settings& s, const Transport& t)
    {
        set_ = s;
        transport_ = t;
        tg_[kSmMorph] = s.morph;
        tg_[kSmTilt] = s.tilt;
        tg_[kSmOddEven] = s.oddEven;
        tg_[kSmStretch] = s.stretch;
        tg_[kSmLogCut] = std::log2(s.cutHz);
        tg_[kSmEmph] = s.emph;
        tg_[kSmLogLow] = std::log2(s.lowCutHz);
        tg_[kSmNoise] = s.noise;
        tg_[kSmDrift] = s.drift;
        tg_[kSmShim] = s.shimmer;
        tg_[kSmBloom] = s.bloom;
        tg_[kSmDamp] = s.damp;
        tg_[kSmDetune] = s.detuneCt;
        tg_[kSmWidth] = s.width;
        tg_[kSmEnvCut] = s.envCut;
        tg_[kSmEnvEmph] = s.envEmph;
        tg_[kSmEnvMorph] = s.envMorph;
        tg_[kSmLMorph] = s.lmorph;
        tg_[kSmLCut] = s.lcut;
        tg_[kSmLPitch] = s.lpitch;
        tg_[kSmTrans] = s.transpose;
        if (firstSettings_)
        {
            for (int i = 0; i < kNumSmooth; ++i) sm_[i] = tg_[i];
            firstSettings_ = false;
        }
        // A glide that reaches 95 % of the way in glideMs (three time constants), per tick.
        glideK_ = s.glideMs <= 0.0f ? 1.0f : 1.0f - std::exp(-3.0f * kTick / (s.glideMs * 0.001f * sr_));
        const float* A = shapeTable(s.shapeA, s.seed);
        const float* B = shapeTable(s.shapeB, s.seed);
        // Partials is smoothed like every other spectral control: the top partial fades in or out
        // instead of appearing, which keeps the power normaliser from stepping when the count moves.
        tg_[kSmParts] = (float)(s.parts < 1 ? 1 : (s.parts > kParts ? kParts : s.parts));
        if (A != tableA_ || B != tableB_)
        {
            tableA_ = A;
            tableB_ = B;
            for (Group& G : groups_) G.dirty = true;
        }
    }

    // Per block, before render(): nothing that depends on the block length.
    void beginBlock()
    {
        for (float& b : vizBand_) b = 0.0f;
    }

    void setBend(float b) { bend_ = b; }
    void setWheel(float w) { wheel_ = w; }
    void setChannelPressure(float p)
    {
        for (Lane& V : lanes_) if (V.active) V.pressure = p;
        chanPressure_ = p;
    }
    void setPolyPressure(int note, float p)
    {
        for (Lane& V : lanes_) if (V.active && V.note == note && !V.released) V.pressure = p;
    }

    // ------------------------------------------------------------------ voices

    // Starts voice v on a note. legato: the envelopes keep running and only the pitch moves.
    // glide: from the pitch the voice had; fromPitch >= 0: from that pitch (a new voice taking
    // over from one that gives way).
    void start(int v, int note, float vel, bool legato, bool glide, float fromPitch = -1.0f)
    {
        Lane& V = lanes_[v];
        Group& G = groups_[v / kLanes];
        const int l = v % kLanes;
        const bool sounding = V.active && !(V.killing && V.killG < 0.1f);
        const float target = (float)note;
        if (legato && sounding && !V.killing)
        {
            V.note = note;
            V.target = target;
            if (!glide) V.pitch = target;
            V.gate = true;
            V.released = false;
            return;
        }
        if (!sounding)
        {
            // A fresh voice: every partial on its own random phase (so twenty-four sines do not
            // all start at their peak), its own pan, drift, shimmer rate and beat phase.
            clearLane(G, l);
            V = Lane(V.lfo);
            V.fresh = true;
            V.pitch = fromPitch >= 0.0f ? fromPitch : target;
            if (fromPitch >= 0.0f && set_.glideMs <= 0.0f) V.pitch = target;
            uint32_t h = an::hashSeed(0xA07A1Fu + 7919u * ++counter_);
            for (int k = 0; k < kParts; ++k)
            {
                h = an::hashSeed(h + (uint32_t)k);
                const float a = (float)(h & 0xFFFF) / 65535.0f, b = (float)(h >> 16) / 65535.0f;
                G.u[k][l] = an::sinTurns(a + 0.25f);
                G.v[k][l] = an::sinTurns(a);
                G.panDir[k][l] = (k & 1 ? 1.0f : -1.0f) * (0.35f + 0.65f * b);
                G.shimPh[k][l] = b;
                G.shimRnd[k][l] = 0.45f + 1.25f * a;
                G.beatPh[k][l] = a;
                G.beatRnd[k][l] = 0.6f + 0.8f * b;
                G.beatOff[k][l] = 0.1f + 0.25f * a;
                G.drift[k].seed(l, h);
            }
            V.panVoice = ((counter_ & 1) ? 1.0f : -1.0f) * 0.25f;
            panDirty_ |= 1u << (v / kLanes);
            G.dirty = true;
        }
        else if (!glide)
            V.pitch = target;
        if (V.killing) V.killG = 1.0f;
        V.active = true;
        V.killing = false;
        V.gate = true;
        V.released = false;
        V.note = note;
        V.target = target;
        V.vel = vel;
        V.velGain = 1.0f - set_.velSens * 0.7f * (1.0f - vel);
        V.pressure = chanPressure_;
        V.age = 0.0f;
        V.lfo.restart();
        V.lfoY = 0.0f;
        V.lfoFirst = true;
        G.amp.gate(l, true);
        G.menv.gate(l, true);
        needTick_ = true;
        G.dirty = true;
        newest_ = v;
    }

    void release(int v)
    {
        Lane& V = lanes_[v];
        if (!V.active) return;
        V.gate = false;
        V.released = true;
        groups_[v / kLanes].amp.gate(v % kLanes, false);
        groups_[v / kLanes].menv.gate(v % kLanes, false);
    }

    // Fades voice v out over `ms` and frees it (a voice giving way, a program change).
    void kill(int v, float ms)
    {
        Lane& V = lanes_[v];
        if (!V.active) return;
        release(v);
        V.killing = true;
        V.killStep = (float)kTick / std::fmax(ms * 0.001f * sr_, (float)kTick);
    }

    void killAll(float ms = 8.0f)
    {
        for (int v = 0; v < kVoices; ++v) kill(v, ms);
    }

    uint32_t takeFinished()
    {
        const uint32_t f = finished_;
        finished_ = 0;
        return f;
    }

    int numActive() const
    {
        int n = 0;
        for (const Lane& V : lanes_) n += V.active ? 1 : 0;
        return n;
    }
    bool isActive(int v) const { return lanes_[v].active; }
    float loudness(int v) const { return lanes_[v].level; }
    float pitchOf(int v) const { return lanes_[v].pitch; }

    float vizBand(int b) const { return vizBand_[b]; }
    // Where the newest voice's modulated Cutoff sits, 20 Hz .. 20 kHz as 0 .. 1.
    float vizCut() const { return vizCut_; }

    // ------------------------------------------------------------------ render

    void render(float* L, float* R, int from, int to)
    {
        int pos = from;
        while (pos < to)
        {
            if (needTick_ || sinceTick_ >= kTick)
            {
                tick();
                sinceTick_ = 0;
                needTick_ = false;
            }
            int n = to - pos;
            if (n > kChunk) n = kChunk;
            if (n > kTick - sinceTick_) n = kTick - sinceTick_;
            chunk(L + pos, R + pos, n);
            sinceTick_ += n;
            pos += n;
        }
    }

private:
    enum Smooth
    {
        kSmMorph = 0, kSmTilt, kSmOddEven, kSmStretch, kSmLogCut, kSmEmph, kSmLogLow, kSmNoise,
        kSmDrift, kSmShim, kSmBloom, kSmDamp, kSmDetune, kSmWidth,
        kSmEnvCut, kSmEnvEmph, kSmEnvMorph, kSmLMorph, kSmLCut, kSmLPitch, kSmTrans, kSmParts,
        kNumSmooth
    };

    struct Lane
    {
        Lane() = default;
        explicit Lane(const Lfo& keep) : lfo(keep) {}
        bool active = false, gate = false, released = false, killing = false, fresh = false;
        int note = 60;
        float vel = 0.8f, velGain = 1.0f, pressure = 0.0f;
        float pitch = 60.0f, target = 60.0f;
        float killG = 1.0f, killStep = 0.0f;
        float level = 0.0f;       // output-referred amplitude, per tick
        float age = 0.0f;
        float panVoice = 0.0f;
        int quiet = 0;
        Lfo lfo;
        float lfoY = 0.0f;
        bool lfoFirst = true;
    };

    struct alignas(32) Group
    {
        f4 u[kParts] = {}, v[kParts] = {}, c[kParts] = {}, s[kParts] = {};
        f4 gL[kParts] = {}, gR[kParts] = {}, dgL[kParts] = {}, dgR[kParts] = {};
        f4 base[kParts] = {};                    // shape x Odd/Even x Tilt x Cutoff x Emphasis
        f4 lf2[kParts] = {}, fHz[kParts] = {}, nyq[kParts] = {};   // the partial's frequency, the band limit
        f4 lr[kParts] = {}, drifted[kParts] = {}, detOff[kParts] = {};
        f4 panL[kParts] = {}, panR[kParts] = {}, panDir[kParts] = {};
        f4 shimPh[kParts] = {}, shimRnd[kParts] = {};
        f4 beatPh[kParts] = {}, beatRnd[kParts] = {}, beatOff[kParts] = {};
        an::Drift<f4> drift[kParts];
        an::Env<f4> amp, menv;
        f4 norm = vf(1.0f);
        f4 lf0c = vf(-100.0f), cutc = vf(-100.0f), emphc = vf(-1.0f), lowc = vf(-100.0f);
        f4 tiltc = vf(-100.0f), morphc = vf(-1.0f), oec = vf(-100.0f), gvc = vf(-1.0f);
        f4 noiseG = {}, noiseA = vf(0.5f), noiseLp = {};
        u4 rng = {};
        bool beatOk[kParts] = {};  // the detuned pair beats; otherwise the partial is offset
        f4 energy = {};            // the last moving tick's per-voice power, for Steal's levels
        int blocks = 0;            // blocks of four partials that carry sound
        bool any = false;
        bool dirty = true;
        bool ramping = true;       // the gain ramps still have to be cleared
    };

    // ------------------------------------------------------------------ the control tick

    void clearLane(Group& G, int l)
    {
        for (int k = 0; k < kParts; ++k)
        {
            G.u[k][l] = 0.0f; G.v[k][l] = 0.0f;
            G.gL[k][l] = 0.0f; G.gR[k][l] = 0.0f; G.dgL[k][l] = 0.0f; G.dgR[k][l] = 0.0f;
            G.base[k][l] = 0.0f;
        }
        G.noiseLp[l] = 0.0f;
        G.energy[l] = 0.0f;
        G.amp.clear(l);
        G.menv.clear(l);
    }

    static int bandOf(int k) { return k < 8 ? k : 8 + (k - 8) / 2; }

    static f4 load(const float* p) { f4 x; std::memcpy(&x, p, sizeof x); return x; }

    void tick()
    {
        const ShapeTables& T = shapes();
        const float tickSec = (float)kTick * invSr_;
        const float a = 1.0f - std::exp(-tickSec / 0.015f);
        for (int i = 0; i < kNumSmooth; ++i) sm_[i] += a * (tg_[i] - sm_[i]);

        // the live partial count, and whether it is still moving (the frequencies and the band
        // limit are recomputed while it travels, so the fading partial follows it)
        const float partsSm = sm_[kSmParts];
        const bool partsMoved = std::fabs(partsSm - partsSeen_) > 1.0e-4f;
        partsSeen_ = partsSm;

        const float envRate = sr_ / (float)kTick;
        const float lfoHz = set_.lsync ? (float)(transport_.bpm / 60.0) / std::fmax(set_.lbeats, 1e-3f) : set_.lrateHz;
        const float bendSt = bend_ * set_.bendRange;
        const float lfoA = 1.0f - std::exp(-tickSec / 0.0015f);

        // Drift wanders well under a hertz: it moves every fourth tick.
        driftPhase_ = (driftPhase_ + 1) & 3;
        const float drift = sm_[kSmDrift];
        const bool doDrift = drift > 1e-4f;
        if (doDrift && std::fabs(set_.driftHz - driftRate_) > 1e-4f)
        {
            driftRate_ = set_.driftHz;
            for (Group& G : groups_)
                for (int k = 0; k < kParts; ++k) G.drift[k].setRate(driftRate_, sr_ / (4 * kTick));
        }
        const float driftOct = drift * drift * kDriftCents / 1200.0f;

        // Stretch: the partial ratios are h^(1 + 0.25 Stretch), harmonic at 0.
        const float stretchExp = 1.0f + 0.25f * sm_[kSmStretch];
        if (std::fabs(stretchExp - stretchNow_) > 1e-6f)
        {
            stretchNow_ = stretchExp;
            for (Group& G : groups_)
            {
                for (int k = 0; k < kParts; ++k) G.lr[k] = vf(stretchExp * T.log2h[k]);
                G.dirty = true;
            }
        }

        const float oe = sm_[kSmOddEven];
        const float morph = sm_[kSmMorph];
        const float emph = sm_[kSmEmph];
        const float logCut = sm_[kSmLogCut], logLow = sm_[kSmLogLow];
        const float width = sm_[kSmWidth];
        const float damp = sm_[kSmDamp];
        const float dampK = damp * damp * 1.1f;
        const float shim = sm_[kSmShim];
        const float detune = sm_[kSmDetune];
        const float bloom = sm_[kSmBloom];
        const float bloomSec = kBloomSec * bloom * bloom;
        const float bloomRise = std::fmax(bloomSec * (1.0f / 6.0f), 0.004f);
        const bool doBloom = bloomSec > 1e-4f;
        const bool doShim = shim > 1e-4f;
        const bool doDetune = detune > 1e-3f;
        const bool doDamp = dampK > 1e-5f;
        const float noise = sm_[kSmNoise];
        const float noiseLvl = noise * noise * kNoiseGain;
        f4 bandNow[kBands] = {};      // the four lanes stay apart until the end: one hsum per band
        ++renorm_;
        const bool doRenorm = (renorm_ & 63) == 0;

        for (int g = 0; g < kGroups; ++g)
        {
            Group& G = groups_[g];
            bool any = false;
            float lf0[kLanes], cutL[kLanes], emphL[kLanes], morphL[kLanes], tiltL[kLanes], ageL[kLanes];
            float gainV[kLanes], noiseV[kLanes];
            for (int l = 0; l < kLanes; ++l)
            {
                Lane& V = lanes_[g * kLanes + l];
                lf0[l] = 0.0f; cutL[l] = logCut; emphL[l] = emph; morphL[l] = morph; tiltL[l] = 0.0f;
                ageL[l] = 0.0f; gainV[l] = 0.0f; noiseV[l] = 0.0f;
                if (!V.active) continue;
                any = true;
                V.age += tickSec;
                ageL[l] = V.age;
                V.pitch += glideK_ * (V.target - V.pitch);
                // the LFO through a 1.5 ms one-pole, so a Square or S&H edge never steps a level
                const float lfoRaw = V.lfo.advance((double)lfoHz * tickSec, set_.lshape);
                V.lfoY = V.lfoFirst ? lfoRaw : V.lfoY + lfoA * (lfoRaw - V.lfoY);
                V.lfoFirst = false;
                const float st = V.pitch + sm_[kSmTrans] + bendSt + sm_[kSmLPitch] * V.lfoY;
                lf0[l] = (st - 69.0f) * (1.0f / 12.0f) + 8.78135971f;   // log2(440)
                // the mod envelope and the LFO on the spectrum: cutoff in octaves, the rest in points
                const float me = G.menv.level()[l];
                const float press = clampf(0.5f * (wheel_ + V.pressure), 0.0f, 1.0f);
                cutL[l] = clampf(logCut + 5.0f * (sm_[kSmEnvCut] * me + sm_[kSmLCut] * V.lfoY) + 2.0f * press,
                                 std::log2(20.0f), std::log2(22000.0f));
                emphL[l] = clampf(emph + sm_[kSmEnvEmph] * me, 0.0f, 1.0f);
                morphL[l] = clampf(morph + sm_[kSmEnvMorph] * me + sm_[kSmLMorph] * V.lfoY, 0.0f, 1.0f);
                // Tilt, with velocity: a hard key is brighter
                tiltL[l] = 0.75f * sm_[kSmTilt] + set_.velSens * (V.vel - 0.7f) * 0.5f;
                if (V.killing) V.killG = std::fmax(0.0f, V.killG - V.killStep);
                gainV[l] = kOutGain * V.velGain * V.killG;
                noiseV[l] = noiseLvl * V.velGain * V.killG;
            }
            G.any = any;
            if (!any)
            {
                G.amp.set(set_.atkMs, set_.decMs, set_.sus, set_.relMs, envRate);
                G.menv.set(set_.mAtkMs, set_.mDecMs, set_.mSus, set_.mRelMs, envRate);
                continue;
            }
            G.amp.set(set_.atkMs, set_.decMs, set_.sus, set_.relMs, envRate);
            G.menv.set(set_.mAtkMs, set_.mDecMs, set_.mSus, set_.mRelMs, envRate);
            const f4 ampNow = G.amp.next();
            G.menv.next();

            const f4 LF0 = load(lf0), CUT = load(cutL), EMPH = load(emphL), MORPH = load(morphL);
            const f4 TILT = load(tiltL), AGE = load(ageL);
            const f4 GV = load(gainV) * ampNow;
            const f4 OE = vf(oe);

            // Detune, before the frequencies: each partial is a pair Detune cents apart, read as
            // the pair's own beating envelope. Above kBeatCapHz the envelope would outrun the
            // control rate, so the partial takes a fixed +-Detune / 2 offset instead (alternating
            // by partial), which is the same two sets a few cents apart with the beat left out.
            bool detChanged = false;
            if (doDetune || detuneWas_)
            {
                const float ratio = std::exp2(detune / 1200.0f) - 1.0f;
                const float off = 0.5f * detune / 1200.0f;
                for (int k = 0; k < kParts; ++k)
                {
                    const f4 half = (0.5f * ratio) * G.beatRnd[k] * G.fHz[k];
                    const bool ok = doDetune && !an::any(half > kBeatCapHz);
                    if (ok != G.beatOk[k]) detChanged = true;
                    G.beatOk[k] = ok;
                    const f4 want = ok || !doDetune ? f4{} : vf((k & 1) ? off : -off);
                    if (an::any(want != G.detOff[k])) detChanged = true;
                    G.detOff[k] = want;
                    if (ok) G.beatPh[k] = fracv(G.beatPh[k] + half * tickSec);
                }
            }
            detuneWas_ = doDetune;

            const bool dirty = G.dirty;
            G.dirty = false;
            const bool driftNow = doDrift && driftPhase_ == 0;
            const bool fq = dirty || driftNow || detChanged || partsMoved ||
                            an::any(LF0 != G.lf0c) || (!doDrift && driftWas_);
            const bool sp = fq || dirty || an::any(CUT != G.cutc) || an::any(EMPH != G.emphc) ||
                            an::any(MORPH != G.morphc) || an::any(TILT != G.tiltc) || an::any(OE != G.oec);
            if (fq) G.lf0c = LF0;
            G.cutc = CUT; G.emphc = EMPH; G.morphc = MORPH; G.tiltc = TILT; G.oec = OE;

            if (fq)
            {
                const f4 nyqHi = vf(0.45f), low = vf(18.0f);
                for (int k = 0; k < kParts; ++k)
                {
                    if (driftNow) G.drifted[k] = G.drift[k].next() * driftOct;
                    else if (!doDrift) G.drifted[k] = f4{};
                    const f4 lf = LF0 + G.lr[k] + G.drifted[k] + G.detOff[k];
                    G.lf2[k] = lf;
                    const f4 f = an::fastExp2(lf);
                    G.fHz[k] = f;
                    const f4 p = an::clampv(f * invSr_, 1e-6f, 0.45f);
                    // the band limit, and the partial count's own fade: partial k is in while
                    // the count is past k + 1 and fades out over the one before that
                    G.nyq[k] = an::clampv((nyqHi - f * invSr_) * 25.0f, 0.0f, 1.0f) *
                               an::clampv((f - low) * 0.125f, 0.0f, 1.0f) *
                               std::fmin(std::fmax(partsSm - (float)k, 0.0f), 1.0f);
                    f4 cc = an::sinTurns(p + 0.25f), ss = an::sinTurns(p);
                    // scale the pair to unit length: no systematic magnitude bias over a long pad
                    const f4 r = 1.5f - 0.5f * (cc * cc + ss * ss);
                    G.c[k] = cc * r;
                    G.s[k] = ss * r;
                }
            }
            driftWas_ = doDrift;

            if (sp)
            {
                // the static spectrum: shape morph, Odd/Even, Tilt, the soft low pass, Emphasis
                // and Low Cut, and the power normaliser over the audible partials
                f4 power = {};
                int top = 0;
                const f4 LOW = vf(logLow);
                for (int k = 0; k < kParts; ++k)
                {
                    const f4 amp = (vf(tableA_[k]) + MORPH * vf(tableB_[k] - tableA_[k])) *
                                   (1.0f + OE * vf(T.oeSign[k]));
                    const f4 x = G.lf2[k] - CUT;
                    const f4 logG = TILT * vf(T.log2h[k]) - 4.0f * hinge(x)
                                  + (2.6f * EMPH) * an::rcp(1.0f + 5.0f * x * x)
                                  - 4.0f * hinge(LOW - G.lf2[k]);
                    const f4 gw = an::vmax(amp, f4{}) * an::fastExp2(logG) * G.nyq[k];
                    G.base[k] = gw;
                    power += gw * gw;
                    if (an::any(gw > 2.0e-4f)) top = k + 1;
                }
                G.blocks = (top + 3) / 4;
                G.norm = rsqrtv(an::vmax(power, vf(1.0e-4f)));
            }

            // pans, when a voice started or Width moved
            if (panDirty_ & (1u << g) || std::fabs(width - panWidth_[g]) > 1e-4f)
            {
                panWidth_[g] = width;
                panDirty_ &= ~(1u << g);
                float pan[kLanes];
                for (int l = 0; l < kLanes; ++l) pan[l] = lanes_[g * kLanes + l].panVoice * width;
                const f4 P = load(pan);
                for (int k = 0; k < kParts; ++k)
                {
                    const f4 pk = an::clampv(P + width * G.panDir[k], -1.0f, 1.0f);
                    const f4 th = (1.0f + pk) * 0.125f;
                    G.panL[k] = an::sinTurns(th + 0.25f);
                    G.panR[k] = an::sinTurns(th);
                }
            }

            // the live gains: Damping, Bloom, Shimmer, Detune's beat, the voice gain and the pans
            f4 fresh = {};
            for (int l = 0; l < kLanes; ++l)
                if (lanes_[g * kLanes + l].fresh) { fresh[l] = 1.0f; lanes_[g * kLanes + l].fresh = false; }
            const bool anyFresh = an::any(fresh != 0.0f);
            const bool still = !sp && !anyFresh && !doDamp && !doBloom && !doShim && !doDetune &&
                               !an::any(GV != G.gvc);
            G.gvc = GV;
            const float invTick = 1.0f / (float)kTick;
            const f4 norm = G.norm * GV;
            const float detScale = 1.0f + 0.41421356f * std::fmin(1.0f, detune * 0.1f);
            f4 energy = {};
            const bool bands = (renorm_ & 1) == 0;
            if (!still)
            {
                for (int k = 0; k < kParts; ++k)
                {
                    f4 g = G.base[k] * norm;
                    if (doDamp) g *= an::fastExp2(an::vmax(vf(-40.0f), vf(-dampK * T.h075[k]) * AGE));
                    if (doBloom)
                    {
                        const float frac = kParts > 1 ? (float)k / (float)(kParts - 1) : 0.0f;
                        const float at = bloomSec * (bloom > 0.0f ? frac : 1.0f - frac);
                        const f4 u = an::clampv((AGE - at) * (1.0f / bloomRise), 0.0f, 1.0f);
                        g *= u * u * (3.0f - 2.0f * u);
                    }
                    if (doShim)
                    {
                        const float d = 0.6f * shim * (0.3f + 0.7f * (kParts > 1 ? (float)k / (float)(kParts - 1) : 0.0f));
                        G.shimPh[k] = fracv(G.shimPh[k] + (set_.shimHz * tickSec) * G.shimRnd[k]);
                        g *= 1.0f + d * an::sinTurns(G.shimPh[k]);
                    }
                    f4 tL = g * G.panL[k], tR = g * G.panR[k];
                    // A beating pair carries the same power as the single partial it replaces, so
                    // it is scaled by root two; a pair rendered as an offset is one sine and is not.
                    if (doDetune && G.beatOk[k])
                    {
                        tL *= detScale * an::sinTurns(fracv(G.beatPh[k] + 0.25f));
                        tR *= detScale * an::sinTurns(fracv(G.beatPh[k] + 0.25f + G.beatOff[k] * width));
                    }
                    if (anyFresh)
                    {
                        G.gL[k] = fresh != 0.0f ? tL : G.gL[k];
                        G.gR[k] = fresh != 0.0f ? tR : G.gR[k];
                    }
                    G.dgL[k] = (tL - G.gL[k]) * invTick;
                    G.dgR[k] = (tR - G.gR[k]) * invTick;
                    const f4 e = tL * tL + tR * tR;
                    energy += e;
                    if (bands) bandNow[bandOf(k)] += e;
                }
                G.ramping = true;
                G.energy = energy;
            }
            else
            {
                // Nothing in the gains moved. Stop the ramps once, then leave the partials alone:
                // the levels and the band energies are the ones the last moving tick left.
                if (G.ramping)
                {
                    for (int k = 0; k < kParts; ++k) { G.dgL[k] = f4{}; G.dgR[k] = f4{}; }
                    G.ramping = false;
                }
                energy = G.energy;
                if (bands)
                    for (int k = 0; k < kParts; ++k)
                        bandNow[bandOf(k)] += G.gL[k] * G.gL[k] + G.gR[k] * G.gR[k];
            }

            // the oscillator state back on the unit circle, against rounding over a long pad
            if (doRenorm)
                for (int k = 0; k < kParts; ++k)
                {
                    const f4 r = 1.5f - 0.5f * (G.u[k] * G.u[k] + G.v[k] * G.v[k]);
                    G.u[k] *= r;
                    G.v[k] *= r;
                }

            // the air layer: white noise through a one-pole at the voice's own cutoff
            G.noiseG = load(noiseV) * ampNow;
            G.noiseA = an::onePoleG(an::clampv(an::fastExp2(CUT) * invSr_, 1.0e-5f, 0.45f));

            // voice ends: the envelope idle, or the fade finished
            for (int l = 0; l < kLanes; ++l)
            {
                const int vi = g * kLanes + l;
                Lane& V = lanes_[vi];
                if (!V.active) continue;
                V.level = std::sqrt(std::fmax(energy[l], 0.0f));
                bool done = false;
                if (V.killing && V.killG <= 0.0f)
                {
                    if (V.quiet++ >= 1) done = true;     // one tick more: the gains ramped to zero
                }
                else if (G.amp.idle(l) && V.age > 0.02f)
                    done = true;
                if (done)
                {
                    V.active = false;
                    clearLane(G, l);
                    finished_ |= 1u << vi;
                }
            }
        }
        if (lanes_[newest_].active) vizCut_ = clampf((groups_[newest_ / kLanes].cutc[newest_ % kLanes] -
                                                      4.32192809f) * (1.0f / 9.96578428f), 0.0f, 1.0f);
        const bool bands = (renorm_ & 1) == 0;
        if (bands)
            for (int b = 0; b < kBands; ++b)
                vizBand_[b] = std::fmax(vizBand_[b], std::sqrt(std::fmax(hsum(bandNow[b]), 0.0f)));
    }

    // ------------------------------------------------------------------ audio

    void chunk(float* L, float* R, int n)
    {
        f4 accL[kChunk], accR[kChunk];
        for (int i = 0; i < n; ++i) { accL[i] = f4{}; accR[i] = f4{}; }
        for (int g = 0; g < kGroups; ++g)
        {
            Group& G = groups_[g];
            if (!G.any) continue;
            partials(G, accL, accR, n);
            if (an::any(G.noiseG > 1.0e-7f))
            {
                f4 lp = G.noiseLp;
                const f4 a = G.noiseA, gn = G.noiseG;
                for (int i = 0; i < n; ++i)
                {
                    lp += a * (an::bipolarNoise<f4>(G.rng) - lp);
                    const f4 o = lp * gn;
                    accL[i] += o;
                    accR[i] += o;
                }
                G.noiseLp = lp;
            }
        }
        // The four lanes down to one stereo pair, through a 5 Hz DC blocker. Two scalar filters,
        // not one of four lanes: packing two sums into a vector and reading two lanes back out
        // costs more than the four adds it saves.
        float xl = dcXL_, yl = dcYL_, xr = dcXR_, yr = dcYR_;
        const float r = dcR_;
        for (int i = 0; i < n; ++i)
        {
            const float l = hsum(accL[i]), rr = hsum(accR[i]);
            yl = l - xl + r * yl;
            xl = l;
            yr = rr - xr + r * yr;
            xr = rr;
            L[i] += yl;
            R[i] += yr;
        }
        dcXL_ = xl; dcYL_ = yl; dcXR_ = xr; dcYR_ = yr;
    }

    // Four partials at a time over the chunk: the rotation, then the ramped output gains.
    void partials(Group& G, f4* oL, f4* oR, int n)
    {
        for (int kb = 0; kb < G.blocks * 4; kb += 4)
        {
            f4 u0 = G.u[kb], u1 = G.u[kb + 1], u2 = G.u[kb + 2], u3 = G.u[kb + 3];
            f4 v0 = G.v[kb], v1 = G.v[kb + 1], v2 = G.v[kb + 2], v3 = G.v[kb + 3];
            f4 l0 = G.gL[kb], l1 = G.gL[kb + 1], l2 = G.gL[kb + 2], l3 = G.gL[kb + 3];
            f4 r0 = G.gR[kb], r1 = G.gR[kb + 1], r2 = G.gR[kb + 2], r3 = G.gR[kb + 3];
            const f4 c0 = G.c[kb], c1 = G.c[kb + 1], c2 = G.c[kb + 2], c3 = G.c[kb + 3];
            const f4 s0 = G.s[kb], s1 = G.s[kb + 1], s2 = G.s[kb + 2], s3 = G.s[kb + 3];
            const f4 dl0 = G.dgL[kb], dl1 = G.dgL[kb + 1], dl2 = G.dgL[kb + 2], dl3 = G.dgL[kb + 3];
            const f4 dr0 = G.dgR[kb], dr1 = G.dgR[kb + 1], dr2 = G.dgR[kb + 2], dr3 = G.dgR[kb + 3];
            for (int i = 0; i < n; ++i)
            {
                const f4 a0 = c0 * u0 - s0 * v0; v0 = s0 * u0 + c0 * v0; u0 = a0;
                const f4 a1 = c1 * u1 - s1 * v1; v1 = s1 * u1 + c1 * v1; u1 = a1;
                const f4 a2 = c2 * u2 - s2 * v2; v2 = s2 * u2 + c2 * v2; u2 = a2;
                const f4 a3 = c3 * u3 - s3 * v3; v3 = s3 * u3 + c3 * v3; u3 = a3;
                l0 += dl0; l1 += dl1; l2 += dl2; l3 += dl3;
                r0 += dr0; r1 += dr1; r2 += dr2; r3 += dr3;
                oL[i] += (a0 * l0 + a1 * l1) + (a2 * l2 + a3 * l3);
                oR[i] += (a0 * r0 + a1 * r1) + (a2 * r2 + a3 * r3);
            }
            G.u[kb] = u0; G.u[kb + 1] = u1; G.u[kb + 2] = u2; G.u[kb + 3] = u3;
            G.v[kb] = v0; G.v[kb + 1] = v1; G.v[kb + 2] = v2; G.v[kb + 3] = v3;
            G.gL[kb] = l0; G.gL[kb + 1] = l1; G.gL[kb + 2] = l2; G.gL[kb + 3] = l3;
            G.gR[kb] = r0; G.gR[kb + 1] = r1; G.gR[kb + 2] = r2; G.gR[kb + 3] = r3;
        }
        // the silent partials above the audible ones keep their gains moving with the rest
        for (int k = G.blocks * 4; k < kParts; ++k)
        {
            G.gL[k] += G.dgL[k] * (float)n;
            G.gR[k] += G.dgR[k] * (float)n;
        }
    }

    // ------------------------------------------------------------------ state

    Group groups_[kGroups];
    Lane lanes_[kVoices];
    Settings set_;
    Transport transport_;
    float sm_[kNumSmooth] = {}, tg_[kNumSmooth] = {};
    bool firstSettings_ = true;
    float sr_ = 44100.0f, invSr_ = 1.0f / 44100.0f;
    float glideK_ = 1.0f;
    float bend_ = 0.0f, wheel_ = 0.0f, chanPressure_ = 0.0f;
    float driftRate_ = -1.0f, stretchNow_ = -1.0f;
    int driftPhase_ = 0;
    bool driftWas_ = false;
    bool detuneWas_ = false;
    const float* tableA_ = nullptr;
    const float* tableB_ = nullptr;
    float partsSeen_ = (float)kParts;
    float panWidth_[kGroups] = {-1.0f, -1.0f, -1.0f};
    uint32_t panDirty_ = 0;
    int sinceTick_ = kTick;
    bool needTick_ = false;
    uint32_t finished_ = 0, counter_ = 0, renorm_ = 0;
    int newest_ = 0;
    float vizBand_[kBands] = {};
    float vizCut_ = 1.0f;
    float dcXL_ = 0.0f, dcYL_ = 0.0f, dcXR_ = 0.0f, dcYR_ = 0.0f;
    float dcR_ = 0.9993f;
};

} // namespace aura

#endif // AURA_ENGINE_H
