// felt_engine.h - Felt's voices: sixteen modal partials per voice, four voices to a SIMD vector,
// five vectors (twenty lanes: sixteen sounding notes and room for the ones fading out after
// giving way), plus the one tape and the one age every voice goes through.
//
// SPDX-License-Identifier: MIT
//
// One partial is a two-pole resonator in coupled form (a rotation by the partial's frequency,
// scaled by its decay per sample), as Glass's are (plugins/Glass/src/glass_engine.h; the
// resonator, the series for r, the Nyquist fade, the power normaliser, the tick and chunk
// scheduling, the strike pulse and the kill fade are that file's, adapted - Felt does not
// include it):
//     u' = c u - s v + x            c = r cos(2 pi f / sr), s = r sin(2 pi f / sr)
//     v' = s u + c v                r = 10^(-3 / (T60 sr))
// Its amplitude does not jump when f or r change, so pitch, glide, drift, wow and damping move
// without a click. x is the hammer's force.
//
// Unlike Glass a voice sums to one channel: the pickup of a tine piano is mono, and the stereo
// picture here is the keyboard's (low left, high right) and the auto-pan's, not the body's. That
// halves the output-gain work and lets the pickup's nonlinearity sit on the voice's own sum.
//
// Models (chosen at note on, so a change leaves sounding notes alone):
//   Felt  a felt-damped upright string: partials at k sqrt(1 + B k^2) with B from the key (the
//         treble is stiffer), radiated through a hammer-position comb (a hammer an eighth of the
//         way along the string nearly cancels partial 8). Two or three strings per note, by key,
//         beating against each other (String Beat). A soft hammer: the contact time falls with
//         Hardness and with velocity, so a soft note is dark and a hard one opens up.
//   Tine  a struck tine and its tone bar: the note, a strong octave from the bar, and the tine's
//         own bending modes (6.27, 17.55, 34.4, 56.8) for the bell in the attack. An
//         electromagnetic pickup whose even-order nonlinearity grows with the tine's swing
//         (Bark), and whose level falls across the keyboard as a real one's does.
//   Reed  a struck reed: odd partials strong, even ones faint, a gritty odd-order pickup, and a
//         release that darkens (the upper partials damp faster than the note).
//   Toy   metal rods: a free bar's modes (1, 2.76, 5.40, 8.93 ...), short, bright, mechanical.
//
// Wear: Drift (each voice wanders on its own, an::Drift), Detune (a seeded offset per key: the
// instrument's tuning stretch and a few notes out), one tape for every voice (Wow and Flutter as
// a shared pitch offset, Age as high loss, hiss and dropouts after the mix), and Mechanics (the
// key's thump, the hammer's felt and the damper landing).

#ifndef FELT_ENGINE_H
#define FELT_ENGINE_H

#include "../../../shared/peacock/analog.h"

#include <cmath>
#include <cstdint>
#include <cstring>

namespace felt {

namespace an = peacock::analog;
using an::f4;
using an::i4;
using an::u4;

constexpr int kLanes = 4;
constexpr int kGroups = 5;
constexpr int kVoices = kGroups * kLanes;   // twenty lanes
constexpr int kPolyphony = 16;              // notes that sound at once
constexpr int kModes = 16;
constexpr int kChunk = 16;                  // samples per inner loop
constexpr int kTick = 32;                   // control period: pitch, decay, gains
constexpr int kBands = 12;                  // visualiser key bands, A0 up

enum Model { kFelt = 0, kTine, kReed, kToy, kNumModels };

// ---------------------------------------------------------------------------------- models

struct ModelDef
{
    const char* name;
    float ratio[kModes];     // partial frequency over the note's (Felt computes its own)
    float gain[kModes];      // how strongly it radiates
    float alpha;             // damping law: a partial's decay rate goes as ratio^alpha
    float keyRate;           // decay against the key: rate x 2^(keyRate (key - 60) / 12)
    float decayScale;        // what the Decay control means for this model
    float contactMs;         // the hammer's contact time at Hardness 0, velocity 0
    float relTilt;           // how much faster the upper partials damp after release
    float bark2, bark3;      // the pickup at Bark 100 %: even and odd shaping
    float keyLevel;          // output against the key: x 2^(keyLevel (key - 60) / 12)
};

static const ModelDef kModelDefs[kNumModels] = {
    // Felt: the ratios are computed per key from the string's stiffness; the gains are the
    // hammer-position comb of a hammer an eighth of the way along the string and a third of
    // that wide, (|sin(pi k / 8)| exp(-(pi k / 20)^2 / 2) + 0.085) / k, so partial 8 nearly
    // cancels and the second lobe above it is smeared, over a radiation tilt of 1 / k.
    {"Felt",
     {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16},
     {1.000f, 0.819f, 0.656f, 0.489f, 0.330f, 0.194f, 0.091f, 0.023f, 0.054f, 0.063f, 0.057f,
      0.046f, 0.033f, 0.023f, 0.016f, 0.011f},
     0.62f, 0.62f, 1.00f, 8.0f, 0.30f, 0.0f, 0.00f, 0.0f},
    // Tine: the note, the tone bar's octave, then the tine's bending modes (the bell).
    {"Tine",
     {1.000f, 2.000f, 3.010f, 4.020f, 6.270f, 8.200f, 11.40f, 14.90f, 17.55f, 21.40f, 26.00f,
      31.20f, 34.40f, 40.00f, 47.00f, 56.80f},
     {1.000f, 0.700f, 0.110f, 0.060f, 0.300f, 0.050f, 0.060f, 0.040f, 0.220f, 0.030f, 0.030f,
      0.022f, 0.140f, 0.018f, 0.016f, 0.080f},
     0.42f, 0.34f, 1.35f, 2.0f, 0.18f, 1.60f, 0.00f, -0.22f},
    // Reed: odd partials strong, even ones faint; a gritty odd-order pickup.
    {"Reed",
     {1.000f, 2.010f, 3.000f, 4.030f, 5.000f, 6.200f, 7.000f, 9.000f, 11.00f, 13.00f, 15.00f,
      17.00f, 19.00f, 21.00f, 23.00f, 25.00f},
     {1.000f, 0.180f, 0.620f, 0.100f, 0.420f, 0.070f, 0.300f, 0.220f, 0.160f, 0.120f, 0.090f,
      0.070f, 0.055f, 0.045f, 0.035f, 0.030f},
     0.78f, 0.46f, 0.85f, 2.5f, 0.55f, 0.00f, -1.50f, -0.10f},
    // Toy: a free bar's bending modes, short and bright.
    {"Toy",
     {1.000f, 2.7565f, 5.4039f, 8.9330f, 13.3443f, 18.6379f, 24.8135f, 31.8712f, 39.8110f,
      48.6328f, 58.3367f, 68.9226f, 80.3906f, 92.7407f, 105.973f, 120.088f},
     {1.000f, 0.450f, 0.220f, 0.130f, 0.080f, 0.050f, 0.035f, 0.025f, 0.018f, 0.013f, 0.010f,
      0.008f, 0.006f, 0.005f, 0.004f, 0.003f},
     0.50f, 0.52f, 0.34f, 0.55f, 0.26f, 0.00f, 0.50f, 0.0f},
};

// log2 of every ratio and of the harmonic each partial aims at (Stretch 0 % puts it there).
struct ModelTables
{
    float lm[kNumModels][kModes] = {};
    float lh[kNumModels][kModes] = {};
    float g[kNumModels][kModes] = {};

    ModelTables()
    {
        for (int m = 0; m < kNumModels; ++m)
            for (int k = 0; k < kModes; ++k)
            {
                lm[m][k] = std::log2(kModelDefs[m].ratio[k]);
                lh[m][k] = std::log2(std::fmax(1.0f, std::round(kModelDefs[m].ratio[k])));
                g[m][k] = kModelDefs[m].gain[k];
            }
    }
};

inline const ModelTables& models()
{
    static const ModelTables t;
    return t;
}

// The string's stiffness: partial k of the note sits at k sqrt(1 + B k^2). B is smallest in the
// middle of the keyboard and rises steeply in the treble, as a real instrument's does.
inline float stiffnessOf(float key)
{
    return 6.0e-5f * (1.0f + std::exp2((key - 64.0f) / 12.0f));
}

// ---------------------------------------------------------------------------------- small maths

inline f4 vf(float x) { return f4{x, x, x, x}; }
inline float hsum(f4 x) { return (x[0] + x[1]) + (x[2] + x[3]); }

// 1 / sqrt(x) for x > 0: a bit-level guess and two Newton steps (5e-6 relative).
inline f4 rsqrtv(f4 x)
{
    f4 y = an::fromBits<f4>((i4{} + 0x5F3759DF) - (an::bitsOf(x) >> 1));
    y = y * (1.5f - 0.5f * x * y * y);
    y = y * (1.5f - 0.5f * x * y * y);
    return y;
}

inline f4 fracv(f4 x) { return x - an::toFloat<f4>(an::toInt(x)); }

inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

// A key's own detune, -1..1 with a peak of exactly 1: a shaped random per key (most keys a little
// out, a few well out) over the instrument's tuning stretch (the treble sharp, the bass flat).
inline float keyDetuneUnit(int note, int seed)
{
    const uint32_t h = an::hashSeed(0x9E3779B9u * (uint32_t)(note + 1) + 0x85EBCA6Bu * (uint32_t)(seed + 1));
    const float a = (float)(h & 0xFFFFFFu) * (1.0f / 8388608.0f) - 1.0f;   // -1..1
    const float shaped = a * (0.25f + 0.75f * a * a);
    const float stretch = clampf(((float)note - 60.0f) / 40.0f, -1.0f, 1.0f);
    return (shaped + 0.35f * stretch) * (1.0f / 1.35f);
}

// ---------------------------------------------------------------------------------- settings

struct Settings
{
    int model = kFelt;
    float hard = 0.45f, unisonCt = 6.0f, bark = 0.30f, body = 0.5f, mech = 0.35f;
    float decayMs = 7000.0f, damper = 0.70f, stretch = 0.5f, tone = 0.0f, atkMs = 0.5f;
    float drift = 0.0f, detuneCt = 0.0f;
    int seed = 7;
    float wow = 0.0f, wowHz = 0.6f, flutter = 0.0f, age = 0.0f;
    float trem = 0.0f;
    bool tsync = false;
    float trateHz = 5.5f, tbeats = 0.5f, tpan = 0.0f;
    float width = 0.4f, velSens = 0.6f;
    float glideMs = 0.0f, transpose = 0.0f, bendRange = 2.0f;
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
    static constexpr float kHitGain = 2.2f;        // hammer pulse (unit area)
    static constexpr float kFeltGain = 0.55f;      // the hammer's felt into the partials, at Mechanics 100 %
    static constexpr float kFeltDirect = 0.030f;   // and heard directly
    static constexpr float kThumpGain = 0.060f;    // the key's thud at Mechanics 100 %
    static constexpr float kThumpHz = 86.0f;
    static constexpr float kThumpT60 = 0.095f;
    static constexpr float kRelGain = 0.024f;      // the damper landing at Mechanics 100 %
    static constexpr float kBodyGain = 0.9f;       // the body resonances at Body 100 %
    static constexpr float kOutGain = 0.0353f;   // Init on the set's shared phrase: -18.1 LUFS
    static constexpr float kHissGain = 0.0014f;    // tape hiss at Age 100 %
    static constexpr float kPickPre = 2.2f;        // level into the pickup's nonlinearity
    static constexpr float kWowCents = 34.0f;      // the tape's wow at 100 %
    static constexpr float kFlutterCents = 30.0f;

    void prepare(double sr)
    {
        sr_ = (float)sr;
        invSr_ = 1.0f / sr_;
        models();
        for (int g = 0; g < kGroups; ++g)
        {
            Group& G = groups_[g];
            G = Group();
            for (int l = 0; l < kLanes; ++l)
            {
                an::setLane(G.rng, l, an::hashSeed(0x51ED27u + 977u * (uint32_t)(g * kLanes + l)));
                G.drift.seed(l, an::hashSeed(0xB5297A4Du + 2749u * (uint32_t)(g * kLanes + l)));
            }
            G.drift.setRate(0.2f, sr_ / (2 * kTick));
        }
        for (int v = 0; v < kVoices; ++v) lanes_[v] = Lane();
        driftRate_ = -1.0f;
        tape_ = Tape();
        post_ = Post();
        post_.dcR = 1.0f - 6.2831853f * 5.0f * invSr_;
        bodyReset();
        firstSettings_ = true;
        sinceTick_ = kTick;
        finished_ = 0;
        counter_ = 0;
    }

    void setSettings(const Settings& s, const Transport& t)
    {
        set_ = s;
        transport_ = t;
        tg_[kSmHard] = s.hard;
        tg_[kSmUnison] = s.unisonCt;
        tg_[kSmBark] = s.bark;
        tg_[kSmBody] = s.body;
        tg_[kSmMech] = s.mech;
        tg_[kSmLogDecay] = std::log2(s.decayMs * 0.001f);
        tg_[kSmDamper] = s.damper;
        tg_[kSmStretch] = s.stretch;
        tg_[kSmTone] = s.tone;
        tg_[kSmDrift] = s.drift;
        tg_[kSmDetune] = s.detuneCt;
        tg_[kSmWow] = s.wow;
        tg_[kSmFlutter] = s.flutter;
        tg_[kSmAge] = s.age;
        tg_[kSmTrem] = s.trem;
        tg_[kSmTpan] = s.tpan;
        tg_[kSmWidth] = s.width;
        tg_[kSmTrans] = s.transpose;
        if (firstSettings_)
        {
            for (int i = 0; i < kNumSmooth; ++i) sm_[i] = tg_[i];
            firstSettings_ = false;
        }
        // A glide that reaches 95 % of the way in glideMs (three time constants), per tick.
        glideK_ = s.glideMs <= 0.0f ? 1.0f : 1.0f - std::exp(-3.0f * kTick / (s.glideMs * 0.001f * sr_));
    }

    void beginBlock()
    {
        for (float& b : vizBand_) b = 0.0f;
    }

    void setBend(float b) { bend_ = b; }
    void setWheel(float w) { wheel_ = w; }
    void setChannelPressure(float p) { chanPressure_ = p; }

    // ------------------------------------------------------------------ voices

    // Starts voice v on a note. legato: the voice keeps sounding and only moves its pitch (no new
    // hammer). glide: from the pitch it had; fromPitch >= 0: from that pitch (a new voice
    // replacing one that gives way).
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
            V.rel = 0.0f;
            V.detUnit = keyDetuneUnit(note, set_.seed);
            return;
        }
        if (!sounding)
        {
            // A fresh voice: silent partials, its own random string offsets and beat phases.
            clearLane(G, l);
            V = Lane();
            V.fresh = true;
            V.pitch = fromPitch >= 0.0f ? fromPitch : target;
            if (fromPitch >= 0.0f && set_.glideMs <= 0.0f) V.pitch = target;
            uint32_t h = an::hashSeed(0xC0FFEEu + 7919u * ++counter_);
            for (int k = 0; k < kModes; ++k)
            {
                h = an::hashSeed(h + (uint32_t)k);
                const float a = (float)(h & 0xFFFF) / 65535.0f, b = (float)(h >> 16) / 65535.0f;
                // how far this partial's strings sit apart, and the third against the pair; the
                // note's own partial beats at exactly the String Beat rate, so it can be measured
                G.beatRnd[k][l] = k == 0 ? 1.0f : 0.55f + 0.9f * a;
                G.beatRnd2[k][l] = 1.45f + 0.8f * b;
                G.beatPh[k][l] = k == 0 ? 0.0f : a;
                G.beatPh2[k][l] = b;
            }
            G.dirty = true;
        }
        else if (!glide)
            V.pitch = target;
        if (V.killing) V.killG = 1.0f;
        V.active = true;
        V.killing = false;
        V.gate = true;
        V.released = false;
        V.rel = 0.0f;
        V.relVel = 0.5f;
        V.note = note;
        V.target = target;
        V.vel = vel;
        V.model = set_.model;
        V.detUnit = keyDetuneUnit(note, set_.seed);
        // Three strings in the treble, two in the tenor, one in the deep bass: what beats.
        V.strings = V.model != kFelt ? 2.0f : (note < 36 ? 1.0f : (note < 48 ? 2.0f : 3.0f));
        V.velGain = 1.0f - set_.velSens * (1.0f - vel);
        V.age = 0.0f;
        V.quiet = 0;
        V.matKey = -1000.0f;
        const float atkSamples = std::fmax(set_.atkMs * 0.001f * sr_, 1.0f);
        V.envStep = (float)kTick / atkSamples;
        V.env = set_.atkMs <= 1.0f && V.fresh ? 1.0f : (V.fresh ? 0.0f : V.env);
        if (V.env > 1.0f) V.env = 1.0f;
        hit(G, l, V, 1.0f);
        needTick_ = true;
        G.dirty = true;
    }

    void release(int v, float relVel = 0.5f)
    {
        Lane& V = lanes_[v];
        if (!V.active) return;
        V.gate = false;
        if (!V.released)
        {
            V.relVel = relVel;
            damperLands(groups_[v / kLanes], v % kLanes, V);
        }
        V.released = true;
    }

    // Fades voice v out over `ms` and frees it (a voice giving way, a program change).
    void kill(int v, float ms)
    {
        Lane& V = lanes_[v];
        if (!V.active) return;
        V.gate = false;
        V.released = true;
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
    float vizWow() const { return vizWow_; }

    // The visualiser's key bands: twelve over the 88 keys from A0 up.
    static int bandOf(int note)
    {
        const int b = (int)std::floor(((float)note - 21.0f) * (float)kBands / 88.0f);
        return b < 0 ? 0 : (b > kBands - 1 ? kBands - 1 : b);
    }

    // ------------------------------------------------------------------ render

    // Writes [from, to) of L and R (one buffer on a mono host: it gets both channels summed).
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
        kSmHard = 0, kSmUnison, kSmBark, kSmBody, kSmMech, kSmLogDecay, kSmDamper, kSmStretch, kSmTone,
        kSmDrift, kSmDetune, kSmWow, kSmFlutter, kSmAge, kSmTrem, kSmTpan, kSmWidth, kSmTrans, kNumSmooth
    };

    struct Lane
    {
        bool active = false, gate = false, released = false, killing = false, fresh = false;
        int note = 60, model = kFelt;
        float vel = 0.8f, velGain = 1.0f, relVel = 0.5f, strings = 3.0f, detUnit = 0.0f;
        float pitch = 60.0f, target = 60.0f;
        float rel = 0.0f;                     // 0 while held, rises to 1 after release: the damper
        float env = 1.0f, envStep = 1.0f;     // the swell (Attack)
        float killG = 1.0f, killStep = 0.0f;
        float flash = 0.0f;                   // hammer activity for the visualiser
        float level = 0.0f;                   // output-referred amplitude, per tick
        float age = 0.0f;
        int quiet = 0;
        float matKey = -1000.0f, matStretch = -1.0f;   // what the partial table was built for
        float alpha = 1.0f, relTilt = 0.0f;
    };

    struct alignas(32) Group
    {
        f4 u[kModes] = {}, v[kModes] = {}, c[kModes] = {}, s[kModes] = {};
        f4 g[kModes] = {}, dg[kModes] = {};
        f4 lr[kModes] = {}, mg[kModes] = {};
        f4 beatPh[kModes] = {}, beatPh2[kModes] = {}, beatRnd[kModes] = {}, beatRnd2[kModes] = {};
        an::Drift<f4> drift;
        f4 drifted = {};
        // the tick's work, kept until its inputs move
        f4 cosT[kModes] = {}, sinT[kModes] = {}, r[kModes] = {}, law[kModes] = {}, nyq[kModes] = {};
        f4 fHz[kModes] = {};
        f4 lf0c = vf(-100.0f), rbc = {}, rrc = {}, alc = {}, rtc = {}, norm = {};
        bool dirty = true;
        // the hammer pulse, the felt, the damper landing, the key's thump
        f4 pPh = vf(1.0f), pInc = {}, pAmp = {};
        f4 bEnv = {}, bDec = {}, bLvl = {}, bDir = {};
        f4 rEnv = {}, rDec = {}, rLvl = {};
        f4 thU = {}, thV = {}, thC = {}, thS = {};
        // the pickup and the output
        f4 bk2 = {}, bk3 = {}, bkPre = vf(kPickPre), bkOut = vf(1.0f / kPickPre);
        f4 panL = vf(0.70710678f), panR = vf(0.70710678f);
        u4 rng = {};
        int blocks = 0;            // mode blocks of four that carry sound
        bool any = false, anyPickup = false, anyNoise = false;
    };

    // One tape for every voice: a slow wow and a fast, unsteady flutter, as a shared pitch offset.
    struct Tape
    {
        double wowPh = 0.0;
        float fl1 = 0.0f, fl2 = 0.0f, fl3 = 0.0f;
        float cents = 0.0f;
        uint32_t rng = 0x6C078965u;
    };

    // After the mix: the tone tilt, the tape's age (high loss, hiss, dropouts), the tremolo and
    // the auto-pan. Every gain and coefficient ramps per sample from the tick's values. At Age 0,
    // Tone 0 and Tremolo 0 the whole section is a unity gain and the one-poles pass their input
    // through unchanged, so Init is exactly the voices plus the DC blocker.
    struct Post
    {
        double tremPh = 0.0;
        float lp[2] = {}, tilt[2] = {};
        float a = 1.0f, aD = 0.0f;                               // the age one-pole's coefficient
        float tiltA = 0.0f, lowG = 1.0f, highG = 1.0f, lowGD = 0.0f, highGD = 0.0f;
        float gl = 1.0f, gr = 1.0f, glD = 0.0f, grD = 0.0f;      // tremolo and pan
        float hiss = 0.0f, hissD = 0.0f;
        float dropEnv = 0.0f, dropStep = 0.0f, dropTo = 0.0f;
        int dropIn = 0;
        float dcX[2] = {}, dcY[2] = {}, dcR = 0.9993f;
        uint32_t rng = 0x2545F491u;
        bool quiet = true;
    };

    // ------------------------------------------------------------------ the control tick

    void clearLane(Group& G, int l)
    {
        for (int k = 0; k < kModes; ++k)
        {
            G.u[k][l] = 0.0f; G.v[k][l] = 0.0f;
            G.g[k][l] = 0.0f; G.dg[k][l] = 0.0f;
        }
        G.pPh[l] = 1.0f; G.pAmp[l] = 0.0f;
        G.bEnv[l] = 0.0f; G.bLvl[l] = 0.0f; G.bDir[l] = 0.0f;
        G.rEnv[l] = 0.0f; G.rLvl[l] = 0.0f;
        G.thU[l] = 0.0f; G.thV[l] = 0.0f;
    }

    // The hammer's contact: a raised-cosine force of unit area over the contact time, the felt's
    // noise as long, and the key's thud under it. Felt stiffens as it is struck harder, and the
    // treble hammers are harder, so a soft low note is dark and a hard one opens up.
    void hit(Group& G, int l, Lane& V, float amp)
    {
        const ModelDef& M = kModelDefs[V.model];
        const float h = clampf(sm_[kSmHard], 0.0f, 1.0f);
        const float velTerm = std::pow(0.30f + 0.70f * (1.0f - V.vel), 1.8f);
        const float keyTerm = std::exp2(-((float)V.note - 60.0f) / 34.0f);
        const float contactMs = clampf(M.contactMs * std::pow(0.030f, h) * velTerm * keyTerm, 0.04f, 20.0f);
        const float n = std::fmax(contactMs * 0.001f * sr_, 1.5f);
        G.pPh[l] = 0.0f;
        G.pInc[l] = 1.0f / n;
        G.pAmp[l] = amp * kHitGain * 2.0f / n;
        // the felt itself: a burst as long as the contact, into the partials and heard a little
        const float mech = sm_[kSmMech];
        const float nz = mech * mech * (0.35f + 0.65f * V.vel);
        const float burstMs = 1.2f + 2.0f * contactMs;
        G.bEnv[l] = 1.0f;
        G.bDec[l] = std::exp(-1.0f / (burstMs * 0.001f * sr_));
        G.bLvl[l] = amp * nz * kFeltGain;
        G.bDir[l] = amp * nz * kFeltDirect;
        // the key hitting its bed: one resonator at a fixed low pitch, not the note's
        const float w = 6.2831853f * kThumpHz * invSr_;
        const float rr = std::pow(10.0f, -3.0f / (kThumpT60 * sr_));
        G.thC[l] = rr * std::cos(w);
        G.thS[l] = rr * std::sin(w);
        G.thU[l] += amp * mech * std::pow(V.vel, 0.6f) * kThumpGain;
        V.flash = std::fmax(V.flash, amp * (0.35f + 0.65f * V.vel));
    }

    // The damper landing on a released string: a short, soft noise, louder the faster the key
    // comes up and the harder the damper bites.
    void damperLands(Group& G, int l, Lane& V)
    {
        const float amt = sm_[kSmMech] * sm_[kSmDamper] * (0.4f + 0.9f * V.relVel) * V.velGain;
        if (amt <= 1e-4f) return;
        G.rEnv[l] = 1.0f;
        G.rDec[l] = std::exp(-1.0f / (0.022f * sr_));
        G.rLvl[l] = amt * kRelGain;
    }

    // The partial table for one lane: the model's ratios pulled toward or pushed past their
    // harmonic targets by Stretch (50 % the instrument's own), with Felt's computed from the
    // string's stiffness at that key.
    void tableOf(Group& G, int l, Lane& V, float key, float stretch)
    {
        const ModelTables& T = models();
        const float s = 2.0f * stretch;
        if (V.model == kFelt)
        {
            const float B = stiffnessOf(key);
            // a tuner tunes the first partial, not the ideal string, so the whole series is
            // shifted down by partial 1's own stiffness and the note comes out exactly in tune
            const float ref = 0.5f * std::log2(1.0f + B);
            for (int k = 0; k < kModes; ++k)
            {
                const float kk = (float)(k + 1);
                const float lm = T.lh[kFelt][k] + 0.5f * std::log2(1.0f + B * kk * kk) - ref;
                G.lr[k][l] = T.lh[kFelt][k] + s * (lm - T.lh[kFelt][k]);
                G.mg[k][l] = T.g[kFelt][k];
            }
        }
        else
        {
            const int m = V.model;
            for (int k = 0; k < kModes; ++k)
            {
                G.lr[k][l] = T.lh[m][k] + s * (T.lm[m][k] - T.lh[m][k]);
                G.mg[k][l] = T.g[m][k];
            }
        }
        V.alpha = kModelDefs[V.model].alpha;
        V.relTilt = kModelDefs[V.model].relTilt;
        V.matKey = key;
        V.matStretch = stretch;
        G.dirty = true;
    }

    void tick()
    {
        const float tickSec = (float)kTick * invSr_;
        const float a = 1.0f - std::exp(-tickSec / 0.015f);
        for (int i = 0; i < kNumSmooth; ++i) sm_[i] += a * (tg_[i] - sm_[i]);

        tapeTick(tickSec);
        postTick(tickSec);
        bodyTick();

        // Drift wanders at well under 1 Hz, so it moves every other tick.
        const float drift = sm_[kSmDrift];
        driftTick_ = !driftTick_;
        if (drift > 0.0f && std::fabs(drift - driftRate_) > 0.01f)
        {
            driftRate_ = drift;
            for (Group& G : groups_) G.drift.setRate(0.10f + 0.40f * drift, sr_ / (2 * kTick));
        }
        const bool doDrift = drift > 0.0f;
        const float driftOct = drift * drift * 45.0f / 1200.0f;

        const float decay = std::exp2(sm_[kSmLogDecay]);
        const float damperRate = (std::exp2(9.2312212f * sm_[kSmDamper]) - 1.0f) * (1.0f / 30.0f);
        const float bendSt = bend_ * set_.bendRange;
        const float width = sm_[kSmWidth];
        const float unison = sm_[kSmUnison];
        const float stretch = sm_[kSmStretch];
        const float relA = 1.0f - std::exp(-tickSec / 0.004f);
        const float bark = clampf(sm_[kSmBark] + 0.45f * (wheel_ + chanPressure_), 0.0f, 1.0f);
        float bandNow[kBands] = {};

        for (int g = 0; g < kGroups; ++g)
        {
            Group& G = groups_[g];
            bool any = false, anyPickup = false, anyNoise = false;
            float lf0[kLanes], rateB[kLanes], rateRel[kLanes], gainV[kLanes], gainE[kLanes];
            float alpha[kLanes], relTilt[kLanes], pan[kLanes];
            float bk2[kLanes], bk3[kLanes], bkPre[kLanes], bkOut[kLanes];
            if (doDrift && driftTick_) G.drifted = G.drift.next() * driftOct;
            else if (!doDrift) G.drifted = f4{};
            for (int l = 0; l < kLanes; ++l)
            {
                Lane& V = lanes_[g * kLanes + l];
                lf0[l] = 0.0f; rateB[l] = 1.0f; rateRel[l] = 0.0f; gainV[l] = 0.0f; gainE[l] = 0.0f;
                alpha[l] = 1.0f; relTilt[l] = 0.0f; pan[l] = 0.0f;
                bk2[l] = 0.0f; bk3[l] = 0.0f; bkPre[l] = kPickPre; bkOut[l] = 1.0f / kPickPre;
                if (!V.active) continue;
                any = true;
                V.age += tickSec;
                const ModelDef& M = kModelDefs[V.model];
                V.pitch += glideK_ * (V.target - V.pitch);
                const float detSt = V.detUnit * sm_[kSmDetune] * 0.01f;
                const float st = V.pitch + sm_[kSmTrans] + bendSt + detSt + tape_.cents * 0.01f;
                lf0[l] = (st - 69.0f) * (1.0f / 12.0f) + 8.78135971f + G.drifted[l];   // log2(440)
                // the partial table: rebuilt when the key or Stretch moves (not with the pitch,
                // so glide, bend, wow and drift leave the spectrum alone)
                const float key = V.target + sm_[kSmTrans];
                if (std::fabs(key - V.matKey) > 0.01f || std::fabs(stretch - V.matStretch) > 1e-4f)
                    tableOf(G, l, V, key, stretch);
                alpha[l] = V.alpha;
                relTilt[l] = V.relTilt;
                // decay: Decay is the note's own partial at middle C; a higher key rings shorter
                const float keyScale = std::exp2(M.keyRate * (key - 60.0f) / 12.0f);
                rateB[l] = (1.0f / std::fmax(decay * M.decayScale, 0.02f)) * clampf(keyScale, 0.2f, 8.0f);
                if (V.released) V.rel += relA * (1.0f - V.rel);
                // release velocity: a key let go fast drops the damper hard
                rateRel[l] = V.rel * damperRate * (0.45f + 1.1f * V.relVel);
                V.env = std::fmin(1.0f, V.env + V.envStep);
                if (V.killing) V.killG = std::fmax(0.0f, V.killG - V.killStep);
                const float keyLvl = std::exp2(M.keyLevel * (key - 60.0f) / 12.0f);
                gainE[l] = kOutGain * V.velGain * keyLvl;
                gainV[l] = gainE[l] * V.env * V.killG;
                pan[l] = width * clampf((V.target - 60.0f) / 36.0f, -1.0f, 1.0f);
                // the pickup: the tine's even-order swing, the reed's odd-order grit
                bk2[l] = M.bark2 * bark;
                bk3[l] = M.bark3 * bark;
                // A harder strike swings the tine further past the pickup, so the shaping grows with
                // the velocity whatever Vel Sens does to the level: drive the nonlinearity harder and
                // take the same factor off the output, which leaves the linear term alone.
                bkPre[l] = kPickPre * (0.45f + 1.15f * V.vel);
                bkOut[l] = 1.0f / (bkPre[l] * (1.0f + 0.40f * std::fabs(bk2[l]) + 0.45f * std::fabs(bk3[l])));
                if (bk2[l] != 0.0f || bk3[l] != 0.0f) anyPickup = true;
                if (G.bLvl[l] + G.bDir[l] + G.rLvl[l] > 0.0f) anyNoise = true;
                V.flash *= std::exp(-tickSec / 0.09f);
                const int b = bandOf(V.note);
                bandNow[b] = std::fmax(bandNow[b], V.flash * V.velGain * 0.35f);
            }
            G.any = any;
            G.anyPickup = anyPickup;
            G.anyNoise = anyNoise;
            if (!any) continue;

            const f4 LF0 = load(lf0), RB = load(rateB), RR = load(rateRel);
            const f4 GV = load(gainV), GE = load(gainE);
            const f4 ALPHA = load(alpha), RT = load(relTilt);
            G.bk2 = load(bk2);
            G.bk3 = load(bk3);
            G.bkPre = load(bkPre);
            G.bkOut = load(bkOut);

            // pass 1, only what moved: the frequencies (pitch, drift, wow, the key's detune), the
            // decays (Decay, the damper, the release tilt), the hammer's coupling and the power
            // normaliser over the audible partials.
            const bool dirty = G.dirty;
            G.dirty = false;
            const bool driftNow = doDrift && driftTick_;
            const bool fq = dirty || driftNow || (driftTick_ && an::any(LF0 != G.lf0c));
            const bool rt = dirty || an::any(RB != G.rbc) || an::any(RR != G.rrc) ||
                            an::any(ALPHA != G.alc) || an::any(RT != G.rtc);
            const bool lawNow = dirty || an::any(ALPHA != G.alc);
            if (fq) G.lf0c = LF0;
            G.rbc = RB; G.rrc = RR; G.alc = ALPHA; G.rtc = RT;
            if (fq || rt)
            {
                f4 power = {};
                int top = 0;
                for (int k = 0; k < kModes; ++k)
                {
                    if (fq)
                    {
                        const f4 f = an::fastExp2(LF0 + G.lr[k]);
                        const f4 p = an::clampv(f * invSr_, 1e-5f, 0.45f);
                        G.fHz[k] = f;
                        G.nyq[k] = an::clampv((0.45f - f * invSr_) * 25.0f, 0.0f, 1.0f) *
                                   an::clampv((f - 12.0f) * 0.125f, 0.0f, 1.0f);
                        G.cosT[k] = an::sinTurns(p + 0.25f);
                        G.sinT[k] = an::sinTurns(p);
                    }
                    if (rt)
                    {
                        if (lawNow) G.law[k] = an::fastExp2(ALPHA * G.lr[k]);
                        const f4 rate = RB * G.law[k] + RR * (1.0f + RT * G.lr[k]);
                        // r = exp(-z), z = ln(1000) rate / sr: a Taylor series, since fastExp2's
                        // error near 1 would cut a 30 s decay to 13 s
                        const f4 z = (6.9077553f * invSr_) * an::vmin(rate, vf(400.0f));
                        G.r[k] = 1.0f - z * (1.0f - z * (0.5f - z * (0.16666667f - z * 0.041666668f)));
                    }
                    G.c[k] = G.r[k] * G.cosT[k];
                    G.s[k] = G.r[k] * G.sinT[k];
                    const f4 gw = G.mg[k] * G.nyq[k];
                    power += gw * gw;
                    if (an::any(G.nyq[k] > 0.0f)) top = k + 1;
                }
                G.blocks = (top + 3) / 4;
                G.norm = rsqrtv(an::vmax(power, vf(0.05f)));
            }
            const f4 norm = G.norm;

            // the voice's place across the stereo field: its key, times Width
            {
                const f4 P = an::clampv(load(pan), -1.0f, 1.0f);
                const f4 th = (1.0f + P) * 0.125f;
                G.panL = an::sinTurns(th + 0.25f);
                G.panR = an::sinTurns(th);
            }

            // pass 2: the output gains, with the strings beating against each other, the energy
            // for the visualiser and the voice's end
            const bool doBeat = unison > 0.0f;
            const float split = std::exp2(unison / 1200.0f) - 1.0f;
            const float depth = 0.5f * std::fmin(1.0f, unison * 0.25f);
            f4 fresh = {};
            for (int l = 0; l < kLanes; ++l)
                if (lanes_[g * kLanes + l].fresh) { fresh[l] = 1.0f; lanes_[g * kLanes + l].fresh = false; }
            const bool anyFresh = an::any(fresh != 0.0f);
            const float invTick = 1.0f / (float)kTick;
            f4 strings = {};
            for (int l = 0; l < kLanes; ++l) strings[l] = lanes_[g * kLanes + l].strings;
            f4 energy = {};
            for (int k = 0; k < kModes; ++k)
            {
                const f4 gs = G.mg[k] * G.nyq[k] * norm * GV;
                f4 t = gs;
                if (doBeat)
                {
                    // two strings beat once; a third adds a slower second swing
                    const f4 hz = an::vmin(G.fHz[k] * (split * G.beatRnd[k]), vf(16.0f));
                    G.beatPh[k] = fracv(G.beatPh[k] + hz * tickSec);
                    const f4 d = an::vmin(depth * G.beatRnd[k] * 0.8f, vf(0.5f));
                    f4 b = (1.0f - d) + d * an::sinTurns(G.beatPh[k]);
                    const f4 hz2 = an::vmin(G.fHz[k] * (split * G.beatRnd2[k] * 0.55f), vf(16.0f));
                    G.beatPh2[k] = fracv(G.beatPh2[k] + hz2 * tickSec);
                    const f4 d2 = (strings > 2.5f ? an::vmin(0.6f * d, vf(0.3f)) : f4{});
                    b = b * ((1.0f - d2) + d2 * an::sinTurns(G.beatPh2[k]));
                    t = (strings > 1.5f ? b : vf(1.0f)) * gs;
                }
                if (anyFresh) G.g[k] = fresh != 0.0f ? t : G.g[k];
                G.dg[k] = (t - G.g[k]) * invTick;
                const f4 a2 = G.u[k] * G.u[k] + G.v[k] * G.v[k];
                const f4 ge = G.mg[k] * G.nyq[k] * norm * GE;
                energy += a2 * (ge * ge);
            }

            // voice ends: silent, the hammer and the mechanics idle, or faded out
            for (int l = 0; l < kLanes; ++l)
            {
                const int vi = g * kLanes + l;
                Lane& V = lanes_[vi];
                if (!V.active) continue;
                const float lvl = std::sqrt(std::fmax(energy[l], 0.0f));
                V.level = lvl;
                const int b = bandOf(V.note);
                bandNow[b] = std::fmax(bandNow[b], lvl);
                bool done = false;
                if (V.killing && V.killG <= 0.0f)
                {
                    if (V.quiet++ >= 1) done = true;     // one tick more: the gains ramped to zero
                }
                else
                {
                    const bool idle = G.pPh[l] >= 1.0f && G.bEnv[l] < 1e-3f && G.rEnv[l] < 1e-3f &&
                                      std::fabs(G.thU[l]) + std::fabs(G.thV[l]) < 1e-6f;
                    if (idle && lvl < 1.2e-5f && V.age > 0.02f) done = true;
                }
                if (done)
                {
                    V.active = false;
                    clearLane(G, l);
                    finished_ |= 1u << vi;
                }
            }
        }
        for (int b = 0; b < kBands; ++b) vizBand_[b] = std::fmax(vizBand_[b], bandNow[b]);
    }

    static f4 load(const float* p) { f4 x; std::memcpy(&x, p, sizeof x); return x; }

    // ------------------------------------------------------------------ the tape

    void tapeTick(float tickSec)
    {
        const float wow = sm_[kSmWow], fl = sm_[kSmFlutter];
        if (wow <= 1e-4f && fl <= 1e-4f && std::fabs(tape_.cents) < 1e-4f)
        {
            tape_.cents = 0.0f;
            vizWow_ = 0.5f;
            return;
        }
        tape_.wowPh += (double)(set_.wowHz * tickSec);
        if (tape_.wowPh >= 1.0) tape_.wowPh -= std::floor(tape_.wowPh);
        const float w = an::sinTurns((float)tape_.wowPh);
        // flutter: noise through three one-poles, so it wavers near 8 Hz without a pitch of its own
        tape_.rng ^= tape_.rng << 13; tape_.rng ^= tape_.rng >> 17; tape_.rng ^= tape_.rng << 5;
        const float nz = (float)(int32_t)tape_.rng * (1.0f / 2147483648.0f);
        const float k1 = 1.0f - std::exp(-tickSec * 6.2831853f * 11.0f);
        const float k2 = 1.0f - std::exp(-tickSec * 6.2831853f * 5.0f);
        tape_.fl1 += k1 * (nz - tape_.fl1);
        tape_.fl2 += k2 * (tape_.fl1 - tape_.fl2);
        tape_.fl3 += k2 * (tape_.fl2 - tape_.fl3);
        const float f = (tape_.fl2 - tape_.fl3) * 6.0f;
        tape_.cents = wow * wow * kWowCents * w + fl * fl * kFlutterCents * f;
        vizWow_ = clampf(0.5f + 0.5f * tape_.cents / (kWowCents * 0.7f), 0.0f, 1.0f);
    }

    // ------------------------------------------------------------------ the body

    // The soundboard (Felt and Toy), the tone bar and cabinet (Tine, Reed): two resonances in
    // parallel with the voices, on the mix. Body is how much of it is heard.
    void bodyReset()
    {
        for (int i = 0; i < 2; ++i)
            for (int c = 0; c < 2; ++c) { bodyU_[i][c] = 0.0f; bodyV_[i][c] = 0.0f; }
        bodyWet_ = bodyWetT_ = 0.0f;
    }

    void bodyTick()
    {
        static const float hz[2] = {118.0f, 396.0f};
        static const float t60[2] = {0.085f, 0.045f};
        for (int i = 0; i < 2; ++i)
        {
            const float w = 6.2831853f * hz[i] * invSr_;
            const float r = std::pow(10.0f, -3.0f / (t60[i] * sr_));
            bodyC_[i] = r * std::cos(w);
            bodyS_[i] = r * std::sin(w);
        }
        bodyWet_ = bodyWetT_;
        bodyWetT_ = sm_[kSmBody] * sm_[kSmBody] * kBodyGain;
        bodyStep_ = (bodyWetT_ - bodyWet_) * (1.0f / (float)kTick);
    }

    // ------------------------------------------------------------------ after the mix

    void postTick(float tickSec)
    {
        Post& P = post_;
        const float age = sm_[kSmAge], trem = sm_[kSmTrem];
        // the age one-pole: a pass-through at Age 0 (a = 1), down to 1.25 kHz at Age 100 %
        const float fc = 20000.0f * std::exp2(-4.0f * age);
        const float aT = age <= 1e-4f ? 1.0f : 1.0f - std::exp(-6.2831853f * std::fmin(fc, 0.45f * sr_) * invSr_);
        // a gain that has arrived is set exactly, so the section can go quiet again
        if (std::fabs(aT - P.a) < 1e-7f) P.a = aT;
        P.aD = (aT - P.a) * (1.0f / (float)kTick);
        P.tiltA = 1.0f - std::exp(-6.2831853f * 700.0f * invSr_);
        // the tone tilt's two gains, as a step every tick would put a burst of noise into the
        // top of the sound: they walk to their targets sample by sample, as the other gains do
        const float tone = clampf(sm_[kSmTone], -1.0f, 1.0f);
        const float lowT = 1.0f - 0.72f * tone, highT = 1.0f + 0.72f * tone;
        if (std::fabs(lowT - P.lowG) < 1e-6f) P.lowG = lowT;
        if (std::fabs(highT - P.highG) < 1e-6f) P.highG = highT;
        P.lowGD = (lowT - P.lowG) * (1.0f / (float)kTick);
        P.highGD = (highT - P.highG) * (1.0f / (float)kTick);
        const float hiss = age * age * kHissGain;
        P.hissD = (hiss - P.hiss) * (1.0f / (float)kTick);
        // dropouts: more likely the older the tape, a dip of up to 11 dB over 45 to 135 ms
        if (P.dropIn > 0) --P.dropIn;
        if (P.dropStep != 0.0f)
        {
            P.dropEnv += P.dropStep;
            if (P.dropStep > 0.0f && P.dropEnv >= P.dropTo)
            {
                P.dropEnv = P.dropTo;
                P.dropStep = -P.dropTo * (float)kTick / (0.09f * sr_);
            }
            else if (P.dropStep < 0.0f && P.dropEnv <= 0.0f)
            {
                P.dropEnv = 0.0f;
                P.dropStep = 0.0f;
            }
        }
        else if (age > 0.03f && P.dropIn <= 0)
        {
            P.rng ^= P.rng << 13; P.rng ^= P.rng >> 17; P.rng ^= P.rng << 5;
            const float u = (float)(P.rng >> 8) * (1.0f / 16777216.0f);
            const float chance = (0.08f + 1.2f * age * age * age) * tickSec;
            if (u < chance)
            {
                P.dropTo = 0.35f + 0.55f * (u / std::fmax(chance, 1e-12f));
                P.dropStep = P.dropTo * (float)kTick / (0.045f * sr_);
                P.dropIn = (int)(0.3f * sr_ / kTick);
            }
        }
        const float dropG = 1.0f - 0.72f * P.dropEnv;
        // the tremolo and the auto-pan: one LFO, Trem Pan turns its volume into movement
        float lfo = 0.0f;
        if (trem > 1e-4f)
        {
            if (set_.tsync && transport_.playing)
                P.tremPh = transport_.ppq / (double)std::fmax(set_.tbeats, 1e-3f);
            else
            {
                const float hz = set_.tsync ? (float)(transport_.bpm / 60.0) / std::fmax(set_.tbeats, 1e-3f)
                                            : set_.trateHz;
                P.tremPh += (double)(hz * tickSec);
            }
            P.tremPh -= std::floor(P.tremPh);
            lfo = an::sinTurns((float)P.tremPh);
        }
        else
            P.tremPh = 0.0;
        const float panDepth = trem * sm_[kSmTpan];
        const float ampDepth = trem * (1.0f - sm_[kSmTpan]);
        const float amp = 1.0f - 0.5f * ampDepth * (1.0f - lfo);
        const float gl = dropG * amp * (1.0f - 0.5f * panDepth * (1.0f + lfo));
        const float gr = dropG * amp * (1.0f - 0.5f * panDepth * (1.0f - lfo));
        P.glD = (gl - P.gl) * (1.0f / (float)kTick);
        P.grD = (gr - P.gr) * (1.0f / (float)kTick);
        // Nothing in this section is doing anything, and nothing is still on its way there: the
        // chunk can take the short path (the DC blocker alone), which is what Init plays.
        P.quiet = P.a == 1.0f && P.aD == 0.0f && P.hiss == 0.0f && P.hissD == 0.0f &&
                  P.gl == 1.0f && P.gr == 1.0f && P.glD == 0.0f && P.grD == 0.0f &&
                  P.lowG == 1.0f && P.highG == 1.0f && P.lowGD == 0.0f && P.highGD == 0.0f;
    }

    void postChunk(float* L, float* R, int n)
    {
        Post& P = post_;
        const bool mono = R == L;
        if (P.quiet)
        {
            // the DC blocker (the pickup's even-order shaping leaves an offset behind) and the
            // tone tilt's one-pole, which costs two operations and has to keep following the
            // signal: turning Tone up mid-note splits the band this filter defines, and a state
            // left behind would put the whole top of the sound into one step
            float x0 = P.dcX[0], y0 = P.dcY[0], x1 = P.dcX[1], y1 = P.dcY[1];
            float t0 = P.tilt[0], t1 = P.tilt[1];
            const float r = P.dcR, ta = P.tiltA;
            for (int i = 0; i < n; ++i)
            {
                const float a = L[i];
                t0 += ta * (a - t0);
                y0 = a - x0 + r * y0;
                x0 = a;
                L[i] = y0;
                if (!mono)
                {
                    const float b = R[i];
                    t1 += ta * (b - t1);
                    y1 = b - x1 + r * y1;
                    x1 = b;
                    R[i] = y1;
                }
            }
            P.dcX[0] = x0; P.dcY[0] = y0; P.dcX[1] = x1; P.dcY[1] = y1;
            P.tilt[0] = t0; P.tilt[1] = mono ? t0 : t1;
            // at Age 0 the tape's one-pole passes its input, so its state is the last sample
            P.lp[0] = P.dcX[0];
            P.lp[1] = mono ? P.dcX[0] : P.dcX[1];
            return;
        }
        const float ta = P.tiltA, r = P.dcR;
        float a = P.a, hiss = P.hiss, gl = P.gl, gr = P.gr;
        float lowG = P.lowG, highG = P.highG;
        for (int i = 0; i < n; ++i)
        {
            a += P.aD;
            lowG += P.lowGD;
            highG += P.highGD;
            hiss += P.hissD;
            gl += P.glD;
            gr += P.grD;
            P.rng ^= P.rng << 13; P.rng ^= P.rng >> 17; P.rng ^= P.rng << 5;
            const float nz = (float)(int32_t)P.rng * (1.0f / 2147483648.0f) * hiss;
            for (int c = 0; c < (mono ? 1 : 2); ++c)
            {
                float* b = c == 0 ? L : R;
                float y = b[i] + nz;
                P.tilt[c] += ta * (y - P.tilt[c]);               // the tone tilt, round 700 Hz
                y = P.tilt[c] * lowG + (y - P.tilt[c]) * highG;
                P.lp[c] += a * (y - P.lp[c]);                    // the highs the tape lost
                y = P.lp[c] * (c == 0 ? gl : gr);
                const float d = y - P.dcX[c] + r * P.dcY[c];
                P.dcX[c] = y;
                P.dcY[c] = d;
                b[i] = d;
            }
        }
        P.a = a; P.hiss = hiss; P.gl = gl; P.gr = gr; P.lowG = lowG; P.highG = highG;
    }

    // ------------------------------------------------------------------ audio

    void chunk(float* L, float* R, int n)
    {
        f4 accL[kChunk], accR[kChunk];
        for (int i = 0; i < n; ++i) { accL[i] = f4{}; accR[i] = f4{}; }
        f4 x[kChunk], dir[kChunk], o[kChunk];
        bool sounded = false;
        for (int g = 0; g < kGroups; ++g)
        {
            Group& G = groups_[g];
            if (!G.any) continue;
            sounded = true;
            excite(G, x, dir, n);
            for (int i = 0; i < n; ++i) o[i] = f4{};
            modes(G, x, o, n);
            if (G.anyPickup)
                for (int i = 0; i < n; ++i)
                {
                    // the pickup: bounded by a cubic knee, then the even and odd shaping that the
                    // tine's swing (and so the velocity) drives
                    const f4 xb = an::knee(o[i] * G.bkPre, 1.0f);
                    o[i] = (xb + (G.bk2 * xb) * xb + ((G.bk3 * xb) * xb) * xb) * G.bkOut;
                }
            for (int i = 0; i < n; ++i)
            {
                const f4 v = o[i] + dir[i];
                accL[i] += v * G.panL;
                accR[i] += v * G.panR;
            }
        }
        float body = bodyWet_;
        const bool doBody = bodyWet_ > 1e-5f || bodyWetT_ > 1e-5f;
        if (!sounded && !doBody)
        {
            for (int i = 0; i < n; ++i) { L[i] = 0.0f; if (R != L) R[i] = 0.0f; }
            bodyWet_ += (float)n * bodyStep_;
            postChunk(L, R, n);
            return;
        }
        if (R != L)
            for (int i = 0; i < n; ++i) { L[i] = hsum(accL[i]); R[i] = hsum(accR[i]); }
        else
            for (int i = 0; i < n; ++i) L[i] = 0.5f * (hsum(accL[i]) + hsum(accR[i]));
        if (doBody)
        {
            // two resonances fed by the mix, added to it: the box the strings sit in
            const int ch = R == L ? 1 : 2;
            for (int i = 0; i < n; ++i)
            {
                body += bodyStep_;
                for (int c = 0; c < ch; ++c)
                {
                    float* b = c == 0 ? L : R;
                    const float in = b[i];
                    float add = 0.0f;
                    for (int r = 0; r < 2; ++r)
                    {
                        const float u = bodyC_[r] * bodyU_[r][c] - bodyS_[r] * bodyV_[r][c] + in * (r == 0 ? 0.26f : 0.16f);
                        bodyV_[r][c] = bodyS_[r] * bodyU_[r][c] + bodyC_[r] * bodyV_[r][c];
                        bodyU_[r][c] = u;
                        add += u;
                    }
                    b[i] = in + body * add;
                }
            }
        }
        bodyWet_ += (float)n * bodyStep_;
        postChunk(L, R, n);
    }

    // The hammer's force for the chunk: x into the partials, dir straight to the output (the
    // felt heard directly, the key's thud, the damper landing).
    void excite(Group& G, f4* x, f4* dir, int n)
    {
        const bool pulse = an::any(G.pPh < 1.0f);
        const bool burst = G.anyNoise && an::any(G.bEnv * (G.bLvl + G.bDir) + G.rEnv * G.rLvl > 1e-8f);
        const bool thump = an::any(an::vabs(G.thU) + an::vabs(G.thV) > 1e-7f);
        if (!pulse && !burst && !thump)
        {
            // the common case: the strings are ringing on and nothing is striking them
            for (int i = 0; i < n; ++i) { x[i] = f4{}; dir[i] = f4{}; }
            return;
        }
        f4 ph = G.pPh, env = G.bEnv, renv = G.rEnv, tu = G.thU, tv = G.thV;
        for (int i = 0; i < n; ++i)
        {
            f4 xi = {}, di = {};
            if (pulse)
            {
                const f4 on = ph < 1.0f ? vf(1.0f) : vf(0.0f);
                const f4 sn = an::sinTurns(an::vmin(ph, vf(0.999f)) * 0.5f);
                xi += G.pAmp * on * sn * sn;
                ph = an::vmin(ph + G.pInc, vf(1.0f));
            }
            if (burst)
            {
                const f4 nz = an::bipolarNoise<f4>(G.rng);
                xi += G.bLvl * env * nz;
                di += G.bDir * env * nz + G.rLvl * renv * nz;
                env *= G.bDec;
                renv *= G.rDec;
            }
            if (thump)
            {
                const f4 u = G.thC * tu - G.thS * tv;
                tv = G.thS * tu + G.thC * tv;
                tu = u;
                di += u;
            }
            x[i] = xi;
            dir[i] = di;
        }
        G.pPh = ph;
        G.bEnv = env < 1e-9f ? vf(0.0f) : env;
        G.rEnv = renv < 1e-9f ? vf(0.0f) : renv;
        G.thU = tu;
        G.thV = tv;
    }

    // The partials, four at a time over the chunk, into the voice's own (mono) sum. Every
// partial takes the whole hammer force: how much of it a partial really takes is in the
// model's gain table, which is the same thing for a linear resonator and one multiply less.
    void modes(Group& G, const f4* x, f4* o, int n)
    {
        for (int kb = 0; kb < G.blocks * 4; kb += 4)
        {
            f4 u0 = G.u[kb], u1 = G.u[kb + 1], u2 = G.u[kb + 2], u3 = G.u[kb + 3];
            f4 v0 = G.v[kb], v1 = G.v[kb + 1], v2 = G.v[kb + 2], v3 = G.v[kb + 3];
            f4 g0 = G.g[kb], g1 = G.g[kb + 1], g2 = G.g[kb + 2], g3 = G.g[kb + 3];
            const f4 c0 = G.c[kb], c1 = G.c[kb + 1], c2 = G.c[kb + 2], c3 = G.c[kb + 3];
            const f4 s0 = G.s[kb], s1 = G.s[kb + 1], s2 = G.s[kb + 2], s3 = G.s[kb + 3];
            const f4 d0 = G.dg[kb], d1 = G.dg[kb + 1], d2 = G.dg[kb + 2], d3 = G.dg[kb + 3];
            for (int i = 0; i < n; ++i)
            {
                const f4 xi = x[i];
                const f4 a0 = c0 * u0 - s0 * v0 + xi; v0 = s0 * u0 + c0 * v0; u0 = a0;
                const f4 a1 = c1 * u1 - s1 * v1 + xi; v1 = s1 * u1 + c1 * v1; u1 = a1;
                const f4 a2 = c2 * u2 - s2 * v2 + xi; v2 = s2 * u2 + c2 * v2; u2 = a2;
                const f4 a3 = c3 * u3 - s3 * v3 + xi; v3 = s3 * u3 + c3 * v3; u3 = a3;
                g0 += d0; g1 += d1; g2 += d2; g3 += d3;
                o[i] += (a0 * g0 + a1 * g1) + (a2 * g2 + a3 * g3);
            }
            G.u[kb] = u0; G.u[kb + 1] = u1; G.u[kb + 2] = u2; G.u[kb + 3] = u3;
            G.v[kb] = v0; G.v[kb + 1] = v1; G.v[kb + 2] = v2; G.v[kb + 3] = v3;
            G.g[kb] = g0; G.g[kb + 1] = g1; G.g[kb + 2] = g2; G.g[kb + 3] = g3;
        }
        // the silent blocks above the audible partials keep their gains moving with the rest
        for (int k = G.blocks * 4; k < kModes; ++k) G.g[k] += G.dg[k] * (float)n;
    }

    // ------------------------------------------------------------------ state

    Group groups_[kGroups];
    Lane lanes_[kVoices];
    Settings set_;
    Transport transport_;
    Tape tape_;
    Post post_;
    float sm_[kNumSmooth] = {}, tg_[kNumSmooth] = {};
    bool firstSettings_ = true;
    float sr_ = 44100.0f, invSr_ = 1.0f / 44100.0f;
    float glideK_ = 1.0f;
    float bend_ = 0.0f, wheel_ = 0.0f, chanPressure_ = 0.0f;
    float driftRate_ = -1.0f;
    bool driftTick_ = false;
    int sinceTick_ = kTick;
    bool needTick_ = false;
    uint32_t finished_ = 0, counter_ = 0;
    float vizBand_[kBands] = {};
    float vizWow_ = 0.5f;
    // the body
    float bodyU_[2][2] = {}, bodyV_[2][2] = {}, bodyC_[2] = {}, bodyS_[2] = {};
    float bodyWet_ = 0.0f, bodyWetT_ = 0.0f, bodyStep_ = 0.0f;
};

} // namespace felt

#endif // FELT_ENGINE_H
