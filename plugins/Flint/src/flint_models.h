// flint_models.h - what each of Flint's models is: knobs in, a strike's recipe (Hit) out.
//
// SPDX-License-Identifier: MIT
//
// A model is a pure function of the voice's knobs at the moment of the strike (Tune already
// moved by Vary and Drift, Tone by velocity): no state, so the same knobs always give the same
// recipe, and the engine (flint_dsp.h) never needs to know which model it plays.
//
// Every knob means the same thing in every model of a voice, in the model's own terms:
//   Tune   the fundamental, semitones from the voice's base pitch
//   Decay  the body's time to -60 dB
//   Tone   dark to bright: drive, a filter, a mallet's hardness or an FM index
//   Shape  the voice's own character control (Kick Punch, Snare Snap, Clap Spread, Hat Metal,
//          Tom Bend, Perc Ring); what it moves in each model is written beside the model.

#ifndef FLINT_MODELS_H
#define FLINT_MODELS_H

#include <cmath>

#include "flint_dsp.h"

namespace flint {

enum Voice { kKick = 0, kSnare, kClap, kCHat, kOHat, kLoTom, kHiTom, kPerc, kNumVoices };
constexpr int kNumModels = 4;

// Each voice's four models, in Model's order. Names fit the MPC's value box (8 characters).
inline const char* const* modelNames(int voice)
{
    static const char* const kick[kNumModels] = {"Analog", "Hard", "FM", "Skin"};
    static const char* const snare[kNumModels] = {"Analog", "FM", "Skin", "Crack"};
    static const char* const clap[kNumModels] = {"Analog", "Crowd", "Foley", "Crackle"};
    static const char* const hat[kNumModels] = {"Analog", "Noise", "FM", "Plate"};
    static const char* const tom[kNumModels] = {"Analog", "Skin", "FM", "Log"};
    static const char* const perc[kNumModels] = {"Wood", "Cowbell", "Glass", "Zap"};
    switch (voice)
    {
        case kKick: return kick;
        case kSnare: return snare;
        case kClap: return clap;
        case kCHat: case kOHat: return hat;
        case kLoTom: case kHiTom: return tom;
        default: return perc;
    }
}

// The voice's base pitch at Tune 0, Hz.
inline float basePitch(int voice)
{
    static const float hz[kNumVoices] = {50.0f, 180.0f, 1150.0f, 300.0f, 300.0f, 98.0f, 147.0f, 520.0f};
    return hz[voice];
}

// Each model's level trim, so every model of a voice is as loud as the voice's first model at the
// defaults (K-weighted, measured by tests/check.py --only trims, which prints the table).
inline float modelTrim(int voice, int model)
{
    static const float trim[kNumVoices][kNumModels] = {
        {0.901f, 0.940f, 0.955f, 1.039f},
        {1.364f, 1.227f, 1.151f, 1.172f},
        {1.180f, 1.500f, 0.833f, 3.917f},
        {1.760f, 0.756f, 0.794f, 2.113f},
        {1.012f, 0.446f, 0.460f, 1.220f},
        {0.781f, 0.713f, 0.833f, 0.698f},
        {0.795f, 0.790f, 0.885f, 0.754f},
        {1.033f, 0.388f, 0.795f, 0.541f},
    };
    return trim[voice][model];
}

// The knobs as a strike sees them.
struct Knobs
{
    float tune = 0.0f;    // semitones
    float decay = 0.3f;   // s
    float tone = 0.5f;    // 0..1
    float shape = 0.5f;   // 0..1
};

inline float oct(float x) { return std::exp2(x); }

inline void setModes(Hit& h, int n, const float* ratio, const float* gain, const float* decayRel, float decay)
{
    h.body = kBodyModal;
    h.modes = n;
    for (int k = 0; k < n; ++k)
    {
        h.ratio[k] = ratio[k];
        h.mgain[k] = gain[k];
        h.mdecay[k] = decay * decayRel[k];
    }
}

// Circular membrane, struck off centre: the first eight modes' frequency ratios.
constexpr float kMembrane[8] = {1.0f, 1.594f, 2.136f, 2.296f, 2.653f, 2.918f, 3.156f, 3.501f};
// Free-free bar (a woodblock, a log, a marimba bar before tuning).
constexpr float kBar[4] = {1.0f, 2.756f, 5.404f, 8.933f};

// ------------------------------------------------------------------------------------ kick

inline void kickModel(int model, const Knobs& k, Hit& h)
{
    const float f0 = basePitch(kKick) * oct(k.tune / 12.0f), t = k.tone, s = k.shape;
    h.f0 = f0;
    switch (model)
    {
        case 0:   // Analog: a sine falling from (1 + sweep) x f0; Punch is how far and how fast
            h.body = kBodySine;
            h.sweep = 1.5f + 8.0f * s;
            h.sweepTau = 0.028f - 0.016f * s;
            h.bodyDecay = k.decay;
            h.clickGain = 0.04f + 0.30f * s * s;
            h.clickTau = 0.0008f;
            h.clickHz = 2500.0f + 3000.0f * t;
            h.drive = t > 0.05f ? 1.0f + 3.0f * t * t : 0.0f;
            h.post = kLp;
            h.postHz = 300.0f * oct(5.5f * t);
            break;
        case 1:   // Hard: a held, driven sine with a fast sweep and a noisy tick on top
            h.body = kBodySine;
            h.sweep = 4.0f + 12.0f * s;
            h.sweepTau = 0.012f - 0.006f * s;
            h.bodyHold = 0.02f;
            h.bodyDecay = k.decay;
            h.drive = 2.5f + 3.0f * t;
            h.noiseGain = 0.25f + 0.35f * s;
            h.noiseFilter = kBp;
            h.noiseHz = 2500.0f;
            h.noiseQ = 0.8f;
            h.noiseDecay = 0.02f + 0.03f * t;
            h.post = kLp;
            h.postHz = 2000.0f * oct(3.0f * t);
            break;
        case 2:   // FM: Tone moves the modulator's ratio (0.5 to 3, inharmonic between), Punch
                  // the index and the sweep: knocks, zaps, growls
            h.body = kBodyFm;
            h.sweep = 0.5f + 3.0f * s;
            h.sweepTau = 0.02f;
            h.fmRatio = 0.5f + 2.5f * t;
            h.fmIndex = 0.5f + 6.0f * s;
            h.fmTau = 0.012f + 0.05f * (1.0f - s);
            h.fmFloor = 0.1f * t;
            h.bodyDecay = k.decay;
            h.post = kLp;
            h.postHz = 600.0f * oct(4.5f * t);
            break;
        default:  // Skin: a struck membrane; Tone is the beater's hardness, Punch the tension's
                  // pitch drop as the head settles
        {
            static const float g[6] = {1.0f, 0.38f, 0.26f, 0.18f, 0.13f, 0.09f};
            static const float d[6] = {1.0f, 0.42f, 0.3f, 0.24f, 0.2f, 0.16f};
            setModes(h, 6, kMembrane, g, d, k.decay);
            h.strike = 0.004f - 0.0034f * t;
            h.strikeNoise = 0.3f * t;
            h.sweep = 0.1f + 0.9f * s;
            h.sweepTau = 0.035f;
            h.clickGain = 0.12f * t;
            h.clickTau = 0.0006f;
            h.clickHz = 3500.0f;
            break;
        }
    }
}

// ------------------------------------------------------------------------------------ snare

inline void snareModel(int model, const Knobs& k, Hit& h)
{
    const float f0 = basePitch(kSnare) * oct(k.tune / 12.0f), t = k.tone, s = k.shape;
    h.f0 = f0;
    switch (model)
    {
        case 0:   // Analog: two sines for the body, noise for the wires; Snap is the wires
            h.body = kBodySine;
            h.ratio2 = 1.62f;
            h.gain2 = 0.7f;
            h.decay2 = std::fmin(k.decay * 0.3f, 0.3f);
            h.sweep = 0.35f;
            h.sweepTau = 0.012f;
            h.bodyDecay = clampf(k.decay * 0.45f, 0.04f, 0.8f);
            h.bodyGain = 1.0f - 0.45f * s;
            h.noiseGain = 0.25f + 1.1f * s;
            h.noiseDecay = k.decay;
            h.noiseFilter = kBp;
            h.noiseHz = 2500.0f * oct(2.2f * t);
            h.noiseQ = 0.5f;
            h.clickGain = 0.15f;
            h.clickHz = 3000.0f;
            break;
        case 1:   // FM: an inharmonic, clanging body; Tone is the index
            h.body = kBodyFm;
            h.sweep = 0.6f;
            h.sweepTau = 0.01f;
            h.fmRatio = 2.31f;
            h.fmIndex = 1.5f + 4.5f * t;
            h.fmTau = 0.018f;
            h.fmFloor = 0.15f;
            h.bodyDecay = clampf(k.decay * 0.5f, 0.04f, 1.0f);
            h.bodyGain = 1.0f - 0.4f * s;
            h.noiseGain = 0.2f + 0.9f * s;
            h.noiseDecay = k.decay * 0.9f;
            h.noiseFilter = kBp;
            h.noiseHz = 5000.0f;
            h.noiseQ = 0.7f;
            break;
        case 2:   // Skin: a struck head and its wires, which rattle with it
        {
            static const float g[8] = {1.0f, 0.55f, 0.4f, 0.34f, 0.26f, 0.21f, 0.17f, 0.13f};
            static const float d[8] = {1.0f, 0.7f, 0.55f, 0.5f, 0.45f, 0.4f, 0.35f, 0.3f};
            setModes(h, 8, kMembrane, g, d, k.decay * 0.6f);
            h.strike = 0.0019f - 0.0013f * t;
            h.strikeNoise = 0.2f;
            h.sweep = 0.08f;
            h.sweepTau = 0.02f;
            h.bodyGain = 1.0f - 0.35f * s;
            h.noiseGain = 0.1f + 1.0f * s;
            h.noiseDecay = k.decay * 0.85f;
            h.noiseHold = 0.004f;
            h.noiseFilter = kBp;
            h.noiseHz = 4200.0f * oct(1.5f * (t - 0.5f));
            h.noiseQ = 0.6f;
            break;
        }
        default:  // Crack: a rim's high, short modes and a sharp band of noise
        {
            static const float r[3] = {2.9f, 5.2f, 8.6f};
            static const float g[3] = {1.0f, 0.7f, 0.5f};
            static const float d[3] = {1.0f, 0.7f, 0.5f};
            setModes(h, 3, r, g, d, k.decay * 0.25f);
            h.strike = 0.0003f;
            h.strikeNoise = 0.5f;
            h.noiseGain = 0.4f + 1.0f * s;
            h.noiseDecay = k.decay * 0.5f;
            h.noiseFilter = kBp;
            h.noiseHz = 1800.0f * oct(1.5f * t);
            h.noiseQ = 1.5f;
            h.clickGain = 0.5f;
            h.clickHz = 4000.0f;
            h.post = kHp;
            h.postHz = 250.0f;
            break;
        }
    }
}

// ------------------------------------------------------------------------------------ clap

inline void clapModel(int model, const Knobs& k, Hit& h)
{
    const float f0 = basePitch(kClap) * oct(k.tune / 12.0f), t = k.tone, s = k.shape;
    h.f0 = f0;
    switch (model)
    {
        case 0:   // Analog: four claps of band-passed noise, then the tail; Spread spaces them
            h.noiseEnv = kEnvBursts;
            h.bursts = 4;
            h.burstGap = 0.004f + 0.016f * s;
            h.burstDecay = 0.0035f;
            h.burstJitter = 0.1f;
            h.burstSpread = 0.03f;
            h.noiseHz = f0;
            h.noiseQ = 1.4f;
            h.noiseFilter = kBp;
            h.noiseDecay = k.decay;
            h.noiseGain = 1.6f;
            h.post = kLp;
            h.postHz = 2500.0f * oct(2.6f * t);
            break;
        case 1:   // Crowd: eight hands, each its own pitch and moment
            h.noiseEnv = kEnvBursts;
            h.bursts = 8;
            h.burstGap = 0.002f + 0.008f * s;
            h.burstDecay = 0.004f;
            h.burstJitter = 0.6f;
            h.burstSpread = 0.35f;
            h.noiseHz = f0;
            h.noiseQ = 1.0f;
            h.noiseFilter = kBp;
            h.noiseDecay = k.decay;
            h.noiseGain = 1.4f;
            h.post = kLp;
            h.postHz = 3000.0f * oct(2.3f * t);
            break;
        case 2:   // Foley: one short slap into a small woody body; Spread is its resonance
        {
            static const float r[2] = {0.9f, 2.4f};
            static const float g[2] = {1.0f, 0.6f};
            static const float d[2] = {0.4f, 0.25f};
            setModes(h, 2, r, g, d, k.decay);
            h.strike = 0.0004f;
            h.strikeNoise = 0.6f;
            h.bodyGain = 0.5f;
            h.noiseGain = 1.0f;
            h.noiseDecay = k.decay * 0.5f;
            h.noiseFilter = kBp;
            h.noiseHz = f0 * 1.6f;
            h.noiseQ = 2.0f + 10.0f * s;
            h.post = kHp;
            h.postHz = 150.0f * oct(3.0f * t);
            break;
        }
        default:  // Crackle: sparse impulses whose rate falls with the decay: leaves, embers
            h.noiseEnv = kEnvCrackle;
            h.crackle = 300.0f + 3000.0f * s;
            h.noiseHz = f0 * oct(1.5f * (t - 0.5f));
            h.noiseQ = 0.9f;
            h.noiseFilter = kBp;
            h.noiseDecay = k.decay;
            h.noiseGain = 1.0f;
            break;
    }
}

// ------------------------------------------------------------------------------------ hats

inline void hatModel(int model, const Knobs& k, Hit& h)
{
    const float f0 = basePitch(kCHat) * oct(k.tune / 12.0f), t = k.tone, s = k.shape;
    // The band the hat lives in: half of Tune's movement, and Tone an octave either way.
    const float fc = 8000.0f * oct(k.tune / 24.0f + 1.2f * (t - 0.5f));
    h.f0 = f0;
    switch (model)
    {
        case 0:   // Analog: six squares at inharmonic ratios and noise through one band around fc;
                  // Metal is the squares' share
        {
            static const float r[6] = {1.0f, 1.483f, 1.800f, 2.546f, 2.630f, 3.897f};
            h.body = kBodySquares;
            h.squares = 6;
            for (int i = 0; i < 6; ++i) h.sqRatio[i] = r[i];
            h.bodyGain = 4.0f * std::sin(1.5707963f * s);   // an equal-power crossfade
            h.bodyDecay = k.decay;
            h.noiseGain = 0.95f * std::cos(1.5707963f * s) + 0.03f;
            h.noiseDecay = k.decay;
            h.noiseFilter = kOff;
            h.post = kBp;
            h.postHz = fc;
            h.postQ = 0.9f;
            break;
        }
        case 1:   // Noise: noise through a band; Metal is the band's resonance, to a whistle
            h.noiseGain = 1.0f;
            h.noiseDecay = k.decay;
            h.noiseFilter = kBp;
            h.noiseHz = fc;
            h.noiseQ = 0.6f + 7.0f * s * s;
            h.post = kHp;
            h.postHz = fc * 0.5f;
            break;
        case 2:   // FM: a bright inharmonic pair; Metal moves the ratio and the index
            h.body = kBodyFm;
            h.f0 = fc * 0.3f;
            h.fmRatio = 1.37f + 0.91f * s;
            h.fmIndex = 2.0f + 3.5f * s;
            h.fmTau = k.decay * 0.3f;
            h.fmFloor = 0.5f;
            h.bodyDecay = k.decay;
            h.noiseGain = 0.1f;
            h.noiseDecay = k.decay * 0.7f;
            h.noiseFilter = kHp;
            h.noiseHz = fc;
            h.post = kHp;
            h.postHz = fc * 0.6f;
            break;
        default:  // Plate: a struck metal plate's modes; Metal spreads them further apart
        {
            static const float base[8] = {1.0f, 1.42f, 1.94f, 2.37f, 2.93f, 3.48f, 4.11f, 4.82f};
            static const float g[8] = {1.0f, 0.9f, 0.8f, 0.7f, 0.6f, 0.5f, 0.45f, 0.4f};
            static const float d[8] = {1.0f, 0.9f, 0.8f, 0.7f, 0.6f, 0.55f, 0.5f, 0.45f};
            float r[8];
            for (int i = 0; i < 8; ++i) r[i] = 1.0f + (base[i] - 1.0f) * (0.6f + 0.8f * s);
            setModes(h, 8, r, g, d, k.decay);
            h.f0 = 2100.0f * oct(k.tune / 12.0f);
            h.strike = 0.0002f + 0.0006f * (1.0f - t);
            h.strikeNoise = 0.5f;
            h.noiseGain = 0.15f;
            h.noiseDecay = k.decay * 0.5f;
            h.noiseFilter = kHp;
            h.noiseHz = fc;
            h.post = kHp;
            h.postHz = 2500.0f;
            break;
        }
    }
}

// ------------------------------------------------------------------------------------ toms

inline void tomModel(int voice, int model, const Knobs& k, Hit& h)
{
    const float f0 = basePitch(voice) * oct(k.tune / 12.0f), t = k.tone, s = k.shape;
    h.f0 = f0;
    switch (model)
    {
        case 0:   // Analog: a sine with a falling pitch and a soft thump; Bend is the fall
            h.body = kBodySine;
            h.ratio2 = 1.59f;
            h.gain2 = 0.25f;
            h.decay2 = k.decay * 0.3f;
            h.sweep = 0.05f + 0.95f * s;
            h.sweepTau = 0.06f;
            h.bodyDecay = k.decay;
            h.noiseGain = 0.25f;
            h.noiseDecay = 0.04f;
            h.noiseFilter = kLp;
            h.noiseHz = 900.0f;
            h.drive = t > 0.05f ? 1.0f + 2.5f * t : 0.0f;
            h.post = kLp;
            h.postHz = 500.0f * oct(4.5f * t);
            break;
        case 1:   // Skin: a struck membrane; Bend is the head's settling pitch
        {
            static const float g[6] = {1.0f, 0.45f, 0.3f, 0.22f, 0.16f, 0.12f};
            static const float d[6] = {1.0f, 0.6f, 0.45f, 0.4f, 0.35f, 0.3f};
            setModes(h, 6, kMembrane, g, d, k.decay);
            h.strike = 0.003f - 0.0026f * t;
            h.strikeNoise = 0.2f;
            h.sweep = 0.05f + 0.7f * s;
            h.sweepTau = 0.05f;
            break;
        }
        case 2:   // FM: a synth tom, to a falling "pew" at full Bend; Tone is the index
            h.body = kBodyFm;
            h.sweep = 0.2f + 3.0f * s;
            h.sweepTau = 0.04f + 0.05f * s;
            h.fmRatio = 1.0f;
            h.fmIndex = 0.3f + 3.5f * t;
            h.fmTau = 0.05f;
            h.fmFloor = 0.2f;
            h.bodyDecay = k.decay;
            h.post = kLp;
            h.postHz = 1200.0f * oct(3.5f * t);
            break;
        default:  // Log: a slit drum's wooden tongue, a fifth higher; Bend a small fall
        {
            static const float g[3] = {1.0f, 0.45f, 0.2f};
            static const float d[3] = {1.0f, 0.35f, 0.15f};
            setModes(h, 3, kBar, g, d, k.decay);
            h.f0 = f0 * 1.5f;
            h.strike = 0.0015f - 0.0012f * t;
            h.strikeNoise = 0.15f;
            h.sweep = 0.15f * s;
            h.sweepTau = 0.015f;
            break;
        }
    }
}

// ------------------------------------------------------------------------------------ perc

inline void percModel(int model, const Knobs& k, Hit& h)
{
    const float f0 = basePitch(kPerc) * oct(k.tune / 12.0f), t = k.tone, s = k.shape;
    h.f0 = f0;
    switch (model)
    {
        case 0:   // Wood: a struck bar; Ring is how long its upper modes last
        {
            static const float g[4] = {1.0f, 0.55f, 0.3f, 0.15f};
            const float r = 0.2f + 0.6f * s;
            const float d[4] = {1.0f, r, r * r, r * r * r};
            setModes(h, 4, kBar, g, d, k.decay);
            h.strike = 0.0006f + 0.0012f * (1.0f - t);
            h.strikeNoise = 0.25f;
            break;
        }
        case 1:   // Cowbell: two squares a near fifth apart through a band; Ring is its resonance
            h.body = kBodySquares;
            h.squares = 2;
            h.sqRatio[0] = 1.0f;
            h.sqRatio[1] = 1.4836f;
            h.f0 = f0 * 1.04f;
            h.bodyDecay = k.decay;
            h.bodyHold = 0.002f;
            h.post = kBp;
            h.postHz = f0 * 1.6f * oct(t - 0.5f);
            h.postQ = 1.0f + 6.0f * s;
            break;
        case 2:   // Glass: four modes, each a pair a little apart, so they beat; Ring is the beating
        {
            static const float base[4] = {1.0f, 2.32f, 4.25f, 6.63f};
            static const float g4[4] = {0.5f, 0.3f, 0.2f, 0.12f};
            static const float d4[4] = {1.0f, 0.7f, 0.45f, 0.3f};
            const float dt = 0.0008f + 0.006f * s;
            float r[8], g[8], d[8];
            for (int i = 0; i < 4; ++i)
            {
                r[2 * i] = base[i] * (1.0f - dt);
                r[2 * i + 1] = base[i] * (1.0f + dt);
                g[2 * i] = g[2 * i + 1] = g4[i];
                d[2 * i] = d[2 * i + 1] = d4[i];
            }
            setModes(h, 8, r, g, d, k.decay);
            h.f0 = f0 * 2.2f;
            h.strike = 0.00015f + 0.0004f * (1.0f - t);
            h.strikeNoise = 0.3f;
            break;
        }
        default:  // Zap: a sine diving from far above; Ring is how far and how long the dive is
            h.body = kBodyFm;
            h.sweep = 4.0f + 28.0f * s;
            h.sweepTau = 0.006f + 0.05f * s;
            h.fmRatio = 1.5f;
            h.fmIndex = 2.0f * t;
            h.fmTau = 0.03f;
            h.bodyDecay = k.decay;
            break;
    }
}

// The recipe for one strike of `voice` playing `model`.
inline void makeHit(int voice, int model, const Knobs& k, Hit& h)
{
    h = Hit();
    switch (voice)
    {
        case kKick: kickModel(model, k, h); break;
        case kSnare: snareModel(model, k, h); break;
        case kClap: clapModel(model, k, h); break;
        case kCHat: case kOHat: hatModel(model, k, h); break;
        case kLoTom: case kHiTom: tomModel(voice, model, k, h); break;
        default: percModel(model, k, h); break;
    }
    h.gain *= modelTrim(voice, model);
}

} // namespace flint

#endif // FLINT_MODELS_H
