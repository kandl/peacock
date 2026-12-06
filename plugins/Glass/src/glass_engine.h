// glass_engine.h - Glass's voices: sixteen modal partials per voice, four voices to a SIMD
// vector, three vectors (twelve lanes: eight sounding notes and room for the ones fading out
// after giving way).
//
// SPDX-License-Identifier: MIT
//
// One partial is a two-pole resonator in coupled form (a rotation by the partial's frequency,
// scaled by its decay per sample):
//     u' = c u - s v + x win        c = r cos(2 pi f / sr), s = r sin(2 pi f / sr)
//     v' = s u + c v                r = 10^(-3 / (T60 sr))
// Its amplitude does not jump when f or r change, so pitch, drift, glide and damping move
// every sample-accurate partial without a click. x is the exciter's force; win the partial's
// coupling to where the object is played (Position) times the exciter's own weighting.
//
// Exciters (per voice, chosen at note on):
//   Strike  a mallet: a raised-cosine force pulse whose length is Hardness (6 ms felt to 0.07 ms
//           steel), plus a noise burst (Noise). Pressure under 50 % lets the mallet bounce
//           (a falling series of hits), over 50 % presses it into the object (a dead stroke).
//   Pluck   a short pulse with the partials tilted by Hardness (finger to plectrum) and a pitch
//           snap that settles in 25 ms (Pressure: how hard the pull).
//   Bow     friction: the bow's speed against the object's velocity at the contact point
//           through a stick-slip table (Pressure: how hard the bow presses), plus rosin noise.
//           Computed sample by sample, since the force depends on the partials' response.
//   Blow    breath: noise through a low pass (Hardness: brightness) into the partials, each
//           weighted so a long ring and a short one take the same power; Pressure overblows
//           toward the upper partials. Noise lets the air itself be heard.
// Materials (Material 0..100: Skin, Wood, Stone, Glass, Metal, Bell at 0, 20, ..., 100) are
// tables of partial ratios, radiation gains and a damping law; between two the ratios
// interpolate in log frequency, so a turn of Material slides the partials from one family to
// the next. Inharm pulls the ratios to the nearest harmonics (0 %), leaves them (50 %), or
// pushes them twice as far (100 %). Beat splits each partial into a close pair (rendered as
// the pair's beating envelope on the partial's gains, which is what the ear hears) and Drift
// lets each partial wander on its own.

#ifndef GLASS_ENGINE_H
#define GLASS_ENGINE_H

#include "../../../shared/peacock/analog.h"

#include <cmath>
#include <cstdint>
#include <cstring>

namespace glass {

namespace an = peacock::analog;
using an::f4;
using an::i4;
using an::u4;

constexpr int kLanes = 4;
constexpr int kGroups = 3;
constexpr int kVoices = kGroups * kLanes;   // twelve lanes
constexpr int kPolyphony = 8;               // notes that sound at once
constexpr int kModes = 16;
constexpr int kChunk = 16;                  // samples per inner loop
constexpr int kTick = 32;                   // control period: pitch, decay, gains
constexpr int kTubeLen = 4096;
constexpr int kMaterials = 6;
constexpr int kBands = 6;

enum Exciter { kStrike = 0, kPluck, kBow, kBlow, kNumExciters };
enum FilterType { kLp = 0, kBp, kHp };
enum LfoShape { kLfoSine = 0, kLfoTriangle, kLfoSaw, kLfoSquare, kLfoSH, kLfoDrift };

// The partial groups the visualiser shows: 1, 2, 3-4, 5-7, 8-11, 12-16.
constexpr int kBandStart[kBands + 1] = {0, 1, 2, 4, 7, 11, 16};

// ---------------------------------------------------------------------------------- materials

struct MaterialDef
{
    const char* name;
    float ratio[kModes];     // partial frequency over the note's
    float target[kModes];    // where Inharm 0 puts it: the nearest harmonic
    float gain[kModes];      // how strongly it radiates
    float alpha;             // damping law: a partial's decay rate goes as ratio^alpha (Damping 50 %)
};

// Partial 0 is the note in every material (the bell's prime), so a Material sweep keeps the pitch.
static const MaterialDef kMaterialDefs[kMaterials] = {
    // Skin: a circular membrane's modes (Bessel zeros over the first).
    {"Skin",
     {1.000f, 1.594f, 2.136f, 2.296f, 2.653f, 2.918f, 3.156f, 3.501f, 3.600f, 3.652f, 4.060f, 4.154f, 4.601f, 4.832f, 4.903f, 5.131f},
     {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16},
     {1.00f, 0.80f, 0.62f, 0.55f, 0.45f, 0.40f, 0.34f, 0.30f, 0.27f, 0.24f, 0.21f, 0.19f, 0.16f, 0.14f, 0.12f, 0.10f},
     1.4f},
    // Wood: a marimba bar, its arch tuned so the second bending mode sits near the double
    // octave, with the torsional modes between.
    {"Wood",
     {1.000f, 2.570f, 3.932f, 5.360f, 6.900f, 9.170f, 11.00f, 13.60f, 16.10f, 18.90f, 22.00f, 25.40f, 29.00f, 33.00f, 37.20f, 41.80f},
     {1, 3, 4, 5, 7, 9, 11, 14, 16, 19, 22, 25, 29, 33, 37, 42},
     {1.00f, 0.30f, 0.60f, 0.18f, 0.22f, 0.32f, 0.13f, 0.16f, 0.10f, 0.09f, 0.07f, 0.06f, 0.05f, 0.04f, 0.035f, 0.03f},
     1.7f},
    // Stone: a thick slab (a lithophone): dense, slightly stretched, dull.
    {"Stone",
     {1.000f, 1.620f, 2.450f, 3.180f, 3.900f, 4.820f, 5.700f, 6.620f, 7.700f, 8.900f, 10.10f, 11.40f, 12.90f, 14.50f, 16.20f, 18.00f},
     {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 15, 16, 18},
     {1.00f, 0.72f, 0.58f, 0.50f, 0.42f, 0.36f, 0.31f, 0.27f, 0.23f, 0.20f, 0.17f, 0.15f, 0.13f, 0.11f, 0.10f, 0.09f},
     1.3f},
    // Glass: a free bar's bending modes (1, 2.76, 5.40, 8.93 ...) with three faint torsional ones.
    {"Glass",
     {1.000f, 2.7565f, 3.910f, 5.4039f, 7.190f, 8.9330f, 10.980f, 13.3443f, 18.6379f, 24.8135f, 31.8712f, 39.8110f, 48.6328f, 58.3367f, 68.9226f, 80.3906f},
     {1, 3, 4, 5, 7, 9, 11, 13, 19, 25, 32, 40, 49, 58, 69, 80},
     {1.00f, 0.62f, 0.14f, 0.45f, 0.11f, 0.34f, 0.09f, 0.27f, 0.21f, 0.16f, 0.12f, 0.10f, 0.08f, 0.065f, 0.05f, 0.04f},
     0.8f},
    // Metal: a plate or gong: many close, inharmonic modes that ring long.
    {"Metal",
     {1.000f, 1.350f, 1.670f, 2.150f, 2.390f, 2.860f, 3.360f, 3.530f, 4.190f, 4.490f, 4.950f, 5.450f, 5.980f, 6.480f, 6.990f, 7.530f},
     {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16},
     {1.00f, 0.85f, 0.80f, 0.72f, 0.70f, 0.62f, 0.58f, 0.55f, 0.50f, 0.46f, 0.42f, 0.40f, 0.36f, 0.33f, 0.30f, 0.28f},
     0.55f},
    // Bell: prime, hum (an octave under), minor-third tierce, quint, nominal and the partials above.
    {"Bell",
     {1.000f, 0.500f, 1.190f, 1.510f, 2.000f, 2.520f, 2.660f, 3.010f, 4.170f, 5.430f, 6.800f, 8.210f, 9.670f, 11.20f, 12.80f, 14.50f},
     {1, 0.5f, 1, 1.5f, 2, 2.5f, 2.5f, 3, 4, 5.5f, 7, 8, 9.5f, 11, 13, 14.5f},
     {1.00f, 0.80f, 0.70f, 0.35f, 0.90f, 0.40f, 0.45f, 0.30f, 0.30f, 0.22f, 0.18f, 0.14f, 0.11f, 0.09f, 0.07f, 0.06f},
     0.6f},
};

struct MaterialTables
{
    float lm[kMaterials][kModes];   // log2 ratio
    float lh[kMaterials][kModes];   // log2 harmonic target
    float g[kMaterials][kModes];
    float alpha[kMaterials];

    MaterialTables()
    {
        for (int m = 0; m < kMaterials; ++m)
        {
            for (int k = 0; k < kModes; ++k)
            {
                lm[m][k] = std::log2(kMaterialDefs[m].ratio[k]);
                lh[m][k] = std::log2(kMaterialDefs[m].target[k]);
                g[m][k] = kMaterialDefs[m].gain[k];
            }
            alpha[m] = kMaterialDefs[m].alpha;
        }
    }
};

inline const MaterialTables& materials()
{
    static const MaterialTables t;
    return t;
}

// ---------------------------------------------------------------------------------- small maths

inline f4 vf(float x) { return f4{x, x, x, x}; }
inline float hsum(f4 x) { return (x[0] + x[1]) + (x[2] + x[3]); }
inline float hmax(f4 x) { return std::fmax(std::fmax(x[0], x[1]), std::fmax(x[2], x[3])); }

// 1 / sqrt(x) for x > 0: a bit-level guess and two Newton steps (5e-6 relative).
inline f4 rsqrtv(f4 x)
{
    f4 y = an::fromBits<f4>((i4{} + 0x5F3759DF) - (an::bitsOf(x) >> 1));
    y = y * (1.5f - 0.5f * x * y * y);
    y = y * (1.5f - 0.5f * x * y * y);
    return y;
}

// The fractional part of x >= 0.
inline f4 fracv(f4 x) { return x - an::toFloat<f4>(an::toInt(x)); }

inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

// ---------------------------------------------------------------------------------- LFO

// One LFO per voice (Orbit's): Sine, Triangle, Saw, Square, S&H and Drift (a Catmull-Rom curve
// through a new random point every cycle).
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
    int exciter = kStrike;
    float hard = 0.55f, press = 0.5f, noise = 0.1f;
    float matl = 60.0f, inharm = 0.5f, pos = 0.3f;
    float decayMs = 2500.0f, damping = 0.5f, damper = 0.3f;
    float drift = 0.0f, beat = 0.0f, sagSt = 0.0f, width = 0.5f;
    float tube = 0.0f, tubeSt = 0.0f;
    float cutHz = 20000.0f, res = 0.0f;
    int ftype = kLp;
    float atkMs = 0.5f, velSens = 0.6f;
    bool lsync = false;
    float lrateHz = 3.0f, lbeats = 1.0f;
    int lshape = kLfoSine;
    float lpos = 0.0f, lmatl = 0.0f, lpitch = 0.0f;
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
    // How loud each exciter drives the partials (set so the bank's exciters meet at one level).
    static constexpr float kHitGain = 2.2f;        // strike pulse (unit area)
    static constexpr float kPluckGain = 2.4f;
    static constexpr float kBurstGain = 0.9f;      // noise burst into the partials, at Noise 100 %
    static constexpr float kBurstDirect = 0.05f;   // and heard directly
    static constexpr float kBowSpeed = 0.12f;      // bow velocity at full force
    static constexpr float kBowCouple = 60.0f;      // force into the partials, per unit of loss
    static constexpr float kBowMinLoss = 2.5e-4f;  // the least loss used for that: a build-up of ~0.3 s
    static constexpr float kBowTilt = 2.5f;        // a partial's mobility falls as ratio^-(tilt + 1 - 2 pressure)
    // and as (k + 1)^-1.5 by its order, so a dense spectrum (Metal) still bows on its first
    static constexpr float kBowIndex[kModes] = {1.0f, 0.3536f, 0.1925f, 0.125f, 0.0894f, 0.068f, 0.054f, 0.0442f,
                                                0.037f, 0.0316f, 0.0274f, 0.0241f, 0.0213f, 0.0191f, 0.0172f, 0.0156f};
    static constexpr float kSlopeLight = 7.0f, kSlopeHeavy = 2.5f;
    static constexpr float kHairGain = 0.02f;      // rosin noise at Noise 100 %
    static constexpr float kBreathGain = 0.9f;
    static constexpr float kAirGain = 0.24f;       // the breath heard directly at Noise 100 %
    static constexpr float kOutGain = 0.07f;       // a voice's partials into the mix
    static constexpr float kBowOut = 4.5f;         // bowed and blown partials sit lower: lifted so a
    static constexpr float kBlowOut = 4.0f;        // held note is about as loud as a struck one

    void prepare(double sr)
    {
        sr_ = (float)sr;
        invSr_ = 1.0f / sr_;
        materials();
        for (int g = 0; g < kGroups; ++g)
        {
            Group& G = groups_[g];
            G = Group();
            for (int l = 0; l < kLanes; ++l) an::setLane(G.rng, l, an::hashSeed(0x51ED27u + 977u * (uint32_t)(g * kLanes + l)));
            for (int k = 0; k < kModes; ++k) G.drift[k].setRate(0.2f, sr_ / kTick);
        }
        for (int v = 0; v < kVoices; ++v)
        {
            lanes_[v] = Lane();
            lanes_[v].lfo.rng = 0x2545F491u + 0x9E3779B9u * (uint32_t)(v + 1);
        }
        std::memset(tube_, 0, sizeof tube_);
        driftRate_ = -1.0f;
        filterReset();
        firstSettings_ = true;
        sinceTick_ = kTick;
        finished_ = 0;
        counter_ = 0;
    }

    void setSettings(const Settings& s, const Transport& t)
    {
        set_ = s;
        transport_ = t;
        tg_[kSmMatl] = s.matl;
        tg_[kSmInh] = s.inharm;
        tg_[kSmPos] = s.pos;
        tg_[kSmLogDecay] = std::log2(s.decayMs * 0.001f);
        tg_[kSmDamping] = s.damping;
        tg_[kSmDamper] = s.damper;
        tg_[kSmDrift] = s.drift;
        tg_[kSmBeat] = s.beat;
        tg_[kSmSag] = s.sagSt;
        tg_[kSmWidth] = s.width;
        tg_[kSmTube] = s.tube;
        tg_[kSmTubeSt] = s.tubeSt;
        tg_[kSmLogCut] = std::log2(s.cutHz);
        tg_[kSmRes] = s.res;
        tg_[kSmLpos] = s.lpos;
        tg_[kSmLmatl] = s.lmatl;
        tg_[kSmLpitch] = s.lpitch;
        tg_[kSmHard] = s.hard;
        tg_[kSmPress] = s.press;
        tg_[kSmNoise] = s.noise;
        tg_[kSmTrans] = (float)s.transpose;
        if (firstSettings_)
        {
            for (int i = 0; i < kNumSmooth; ++i) sm_[i] = tg_[i];
            firstSettings_ = false;
            ftypeNow_ = s.ftype;
            for (int i = 0; i < 3; ++i) tap_[i] = tapTarget_[i] = i == s.ftype ? 1.0f : 0.0f;
            coefSnap_ = true;
            dryT_ = 1.0f - sm_[kSmTube];
        }
        // A glide that reaches 95 % of the way in glideMs (three time constants), per tick.
        glideK_ = s.glideMs <= 0.0f ? 1.0f : 1.0f - std::exp(-3.0f * kTick / (s.glideMs * 0.001f * sr_));
    }

    // Per block, before render(): nothing that depends on the block length.
    void beginBlock()
    {
        for (float& b : vizBand_) b = 0.0f;
        vizExc_ = 0.0f;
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

    // Starts voice v on a note. legato: the voice keeps sounding and only moves its pitch (no new
    // strike, the bow or breath goes on). glide: from the pitch it had (Mono, Legato, a voice
    // taken over); fromPitch >= 0: from that pitch (a new voice replacing one that gives way).
    void start(int v, int note, float vel, bool legato, bool glide, float fromPitch = -1.0f)
    {
        Lane& V = lanes_[v];
        Group& G = groups_[v / kLanes];
        const int l = v % kLanes;
        // A voice still sounding is taken over: its partials ring on into the new strike. One
        // nearly faded out starts afresh.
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
            return;
        }
        if (!sounding)
        {
            // A fresh voice: silent partials, its own random partial pans, beat rates and drift.
            clearLane(G, l);
            V = Lane(V.lfo);
            V.fresh = true;
            V.pitch = fromPitch >= 0.0f ? fromPitch : target;
            if (fromPitch >= 0.0f && set_.glideMs <= 0.0f) V.pitch = target;
            uint32_t h = an::hashSeed(0xC0FFEEu + 7919u * ++counter_);
            for (int k = 0; k < kModes; ++k)
            {
                h = an::hashSeed(h + (uint32_t)k);
                const float a = (float)(h & 0xFFFF) / 65535.0f, b = (float)(h >> 16) / 65535.0f;
                G.panDir[k][l] = (k & 1 ? 1.0f : -1.0f) * (0.35f + 0.65f * a);
                G.beatRnd[k][l] = 0.55f + 0.9f * b;
                G.beatPh[k][l] = a;
                G.beatOff[k][l] = 0.15f + 0.2f * b;
                G.drift[k].seed(l, h);
            }
            V.panVoice = ((counter_ & 1) ? 1.0f : -1.0f) * 0.25f;
            V.matCache = -1.0f;
            panDirty_ |= 1u << (v / kLanes);
            G.dirty = true;
            if (tubeUsed_ & (1u << v))
            {
                for (int j = 0; j < kTubeLen; ++j) tube_[v / kLanes][j][l] = 0.0f;
                tubeUsed_ &= ~(1u << v);
            }
            G.tubeLp[l] = 0.0f;
            V.tubeLevel = 0.0f;
            V.tubeFresh = true;
        }
        else if (!glide)
            V.pitch = target;
        if (V.killing) V.killG = 1.0f;
        V.active = true;
        V.killing = false;
        V.gate = true;
        V.released = false;
        V.rel = 0.0f;
        V.note = note;
        V.target = target;
        V.vel = vel;
        V.exc = set_.exciter;
        V.velGain = 1.0f - set_.velSens * (1.0f - vel);
        V.pressure = chanPressure_;
        V.sagEnv = 1.0f;
        V.age = 0.0f;
        V.quiet = 0;
        V.lfo.restart();
        V.lfoY = 0.0f;
        V.lfoHeld = 2.0f;
        // The swell: struck and plucked voices fade in over Attack; bowed and blown ones push
        // their exciter up over it instead.
        const float atkSamples = std::fmax(set_.atkMs * 0.001f * sr_, 1.0f);
        V.envStep = (float)kTick / atkSamples;
        if (V.exc == kStrike || V.exc == kPluck)
        {
            V.env = set_.atkMs <= 1.0f && V.fresh ? 1.0f : (V.fresh ? 0.0f : V.env);
            if (V.env > 1.0f) V.env = 1.0f;
            const float p = sm_[kSmPress];
            V.bounce = V.exc == kStrike && p < 0.5f ? (0.5f - p) * 2.0f : 0.0f;
            V.choke = V.exc == kStrike && p > 0.5f ? (p - 0.5f) * 2.0f : 0.0f;
            V.chokeEnv = V.choke > 0.0f ? 1.0f : 0.0f;
            hit(G, l, V, 1.0f);
            if (V.bounce > 0.0f)
            {
                V.bounceE = 0.3f + 0.45f * V.bounce;
                V.bounceGap = (0.012f + 0.07f * V.bounce) * sr_;
                V.bounceIn = (int)V.bounceGap;
                V.bounceAmp = V.bounceE;
            }
            else V.bounceIn = -1;
            V.snapCt = V.exc == kPluck ? (8.0f + 45.0f * p) * (0.4f + 0.6f * vel) : 0.0f;
            V.snapEnv = 1.0f;
        }
        else
        {
            V.env = 1.0f;
            V.excEnv = V.fresh ? 0.0f : V.excEnv;
            V.excAtk = 1.0f - std::exp(-3.0f * kTick / std::fmax(std::fmax(set_.atkMs, 8.0f) * 0.001f * sr_, 1.0f));
            V.bounceIn = -1;
            V.snapCt = 0.0f;
            V.choke = 0.0f;
            V.chokeEnv = 0.0f;
        }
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
    int newest() const { return newest_; }

    float vizBand(int b) const { return vizBand_[b]; }
    float vizExciter() const { return vizExc_; }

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
        kSmMatl = 0, kSmInh, kSmPos, kSmLogDecay, kSmDamping, kSmDamper, kSmDrift, kSmBeat, kSmSag, kSmWidth,
        kSmTube, kSmTubeSt, kSmLogCut, kSmRes, kSmLpos, kSmLmatl, kSmLpitch, kSmHard, kSmPress, kSmNoise, kSmTrans, kNumSmooth
    };

    struct Lane
    {
        Lane() = default;
        explicit Lane(const Lfo& keep) : lfo(keep) {}
        bool active = false, gate = false, released = false, killing = false, fresh = false;
        int note = 60, exc = kStrike;
        float vel = 0.8f, velGain = 1.0f, pressure = 0.0f;
        float pitch = 60.0f, target = 60.0f;
        float snapCt = 0.0f, snapEnv = 0.0f, sagEnv = 0.0f;
        float rel = 0.0f;                     // 0 while held, rises to 1 after release: the damper
        float choke = 0.0f, chokeEnv = 0.0f;  // a dead stroke: the mallet left on the object
        float bounce = 0.0f, bounceE = 0.0f, bounceGap = 0.0f, bounceAmp = 0.0f;
        int bounceIn = -1;
        float env = 1.0f, envStep = 1.0f;     // output swell (Strike, Pluck)
        float excEnv = 0.0f, excAtk = 1.0f;   // bow or breath force (Bow, Blow)
        float killG = 1.0f, killStep = 0.0f;
        float flash = 0.0f;                   // exciter activity for the visualiser
        float level = 0.0f;                   // output-referred amplitude, per tick
        float age = 0.0f;
        int quiet = 0;
        float matCache = -1.0f, inhCache = -1.0f, alpha = 1.0f;
        float panVoice = 0.0f;
        float tubeLevel = 0.0f;
        bool tubeFresh = true;                // the tube's length starts on its target
        Lfo lfo;
        float lfoY = 0.0f, lfoHeld = 2.0f;    // lfoHeld: the value material and position follow
    };

    struct alignas(32) Group
    {
        f4 u[kModes] = {}, v[kModes] = {}, c[kModes] = {}, s[kModes] = {};
        f4 gL[kModes] = {}, gR[kModes] = {}, dgL[kModes] = {}, dgR[kModes] = {};
        f4 win[kModes] = {}, wb[kModes] = {};
        f4 lr[kModes] = {}, mg[kModes] = {};
        f4 panL[kModes] = {}, panR[kModes] = {}, panDir[kModes] = {};
        f4 beatPh[kModes] = {}, beatRnd[kModes] = {}, beatOff[kModes] = {};
        an::Drift<f4> drift[kModes];
        // the tick's work, kept until its inputs move
        f4 cosT[kModes] = {}, sinT[kModes] = {}, r[kModes] = {}, law[kModes] = {}, wpos[kModes] = {}, nyq[kModes] = {};
        f4 fHz[kModes] = {}, drifted[kModes] = {};
        f4 lf0c = vf(-100.0f), xc = vf(-1.0f), rbc = {}, rrc = {}, rcc = {}, alc = {}, norm = {};
        f4 betac = vf(-1.0f), overc = vf(-100.0f);
        bool dirty = true;         // a voice started or its material moved: recompute everything
        // strike pulse, noise burst, breath, bow
        f4 pPh = vf(1.0f), pInc = {}, pAmp = {};
        f4 bEnv = {}, bDec = {}, bLvl = {}, bDir = {};
        f4 brLvl = {}, brLp = {}, brA = {}, brAir = {}, brTube = {};
        f4 bowVb = {}, bowSlope = vf(3.0f), bowOn = {}, hair = {}, vbody = {};
        u4 rng = {};
        // the tube: one delay line per group, the lanes interleaved, one write position
        // (length, feedback, input gain and wet level ramp sample by sample to the tick's values)
        f4 tubeN = vf(2.0f), tubeG = {}, tubeIn = {}, tubeWet = {}, tubeLp = {}, tubeA = vf(0.5f);
        f4 tubeNT = vf(2.0f), tubeGT = {}, tubeInT = {}, tubeWetT = {};
        f4 tubeND = {}, tubeGD = {}, tubeInD = {}, tubeWetD = {};
        int tubeW = 0;
        int blocks = 0;            // mode blocks of four that carry sound
        bool any = false, anyBow = false, anyBreath = false, anyTube = false;
    };

    // ------------------------------------------------------------------ the control tick

    void clearLane(Group& G, int l)
    {
        for (int k = 0; k < kModes; ++k)
        {
            G.u[k][l] = 0.0f; G.v[k][l] = 0.0f;
            G.gL[k][l] = 0.0f; G.gR[k][l] = 0.0f; G.dgL[k][l] = 0.0f; G.dgR[k][l] = 0.0f;
            G.win[k][l] = 0.0f; G.wb[k][l] = 0.0f;
        }
        G.pPh[l] = 1.0f; G.pAmp[l] = 0.0f; G.bEnv[l] = 0.0f; G.bLvl[l] = 0.0f; G.bDir[l] = 0.0f;
        G.brLvl[l] = 0.0f; G.brLp[l] = 0.0f; G.tubeLp[l] = 0.0f; G.bowVb[l] = 0.0f; G.bowOn[l] = 0.0f; G.hair[l] = 0.0f; G.vbody[l] = 0.0f;
    }

    // One mallet contact (a note's first or a bounce): a raised-cosine force of unit area over
    // the contact time, and a burst of noise as long.
    void hit(Group& G, int l, Lane& V, float amp)
    {
        float h = sm_[kSmHard] + set_.velSens * 0.35f * (V.vel - 0.7f);
        h = clampf(h, 0.0f, 1.0f);
        const float contactMs = V.exc == kPluck ? 0.12f : 6.0f * std::pow(0.012f, h);
        const float n = std::fmax(contactMs * 0.001f * sr_, 1.5f);
        G.pPh[l] = 0.0f;
        G.pInc[l] = 1.0f / n;
        G.pAmp[l] = amp * (V.exc == kPluck ? kPluckGain : kHitGain) * 2.0f / n;
        const float nz = sm_[kSmNoise] * sm_[kSmNoise];
        const float burstMs = V.exc == kPluck ? 2.5f : 1.5f + 1.5f * contactMs;
        G.bEnv[l] = 1.0f;
        G.bDec[l] = std::exp(-1.0f / (burstMs * 0.001f * sr_));
        G.bLvl[l] = amp * nz * kBurstGain;
        G.bDir[l] = amp * nz * kBurstDirect;
        V.flash = std::fmax(V.flash, amp);
    }

    void materialOf(Group& G, int l, Lane& V, float m, float inh)
    {
        const MaterialTables& T = materials();
        const float x = clampf(m, 0.0f, 100.0f) * 0.05f;
        int i = (int)x;
        if (i > kMaterials - 2) i = kMaterials - 2;
        const float t = x - (float)i;
        const float s = 2.0f * inh;
        for (int k = 0; k < kModes; ++k)
        {
            const float lm = T.lm[i][k] + t * (T.lm[i + 1][k] - T.lm[i][k]);
            const float lh = T.lh[i][k] + t * (T.lh[i + 1][k] - T.lh[i][k]);
            G.lr[k][l] = lh + s * (lm - lh);
            G.mg[k][l] = T.g[i][k] + t * (T.g[i + 1][k] - T.g[i][k]);
        }
        V.alpha = T.alpha[i] + t * (T.alpha[i + 1] - T.alpha[i]);
        G.dirty = true;
        V.matCache = m;
        V.inhCache = inh;
    }

    void tick()
    {
        const float tickSec = (float)kTick * invSr_;
        // Parameter smoothing: 15 ms one-poles at the tick rate.
        const float a = 1.0f - std::exp(-tickSec / 0.015f);
        for (int i = 0; i < kNumSmooth; ++i) sm_[i] += a * (tg_[i] - sm_[i]);
        if (set_.ftype != ftypeNow_)
        {
            ftypeNow_ = set_.ftype;
            for (int i = 0; i < 3; ++i) tapTarget_[i] = i == ftypeNow_ ? 1.0f : 0.0f;
        }
        filterCoefs();
        dryNow_ = dryT_;
        dryT_ = 1.0f - sm_[kSmTube];
        dryStep_ = (dryT_ - dryNow_) * (1.0f / (float)kTick);

        // Drift moves every other tick (it wanders at well under 1 Hz).
        const float drift = sm_[kSmDrift];
        driftTick_ = !driftTick_;
        if (drift > 0.0f && std::fabs(drift - driftRate_) > 0.01f)
        {
            driftRate_ = drift;
            for (Group& G : groups_)
                for (int k = 0; k < kModes; ++k) G.drift[k].setRate(0.12f + 0.5f * drift, sr_ / (2 * kTick));
        }

        const float decay = std::exp2(sm_[kSmLogDecay]);
        const float baseRate = 1.0f / std::fmax(decay, 0.02f);
        // Damper: after release, nothing added at 0 % (the object rings out at its Decay), up to
        // a T60 of 50 ms at 100 %.
        const float damperRate = (std::exp2(9.2312212f * sm_[kSmDamper]) - 1.0f) * (1.0f / 30.0f);
        // Sag: the pitch offset settles with a quarter of the decay (50 ms to 2 s)
        const float sagK = std::exp(-tickSec / clampf(0.25f * decay, 0.05f, 2.0f));
        const float lfoHz = set_.lsync ? (float)(transport_.bpm / 60.0) / std::fmax(set_.lbeats, 1e-3f) : set_.lrateHz;
        const float bendSt = bend_ * set_.bendRange;
        const float width = sm_[kSmWidth];
        const float beat = sm_[kSmBeat];
        const float relA = 1.0f - std::exp(-tickSec / 0.004f);
        const float lfoA = 1.0f - std::exp(-tickSec / 0.0015f);
        float bandNow[kBands] = {};

        for (int g = 0; g < kGroups; ++g)
        {
            Group& G = groups_[g];
            bool any = false, anyBow = false, anyBreath = false;
            float lf0[kLanes], xpos[kLanes], rateB[kLanes], rateRel[kLanes], rateChoke[kLanes], gainV[kLanes], gainE[kLanes];
            float beta[kLanes], isBow[kLanes], isBlow[kLanes], over[kLanes], alpha[kLanes], pan[kLanes];
            for (int l = 0; l < kLanes; ++l)
            {
                Lane& V = lanes_[g * kLanes + l];
                lf0[l] = 0.0f; xpos[l] = 0.5f; rateB[l] = 1.0f; rateRel[l] = 0.0f; rateChoke[l] = 0.0f; gainV[l] = 0.0f;
                gainE[l] = 0.0f;
                beta[l] = 0.0f; isBow[l] = 0.0f; isBlow[l] = 0.0f; over[l] = 0.0f; alpha[l] = 1.0f; pan[l] = 0.0f;
                if (!V.active) continue;
                any = true;
                V.age += tickSec;
                // pitch: glide, LFO, bend, sag, pluck snap
                V.pitch += glideK_ * (V.target - V.pitch);
                // the LFO through a 1.5 ms one-pole, so a Square or S&H edge never steps a level
                const float lfoRaw = V.lfo.advance((double)lfoHz * tickSec, set_.lshape);
                V.lfoY = V.lfoHeld > 1.5f ? lfoRaw : V.lfoY + lfoA * (lfoRaw - V.lfoY);
                float st = V.pitch + sm_[kSmTrans] + bendSt + sm_[kSmLpitch] * V.lfoY + sm_[kSmSag] * V.sagEnv +
                           V.snapCt * V.snapEnv * 0.01f;
                lf0[l] = (st - 69.0f) * (1.0f / 12.0f) + 8.78135971f;   // log2(440)
                V.snapEnv = V.snapEnv > 1e-4f ? V.snapEnv * std::exp(-tickSec / 0.025f) : 0.0f;
                V.sagEnv = V.sagEnv > 1e-4f ? V.sagEnv * sagK : 0.0f;
                // material and position, with the LFO (its moves every other tick: they recompute
                // every partial)
                if (driftTick_ || V.lfoHeld > 1.5f) V.lfoHeld = V.lfoY;
                const float m = clampf(sm_[kSmMatl] + 50.0f * sm_[kSmLmatl] * V.lfoHeld, 0.0f, 100.0f);
                const float inh = sm_[kSmInh];
                if (std::fabs(m - V.matCache) > 0.005f || std::fabs(inh - V.inhCache) > 1e-5f) materialOf(G, l, V, m, inh);
                alpha[l] = V.alpha;
                xpos[l] = 0.03f + 0.47f * clampf(sm_[kSmPos] + 0.5f * sm_[kSmLpos] * V.lfoHeld, 0.0f, 1.0f);
                // decay: Decay is the note's own partial at middle C; a higher note rings shorter
                // (by the key, not the moving pitch, so vibrato leaves the decays alone)
                const float keyScale = std::exp2(0.25f * (V.target + set_.transpose - 60.0f) / 12.0f);
                rateB[l] = baseRate * clampf(keyScale, 0.3f, 3.0f);
                if (V.released) V.rel += relA * (1.0f - V.rel);
                rateRel[l] = V.rel * damperRate;
                V.chokeEnv = V.chokeEnv > 1e-3f ? V.chokeEnv * std::exp(-tickSec / (0.03f + 0.12f * V.choke)) : 0.0f;
                rateChoke[l] = V.choke * V.chokeEnv * 7.0f;     // about -60 dB in all at full
                // envelopes; the exciter's state for the chunk (only its own kind is non-zero)
                G.bowVb[l] = 0.0f; G.bowOn[l] = 0.0f; G.hair[l] = 0.0f; G.brLvl[l] = 0.0f; G.brAir[l] = 0.0f;
                float excGain = 1.0f;
                if (V.exc == kStrike || V.exc == kPluck)
                {
                    V.env = std::fmin(1.0f, V.env + V.envStep);
                }
                else
                {
                    const float pe = clampf(sm_[kSmPress] + 0.5f * (wheel_ + V.pressure), 0.0f, 1.0f);
                    if (V.gate) V.excEnv += V.excAtk * (1.0f - V.excEnv);
                    else V.excEnv -= V.excEnv * (1.0f - std::exp(-tickSec / 0.03f));
                    if (V.exc == kBow)
                    {
                        isBow[l] = 1.0f;
                        anyBow = true;
                        G.bowVb[l] = kBowSpeed * V.excEnv;
                        G.bowSlope[l] = kSlopeLight - (kSlopeLight - kSlopeHeavy) * pe;
                        G.bowOn[l] = V.excEnv;      // the bow's contact: lifted, it no longer grips
                        // a heavy bow scrapes more rosin noise and plays louder (both unity at 50 %)
                        G.hair[l] = kHairGain * sm_[kSmNoise] * sm_[kSmNoise] * V.excEnv * (0.4f + 1.2f * pe);
                        // a heavy bow grips the partials and holds them down: lifted back up, past level
                        excGain = kBowOut * (0.75f + 0.5f * pe) / (1.0f - 0.7f * pe * pe * pe);
                        // and couples the upper partials more (heard on Metal and Bell: on a sparse
                        // spectrum the bow locks to the first partial whatever the tilt)
                        over[l] = -(kBowTilt + 1.0f - 2.0f * pe);
                    }
                    else
                    {
                        isBlow[l] = 1.0f;
                        anyBreath = true;
                        G.brLvl[l] = kBreathGain * V.excEnv * (0.3f + 0.7f * pe);
                        // breath favours the low partials (ratio^-1.8 .. ^-0.2): Pressure overblows
                        over[l] = 1.6f * pe - 1.8f;
                        const float fc = 150.0f * std::exp2(7.0f * sm_[kSmHard]);
                        G.brA[l] = 1.0f - std::exp(-6.2831853f * std::fmin(fc, 0.4f * sr_) * invSr_);
                        G.brAir[l] = kAirGain * sm_[kSmNoise] * sm_[kSmNoise] * V.excEnv;
                        excGain = kBlowOut;
                    }
                    V.flash = std::fmax(V.flash, V.excEnv * (0.5f + 0.5f * pe));
                }
                if (V.exc == kPluck) beta[l] = 1.7f - 1.5f * sm_[kSmHard];
                // the kill fade
                if (V.killing) V.killG = std::fmax(0.0f, V.killG - V.killStep);
                gainE[l] = kOutGain * V.velGain * excGain;
                gainV[l] = gainE[l] * V.env * V.killG;
                pan[l] = V.panVoice * width;
                V.flash *= std::exp(-tickSec / 0.08f);
                vizExc_ = std::fmax(vizExc_, V.flash * V.velGain);
            }
            G.any = any;
            G.anyBow = anyBow;
            G.anyBreath = anyBreath;
            if (!any) continue;

            const f4 LF0 = load(lf0), X = load(xpos), RB = load(rateB), RR = load(rateRel), RC = load(rateChoke);
            const f4 GV = load(gainV), GE = load(gainE), BETA = load(beta), BOW = load(isBow), BLOW = load(isBlow), OVER = load(over);
            const f4 ALPHA = load(alpha) * (2.0f * sm_[kSmDamping]);
            const bool anyPluck = an::any(BETA != 0.0f), anyOver = anyBreath || anyBow;
            const bool doDrift = drift > 0.0f;
            const float driftOct = drift * drift * 35.0f / 1200.0f;

            // pass 1, only what moved: frequencies (pitch, drift, material), decays (Decay,
            // Damping, the damper, a dead stroke), the couplings (Position) and the normaliser
            // over the audible partials.
            const bool dirty = G.dirty;
            G.dirty = false;
            const bool driftNow = doDrift && driftTick_;
            // a moving pitch (glide, bend, vibrato, sag) is followed every other tick, with Drift
            const bool fq = dirty || driftNow || (driftTick_ && an::any(LF0 != G.lf0c));
            const bool rt = dirty || an::any(RB != G.rbc) || an::any(RR != G.rrc) || an::any(RC != G.rcc) ||
                            an::any(ALPHA != G.alc);
            const bool ps = dirty || an::any(X != G.xc);
            const bool lawNow = dirty || an::any(ALPHA != G.alc);
            if (fq) G.lf0c = LF0;
            G.rbc = RB; G.rrc = RR; G.rcc = RC; G.alc = ALPHA; G.xc = X;
            if (fq || rt || ps)
            {
                f4 power = {};
                int top = 0;
                for (int k = 0; k < kModes; ++k)
                {
                    if (fq)
                    {
                        if (driftNow) G.drifted[k] = G.drift[k].next() * driftOct;
                        else if (!doDrift) G.drifted[k] = f4{};
                        const f4 f = an::fastExp2(LF0 + G.lr[k] + G.drifted[k]);
                        const f4 p = an::clampv(f * invSr_, 1e-5f, 0.45f);
                        G.fHz[k] = f;
                        G.nyq[k] = an::clampv((0.45f - f * invSr_) * 25.0f, 0.0f, 1.0f) *
                                   an::clampv((f - 12.0f) * 0.125f, 0.0f, 1.0f);
                        G.cosT[k] = an::sinTurns(p + 0.25f);
                        G.sinT[k] = an::sinTurns(p);
                    }
                    if (rt)
                    {
                        // decay rate: the law (ratio^alpha), the damper, the mallet left on the object
                        if (lawNow) G.law[k] = an::fastExp2(ALPHA * G.lr[k]);
                        const f4 law = G.law[k];
                        const f4 rate = RB * law + RR * (1.0f + 0.25f * G.lr[k]) + RC * (0.5f + 0.5f * law);
                        // r = exp(-z), z = ln(1000) rate / sr <= 0.07: a Taylor series, since
                        // fastExp2's 2.6e-6 error near 1 would cut a 30 s decay to 13 s
                        const f4 z = (6.9077553f * invSr_) * an::vmin(rate, vf(400.0f));
                        G.r[k] = 1.0f - z * (1.0f - z * (0.5f - z * (0.16666667f - z * 0.041666668f)));
                    }
                    if (fq || rt)
                    {
                        G.c[k] = G.r[k] * G.cosT[k];
                        G.s[k] = G.r[k] * G.sinT[k];
                    }
                    // where the object is played: sin(pi (k + 1) x)
                    if (ps) G.wpos[k] = an::sinTurns(fracv(X * (0.5f * (float)(k + 1))));
                    const f4 w = G.wpos[k];
                    const f4 gw = G.mg[k] * G.nyq[k] * w;
                    power += gw * gw;
                    // exciter weighting: Pluck tilts by ratio, Bow scales by the partial's loss
                    // (equal loop gain for every partial), Blow by sqrt of it (equal power)
                    f4 ex = vf(1.0f);
                    if (anyPluck) ex = an::fastExp2(-BETA * an::vmax(G.lr[k], vf(0.0f)));
                    if (anyBow || anyBreath)
                    {
                        const f4 loss = an::vmax(1.0f - G.r[k], vf(1e-7f));
                        // OVER: the bow's tilt (from Pressure), or the breath's overblowing
                        const f4 o = an::fastExp2(OVER * an::vmin(an::vmax(G.lr[k], vf(0.0f)), vf(4.0f)));
                        const f4 bow = (kBowCouple * kBowIndex[k]) * an::vmax(loss, vf(kBowMinLoss)) * o;
                        const f4 blow = loss * rsqrtv(loss) * 1.41421356f * o;
                        ex = BOW > 0.5f ? bow : (BLOW > 0.5f ? blow : ex);
                    }
                    G.win[k] = w * ex;
                    G.wb[k] = w;
                    if (an::any(G.nyq[k] > 0.0f)) top = k + 1;
                }
                G.blocks = (top + 3) / 4;
                G.norm = rsqrtv(an::vmax(power, vf(0.04f)));
            }
            else if ((anyOver && an::any(OVER != G.overc)) || (anyPluck && an::any(BETA != G.betac)))
            {
                // the exciter's weighting follows its own settings (Pressure, Hardness) every tick
                for (int k = 0; k < kModes; ++k)
                {
                    f4 ex = vf(1.0f);
                    if (anyPluck) ex = an::fastExp2(-BETA * an::vmax(G.lr[k], vf(0.0f)));
                    if (anyBow || anyBreath)
                    {
                        const f4 loss = an::vmax(1.0f - G.r[k], vf(1e-7f));
                        // OVER: the bow's tilt (from Pressure), or the breath's overblowing
                        const f4 o = an::fastExp2(OVER * an::vmin(an::vmax(G.lr[k], vf(0.0f)), vf(4.0f)));
                        const f4 bow = (kBowCouple * kBowIndex[k]) * an::vmax(loss, vf(kBowMinLoss)) * o;
                        const f4 blow = loss * rsqrtv(loss) * 1.41421356f * o;
                        ex = BOW > 0.5f ? bow : (BLOW > 0.5f ? blow : ex);
                    }
                    G.win[k] = G.wpos[k] * ex;
                }
            }
            G.overc = OVER;
            G.betac = BETA;
            const f4 norm = G.norm;

            // pass 2: output gains (pan, beat), the energy for the visualiser and the voice's end
            if (panDirty_ & (1u << g) || std::fabs(width - panWidth_[g]) > 1e-4f)
            {
                panWidth_[g] = width;
                panDirty_ &= ~(1u << g);
                const f4 P = load(pan);
                for (int k = 0; k < kModes; ++k)
                {
                    const f4 pk = an::clampv(P + width * G.panDir[k], -1.0f, 1.0f);
                    const f4 th = (1.0f + pk) * 0.125f;
                    G.panL[k] = an::sinTurns(th + 0.25f);
                    G.panR[k] = an::sinTurns(th);
                }
            }
            const bool doBeat = beat > 0.0f;
            const float split = std::exp2(12.0f * beat * std::sqrt(beat) / 1200.0f) - 1.0f;
            const float depth = 0.5f * std::fmin(1.0f, beat * 4.0f);   // the pair's beating, up to equal partners
            f4 fresh = {};
            for (int l = 0; l < kLanes; ++l)
                if (lanes_[g * kLanes + l].fresh) { fresh[l] = 1.0f; lanes_[g * kLanes + l].fresh = false; }
            const bool anyFresh = an::any(fresh != 0.0f);
            const float invTick = 1.0f / (float)kTick;
            f4 energy = {};
            for (int k = 0; k < kModes; ++k)
            {
                const f4 gs = G.mg[k] * G.nyq[k] * norm * GV;
                f4 tL = gs * G.panL[k], tR = gs * G.panR[k];
                if (doBeat)
                {
                    const f4 hz = an::vmin(G.fHz[k] * (split * G.beatRnd[k]), vf(14.0f));
                    G.beatPh[k] = fracv(G.beatPh[k] + hz * tickSec);
                    const f4 d = an::vmin(depth * G.beatRnd[k] * 0.8f, vf(0.5f));
                    const f4 bl = (1.0f - d) + d * an::sinTurns(G.beatPh[k]);
                    const f4 br = (1.0f - d) + d * an::sinTurns(fracv(G.beatPh[k] + width * G.beatOff[k]));
                    tL *= bl;
                    tR *= br;
                }
                if (anyFresh)
                {
                    G.gL[k] = fresh != 0.0f ? tL : G.gL[k];
                    G.gR[k] = fresh != 0.0f ? tR : G.gR[k];
                }
                G.dgL[k] = (tL - G.gL[k]) * invTick;
                G.dgR[k] = (tR - G.gR[k]) * invTick;
                // what is heard (for the visualiser) and what rings (for the voice's end, without
                // the swell and the fade)
                const f4 a2 = G.u[k] * G.u[k] + G.v[k] * G.v[k];
                bandNow[bandOf(k)] += hsum(a2 * (gs * gs));
                const f4 ge = G.mg[k] * G.nyq[k] * norm * GE;
                energy += a2 * (ge * ge);
            }

            // voice ends: silent, the exciter idle, or faded out
            for (int l = 0; l < kLanes; ++l)
            {
                const int vi = g * kLanes + l;
                Lane& V = lanes_[vi];
                if (!V.active) continue;
                const float lvl = std::sqrt(std::fmax(energy[l], 0.0f)) + V.tubeLevel;
                V.level = lvl;
                bool done = false;
                if (V.killing && V.killG <= 0.0f)
                {
                    if (V.quiet++ >= 1) done = true;     // one tick more: the gains ramped to zero
                }
                else
                {
                    const bool idle = (V.exc == kStrike || V.exc == kPluck)
                                          ? (G.pPh[l] >= 1.0f && V.bounceIn < 0 && G.bEnv[l] < 1e-3f)
                                          : (!V.gate && V.excEnv < 1e-3f);
                    if (idle && lvl < 1.5e-5f && V.age > 0.02f) done = true;
                }
                if (done)
                {
                    V.active = false;
                    clearLane(G, l);
                    finished_ |= 1u << vi;
                }
            }
            tubeTick(G, g);
        }
        for (int b = 0; b < kBands; ++b) vizBand_[b] = std::fmax(vizBand_[b], std::sqrt(bandNow[b]));
    }

    static int bandOf(int k) { return k == 0 ? 0 : (k == 1 ? 1 : (k < 4 ? 2 : (k < 7 ? 3 : (k < 11 ? 4 : 5)))); }

    static f4 load(const float* p) { f4 x; std::memcpy(&x, p, sizeof x); return x; }

    // ------------------------------------------------------------------ the tube

    // The second resonator: a delay line closed at one end (an inverted reflection), so it rings
    // at odd harmonics of its tuning, Tube Tune semitones from the note. Its loop gain gives a ring
    // of up to 2.5 s, the loop's one-pole low pass follows Damping, and a knee bounds the loop.
    void tubeTick(Group& G, int g)
    {
        const float tube = sm_[kSmTube];
        const bool was = G.anyTube;
        G.anyTube = false;
        // last tick's ramps end on their targets
        G.tubeN = G.tubeNT; G.tubeG = G.tubeGT; G.tubeIn = G.tubeInT; G.tubeWet = G.tubeWetT;
        for (int l = 0; l < kLanes; ++l)
        {
            const int vi = g * kLanes + l;
            Lane& V = lanes_[vi];
            G.tubeGT[l] = 0.0f;
            G.tubeInT[l] = 0.0f;
            G.tubeWetT[l] = 0.0f;
            if (!V.active) { G.tubeG[l] = G.tubeIn[l] = G.tubeWet[l] = 0.0f; continue; }
            if (tube <= 1e-4f && V.tubeLevel < 1e-6f)
            {
                V.tubeLevel = 0.0f;
                G.tubeG[l] = G.tubeIn[l] = G.tubeWet[l] = 0.0f;
                continue;
            }
            G.anyTube = true;
            tubeUsed_ |= 1u << vi;
            const float st = V.pitch + sm_[kSmTrans] + bend_ * set_.bendRange + sm_[kSmTubeSt];
            const float f = 440.0f * std::exp2((st - 69.0f) / 12.0f);
            // the loop's low pass delays by about (1 - a) / a samples: taken off the line
            const float a = 0.85f - 0.6f * sm_[kSmDamping];
            float N = sr_ / (2.0f * f) - (1.0f - a) / a;
            N = clampf(N, 2.0f, (float)(kTubeLen - 4));
            const float t60 = 0.12f + 0.6f * std::fmin(std::exp2(sm_[kSmLogDecay]), 4.0f);
            const float relDamp = V.rel * sm_[kSmDamper];
            const float gfb = std::pow(10.0f, -3.0f * (N * invSr_) / (t60 * (1.0f - 0.9f * relDamp)));
            G.tubeA[l] = a;
            G.tubeNT[l] = N;
            if (V.tubeFresh) { G.tubeN[l] = N; V.tubeFresh = false; }
            G.tubeGT[l] = gfb;
            // the tube's peaks have gain 1 / (1 - g): its input is scaled by (1 - g), so a
            // resonance comes out near unity and a change of decay leaves the ringing level alone
            G.tubeInT[l] = (1.0f - gfb) * 4.5f;
            G.tubeWetT[l] = tube * V.killG;
        }
        if (!was) { G.tubeN = G.tubeNT; G.tubeG = G.tubeGT; G.tubeIn = G.tubeInT; G.tubeWet = G.tubeWetT * 0.0f; }
        const float k = 1.0f / (float)kTick;
        G.tubeND = (G.tubeNT - G.tubeN) * k;
        G.tubeGD = (G.tubeGT - G.tubeG) * k;
        G.tubeInD = (G.tubeInT - G.tubeIn) * k;
        G.tubeWetD = (G.tubeWetT - G.tubeWet) * k;
    }

    void tubeChunk(Group& G, int g, f4* oL, f4* oR, const f4* breath, int n)
    {
        f4* buf = tube_[g];
        constexpr int mask = kTubeLen - 1;
        int w = G.tubeW;
        const f4 a = G.tubeA, dN = G.tubeND, dG = G.tubeGD, dIn = G.tubeInD, dW = G.tubeWetD;
        f4 N = G.tubeN, gfb = G.tubeG, inG = G.tubeIn, wet = G.tubeWet;
        float dry = dryNow_;
        f4 lp = G.tubeLp, peak = {};
        const bool sliding = an::any(dN != 0.0f);
        i4 Ni = an::toInt(N);
        f4 fr = N - an::toFloat<f4>(Ni);
        for (int i = 0; i < n; ++i)
        {
            gfb += dG; inG += dIn; wet += dW; dry += dryStep_;
            if (sliding)
            {
                N += dN;
                Ni = an::toInt(N);
                fr = N - an::toFloat<f4>(Ni);
            }
            const f4 in = 0.5f * (oL[i] + oR[i]) + breath[i];
            f4 y0, y1;
            for (int l = 0; l < kLanes; ++l)
            {
                const int r0 = (w - Ni[l]) & mask;
                y0[l] = buf[r0][l];
                y1[l] = buf[(r0 - 1) & mask][l];
            }
            const f4 y = y0 + fr * (y1 - y0);
            lp += a * (y - lp);
            const f4 val = in * inG - gfb * an::knee(lp, 2.0f);
            buf[w] = val;
            w = (w + 1) & mask;
            const f4 o = val * wet;
            peak = an::vmax(peak, an::vabs(o));
            oL[i] = oL[i] * dry + o;
            oR[i] = oR[i] * dry + o;
        }
        G.tubeW = w;
        G.tubeLp = lp;
        G.tubeN = N; G.tubeG = gfb; G.tubeIn = inG; G.tubeWet = wet;
        for (int l = 0; l < kLanes; ++l)
        {
            Lane& V = lanes_[g * kLanes + l];
            V.tubeLevel = std::fmax(peak[l], V.tubeLevel * 0.97f);
        }
    }

    // ------------------------------------------------------------------ audio

    void chunk(float* L, float* R, int n)
    {
        f4 accL[kChunk], accR[kChunk];
        for (int i = 0; i < n; ++i) { accL[i] = f4{}; accR[i] = f4{}; }
        f4 x[kGroups][kChunk], dir[kGroups][kChunk], breath[kGroups][kChunk];
        Group* bowG[kGroups];
        f4* bowX[kGroups];
        int bowIdx[kGroups], nb = 0;
        for (int g = 0; g < kGroups; ++g)
        {
            Group& G = groups_[g];
            if (!G.any) continue;
            excite(G, g, x[g], dir[g], breath[g], n);
            if (G.anyBow) { bowG[nb] = &G; bowX[nb] = x[g]; bowIdx[nb] = g; ++nb; }
        }
        BowScratch bs[kGroups];
        if (nb == 1) bowPass<1>(bowG, bowX, bs, n);
        else if (nb == 2) bowPass<2>(bowG, bowX, bs, n);
        else if (nb == 3) bowPass<3>(bowG, bowX, bs, n);
        int b = 0;
        for (int g = 0; g < kGroups; ++g)
        {
            Group& G = groups_[g];
            if (!G.any) continue;
            f4 oL[kChunk], oR[kChunk];
            for (int i = 0; i < n; ++i) { oL[i] = dir[g][i]; oR[i] = dir[g][i]; }
            if (G.anyBow) bowOutput(G, bs[b++], oL, oR, n);
            else modes(G, x[g], oL, oR, n);
            if (G.anyTube) tubeChunk(G, g, oL, oR, breath[g], n);
            for (int i = 0; i < n; ++i) { accL[i] += oL[i]; accR[i] += oR[i]; }
        }
        dryNow_ += (float)n * dryStep_;
        (void)bowIdx;
        for (int i = 0; i < n; ++i)
        {
            float l = hsum(accL[i]), r = hsum(accR[i]);
            filter(l, r);
            L[i] += l;
            R[i] += r;
        }
    }

    // The exciters' force for the chunk: x into the partials, dir straight to the output,
    // breath (Blow) also into the tube.
    void excite(Group& G, int g, f4* x, f4* dir, f4* breath, int n)
    {
        // a bounce due in this chunk starts at its first sample
        for (int l = 0; l < kLanes; ++l)
        {
            Lane& V = lanes_[g * kLanes + l];
            if (!V.active || V.bounceIn < 0) continue;
            V.bounceIn -= n;
            if (V.bounceIn <= 0)
            {
                hit(G, l, V, V.bounceAmp);
                V.bounceGap *= V.bounceE;
                V.bounceAmp *= V.bounceE;
                V.bounceIn = V.bounceAmp > 0.03f && V.bounceGap > 0.0015f * sr_ ? (int)V.bounceGap : -1;
            }
        }
        const bool pulse = an::any(G.pPh < 1.0f);
        const bool burst = an::any(G.bEnv * (G.bLvl + G.bDir) > 1e-6f);
        f4 ph = G.pPh, env = G.bEnv, lp = G.brLp;
        for (int i = 0; i < n; ++i)
        {
            f4 xi = {}, di = {}, bi = {};
            if (pulse)
            {
                const f4 on = ph < 1.0f ? vf(1.0f) : vf(0.0f);
                const f4 sn = an::sinTurns(an::vmin(ph, vf(0.999f)) * 0.5f);
                xi += G.pAmp * on * sn * sn;
                ph = an::vmin(ph + G.pInc, vf(1.0f));
            }
            if (burst || G.anyBreath || G.anyBow)
            {
                const f4 nz = an::bipolarNoise<f4>(G.rng);
                if (burst)
                {
                    xi += G.bLvl * env * nz;
                    di += G.bDir * env * nz;
                    env *= G.bDec;
                }
                if (G.anyBreath)
                {
                    lp += G.brA * (nz * G.brLvl - lp);
                    xi += lp;
                    di += lp * G.brAir;
                    bi = lp * 2.0f;
                }
                if (G.anyBow) xi += nz * G.hair;
            }
            x[i] = xi;
            dir[i] = di;
            breath[i] = bi;
        }
        G.pPh = ph;
        G.bEnv = env < 1e-7f ? vf(0.0f) : env;
        G.brLp = lp;
    }

    // Struck, plucked and blown: partial by partial, four at a time, over the chunk (from
    // partial `first`).
    void modes(Group& G, const f4* x, f4* oL, f4* oR, int n, int first = 0)
    {
        for (int kb = first; kb < G.blocks * 4; kb += 4)
        {
            f4 u0 = G.u[kb], u1 = G.u[kb + 1], u2 = G.u[kb + 2], u3 = G.u[kb + 3];
            f4 v0 = G.v[kb], v1 = G.v[kb + 1], v2 = G.v[kb + 2], v3 = G.v[kb + 3];
            f4 l0 = G.gL[kb], l1 = G.gL[kb + 1], l2 = G.gL[kb + 2], l3 = G.gL[kb + 3];
            f4 r0 = G.gR[kb], r1 = G.gR[kb + 1], r2 = G.gR[kb + 2], r3 = G.gR[kb + 3];
            const f4 c0 = G.c[kb], c1 = G.c[kb + 1], c2 = G.c[kb + 2], c3 = G.c[kb + 3];
            const f4 s0 = G.s[kb], s1 = G.s[kb + 1], s2 = G.s[kb + 2], s3 = G.s[kb + 3];
            const f4 w0 = G.win[kb], w1 = G.win[kb + 1], w2 = G.win[kb + 2], w3 = G.win[kb + 3];
            const f4 dl0 = G.dgL[kb], dl1 = G.dgL[kb + 1], dl2 = G.dgL[kb + 2], dl3 = G.dgL[kb + 3];
            const f4 dr0 = G.dgR[kb], dr1 = G.dgR[kb + 1], dr2 = G.dgR[kb + 2], dr3 = G.dgR[kb + 3];
            for (int i = 0; i < n; ++i)
            {
                const f4 xi = x[i];
                const f4 a0 = c0 * u0 - s0 * v0 + xi * w0; v0 = s0 * u0 + c0 * v0; u0 = a0;
                const f4 a1 = c1 * u1 - s1 * v1 + xi * w1; v1 = s1 * u1 + c1 * v1; u1 = a1;
                const f4 a2 = c2 * u2 - s2 * v2 + xi * w2; v2 = s2 * u2 + c2 * v2; u2 = a2;
                const f4 a3 = c3 * u3 - s3 * v3 + xi * w3; v3 = s3 * u3 + c3 * v3; u3 = a3;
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
        // the silent blocks above the audible partials keep their gains moving with the rest
        for (int k = G.blocks * 4; k < kModes; ++k)
        {
            G.gL[k] += G.dgL[k] * (float)n;
            G.gR[k] += G.dgR[k] * (float)n;
        }
    }

    // Bowed: the friction force depends on the object's velocity under the bow, so the loop
    // runs sample by sample over the partials that carry it (the lowest kBowModes); the force
    // then drives the partials above them as a struck object's would, four at a time. vbody is
    // the velocity under the bow (those partials through the bow's coupling), bounded by a knee;
    // the force follows the stick-slip table phi = clamp((|dv slope| + 0.75)^-4, 0.01, 0.98).
    // The chain from one sample's vbody to the next is long and serial, so every group that
    // bows runs it in lockstep with the others (their chains overlap in the pipeline).
    static constexpr int kBowModes = 8;

    struct BowScratch
    {
        f4 hist[kBowModes][kChunk];
        f4 fx[kChunk];
    };

    // A friction curve needs no precision: one Newton step after the bit-level guess.
    static f4 rcpRough(f4 a)
    {
        f4 x = an::fromBits<f4>((i4{} + 0x7EF311C3) - an::bitsOf(a));
        return x * (2.0f - a * x);
    }

    template <int NG>
    void bowPass(Group* const* Gs, f4* const* xs, BowScratch* S, int n)
    {
        f4 u[NG][kBowModes], v[NG][kBowModes], vb[NG];
        for (int g = 0; g < NG; ++g)
        {
            for (int k = 0; k < kBowModes; ++k) { u[g][k] = Gs[g]->u[k]; v[g][k] = Gs[g]->v[k]; }
            vb[g] = Gs[g]->vbody;
        }
        for (int i = 0; i < n; ++i)
        {
            f4 force[NG];
            for (int g = 0; g < NG; ++g)
            {
                const Group& G = *Gs[g];
                const f4 dv = G.bowVb - an::knee(vb[g], 0.6f);
                const f4 t = an::vabs(dv * G.bowSlope) + 0.75f;
                const f4 t2 = t * t;
                const f4 phi = an::clampv(rcpRough(t2 * t2), 0.01f, 0.98f);
                force[g] = xs[g][i] + dv * (phi * G.bowOn);
                S[g].fx[i] = force[g];
            }
            for (int g = 0; g < NG; ++g)
            {
                const Group& G = *Gs[g];
                f4 w[kBowModes];
                for (int k = 0; k < kBowModes; ++k)
                {
                    const f4 uu = G.c[k] * u[g][k] - G.s[k] * v[g][k] + force[g] * G.win[k];
                    v[g][k] = G.s[k] * u[g][k] + G.c[k] * v[g][k];
                    u[g][k] = uu;
                    S[g].hist[k][i] = uu;
                    w[k] = uu * G.wb[k];
                }
                static_assert(kBowModes == 8, "the sum below is written for eight");
                vb[g] = ((w[0] + w[1]) + (w[2] + w[3])) + ((w[4] + w[5]) + (w[6] + w[7]));
            }
        }
        for (int g = 0; g < NG; ++g)
        {
            for (int k = 0; k < kBowModes; ++k) { Gs[g]->u[k] = u[g][k]; Gs[g]->v[k] = v[g][k]; }
            Gs[g]->vbody = vb[g];
        }
    }

    // The bowed partials' output (gains ramped as everywhere else), then the partials above them.
    void bowOutput(Group& G, const BowScratch& S, f4* oL, f4* oR, int n)
    {
        for (int kb = 0; kb < kBowModes; kb += 4)
        {
            f4 l0 = G.gL[kb], l1 = G.gL[kb + 1], l2 = G.gL[kb + 2], l3 = G.gL[kb + 3];
            f4 r0 = G.gR[kb], r1 = G.gR[kb + 1], r2 = G.gR[kb + 2], r3 = G.gR[kb + 3];
            const f4 dl0 = G.dgL[kb], dl1 = G.dgL[kb + 1], dl2 = G.dgL[kb + 2], dl3 = G.dgL[kb + 3];
            const f4 dr0 = G.dgR[kb], dr1 = G.dgR[kb + 1], dr2 = G.dgR[kb + 2], dr3 = G.dgR[kb + 3];
            for (int i = 0; i < n; ++i)
            {
                const f4 a0 = S.hist[kb][i], a1 = S.hist[kb + 1][i], a2 = S.hist[kb + 2][i], a3 = S.hist[kb + 3][i];
                l0 += dl0; l1 += dl1; l2 += dl2; l3 += dl3;
                r0 += dr0; r1 += dr1; r2 += dr2; r3 += dr3;
                oL[i] += (a0 * l0 + a1 * l1) + (a2 * l2 + a3 * l3);
                oR[i] += (a0 * r0 + a1 * r1) + (a2 * r2 + a3 * r3);
            }
            G.gL[kb] = l0; G.gL[kb + 1] = l1; G.gL[kb + 2] = l2; G.gL[kb + 3] = l3;
            G.gR[kb] = r0; G.gR[kb + 1] = r1; G.gR[kb + 2] = r2; G.gR[kb + 3] = r3;
        }
        if (G.blocks * 4 > kBowModes) modes(G, S.fx, oL, oR, n, kBowModes);
        else
            for (int k = kBowModes; k < kModes; ++k)
            {
                G.gL[k] += G.dgL[k] * (float)n;
                G.gR[k] += G.dgR[k] * (float)n;
            }
    }

    // ------------------------------------------------------------------ the post filter

    void filterReset()
    {
        ic1_ = ic2_ = dcX_ = dcY_ = f4{};
    }

    // A TPT state-variable filter on the voices' sum, both channels; LP, BP (unity peak) or HP,
    // crossfaded over 10 ms on a change of type. A knee bounds the band state.
    void filterCoefs()
    {
        const float fc = clampf(std::exp2(sm_[kSmLogCut]), 20.0f, 0.45f * sr_);
        const float g = std::tan(3.14159265f * fc * invSr_);
        const float q = 0.70710678f * std::pow(35.0f, clampf(sm_[kSmRes], 0.0f, 1.0f));
        // the coefficients ramp sample by sample from last tick's values to these
        const float k = 1.0f / q;
        const float a1 = 1.0f / (1.0f + g * (g + k));
        const float c[4] = {k, a1, g * a1, g * g * a1};
        coefMoving_ = false;
        if (coefSnap_)
            for (int i = 0; i < 4; ++i) fcT_[i] = c[i];
        coefSnap_ = false;
        for (int i = 0; i < 4; ++i)
        {
            fc_[i] = fcT_[i];
            fcT_[i] = c[i];
            fcD_[i] = (c[i] - fc_[i]) * (1.0f / (float)kTick);
            coefMoving_ |= fcD_[i] != 0.0f;
        }
        // a change of type crossfades the taps over 10 ms
        for (int i = 0; i < 3; ++i)
            tapStep_[i] = tapTarget_[i] > tap_[i] ? 100.0f * invSr_ : (tapTarget_[i] < tap_[i] ? -100.0f * invSr_ : 0.0f);
        dcR_ = 1.0f - 6.2831853f * 5.0f * invSr_;
        tapMoving_ = tapStep_[0] != 0.0f || tapStep_[1] != 0.0f || tapStep_[2] != 0.0f;
    }

    void filter(float& l, float& r)
    {
        if (tapMoving_)
            for (int i = 0; i < 3; ++i)
            {
                tap_[i] += tapStep_[i];
                if ((tapStep_[i] > 0.0f && tap_[i] > tapTarget_[i]) || (tapStep_[i] < 0.0f && tap_[i] < tapTarget_[i]))
                {
                    tap_[i] = tapTarget_[i];
                    tapStep_[i] = 0.0f;
                }
            }
        if (coefMoving_)
            for (int i = 0; i < 4; ++i) fc_[i] += fcD_[i];
        const float fk = fc_[0], fa1 = fc_[1], fa2 = fc_[2], fa3 = fc_[3];
        // both channels in one vector (lanes 0 and 1)
        const f4 in = {l, r, 0.0f, 0.0f};
        const f4 v3 = in - ic2_;
        const f4 v1 = fa1 * ic1_ + fa2 * v3;
        const f4 v2 = ic2_ + fa2 * ic1_ + fa3 * v3;
        ic1_ = an::knee(2.0f * v1 - ic1_, 6.0f);
        ic2_ = 2.0f * v2 - ic2_;
        const f4 hp = in - fk * v1 - v2;
        const f4 y = tap_[0] * v2 + (tap_[1] * fk) * v1 + tap_[2] * hp;
        // DC blocker, 5 Hz
        const f4 d = y - dcX_ + dcR_ * dcY_;
        dcX_ = y;
        dcY_ = d;
        l = d[0];
        r = d[1];
    }

    // ------------------------------------------------------------------ state

    Group groups_[kGroups];
    Lane lanes_[kVoices];
    f4 tube_[kGroups][kTubeLen];
    uint32_t tubeUsed_ = 0;
    Settings set_;
    Transport transport_;
    float sm_[kNumSmooth] = {}, tg_[kNumSmooth] = {};
    bool firstSettings_ = true;
    float sr_ = 44100.0f, invSr_ = 1.0f / 44100.0f;
    float glideK_ = 1.0f;
    float bend_ = 0.0f, wheel_ = 0.0f, chanPressure_ = 0.0f;
    float driftRate_ = -1.0f;
    bool driftTick_ = false;
    float dryNow_ = 1.0f, dryStep_ = 0.0f, dryT_ = 1.0f;   // the body's share against the tube
    float panWidth_[kGroups] = {-1.0f, -1.0f, -1.0f};
    uint32_t panDirty_ = 0;
    int sinceTick_ = kTick;
    bool needTick_ = false;
    uint32_t finished_ = 0, counter_ = 0;
    int newest_ = 0;
    float vizBand_[kBands] = {};
    float vizExc_ = 0.0f;
    // filter
    int ftypeNow_ = kLp;
    float tap_[3] = {1, 0, 0}, tapTarget_[3] = {1, 0, 0}, tapStep_[3] = {};
    bool tapMoving_ = false;
    float fc_[4] = {1.414f, 0, 0, 0}, fcT_[4] = {1.414f, 0, 0, 0}, fcD_[4] = {};   // k, a1, a2, a3
    bool coefMoving_ = false, coefSnap_ = true;
    f4 ic1_ = {}, ic2_ = {}, dcX_ = {}, dcY_ = {};
    float dcR_ = 0.9993f;
};

} // namespace glass

#endif // GLASS_ENGINE_H
