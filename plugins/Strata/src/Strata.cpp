// Strata - wavetable synth for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Signal flow per voice (8 voices):
//
//   Osc 3 (1..4 unison copies)       its first copy is also the Osc 3 modulation source
//   Osc 1, Osc 2 (1..4 copies each)  phase-modulated by Osc 3 (FM 3>1, FM 3>2); Osc 1 crossfades
//                                    towards Osc 1 x Osc 3 (Ring 1x3)
//   Sub (Osc 1 an octave down), Noise (stereo, coloured)
//     -> mixer (Level, Pan, unison spread) -> Drive -> SVF (5 types) -> Amp Env x velocity
//     -> Pan (matrix) -> voice sum -> DC blocker (5 Hz) -> Output -> safety soft clip above
//     -2 dBFS -> out
//
// CPU guard (guardCost): an estimate of what the sounding voices cost; over the budget the
// unison count drops, and if one copy each is still too much, a new note takes the oldest voice.
//
// Rates:
//   per sample  oscillator reads, noise, the filter, the amp envelope, and every destination an
//               audio-rate source (Noise, Osc 3) drives that is a pitch, a position, a level, the
//               FM index, the cutoff or the amp
//   per chunk   (16 samples, shorter at MIDI events and block ends) the mod and filter
//               envelopes, the LFOs, glide, the matrix and parameter smoothing; every value they
//               produce is ramped linearly across the chunk
//   per block   parameter reads, table and warp-mode switches, envelope shapes
//
// Data shapes (each piece of state has one owner):
//   Bank (strata_tables.h)  16 tables x 9 mip levels x 64 frames plus the sub's sine and square,
//                           built by the first instance, immutable, shared by every instance
//   smooth arrays           the panel after smoothing; smS_ at the chunk start, smV_ at its end
//   OscGlobal               per oscillator: the table and warp mode playing, the one fading out
//                           after a switch, the copies' frequency factors and pan gains
//   Voice                   one note: its copies' phases (and a second set for the outgoing
//                           variant of a switch), envelopes, LFO 1, drift, noise state, and the
//                           chunk-end values (Ctl) its next chunk ramps from
//   FilterLanes x 2         the voices' filters, four voices to a SIMD vector (strata_dsp.h)
//   VoiceAllocator / stack  Poly uses the SDK allocator; Mono and Legato play voice 0 from a
//                           stack of held keys (last note priority)

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/midi_cc.h"
#include "dsp/tempo.h"

#include "strata_dsp.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/voices.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace strata;

namespace {

constexpr int kNumOscs = 3;
constexpr int kOscBlock = 8;
constexpr int kSlots = 8;

enum Params
{
    kOutput = 0,
    kOsc1 = 1,                    // + OscParam, then kOsc1 + kOscBlock for Osc 2 and Osc 3
    kUnison = 25, kDetune, kWidth, kDrift, kNoise, kNoiseColor, kSubLevel, kSubWave, kFm31, kFm32, kRing, kOsc3Key,
    kCutoff, kResonance, kFilterType, kDrive, kEnvAmt, kKeyTrack, kVelFilter,
    kFAttack, kFDecay, kFSustain, kFRelease, kAttack, kDecay, kSustain, kRelease,
    kVoiceMode, kGlide, kBendRange, kVelSens,
    kLfo1Sync, kLfo1Rate, kLfo1Div, kLfo1Shape, kLfo2Sync, kLfo2Rate, kLfo2Div, kLfo2Shape,
    kModAttack, kModDecay, kModSustain, kModRelease,
    kSlot1,                       // + 3 (k - 1): Src, Dst, Amt
    kVizPos1 = kSlot1 + 3 * kSlots, kVizPos2, kVizPos3, kVizLevel, kVizEnv,
    kSteal,                       // appended after the viz values: ids and order are permanent
    kDice, kDiceMode,             // the Dice button (momentary) and what it rolls
    kNumParams
};
enum OscParam { kTable = 0, kPos, kWarp, kWarpMode, kCoarse, kFine, kLevel, kPan };
// Each oscillator parameter by name, for the programs.
enum OscParams
{
    kTable1 = kOsc1, kPos1, kWarp1, kWMode1, kCoarse1, kFine1, kLevel1, kPan1,
    kTable2, kPos2, kWarp2, kWMode2, kCoarse2, kFine2, kLevel2, kPan2,
    kTable3, kPos3, kWarp3, kWMode3, kCoarse3, kFine3, kLevel3, kPan3
};
static_assert(kCutoff == 37 && kVoiceMode == 52 && kLfo1Sync == 56 && kModAttack == 64 && kSlot1 == 68, "DESIGN.md order");
static_assert(kVizPos1 == 92 && kSteal == 97 && kDice == 98 && kNumParams == 100, "DESIGN.md order");
static_assert(kPan3 + 1 == kUnison && kTable2 == kOsc1 + kOscBlock, "three oscillator blocks");

// The tables in Table n's order (strata_tables.h).
namespace tbl {
enum { Basic = 0, Pulse, Reso, Vowel, Choir, Additive, Organ, HardSync, Fold, PhaseDst, FM, Bell, Glass, Comb, Digital,
       Grit };
}
static_assert(tbl::Grit + 1 == kNumTables, "one name per table");

enum Source { kSrcOff = 0, kSrcLfo1, kSrcLfo2, kSrcModEnv, kSrcVelocity, kSrcKey, kSrcWheel, kSrcPressure, kSrcRandom,
              kSrcNoise, kSrcOsc3, kSrcWander, kSrcJitter, kSrcGrit, kNumSources };
enum Dest { kDstPitch = 0, kDstPos1, kDstPos2, kDstPos3, kDstPosAll, kDstWarp1, kDstWarp2, kDstWarp3, kDstLevel1,
            kDstLevel2, kDstLevel3, kDstNoise, kDstCutoff, kDstRes, kDstFm31, kDstPan, kDstAmp, kDstLfo1Rate,
            kDstLfo2Rate, kNumDests };
// Destinations an audio-rate source (Noise, Osc 3) drives per sample. Into the others it acts
// through its value at the chunk start, ramped like any control-rate source.
constexpr bool kAudioDest[kNumDests] = {true, true, true, true, true, false, false, false, true,
                                        true, true, true, true, false, true, false, true, false, false};

enum VoiceMode { kPoly = 0, kMono, kLegato, kPoly2 };
enum FilterType { kLp24 = 0, kLp12, kBp, kHp, kNotch, kNumFilterTypes };

// Smoothed panel values (one-pole, 10 ms, stepped per chunk).
enum Sm
{
    sPos = 0, sWarp = 3, sLevel = 6, sPan = 9, sSemis = 12,
    sDetune = 15, sWidth, sDrift, sNoise, sColor, sSub, sSubWave, sFm31, sFm32, sRing, sCut, sRes, sDrive, sEnvAmt,
    sKeyTrack, sVelFilter, sVelSens, kNumSm
};

constexpr float kVoiceGain = 0.17f;      // a 4-note chord: PAD Strata Pad peaks near -7 dBFS, Init -9 (README)
constexpr float kKillMs = 8.0f;          // all-sound-off, program change and reset fade
constexpr float kStealMs = 40.0f;        // a voice that gives way to a new note (60 dB in 30 ms)
constexpr int kSoftenChunks = 8;         // a voice taken over glides its modulation over this many chunks
constexpr float kSwitchMs = 20.0f;       // table and warp-mode crossfade
constexpr float kSlotFadeMs = 5.0f;      // a matrix slot fades out, changes source or destination, fades in
constexpr float kSmoothMs = 10.0f;
constexpr float kC1Hz = 32.7031956626f;  // Osc3 Key Off
constexpr float kDriftCents = 10.0f;     // Drift 100 %
constexpr float kCentFactor = 5.7762265e-4f;   // ln 2 / 1200: 2^(c / 1200) ~ 1 + c x this for |c| <= 10
constexpr float kPreDrive0 = 0.15f;      // mixer -> saturator gain at Drive 0 (the clipper stays nearly linear)
constexpr float kDriveRef = 0.6f;        // the mix level Drive's make-up gain holds steady (one oscillator at 80 %)
constexpr float kDcHz = 5.0f;            // the output DC blocker's corner
constexpr float kLimit = 0.75f;          // the output limiter's ceiling (-2.5 dBFS), under the safety clip's 0.8
constexpr float kCopySpan = 1.036f;      // fastest copy / centre: +50 ct of Detune and +10 ct of Drift
constexpr float kGuardBudget = 275.0f;   // the CPU guard's budget, 0.55 % over the plugin's idle 0.03 % (see guardCost)

// Unison copies: detune offset (fraction of Detune) and pan (fraction of Width) for each count.
// For 3 copies the first is the centre one, so Osc 3's modulation output stays in tune.
const float kUniOffset[kMaxCopies][kMaxCopies] = {
    {0.0f, 0.0f, 0.0f, 0.0f},
    {-0.5f, 0.5f, 0.0f, 0.0f},
    {0.0f, -0.5f, 0.5f, 0.0f},
    {-0.5f, 0.5f, -1.0f / 6.0f, 1.0f / 6.0f}};
const float kUniPan[kMaxCopies][kMaxCopies] = {
    {0.0f, 0.0f, 0.0f, 0.0f},
    {-1.0f, 1.0f, 0.0f, 0.0f},
    {0.0f, -1.0f, 1.0f, 0.0f},
    {-1.0f, 1.0f, -1.0f / 3.0f, 1.0f / 3.0f}};

// sin(x) for x in [0, pi/2] (Taylor to x^7, error below 2e-4): equal-power pan gains per chunk.
inline float sinQuarter(float x)
{
    const float x2 = x * x;
    return x * (1.0f + x2 * (-1.0f / 6.0f + x2 * (1.0f / 120.0f + x2 * (-1.0f / 5040.0f))));
}
inline void panGains(float pan, float& l, float& r)
{
    const float t = (clampf(pan, -1.0f, 1.0f) + 1.0f) * 0.39269908f;   // 0..pi/2
    l = sinQuarter(1.57079633f - t);
    r = sinQuarter(t);
}

inline float safetyClip(float x)
{
    const float a = std::fabs(x);
    if (a <= 0.8f) return x;
    const float y = 0.8f + 0.2f * mpc::dsp::fastTanh((a - 0.8f) * 5.0f);
    return x < 0.0f ? -y : y;
}

// 1 / n for every chunk length (no division per chunk).
struct Reciprocals
{
    float r[kChunk + 1];
    Reciprocals() { r[0] = 0.0f; for (int n = 1; n <= kChunk; ++n) r[n] = 1.0f / (float)n; }
};
const Reciprocals kInv;

// S[i] = sum over k <= i of r_k, where r_k ramps from r0 (excluded) to r1 at k = n - 1 and,
// when oct is given, is scaled by 2^oct[k]. Returns the largest r_k.
// k and k (k + 1) / 2 for k = i + 1: S[i] = r0 k + dr k (k + 1) / 2 without the rate's ramp.
struct RampSums
{
    alignas(16) float k[kChunk], tri[kChunk];
    RampSums()
    {
        for (int i = 0; i < kChunk; ++i) { k[i] = (float)(i + 1); tri[i] = 0.5f * (float)(i + 1) * (float)(i + 2); }
    }
};
const RampSums kRamp;

inline float phaseAdvance(int n, float r0, float r1, const float* oct, float* S)
{
    const float dr = (r1 - r0) * kInv.r[n];
    if (oct == nullptr)
    {
        // Four at a time (S holds a whole chunk; past n nothing reads it).
        const F4 a = splat(r0), b = splat(dr);
        for (int i = 0; i < n; i += 4)
        {
            F4 k, t;
            std::memcpy(&k, kRamp.k + i, 16);
            std::memcpy(&t, kRamp.tri + i, 16);
            const F4 v = a * k + b * t;
            std::memcpy(S + i, &v, 16);
        }
        return std::max(r0, r1);
    }
    float acc = 0.0f, mx = 0.0f;
    int i = 0;
    if (n >= 4)
    {
        // Four at a time: the rates, then their running sum inside the four, then the carry.
        const F4 iota = {1.0f, 2.0f, 3.0f, 4.0f}, zero = splat(0.0f);
        F4 mxv = zero;
        for (; i + 4 <= n; i += 4)
        {
            F4 o;
            std::memcpy(&o, oct + i, 16);
            const F4 r = (splat(r0) + (iota + splat((float)i)) * splat(dr)) * exp2v(o);
            F4 sum = r + __builtin_shufflevector(zero, r, 0, 4, 5, 6);
            sum += __builtin_shufflevector(zero, sum, 0, 1, 4, 5);
            sum += splat(acc);
            std::memcpy(S + i, &sum, 16);
            acc = sum[3];
            mxv = vmax(mxv, r);
        }
        mx = std::max(std::max(mxv[0], mxv[1]), std::max(mxv[2], mxv[3]));
    }
    for (; i < n; ++i)
    {
        const float r = (r0 + (float)(i + 1) * dr) * exp2Fast(oct[i]);
        acc += r;
        S[i] = acc;
        mx = std::max(mx, r);
    }
    return mx;
}

// Zeroes a whole chunk buffer (a fixed size, so no library call).
inline void clearChunk(float* p)
{
    for (int i = 0; i < kChunk; ++i) p[i] = 0.0f;
}

// Per-chunk one-pole coefficients for every chunk length.
struct ChunkCoef
{
    float a[kChunk + 1] = {};
    void prepare(float ms, float sr)
    {
        for (int n = 0; n <= kChunk; ++n) a[n] = ms <= 0.0f ? 1.0f : 1.0f - std::exp(-(float)n / (ms * 0.001f * sr));
    }
};

struct Slot
{
    int src = kSrcOff, dst = kDstPitch;     // what is playing (a change fades through 0)
    float gain = 1.0f, amount = 0.0f;       // fade gain, smoothed amount (-1..1)
    float amt = 0.0f;                       // amount x gain for this chunk
};

// What a voice ramps from: its values at the end of the previous chunk.
struct Ctl
{
    float r = 0.0f, r3 = 0.0f;                       // fundamental and Osc 3's, cycles per sample
    float pos[kNumOscs] = {}, warp[kNumOscs] = {}, level[kNumOscs] = {};
    float noise = 0.0f, fm31 = 0.0f, logCut = 10.0f, g = 0.1f, k = 1.0f, balL = 1.0f, balR = 1.0f, amp = 1.0f;
};

// A smooth random source: a new random target after a random hold, followed through two
// one-poles (Wander, Jitter). Stepped once per chunk.
struct SmoothRand
{
    float target = 0.0f, y1 = 0.0f, y2 = 0.0f;
    int left = 0;
    template <typename Rand>
    float step(int n, int hold, int spread, float a, Rand&& rand01)
    {
        left -= n;
        if (left <= 0)
        {
            target = 2.0f * rand01() - 1.0f;
            left += hold + (int)(rand01() * (float)spread);
        }
        y1 += a * (target - y1);
        y2 += a * (y1 - y2);
        return y2;
    }
    // A note starts somewhere on the path, not at 0.
    template <typename Rand>
    void start(int hold, Rand&& rand01)
    {
        target = y1 = y2 = 2.0f * rand01() - 1.0f;
        left = (int)(rand01() * (float)hold);
    }
};

struct Voice
{
    int note = 60;
    float vel = 1.0f, key = 0.0f, random = 0.0f;
    float pitch = 60.0f, target = 60.0f;            // glided note, semitones
    float velGain = 1.0f, velTarget = 1.0f, velGainPrev = 1.0f;
    float pressure = 0.0f, pressureTarget = 0.0f;
    bool active = false, killing = false, fresh = true;
    uint32_t order = 0;
    Env amp, fenv, menv;
    Lfo lfo1;
    float lfo1RateMod = 0.0f;
    CopyState cs[kNumOscs][kMaxCopies], alt[kNumOscs][kMaxCopies];
    float drift[kNumOscs][kMaxCopies] = {}, driftMid[kNumOscs][kMaxCopies] = {}, driftTarget[kNumOscs][kMaxCopies] = {};
    int driftCount[kNumOscs][kMaxCopies] = {};
    int driftAcc[kNumOscs] = {};
    CopyState sub;
    uint32_t rng = 1u;
    U4 noise = {1u, 2u, 3u, 4u};      // four xorshift streams, one per sample of each four
    float nLpL = 0.0f, nLpR = 0.0f;
    float noiseLast = 0.0f, o3Last = 0.0f;
    Ctl last;
    int soften = 0;                   // chunks left of a takeover's glide (kSoftenChunks)
    SmoothRand wander, jitter;        // the Wander and Jitter sources
    float gritLp = 0.0f, gritHp = 0.0f;   // the Grit source's band pass

    float rand01()
    {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return (float)(rng >> 8) * (1.0f / 16777216.0f);
    }
};

struct OscGlobal
{
    int table = 0, mode = kBend;           // playing
    int oldTable = 0, oldMode = kBend;     // fading out after a switch
    float fade = 1.0f, fade0 = 1.0f;       // the new variant's gain at the chunk end and start
    float centre = 1.0f;                   // the oscillator's frequency / fundamental (Coarse, Fine)
    float mult[kMaxCopies] = {1, 1, 1, 1};  // each copy's (with its detune)
    float gL[2][kMaxCopies] = {}, gR[2][kMaxCopies] = {};   // copy gain x pan: [0] chunk start, [1] end
    int copies = 1;                        // copies with any gain
};

} // namespace

class Strata : public mpc::Plugin
{
public:
    Strata() : mpc::Plugin(makeInfo())
    {
        using mpc::boolParam;
        using mpc::choiceParam;
        using mpc::floatParam;
        using mpc::intParam;
        using mpc::logParam;
        bank_ = acquireBank();   // built here, never on the audio thread

        std::vector<std::string> tables;
        for (int t = 0; t < kNumTables; ++t) tables.push_back(tableNames()[t]);
        // The defaults are Init (program 0): Osc 1 a Basic saw (Position 60) at Level 80, Osc 2
        // silent on the same saw and Osc 3 on a sine (the FM and Ring source); one copy, the
        // filter open, nothing in the matrix.
        const float posDef[kNumOscs] = {60, 60, 0}, lvlDef[kNumOscs] = {80, 0, 0};

        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        for (int o = 0; o < kNumOscs; ++o)
        {
            const std::string n = std::to_string(o + 1);
            auto id = [&n](const char* s) { return "o" + n + s; };
            auto nm = [&n](const char* s) { return std::string(s) + " " + n; };
            addParam(choiceParam(id("tbl").c_str(), nm("Table").c_str(), tables, tbl::Basic));
            addParam(floatParam(id("pos").c_str(), nm("Position").c_str(), 0.0f, 100.0f, posDef[o], "%", 0));
            addParam(floatParam(id("warp").c_str(), nm("Warp").c_str(), 0.0f, 100.0f, 0.0f, "%", 0));
            addParam(choiceParam(id("wmode").c_str(), nm("Warp Mode").c_str(), {"Bend", "Sync", "Mirror", "Crush"}, 0));
            addParam(intParam(id("crs").c_str(), nm("Coarse").c_str(), -24, 24, 0, "st"));
            addParam(floatParam(id("fine").c_str(), nm("Fine").c_str(), -100.0f, 100.0f, 0.0f, "ct", 0));
            addParam(floatParam(id("lvl").c_str(), nm("Level").c_str(), 0.0f, 100.0f, lvlDef[o], "%", 0));
            addParam(floatParam(id("pan").c_str(), nm("Pan").c_str(), -100.0f, 100.0f, 0.0f, "%", 0));
        }
        addParam(intParam("uni", "Unison", 1, 4, 1));
        addParam(floatParam("udet", "Detune", 0.0f, 100.0f, 16.0f, "ct", 0));
        addParam(floatParam("uwide", "Width", 0.0f, 100.0f, 70.0f, "%", 0));
        addParam(floatParam("drift", "Drift", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("noise", "Noise", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("ncol", "Noise Color", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("sub", "Sub Level", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("subw", "Sub Wave", {"Sine", "Square"}, 0));
        addParam(floatParam("fm31", "FM 3>1", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("fm32", "FM 3>2", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("ring", "Ring 1x3", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(boolParam("o3key", "Osc3 Key", true));
        addParam(logParam("cut", "Cutoff", 20.0f, 20000.0f, 20000.0f, "Hz", 0));
        addParam(floatParam("res", "Resonance", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("ftype", "Filter", {"LP 24", "LP 12", "BP", "HP", "Notch"}, kLp24));
        addParam(floatParam("drive", "Drive", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("fenv", "Env Amt", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("ktrk", "Key Track", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("fvel", "Vel>Filter", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("fatk", "F Attack", 0.5f, 10000.0f, 1.0f, "ms", 1));
        addParam(logParam("fdec", "F Decay", 5.0f, 10000.0f, 600.0f, "ms", 0));
        addParam(floatParam("fsus", "F Sustain", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("frel", "F Release", 5.0f, 20000.0f, 250.0f, "ms", 0));
        addParam(logParam("aatk", "Attack", 0.5f, 10000.0f, 2.0f, "ms", 1));
        addParam(logParam("adec", "Decay", 5.0f, 10000.0f, 1000.0f, "ms", 0));
        addParam(floatParam("asus", "Sustain", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(logParam("arel", "Release", 5.0f, 20000.0f, 250.0f, "ms", 0));
        addParam(choiceParam("vmode", "Mode", {"Poly", "Mono", "Legato", "Poly 2"}, kPoly));
        addParam(floatParam("glide", "Glide", 0.0f, 2000.0f, 0.0f, "ms", 0, 0.4f));
        addParam(intParam("bend", "Bend", 0, 12, 2, "st"));
        addParam(floatParam("vel", "Vel Sens", 0.0f, 100.0f, 40.0f, "%", 0));

        const std::vector<std::string> shapes = {"Sine", "Triangle", "Saw", "Square", "S&H", "Drift"};
        addParam(boolParam("l1sync", "LFO1 Sync", false));
        addParam(logParam("l1rate", "LFO1 Rate", 0.02f, 40.0f, 5.0f, "Hz", 2));
        addParam(choiceParam("l1div", "LFO1 Div", mpc::dsp::divisionNames(), mpc::dsp::kDivisionEighth));
        addParam(choiceParam("l1shape", "LFO1 Shape", shapes, Lfo::Sine));
        addParam(boolParam("l2sync", "LFO2 Sync", false));
        addParam(logParam("l2rate", "LFO2 Rate", 0.02f, 40.0f, 0.15f, "Hz", 2));
        addParam(choiceParam("l2div", "LFO2 Div", mpc::dsp::divisionNames(), mpc::dsp::kNumDivisions - 1));
        addParam(choiceParam("l2shape", "LFO2 Shape", shapes, Lfo::Triangle));

        addParam(logParam("matk", "Mod Attack", 0.5f, 10000.0f, 5.0f, "ms", 1));
        addParam(logParam("mdec", "Mod Decay", 5.0f, 10000.0f, 1200.0f, "ms", 0));
        addParam(floatParam("msus", "Mod Sustain", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("mrel", "Mod Release", 5.0f, 20000.0f, 600.0f, "ms", 0));

        // "Wheel" and "Reso" (not "Mod Wheel", "Resonance"): the longer labels do not fit the
        // 122 px value box (130 and 126 px), as in Orbit.
        const std::vector<std::string> sources = {"Off", "LFO 1", "LFO 2", "Mod Env", "Velocity", "Key", "Wheel",
                                                  "Pressure", "Random", "Noise", "Osc 3", "Wander", "Jitter",
                                                  "Grit"};
        const std::vector<std::string> dests = {"Pitch", "Pos 1", "Pos 2", "Pos 3", "Pos All", "Warp 1", "Warp 2",
                                                "Warp 3", "Level 1", "Level 2", "Level 3", "Noise", "Cutoff", "Reso",
                                                "FM 3>1", "Pan", "Amp", "LFO1 Rate", "LFO2 Rate"};
        for (int s = 1; s <= kSlots; ++s)
        {
            const std::string n = std::to_string(s);
            addParam(choiceParam(("m" + n + "src").c_str(), ("Mod " + n + " Src").c_str(), sources, kSrcOff));
            addParam(choiceParam(("m" + n + "dst").c_str(), ("Mod " + n + " Dst").c_str(), dests, kDstPitch));
            addParam(floatParam(("m" + n + "amt").c_str(), ("Mod " + n + " Amt").c_str(), -100.0f, 100.0f, 0.0f, "%", 0));
        }
        for (int o = 1; o <= kNumOscs; ++o)
        {
            const std::string n = std::to_string(o);
            addParam(peacock::vizParam(("vpos" + n).c_str(), ("Viz Pos " + n).c_str()));
        }
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(peacock::vizParam("venv", "Viz Env"));
        // Which voice gives way when all are busy (shared/peacock/voices.h); Released never cuts a held key.
        addParam(choiceParam("steal", "Steal", peacock::stealLabels(), peacock::kStealReleased));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Strata: parameter count mismatch (%d vs %d)", numParams(), (int)kNumParams);

        addPrograms();
        setupDice();
        for (int v = 0; v < kNumVoices; ++v)
        {
            voices_[v].rng = 0x9E3779B9u * (uint32_t)(v + 1);
            for (int k = 0; k < 4; ++k) voices_[v].noise[k] = 0x85EBCA6Bu * (uint32_t)(4 * v + k + 1) + 0x27D4EB2Fu;
            voices_[v].lfo1.seed(0x51ED270Bu * (uint32_t)(v + 3));
        }
        lfo2_.seed(0x2545F491u);
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = (float)sampleRate;
        invSr_ = 1.0f / sr_;
        tan_.prepare(sr_);
        smooth_.prepare(kSmoothMs, sr_);
        fast_.prepare(5.0f, sr_);
        lfoAlpha_.prepare(1.5f, sr_);
        // Wander: a new target every 0.5..1.5 s through 250 ms poles; Jitter: every 40..120 ms
        // through 20 ms; Grit: noise band-passed 60..400 Hz at the control rate.
        wanderC_.prepare(250.0f, sr_);
        jitterC_.prepare(20.0f, sr_);
        gritLpC_.prepare(1000.0f / (6.2831853f * 400.0f), sr_);
        gritHpC_.prepare(1000.0f / (6.2831853f * 60.0f), sr_);
        wanderHold_ = (int)(0.5f * sr_);
        jitterHold_ = (int)(0.04f * sr_);
        driftRate_ = 1.0f / (0.15f * sr_);
        for (Env* e : {&ampShape_, &fenvShape_, &menvShape_}) e->setSampleRate(sr_);
        for (Voice& v : voices_)
            for (Env* e : {&v.amp, &v.fenv, &v.menv}) { e->setSampleRate(sr_); e->reset(); }
        envKey_[0] = -1.0f;
        glideKey_ = -1.0f;
        outGain_ = outTarget_ = mpc::dsp::dbToGain(get(kOutput));
        dcR_ = 1.0f - 6.2831853f * kDcHz / sr_;
        limGain_ = 1.0f;
        limAtk_ = 1.0f - std::exp(-1.0f / (0.0002f * sr_));
        limRel_ = 1.0f - std::exp(-1.0f / (0.15f * sr_));
        dcInL_ = dcInR_ = dcOutL_ = dcOutR_ = 0.0f;
        vizPos_[0].prepare(sampleRate, 0.0f);
        vizPos_[1].prepare(sampleRate, 0.0f);
        vizPos_[2].prepare(sampleRate, 0.0f);
        vizLevel_.prepare(sampleRate, 300.0f);
        vizEnv_.prepare(sampleRate, 0.0f);

        // A real restart (the MPC re-prepares on every load and block-size change): silence.
        for (int i = 0; i < kNumVoices; ++i)
        {
            Voice& v = voices_[i];
            v.active = v.killing = false;
            v.order = 0;
        }
        for (FilterLanes& l : lanes_)
        {
            l.clearInputs();
            for (bool& on : l.lane) on = false;
        }
        alloc_.reset();
        stackSize_ = 0;
        monoSustained_ = false;
        lfo2_.phase = 0.0f;
        lfo2Out_ = 0.0f;
        lfo2RateMod_ = 0.0f;
        wheel_ = wheelTarget_ = 0.0f;
        bend_ = bendTarget_ = 0.0f;
        chanPressure_ = 0.0f;
        readSettings(nullptr);
        snapAll();
        snapPending_ = false;
    }

    // Program change or state load (and after prepare). Sounding notes fade out over 8 ms
    // instead of being cut; once they are silent the smoothing snaps to the new values.
    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
        alloc_.allNotesOff([](int) {});
        stackSize_ = 0;
        monoSustained_ = false;
        for (Voice& v : voices_)
            if (v.active) kill(v);
        snapPending_ = true;
        vizLevel_.reset();
        vizEnv_.reset();
    }

    void process(mpc::ProcessContext& ctx) override
    {
        takeDice();
        frames_ += (uint32_t)ctx.numFrames;
        readSettings(&ctx);
        if (snapPending_ && !anyActive())
        {
            snapAll();
            snapPending_ = false;
        }
        int pos = 0;
        for (int e = 0; e < ctx.numMidiEvents; ++e)
        {
            const mpc::MidiEvent& ev = ctx.midi[e];
            const int at = std::min(std::max(ev.sampleOffset, 0), ctx.numFrames);
            if (at > pos) { render(ctx, pos, at); pos = at; }
            handleMidi(ev);
        }
        render(ctx, pos, ctx.numFrames);

        // DC blocker, output gain (smoothed, 20 ms), then the safety clip, which only acts
        // above 0.8. A warped cycle (Sync's cut-off frame, Crush's treads) can carry DC, and the
        // low-pass types pass it; a mono lead stepped it at every note (Sync Lead: -43 dBFS).
        // One pass with the state in locals: the left and right recursions run side by side
        // (stored members would chain every sample through memory).
        float* L = ctx.outputs[0];
        float* R = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        const int nf = ctx.numFrames;
        const float r = dcR_, target = outTarget_;
        const bool gliding = std::fabs(target - outGain_) > 1.0e-6f * target;
        const float a = gliding ? 1.0f - std::exp(-1.0f / (0.02f * sr_)) : 0.0f;
        float g = gliding ? outGain_ : target;
        float inL = dcInL_, outL = dcOutL_, inR = dcInR_, outR = dcOutR_, peak = 0.0f;
        if (R != L)
            for (int i = 0; i < nf; ++i)
            {
                const float xl = L[i], xr = R[i];
                outL = xl - inL + r * outL;
                outR = xr - inR + r * outR;
                inL = xl;
                inR = xr;
                g += a * (target - g);
                L[i] = outL * g;
                R[i] = outR * g;
                peak = std::max(peak, std::max(std::fabs(L[i]), std::fabs(R[i])));
            }
        else
            for (int i = 0; i < nf; ++i)
            {
                const float xl = L[i];
                outL = xl - inL + r * outL;
                inL = xl;
                g += a * (target - g);
                L[i] = outL * g;
                peak = std::max(peak, std::fabs(L[i]));
            }
        dcInL_ = inL;
        dcInR_ = inR;
        dcOutL_ = std::fabs(outL) < 1.0e-15f ? 0.0f : outL;     // silence decays here, not into denormals
        dcOutR_ = std::fabs(outR) < 1.0e-15f ? 0.0f : outR;
        outGain_ = g;
        // Limiter: a loud stack (a chord and a line on a hot patch, Amp pushed by the matrix)
        // is held at kLimit by a gain that falls in 0.2 ms and recovers over 150 ms, instead of
        // crackling in the safety clip. The clip only catches what the 0.2 ms lets past.
        if (peak > kLimit || limGain_ < 1.0f)
        {
            float lg = limGain_;
            peak = 0.0f;
            for (int i = 0; i < nf; ++i)
            {
                const float pk = R != L ? std::max(std::fabs(L[i]), std::fabs(R[i])) : std::fabs(L[i]);
                const float t = pk > kLimit ? kLimit / pk : 1.0f;
                lg += (t < lg ? limAtk_ : limRel_) * (t - lg);
                L[i] *= lg;
                if (R != L) R[i] *= lg;
                peak = std::max(peak, pk * lg);
            }
            limGain_ = lg > 0.99999f ? 1.0f : lg;
        }
        if (peak > 0.8f)
        {
            for (int i = 0; i < nf; ++i)
            {
                L[i] = safetyClip(L[i]);
                if (R != L) R[i] = safetyClip(R[i]);
            }
            peak = safetyClip(peak);
        }

        const int nv = newestVoice();
        for (int o = 0; o < kNumOscs; ++o)
            vizPos_[o].update(*this, kVizPos1 + o, nv >= 0 ? voices_[nv].last.pos[o] : smV_[sPos + o], ctx.numFrames);
        vizLevel_.update(*this, kVizLevel, peacock::levelToUnit(peak), ctx.numFrames);
        vizEnv_.update(*this, kVizEnv, nv >= 0 ? voices_[nv].amp.level() : 0.0f, ctx.numFrames);
        dice_.publish(ctx.numFrames, sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        return peacock::valueWithUnit(param(index), plainValue, out);
    }

private:
    // Eight voices play; four more let a voice that gives way fade out while the new note
    // starts fresh in its own voice, so nothing a voice carries (its filter, its modulation)
    // jumps from the old note to the new one.
    static constexpr int kNumVoices = 12;
    static constexpr int kPolyphony = 8;

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Strata";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 's', 'T', 'r');
        info.version = 1000;
        info.isInstrument = true;
        info.numInputs = 0;
        info.numOutputs = 2;
        return info;
    }

    // ------------------------------------------------------------------------------- settings

    // Any parameter write (host, screen, program, state) marks the settings stale; the audio
    // thread rereads them at its next block. The viz parameters are written by the plugin itself.
    void parameterChanged(int index, float /*plainValue*/) override
    {
        if (index < kVizPos1 || index >= kSteal) dirty_.store(true, std::memory_order_release);
    }

    void readSettings(const mpc::ProcessContext* ctx)
    {
        if (ctx == nullptr || dirty_.exchange(false, std::memory_order_acq_rel)) readParams();
        readTransport(ctx);
    }

    void readParams()
    {
        for (int o = 0; o < kNumOscs; ++o)
        {
            const int b = kOsc1 + o * kOscBlock;
            smT_[sPos + o] = get(b + kPos) * 0.01f;
            smT_[sWarp + o] = get(b + kWarp) * 0.01f;
            smT_[sLevel + o] = get(b + kLevel) * 0.01f;
            smT_[sPan + o] = get(b + kPan) * 0.01f;
            smT_[sSemis + o] = (float)getInt(b + kCoarse) + get(b + kFine) * 0.01f;
            // A table or warp-mode change crossfades the old variant into the new over 20 ms;
            // a change during a crossfade waits for it to finish.
            OscGlobal& g = osc_[o];
            const int table = std::min(std::max(getInt(b + kTable), 0), kNumTables - 1);
            const int mode = std::min(std::max(getInt(b + kWarpMode), 0), 3);
            if ((table != g.table || mode != g.mode) && g.fade >= 1.0f && g.fade0 >= 1.0f)
            {
                g.oldTable = g.table;
                g.oldMode = g.mode;
                g.table = table;
                g.mode = mode;
                g.fade = g.fade0 = 0.0f;
                for (Voice& v : voices_)
                    for (int c = 0; c < kMaxCopies; ++c) v.alt[o][c] = v.cs[o][c];
            }
        }
        unison_ = std::min(std::max(getInt(kUnison), 1), kMaxCopies);
        smT_[sDetune] = get(kDetune);
        smT_[sWidth] = get(kWidth) * 0.01f;
        smT_[sDrift] = get(kDrift) * 0.01f;
        smT_[sNoise] = get(kNoise) * 0.01f;
        smT_[sColor] = get(kNoiseColor) * 0.01f;
        smT_[sSub] = get(kSubLevel) * 0.01f;
        smT_[sSubWave] = (float)getInt(kSubWave);
        smT_[sFm31] = get(kFm31) * 0.01f;
        smT_[sFm32] = get(kFm32) * 0.01f;
        smT_[sRing] = get(kRing) * 0.01f;
        osc3Key_ = getBool(kOsc3Key);
        smT_[sCut] = std::log2(get(kCutoff));
        smT_[sRes] = get(kResonance) * 0.01f;
        filterType_ = std::min(std::max(getInt(kFilterType), 0), kNumFilterTypes - 1);
        smT_[sDrive] = get(kDrive) * 0.01f;
        smT_[sEnvAmt] = get(kEnvAmt) * 0.01f;
        smT_[sKeyTrack] = get(kKeyTrack) * 0.01f;
        smT_[sVelFilter] = get(kVelFilter) * 0.01f;
        smT_[sVelSens] = get(kVelSens) * 0.01f;
        smMoving_ = true;
        capDirty_ = true;
        outTarget_ = mpc::dsp::dbToGain(get(kOutput));

        steal_ = std::min(std::max(getInt(kSteal), 0), (int)peacock::kNumSteal - 1);
        const int mode = std::min(std::max(getInt(kVoiceMode), 0), (int)kPoly2);
        if (mode != voiceMode_)
        {
            // A mode change releases every note (a held key is not carried across).
            releaseAll();
            voiceMode_ = mode;
        }
        bendRange_ = (float)getInt(kBendRange);

        const float glide = get(kGlide);
        if (glide != glideKey_)
        {
            glideKey_ = glide;
            for (int n = 0; n <= kChunk; ++n)
                glideCoef_[n] = glide <= 0.0f ? 1.0f : 1.0f - std::exp(-3.0f * (float)n / (glide * 0.001f * sr_));
        }

        // Envelope coefficients cost exp and log: recompute only when a stage changes, then
        // hand the curves to every voice.
        const float key[12] = {get(kAttack), get(kDecay), get(kSustain) * 0.01f, get(kRelease),
                               get(kFAttack), get(kFDecay), get(kFSustain) * 0.01f, get(kFRelease),
                               get(kModAttack), get(kModDecay), get(kModSustain) * 0.01f, get(kModRelease)};
        if (std::memcmp(key, envKey_, sizeof(key)) != 0)
        {
            std::memcpy(envKey_, key, sizeof(key));
            ampShape_.set(key[0], key[1], key[2], key[3]);
            fenvShape_.set(key[4], key[5], key[6], key[7]);
            menvShape_.set(key[8], key[9], key[10], key[11]);
            for (Voice& v : voices_)
            {
                if (!v.killing) v.amp.setShape(ampShape_);
                v.fenv.setShape(fenvShape_);
                v.menv.setShape(menvShape_);
            }
        }

        lfo1Shape_ = getInt(kLfo1Shape);
        lfo2Shape_ = getInt(kLfo2Shape);
        lfo1Sync_ = getBool(kLfo1Sync);
        lfo2Sync_ = getBool(kLfo2Sync);
        lfo1Beats_ = mpc::dsp::divisionBeats(getInt(kLfo1Div));
        lfo2Beats_ = mpc::dsp::divisionBeats(getInt(kLfo2Div));
        lfo1Rate_ = get(kLfo1Rate);
        lfo2Rate_ = get(kLfo2Rate);

        for (int s = 0; s < kSlots; ++s)
        {
            slotSrcT_[s] = getInt(kSlot1 + 3 * s);
            slotDstT_[s] = getInt(kSlot1 + 3 * s + 1);
            slotAmtT_[s] = get(kSlot1 + 3 * s + 2) * 0.01f;
        }
    }

    // Tempo-synced LFO rates follow the host every block; LFO 2 locks to the song position.
    void readTransport(const mpc::ProcessContext* ctx)
    {
        const double bpm = ctx != nullptr ? ctx->transport.bpm : 120.0;
        lfo1Hz_ = lfo1Sync_ ? mpc::dsp::beatsToHz(lfo1Beats_, bpm) : lfo1Rate_;
        lfo2Hz_ = lfo2Sync_ ? mpc::dsp::beatsToHz(lfo2Beats_, bpm) : lfo2Rate_;
        if (lfo2Sync_ && ctx != nullptr && ctx->transport.playing && ctx->transport.ppqValid && lfo2Beats_ > 0.0f)
        {
            const double cycles = ctx->transport.ppqPos / (double)lfo2Beats_;
            lfo2_.syncTo((float)(cycles - std::floor(cycles)));
        }
    }

    void snapAll()
    {
        for (int k = 0; k < kNumSm; ++k) smS_[k] = smV_[k] = smT_[k];
        capDirty_ = true;
        for (int c = 0; c < kMaxCopies; ++c)
        {
            uniEff_ = unison_;
            uniOff_[c] = kUniOffset[uniEff_ - 1][c];
            uniPan_[c] = kUniPan[uniEff_ - 1][c];
            uniGain_[c] = c < uniEff_ ? 1.0f / std::sqrt((float)uniEff_) : 0.0f;
        }
        for (int t = 0; t < kNumFilterTypes; ++t) ftw_[t] = ftw0_[t] = t == filterType_ ? 1.0f : 0.0f;
        for (int s = 0; s < kSlots; ++s)
        {
            slot_[s].src = slotSrcT_[s];
            slot_[s].dst = slotDstT_[s];
            slot_[s].gain = 1.0f;
            slot_[s].amount = slotAmtT_[s];
            slot_[s].amt = slotAmtT_[s];
        }
        for (OscGlobal& g : osc_) { g.fade = g.fade0 = 1.0f; g.oldTable = g.table; g.oldMode = g.mode; }
        wheel_ = wheelTarget_;
        bend_ = bendTarget_;
        updateCopies(true);
        kPanel_ = -1.0f;
        colorKey_ = 1.0e9f;
        driveNow(drive_[0], post_[0]);
        drive_[1] = drive_[0];
        post_[1] = post_[0];
        outGain_ = outTarget_;
    }

    // ------------------------------------------------------------------------------- MIDI

    void handleMidi(const mpc::MidiEvent& ev)
    {
        if (ev.isNoteOn())
        {
            noteOn(ev.note(), (float)ev.velocity() / 127.0f);
        }
        else if (ev.isNoteOff())
        {
            noteOff(ev.note());
        }
        else if (ev.isController())
        {
            const int c = ev.controller();
            if (c == mpc::dsp::cc::Sustain) sustain(ev.controllerValue() >= 64);
            else if (c == 1) wheelTarget_ = (float)ev.controllerValue() / 127.0f;
            else if (c == 123) releaseAll();
            else if (c == 120)
            {
                releaseAll();
                for (Voice& v : voices_)
                    if (v.active) kill(v);
            }
        }
        else if (ev.isPitchBend())
        {
            bendTarget_ = clampf((float)ev.pitchBend() / 8192.0f, -1.0f, 1.0f);
        }
        else if (ev.isAftertouch())
        {
            // Channel pressure: every voice (the latest pressure message wins per voice).
            chanPressure_ = (float)ev.data[1] / 127.0f;
            for (Voice& v : voices_)
                if (v.active) v.pressureTarget = chanPressure_;
        }
        else if (ev.status() == 0xA0)
        {
            // Poly pressure: the voices playing that key.
            const float p = (float)ev.data[2] / 127.0f;
            for (Voice& v : voices_)
                if (v.active && !v.amp.releasing() && v.note == ev.data[1]) v.pressureTarget = p;
        }
    }

    bool isPoly() const { return voiceMode_ == kPoly || voiceMode_ == kPoly2; }

    void noteOn(int note, float vel)
    {
        if (isPoly())
        {
            // Steal and the CPU guard's cap (voiceCap) decide; see shared/peacock/voices.h. A
            // voice that gives way fades out over kStealMs in its own lane while the note
            // starts in a free one. A voice taken over (Poly 2's repeated key, or every lane
            // busy) keeps its phases and envelopes and glides its modulation to the new note
            // over kSoftenChunks, so the steal does not click.
            const int cap = voiceCap();
            auto level = [this](int i) { return voices_[i].amp.level() * voices_[i].velGain; };
            const auto pick = alloc_.noteOn(note, steal_, voiceMode_ == kPoly2, cap, level);
            if (pick.cut >= 0) kill(voices_[pick.cut], kStealMs);
            if (pick.voice < 0) return;
            startVoice(pick.voice, note, vel, true, true);
            // Poly glide: the new note slides from the pitch of the voice it replaced.
            if (pick.cut >= 0 && glideKey_ > 0.0f) voices_[pick.voice].pitch = voices_[pick.cut].pitch;
            for (int vi; (vi = alloc_.over(cap, steal_, pick.voice, level)) >= 0;) kill(voices_[vi], kStealMs);
            return;
        }
        // Mono and Legato: voice 0, last note priority.
        const bool keyHeld = stackSize_ > 0;
        removeFromStack(note);
        if (stackSize_ < kStack) stack_[stackSize_++] = note;
        monoSustained_ = false;
        const bool retrigger = voiceMode_ == kMono || !keyHeld || !voices_[0].active;
        startVoice(0, note, vel, retrigger, true);
    }

    void noteOff(int note)
    {
        if (isPoly())
        {
            const int vi = alloc_.noteOff(note);
            if (vi >= 0) release(voices_[vi]);
            return;
        }
        const bool wasTop = stackSize_ > 0 && stack_[stackSize_ - 1] == note;
        removeFromStack(note);
        Voice& v = voices_[0];
        if (stackSize_ == 0)
        {
            if (alloc_.sustain()) monoSustained_ = true;
            else if (v.active) release(v);
        }
        else if (wasTop && v.active)
        {
            // Back to the key still held: glide there without retriggering.
            startVoice(0, stack_[stackSize_ - 1], v.vel, false, true);
        }
    }

    void sustain(bool down)
    {
        alloc_.setSustain(down, [this](int vi) { if (isPoly()) release(voices_[vi]); });
        if (!down && monoSustained_)
        {
            monoSustained_ = false;
            if (stackSize_ == 0 && voices_[0].active) release(voices_[0]);
        }
    }

    void releaseAll()
    {
        alloc_.allNotesOff([this](int vi) { release(voices_[vi]); });
        if (!isPoly() && (stackSize_ > 0 || monoSustained_) && voices_[0].active) release(voices_[0]);
        stackSize_ = 0;
        monoSustained_ = false;
    }

    void removeFromStack(int note)
    {
        int w = 0;
        for (int i = 0; i < stackSize_; ++i)
            if (stack_[i] != note) stack_[w++] = stack_[i];
        stackSize_ = w;
    }

    void release(Voice& v)
    {
        v.amp.noteOff();
        v.fenv.noteOff();
        v.menv.noteOff();
    }

    void kill(Voice& v, float ms = kKillMs)
    {
        v.killing = true;
        v.amp.set(1.0f, 1.0f, 0.0f, ms);
        v.amp.noteOff();
        v.fenv.noteOff();
        v.menv.noteOff();
    }

    void startVoice(int vi, int note, float vel, bool retrigger, bool glide)
    {
        Voice& v = voices_[vi];
        const bool sounding = v.active;
        v.note = note;
        v.target = (float)note;
        v.key = clampf((float)(note - 60) / 48.0f, -1.0f, 1.0f);
        if (!sounding || !glide || glideKey_ <= 0.0f) v.pitch = (float)note;
        if (sounding) v.soften = kSoftenChunks;
        if (retrigger || !sounding)
        {
            v.vel = vel;
            v.random = v.rand01();
            if (v.killing) { v.amp.setShape(ampShape_); v.killing = false; }
            v.amp.noteOn();
            v.fenv.noteOn();
            v.menv.noteOn();
            v.lfo1.restart();
            v.lfo1.newCycle();
            v.pressureTarget = chanPressure_;
        }
        if (!sounding)
        {
            // A fresh voice: the first copy starts at phase 0 (a repeatable attack), the others
            // anywhere; nothing ramps from a previous note.
            for (int o = 0; o < kNumOscs; ++o)
                for (int c = 0; c < kMaxCopies; ++c)
                {
                    CopyState& s = v.cs[o][c];
                    s = CopyState();
                    s.phase = c == 0 ? 0.0f : v.rand01();
                    v.alt[o][c] = s;
                    v.drift[o][c] = v.driftMid[o][c] = v.driftTarget[o][c] = 2.0f * v.rand01() - 1.0f;
                    v.driftCount[o][c] = 0;
                }
            v.sub = CopyState();
            v.soften = 0;
            v.wander.start(wanderHold_, [&v] { return v.rand01(); });
            v.jitter.start(jitterHold_, [&v] { return v.rand01(); });
            v.gritLp = v.gritHp = 0.0f;
            v.nLpL = v.nLpR = 0.0f;
            v.noiseLast = v.o3Last = 0.0f;
            v.lfo1RateMod = 0.0f;
            v.pressure = v.pressureTarget;
            v.amp.reset();
            v.fenv.reset();
            v.menv.reset();
            v.amp.noteOn();
            v.fenv.noteOn();
            v.menv.noteOn();
            v.fresh = true;
            FilterLanes& fl = lanes_[vi >> 2];
            fl.clearLane(vi & 3);
            fl.lane[vi & 3] = true;
        }
        v.velTarget = 1.0f - smV_[sVelSens] * (1.0f - v.vel);
        if (!sounding) v.velGain = v.velGainPrev = v.velTarget;
        v.active = true;
        capDirty_ = true;
        v.order = ++orderCounter_;
    }

    bool anyActive() const
    {
        for (const Voice& v : voices_)
            if (v.active) return true;
        return false;
    }

    int newestVoice() const
    {
        int best = -1;
        for (int i = 0; i < kNumVoices; ++i)
            if (voices_[i].active && (best < 0 || voices_[i].order > voices_[best].order)) best = i;
        return best;
    }

    // ------------------------------------------------------------------------------- chunk globals

    // The copies' frequency factors and pan gains. Only recomputed while something they depend
    // on moves (Coarse, Fine, Pan, Detune, Width, the unison count's fades).
    void updateCopies(bool snap)
    {
        const float a = snap ? 1.0f : smooth_.a[curN_];
        bool moving = snap;
        const float each = 1.0f / std::sqrt((float)uniEff_);
        for (int c = 0; c < kMaxCopies; ++c)
        {
            const float off = kUniOffset[uniEff_ - 1][c], pan = kUniPan[uniEff_ - 1][c];
            const float gain = c < uniEff_ ? each : 0.0f;
            if (uniOff_[c] == off && uniPan_[c] == pan && uniGain_[c] == gain) continue;
            moving = true;
            uniOff_[c] += a * (off - uniOff_[c]);
            uniPan_[c] += a * (pan - uniPan_[c]);
            uniGain_[c] += a * (gain - uniGain_[c]);
            if (std::fabs(uniOff_[c] - off) < 1.0e-5f) uniOff_[c] = off;
            if (std::fabs(uniPan_[c] - pan) < 1.0e-5f) uniPan_[c] = pan;
            if (std::fabs(uniGain_[c] - gain) < 1.0e-4f) uniGain_[c] = gain;
        }
        for (int o = 0; o < kNumOscs && !moving; ++o)
            moving = smS_[sPan + o] != smV_[sPan + o] || smS_[sSemis + o] != smV_[sSemis + o];
        moving = moving || smS_[sDetune] != smV_[sDetune] || smS_[sWidth] != smV_[sWidth];
        if (!moving)
        {
            for (OscGlobal& g : osc_)
                for (int c = 0; c < kMaxCopies; ++c) { g.gL[0][c] = g.gL[1][c]; g.gR[0][c] = g.gR[1][c]; }
            return;
        }
        for (int o = 0; o < kNumOscs; ++o)
        {
            OscGlobal& g = osc_[o];
            g.copies = 1;
            g.centre = exp2Fast(smV_[sSemis + o] * (1.0f / 12.0f));
            for (int c = 0; c < kMaxCopies; ++c)
            {
                g.mult[c] = exp2Fast((smV_[sSemis + o] + uniOff_[c] * smV_[sDetune] * 0.01f) * (1.0f / 12.0f));
                float l, r;
                panGains(smV_[sPan + o] + uniPan_[c] * smV_[sWidth], l, r);
                g.gL[0][c] = snap ? uniGain_[c] * l : g.gL[1][c];
                g.gR[0][c] = snap ? uniGain_[c] * r : g.gR[1][c];
                g.gL[1][c] = uniGain_[c] * l;
                g.gR[1][c] = uniGain_[c] * r;
                if (uniGain_[c] > 0.0f || g.gL[0][c] != 0.0f || g.gR[0][c] != 0.0f) g.copies = c + 1;
            }
        }
    }

    // CPU guard. A chunk's cost is estimated from what every sounding voice renders, in units
    // of 0.002 % of a desktop core (the render harness on an M1 Max, eight voices held, fitted
    // to 20 measured settings to within 0.02 %). Per voice:
    //   9 (envelopes, LFOs, matrix, an LP 12 filter), LP 24 1, Noise or
    //   Osc 3 into Pitch 6, into Cutoff or Amp 4;
    //   each oscillator that runs (heard, or Osc 3 as a modulator): plain 3.2, Bend 4.5, Sync 3.4,
    //   Mirror 3.3, Crush 4.8 (Warp above 0 or modulated), audio-rate Position 2.9, phase
    //   modulated 0.9;
    //   each unison copy it plays: plain 2.4, Bend 5.6, Sync 4.0, Mirror 5.1, Crush 6.8,
    //   audio-rate Position 0.8 (Osc 3 as a modulator only plays one).
    // base is everything but the heard copies, perCopy one copy of every heard oscillator.
    void guardCost(float& base, float& perCopy) const
    {
        bool levelMod[kNumOscs] = {}, warpMod[kNumOscs] = {}, posAudio[kNumOscs] = {};
        bool fmMod = false, pitchAudio = false, filterAudio = false, o3Source = false;
        for (int s = 0; s < kSlots; ++s)
        {
            if (slotSrcT_[s] == kSrcOff || slotAmtT_[s] == 0.0f) continue;
            const int d = slotDstT_[s];
            const bool audio = slotSrcT_[s] == kSrcNoise || slotSrcT_[s] == kSrcOsc3;
            o3Source = o3Source || slotSrcT_[s] == kSrcOsc3;
            for (int o = 0; o < kNumOscs; ++o)
            {
                if (d == kDstLevel1 + o) levelMod[o] = true;
                if (d == kDstWarp1 + o) warpMod[o] = true;
                if (audio && (d == kDstPos1 + o || d == kDstPosAll)) posAudio[o] = true;
            }
            fmMod = fmMod || d == kDstFm31;
            pitchAudio = pitchAudio || (audio && d == kDstPitch);
            filterAudio = filterAudio || (audio && (d == kDstCutoff || d == kDstAmp));
        }
        const bool fm31 = smV_[sFm31] > 0.0f || smT_[sFm31] > 0.0f || fmMod;
        const bool fm32 = smV_[sFm32] > 0.0f || smT_[sFm32] > 0.0f;
        const bool ring = smV_[sRing] > 0.0f || smT_[sRing] > 0.0f;
        o3Source = o3Source || fm31 || fm32 || ring;
        static constexpr float kRun[5] = {4.5f, 3.4f, 3.3f, 4.8f, 3.2f};    // Bend, Sync, Mirror, Crush, plain
        static constexpr float kCopy[5] = {5.6f, 4.0f, 5.1f, 6.8f, 2.4f};
        base = 9.0f + (filterType_ == kLp24 ? 1.0f : 0.0f) + (pitchAudio ? 6.0f : 0.0f) + (filterAudio ? 4.0f : 0.0f);
        perCopy = 0.0f;
        for (int o = 0; o < kNumOscs; ++o)
        {
            const bool heard = smV_[sLevel + o] > 0.0f || smT_[sLevel + o] > 0.0f || levelMod[o];
            if (!heard && !(o == 2 && o3Source)) continue;
            const bool warped = smV_[sWarp + o] > 0.0f || smT_[sWarp + o] > 0.0f || warpMod[o];
            const int m = warped ? osc_[o].mode : 4;
            const bool fm = (o == 0 && fm31) || (o == 1 && fm32);
            base += kRun[m] + (posAudio[o] ? 2.9f : 0.0f) + (fm ? 0.9f : 0.0f);
            const float copy = kCopy[m] + (posAudio[o] ? 0.8f : 0.0f);
            if (heard) perCopy += copy;
            else base += copy;
        }
    }

    // When the estimate passes kGuardBudget the unison count drops for every oscillator alike,
    // never below 1. Copies above it fade out (and back in) through the same smoothing as a
    // Unison change, so the guard is heard as a thinner stack, never as a click.
    int unisonCap() const
    {
        int voices = 0;
        for (const Voice& v : voices_) voices += v.active ? 1 : 0;
        if (voices == 0 || unison_ == 1) return unison_;
        float base, perCopy;
        guardCost(base, perCopy);
        if (perCopy <= 0.0f) return unison_;
        const int fits = (int)((kGuardBudget / (float)voices - base) / perCopy);
        return std::max(1, std::min(unison_, fits));
    }

    // When even one copy each is over the budget for eight voices, a new note in Poly takes
    // the oldest voice above the number that fits (an 8 ms fade, like all-sound-off) instead of
    // adding one. Only at note on: turning a knob never cuts a held note.
    int voiceCap() const
    {
        float base, perCopy;
        guardCost(base, perCopy);
        return std::max(1, std::min(kPolyphony, (int)(kGuardBudget / (base + perCopy))));
    }

    void driveNow(float& pre, float& post) const
    {
        const float d = smV_[sDrive];
        // Into the saturator x - (4/27) x^3 (flat beyond 1.5) 5.5 octaves harder at 100 %; out of it
        // the gain that brings a mix at kDriveRef back to kDriveRef, so turning Drive up changes
        // the tone, not the level (a quieter mix gets a little louder, a louder one a little
        // quieter, by at most a few dB).
        pre = kPreDrive0 * exp2Fast(5.5f * d);
        const float x = std::min(kDriveRef * pre, 1.5f);
        post = kDriveRef / (x - (4.0f / 27.0f) * x * x * x);
    }

    void beginChunk(int n)
    {
        curN_ = n;
        const float a = smooth_.a[n];
        // Once a chunk moves nothing, start and end are equal and stay so until a target changes.
        if (smMoving_)
        {
            bool moved = false;
            for (int k = 0; k < kNumSm; ++k)
            {
                const float s = smV_[k];
                smS_[k] = s;
                float v = s + a * (smT_[k] - s);
                if (std::fabs(smT_[k] - v) < 1.0e-5f) v = smT_[k];
                smV_[k] = v;
                moved = moved || v != s;
            }
            smMoving_ = moved;
        }
        // The guard's inputs change only with the settings, the smoothing and the voice count.
        if (capDirty_ || smMoving_)
        {
            uniEff_ = unisonCap();
            capDirty_ = false;
        }
        updateCopies(false);
        for (OscGlobal& g : osc_)
        {
            g.fade0 = g.fade;
            if (g.fade < 1.0f) g.fade = std::min(1.0f, g.fade + (float)n / (kSwitchMs * 0.001f * sr_));
        }
        for (int t = 0; t < kNumFilterTypes; ++t)
        {
            ftw0_[t] = ftw_[t];
            const float target = t == filterType_ ? 1.0f : 0.0f;
            ftw_[t] += a * (target - ftw_[t]);
            if (std::fabs(target - ftw_[t]) < 1.0e-4f) ftw_[t] = target;
        }
        drive_[0] = drive_[1];
        post_[0] = post_[1];
        if (smS_[sDrive] != smV_[sDrive]) driveNow(drive_[1], post_[1]);
        if (smS_[sRes] != smV_[sRes] || kPanel_ < 0.0f) kPanel_ = 2.0f * exp2Fast(-6.64385619f * smV_[sRes]);

        wheel_ += a * (wheelTarget_ - wheel_);
        bend_ += fast_.a[n] * (bendTarget_ - bend_);
        bendSemis_ = bend_ * bendRange_;

        const float fadeStep = (float)n / (kSlotFadeMs * 0.001f * sr_);
        slotsUseNoise_ = slotsUseOsc3_ = lanesArrays_ = slotsAny_ = slotsUseLfo1_ = false;
        useWander_ = useJitter_ = useGrit_ = false;
        for (int s = 0; s < kSlots; ++s)
        {
            Slot& sl = slot_[s];
            if (slotSrcT_[s] != sl.src || slotDstT_[s] != sl.dst)
            {
                sl.gain -= fadeStep;
                if (sl.gain <= 0.0f) { sl.gain = 0.0f; sl.src = slotSrcT_[s]; sl.dst = slotDstT_[s]; }
            }
            else sl.gain = std::min(1.0f, sl.gain + fadeStep);
            sl.amount += a * (slotAmtT_[s] - sl.amount);
            if (std::fabs(slotAmtT_[s] - sl.amount) < 1.0e-5f) sl.amount = slotAmtT_[s];
            sl.amt = sl.src == kSrcOff ? 0.0f : sl.amount * sl.gain;
            if (sl.amt != 0.0f && sl.src == kSrcNoise) slotsUseNoise_ = true;
            if (sl.amt != 0.0f && sl.src == kSrcOsc3) slotsUseOsc3_ = true;
            if (sl.amt != 0.0f && sl.src == kSrcLfo1) slotsUseLfo1_ = true;
            if (sl.amt != 0.0f && sl.src == kSrcWander) useWander_ = true;
            if (sl.amt != 0.0f && sl.src == kSrcJitter) useJitter_ = true;
            if (sl.amt != 0.0f && sl.src == kSrcGrit) useGrit_ = true;
            if (sl.amt != 0.0f) slotsAny_ = true;
            if (sl.amt != 0.0f && (sl.src == kSrcNoise || sl.src == kSrcOsc3) && (sl.dst == kDstCutoff || sl.dst == kDstAmp))
                lanesArrays_ = true;
        }

        // Noise colour: one one-pole, low pass (Color < 0, 22 kHz down to 500 Hz) or high pass
        // (Color > 0, 20 Hz up to 2 kHz), and the gain that keeps its RMS at white noise's.
        const float col = smV_[sColor];
        if (col == colorKey_) {}
        else if (col < 0.0f)
        {
            const float fc = 500.0f * std::pow(44.0f, 1.0f + col);
            noiseA_ = 1.0f - std::exp(-6.2831853f * std::min(fc, 0.49f * sr_) * invSr_);
            noiseHp_ = false;
            noiseNorm_ = 1.0f / std::sqrt(noiseA_ / (2.0f - noiseA_));
        }
        else if (col > 0.0f)
        {
            const float fc = 20.0f * std::pow(100.0f, col);
            noiseA_ = 1.0f - std::exp(-6.2831853f * fc * invSr_);
            noiseHp_ = true;
            noiseNorm_ = 1.0f / std::sqrt(2.0f * (1.0f - noiseA_) * (1.0f - noiseA_) / (2.0f - noiseA_));
        }
        else { noiseA_ = 1.0f; noiseHp_ = false; noiseNorm_ = 1.0f; }
        colorKey_ = col;

        const float l2hz = lfo2Hz_ * exp2Fast(3.0f * lfo2RateMod_);
        lfo2Out_ = lfo2_.step(lfo2Shape_, l2hz * (float)n * invSr_, lfoAlpha_.a[n]);
    }

    // ------------------------------------------------------------------------------- render

    void render(mpc::ProcessContext& ctx, int from, int to)
    {
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        while (from < to)
        {
            const int n = std::min(kChunk, to - from);
            beginChunk(n);
            newest_ = newestVoice();
            for (int vi = 0; vi < kNumVoices; ++vi)
                if (voices_[vi].active) renderVoice(vi, n);
            float w0[kNumFilterTypes], dw[kNumFilterTypes];
            for (int t = 0; t < kNumFilterTypes; ++t)
            {
                dw[t] = (ftw_[t] - ftw0_[t]) * kInv.r[n];
                w0[t] = ftw0_[t] + dw[t];
            }
            const float dDrive = (drive_[1] - drive_[0]) * kInv.r[n], dPost = (post_[1] - post_[0]) * kInv.r[n];
            const int type = ftw_[filterType_] == 1.0f && ftw0_[filterType_] == 1.0f ? filterType_ : -1;
            FilterLanes* groups[kNumVoices / 4];
            int count = 0;
            bool exact = false;
            for (FilterLanes& fl : lanes_)
                if (fl.any())
                {
                    groups[count++] = &fl;
                    exact = exact || fl.anyExact();
                }
            FilterLanes::process(groups, count, n, type, lanesArrays_, exact, w0, dw, drive_[0] + dDrive, dDrive,
                                 post_[0] + dPost, dPost, outL + from, outR + from);
            for (int vi = 0; vi < kNumVoices; ++vi)
            {
                Voice& v = voices_[vi];
                if (v.active && !v.amp.active()) finishVoice(vi);
            }
            from += n;
        }
    }

    void finishVoice(int vi)
    {
        Voice& v = voices_[vi];
        v.active = false;
        capDirty_ = true;
        if (v.killing) { v.amp.setShape(ampShape_); v.killing = false; }
        alloc_.voiceFinished(vi);
        FilterLanes& fl = lanes_[vi >> 2];
        const int l = vi & 3;
        fl.lane[l] = false;
        fl.silenceLane(l);
    }

    // Drift: per copy, a random target every 0.3..0.7 s, followed through two one-poles
    // (about 0.15 s each), so the pitch wanders without steps. Stepped every 64 samples or so.
    void stepDrift(Voice& v, int o, int copies, int n)
    {
        v.driftAcc[o] += n;
        if (v.driftAcc[o] < 64) return;
        n = v.driftAcc[o];
        v.driftAcc[o] = 0;
        const float a = (float)n * driftRate_;
        for (int c = 0; c < copies; ++c)
        {
            v.driftCount[o][c] -= n;
            if (v.driftCount[o][c] <= 0)
            {
                v.driftTarget[o][c] = 2.0f * v.rand01() - 1.0f;
                v.driftCount[o][c] = (int)((0.3f + 0.4f * v.rand01()) * sr_);
            }
            v.driftMid[o][c] += a * (v.driftTarget[o][c] - v.driftMid[o][c]);
            v.drift[o][c] += a * (v.driftMid[o][c] - v.drift[o][c]);
        }
    }

    LevelRef levelRef(const Wavetable& t, int k) const
    {
        LevelRef r;
        r.base = t.level(k);
        r.stride = t.stride(k);
        r.len = (float)t.len[k];
        return r;
    }

    // Warp coefficients and mip levels for one variant of one oscillator over a chunk. inc is the
    // fastest plain read speed (cycles per sample), fmSpeed what phase modulation adds to it.
    void setupWarp(OscChunk& oc, const Wavetable& t, int mode, float w0, float w1, float inc, float fmSpeed, int n) const
    {
        const float inv = kInv.r[n];
        float s[4] = {0, 0, 0, 0}, e[4] = {0, 0, 0, 0};
        switch (mode)
        {
            case kBend:
            {
                // The knee stays where neither segment reads faster than 0.45 x the sample rate.
                const float kMin = std::min(0.5f, 1.12f * inc);
                const float k0 = clampf(0.5f * (1.0f - 0.9f * w0), kMin, 1.0f - kMin);
                const float k1 = clampf(0.5f * (1.0f - 0.9f * w1), kMin, 1.0f - kMin);
                s[0] = k0; s[1] = 0.5f / k0; s[2] = 0.5f / (1.0f - k0); s[3] = 1.0f - s[2];
                e[0] = k1; e[1] = 0.5f / k1; e[2] = 0.5f / (1.0f - k1); e[3] = 1.0f - e[2];
                oc.level[0] = levelRef(t, mipLevel(inc * std::max(s[1], e[1]) + fmSpeed));
                oc.level[1] = levelRef(t, mipLevel(inc * std::max(s[2], e[2]) + fmSpeed));
                break;
            }
            case kSync:
            {
                // The slave never runs faster than 0.45 x the sample rate (above it, it could only alias).
                const float most = std::max(1.0f, 0.45f / std::max(inc, 1.0e-6f));
                s[0] = std::min(1.0f + 7.0f * w0, most);
                e[0] = std::min(1.0f + 7.0f * w1, most);
                oc.level[0] = levelRef(t, mipLevel(inc * std::max(s[0], e[0]) + fmSpeed));
                break;
            }
            case kMirror:
                s[0] = 1.0f - 0.5f * w0;
                e[0] = 1.0f - 0.5f * w1;
                oc.level[0] = levelRef(t, mipLevel(inc + fmSpeed));
                break;
            case kCrush:
            {
                // 4 x 256^(1 - Warp) treads per cycle, never closer than two samples apart.
                const float most = std::max(1.0f, 0.5f / std::max(inc, 1.0e-6f));
                s[0] = std::min(4.0f * exp2Fast(8.0f * (1.0f - w0)), most);
                e[0] = std::min(4.0f * exp2Fast(8.0f * (1.0f - w1)), most);
                s[1] = std::min(1.0f, 4.0f * w0);
                e[1] = std::min(1.0f, 4.0f * w1);
                s[2] = 1.0f / s[0];
                e[2] = 1.0f / e[0];
                oc.level[0] = levelRef(t, mipLevel(inc + fmSpeed));
                break;
            }
            default:
                oc.level[0] = levelRef(t, mipLevel(inc + fmSpeed));
                break;
        }
        if (mode != kBend) oc.level[1] = oc.level[0];
        for (int q = 0; q < 4; ++q)
        {
            oc.dc[q] = (e[q] - s[q]) * inv;
            oc.c[q] = s[q] + oc.dc[q];
        }
    }

    // Where the read sits between frames: one fixed pair with a ramped weight when the position
    // stays between the same two frames for the chunk, else per sample (fr, w).
    void positions(int n, float p0, float p1, const float* audio, OscChunk& oc, int* fr, float* w) const
    {
        const float dp = (p1 - p0) * kInv.r[n];
        oc.frame = fr;
        oc.weight = w;
        if (audio == nullptr)
        {
            const float xs = (p0 + dp) * (float)(kFrames - 1), xe = p1 * (float)(kFrames - 1);
            const int fs = std::min((int)xs, kFrames - 2), fe = std::min((int)xe, kFrames - 2);
            if (fs == fe)
            {
                oc.fixed = true;
                oc.frame0 = fs;
                oc.w0 = xs - (float)fs;
                oc.dw = dp * (float)(kFrames - 1);
                return;
            }
        }
        oc.fixed = false;
        // Four at a time (the buffers hold a whole chunk; a last partial four runs past n into
        // entries nothing reads).
        const F4 iota = {1.0f, 2.0f, 3.0f, 4.0f}, zero = splat(0.0f), one = splat(1.0f);
        const F4 scale = splat((float)(kFrames - 1));
        const I4 top = {kFrames - 2, kFrames - 2, kFrames - 2, kFrames - 2};
        for (int i = 0; i < n; i += 4)
        {
            F4 p = splat(p0) + (iota + splat((float)i)) * splat(dp);
            if (audio != nullptr)
            {
                F4 a;
                std::memcpy(&a, audio + i, 16);
                p = vmin(vmax(p + a, zero), one);
            }
            const F4 x = p * scale;
            I4 f = __builtin_convertvector(x, I4);
            const I4 over = f > top;
            f = (f & ~over) | (top & over);
            const F4 wv = x - __builtin_convertvector(f, F4);
            std::memcpy(fr + i, &f, 16);
            std::memcpy(w + i, &wv, 16);
        }
    }

    // The general kernels read the frame per sample.
    static void frameArrays(const OscChunk& oc, int* fr, float* w)
    {
        if (!oc.fixed) return;
        for (int i = 0; i < oc.n; ++i)
        {
            fr[i] = oc.frame0;
            w[i] = oc.w0 + (float)i * oc.dw;
        }
    }

    // Per-sample modulation from the audio-rate sources: an x noise + b x osc3 (+ base).
    static bool audioMix(int n, float aN, float aO, const float* noise, const float* o3, float o3Const, float* out)
    {
        if (aN == 0.0f && aO == 0.0f) return false;
        for (int i = 0; i < n; ++i) out[i] = aN * noise[i] + aO * (o3 != nullptr ? o3[i] : o3Const);
        return true;
    }

    // Renders oscillator o's copies over the chunk, adding into dstL/dstR. When levelArr is null
    // the level ramps from lv0 to lv1 inside the copies' gains; otherwise the copies render at
    // unit level into a scratch pair and are mixed in scaled by levelArr per sample.
    void renderOsc(Voice& v, int o, int n, OscChunk& oc, float inc, float fmSpeed, float w0, float w1, float lv0, float lv1,
                   const float* levelArr, int copies, float* raw, float* dstL, float* dstR)
    {
        const OscGlobal& g = osc_[o];
        const Bank& bank = *bank_;
        float* outL = dstL;
        float* outR = dstR;
        if (levelArr != nullptr)
        {
            clearChunk(tmpL_);
            clearChunk(tmpR_);
            outL = tmpL_;
            outR = tmpR_;
            lv0 = lv1 = 1.0f;
        }
        const bool plain = w0 == 0.0f && w1 == 0.0f;
        const float inv = kInv.r[n];
        for (int variant = 0; variant < 2; ++variant)
        {
            const bool old = variant == 1;
            if (old && g.fade0 >= 1.0f && g.fade >= 1.0f) break;
            const float f0 = old ? 1.0f - g.fade0 : g.fade0, f1 = old ? 1.0f - g.fade : g.fade;
            const int mode = plain ? kPlain : (old ? g.oldMode : g.mode);
            const Wavetable& t = bank.table[old ? g.oldTable : g.table];
            setupWarp(oc, t, mode, w0, w1, inc, fmSpeed, n);
            bool needFrameArrays = false;
            const OscKernel kernel = chooseKernel(mode, oc.fm != nullptr, oc.fixed, n, needFrameArrays);
            if (needFrameArrays) frameArrays(oc, frame_[o], weight_[o]);
            CopySet set;
            set.raw = raw != nullptr ? (old ? rawOld_ : raw) : nullptr;
            const float s0 = lv0 * f0, s1 = lv1 * f1, driftCt = kCentFactor * kDriftCents * smV_[sDrift];
            for (int c = 0; c < copies; ++c)
            {
                const float gl0 = g.gL[0][c] * s0, gl1 = g.gL[1][c] * s1;
                const float gr0 = g.gR[0][c] * s0, gr1 = g.gR[1][c] * s1;
                if (gl0 == 0.0f && gl1 == 0.0f && gr0 == 0.0f && gr1 == 0.0f && !(c == 0 && set.raw != nullptr)) continue;
                const int k = set.count++;
                set.index[k] = c;
                set.mult[k] = std::min(g.mult[c] * (1.0f + driftCt * v.drift[o][c]), multLimit_);
                set.dgL[k] = (gl1 - gl0) * inv;
                set.dgR[k] = (gr1 - gr0) * inv;
                set.gL[k] = gl0 + set.dgL[k];
                set.gR[k] = gr0 + set.dgR[k];
            }
            if (set.count > 0 && set.index[0] != 0) set.raw = nullptr;
            kernel(oc, old ? v.alt[o] : v.cs[o], set, outL, outR);
        }
        if (raw != nullptr && (g.fade0 < 1.0f || g.fade < 1.0f))
        {
            // The modulation output crossfades too, so a switch on Osc 3 does not step the FM.
            const float df = (g.fade - g.fade0) * inv;
            for (int i = 0; i < n; ++i)
            {
                const float f = g.fade0 + (float)(i + 1) * df;
                raw[i] = f * raw[i] + (1.0f - f) * rawOld_[i];
            }
        }
        if (levelArr != nullptr)
            for (int i = 0; i < n; ++i)
            {
                dstL[i] += tmpL_[i] * levelArr[i];
                dstR[i] += tmpR_[i] * levelArr[i];
            }
    }

    void renderVoice(int vi, int n)
    {
        Voice& v = voices_[vi];
        const float inv = kInv.r[n];

        // ---- control rate: envelopes, LFO 1, pressure, the matrix
        const float menv = v.menv.advance(n);
        const float fenv = v.fenv.advance(n);
        // LFO 1 only runs while a slot listens to it (it restarts at every note anyway).
        float lfo1 = 0.0f;
        if (slotsUseLfo1_)
        {
            const float l1hz = lfo1Hz_ * (v.lfo1RateMod != 0.0f ? exp2Fast(3.0f * v.lfo1RateMod) : 1.0f);
            lfo1 = v.lfo1.step(lfo1Shape_, l1hz * (float)n * invSr_, lfoAlpha_.a[n]);
        }
        v.pressure += smooth_.a[n] * (v.pressureTarget - v.pressure);
        v.velTarget = 1.0f - smV_[sVelSens] * (1.0f - v.vel);
        v.velGain += fast_.a[n] * (v.velTarget - v.velGain);
        v.pitch += glideCoef_[n] * (v.target - v.pitch);

        // The random sources run only while a slot listens.
        auto rnd = [&v] { return v.rand01(); };
        const float wander = useWander_ ? v.wander.step(n, wanderHold_, 2 * wanderHold_, wanderC_.a[n], rnd) : 0.0f;
        const float jitter = useJitter_ ? clampf(1.4f * v.jitter.step(n, jitterHold_, 2 * jitterHold_, jitterC_.a[n], rnd),
                                                 -1.0f, 1.0f) : 0.0f;
        float grit = 0.0f;
        if (useGrit_)
        {
            v.gritLp += gritLpC_.a[n] * (2.0f * v.rand01() - 1.0f - v.gritLp);
            v.gritHp += gritHpC_.a[n] * (v.gritLp - v.gritHp);
            grit = clampf(1.4f * (v.gritLp - v.gritHp), -1.0f, 1.0f);
        }

        float d[kNumDests] = {}, aN[kNumDests] = {}, aO[kNumDests] = {};
        const float src[kNumSources] = {0.0f, lfo1, lfo2Out_, menv, v.vel, v.key, wheel_, v.pressure, v.random,
                                        v.noiseLast, v.o3Last, wander, jitter, grit};
        for (int s = 0; s < kSlots && slotsAny_; ++s)
        {
            const Slot& sl = slot_[s];
            if (sl.amt == 0.0f) continue;
            if (kAudioDest[sl.dst] && sl.src == kSrcNoise) aN[sl.dst] += sl.amt;
            else if (kAudioDest[sl.dst] && sl.src == kSrcOsc3) aO[sl.dst] += sl.amt;
            else d[sl.dst] += src[sl.src] * sl.amt;
        }
        for (int o = 0; o < kNumOscs; ++o)
        {
            d[kDstPos1 + o] += d[kDstPosAll];
            aN[kDstPos1 + o] += aN[kDstPosAll];
            aO[kDstPos1 + o] += aO[kDstPosAll];
        }
        v.lfo1RateMod = d[kDstLfo1Rate];
        if (vi == newest_) lfo2RateMod_ = d[kDstLfo2Rate];

        // ---- chunk-end values
        Ctl e;
        const float semis = clampf(v.pitch + bendSemis_ + 24.0f * d[kDstPitch], -48.0f, 160.0f);
        e.r = 440.0f * invSr_ * exp2Fast((semis - 69.0f) * (1.0f / 12.0f));
        e.r3 = osc3Key_ ? e.r : kC1Hz * invSr_;
        for (int o = 0; o < kNumOscs; ++o)
        {
            e.pos[o] = clampf(smV_[sPos + o] + d[kDstPos1 + o], 0.0f, 1.0f);
            const float lo = osc_[o].mode == kBend ? -1.0f : 0.0f;
            e.warp[o] = clampf(smV_[sWarp + o] + d[kDstWarp1 + o], lo, 1.0f);
            e.level[o] = clampf(smV_[sLevel + o] + d[kDstLevel1 + o], 0.0f, 1.0f);
        }
        e.noise = clampf(smV_[sNoise] + d[kDstNoise], 0.0f, 1.0f);
        e.fm31 = clampf(smV_[sFm31] + d[kDstFm31], 0.0f, 1.0f);
        const float velScale = 1.0f - smV_[sVelFilter] * (1.0f - v.vel);
        const float logCut = smV_[sCut] + smV_[sKeyTrack] * (v.pitch - 60.0f) * (1.0f / 12.0f) +
                             5.0f * (smV_[sEnvAmt] * velScale * fenv + d[kDstCutoff]);
        e.logCut = logCut;
        e.g = tan_.lookup(logCut);
        e.k = d[kDstRes] == 0.0f ? kPanel_ : 2.0f * exp2Fast(-6.64385619f * clampf(smV_[sRes] + d[kDstRes], 0.0f, 1.0f));   // 2 x 0.01^res
        const float pan = clampf(d[kDstPan], -1.0f, 1.0f);
        e.balL = std::min(1.0f, 1.0f - pan);
        e.balR = std::min(1.0f, 1.0f + pan);
        e.amp = clampf(1.0f + d[kDstAmp], 0.0f, 2.0f);
        if (v.soften > 0 && !v.fresh)
        {
            // A takeover: everything the new note's sources set glides from the old note's
            // values over kSoftenChunks (about 3 ms), a straight line that lands on the new values.
            const float w = 1.0f / (float)v.soften--;
            const Ctl& p = v.last;
            auto glide = [w](float from, float& to) { to = from + w * (to - from); };
            for (int o = 0; o < kNumOscs; ++o)
            {
                glide(p.pos[o], e.pos[o]);
                glide(p.warp[o], e.warp[o]);
                glide(p.level[o], e.level[o]);
            }
            glide(p.noise, e.noise);
            glide(p.fm31, e.fm31);
            glide(p.logCut, e.logCut);
            glide(p.k, e.k);
            glide(p.balL, e.balL);
            glide(p.balR, e.balR);
            glide(p.amp, e.amp);
            e.g = tan_.lookup(e.logCut);
        }
        if (v.fresh) { v.last = e; v.fresh = false; }
        const Ctl s = v.last;
        v.last = e;

        // ---- what must run
        const bool o3AsSource = slotsUseOsc3_ || smS_[sFm31] > 0.0f || smV_[sFm31] > 0.0f || s.fm31 > 0.0f ||
                                e.fm31 > 0.0f || smS_[sFm32] > 0.0f || smV_[sFm32] > 0.0f || smS_[sRing] > 0.0f ||
                                smV_[sRing] > 0.0f;
        bool audible[kNumOscs];
        for (int o = 0; o < kNumOscs; ++o)
            audible[o] = s.level[o] > 0.0f || e.level[o] > 0.0f || aN[kDstLevel1 + o] != 0.0f || aO[kDstLevel1 + o] != 0.0f;
        const bool noiseAudible = s.noise > 0.0f || e.noise > 0.0f || aN[kDstNoise] != 0.0f || aO[kDstNoise] != 0.0f;
        const bool needNoise = noiseAudible || slotsUseNoise_;

        // ---- white noise (the source) for this chunk
        if (needNoise)
        {
            // Four xorshift streams side by side; the right channel reads the same bits rotated,
            // and the matrix's Noise source rotated again. The source must not be the noise it
            // modulates: Noise into Cutoff of the noise itself multiplies a signal by itself,
            // which is DC (-26 dBFS on Wind Tunnel). Rotated, the streams correlate by 0.2 %.
            const F4 scale = splat(4.656612873e-10f);
            U4 x = v.noise;
            for (int i = 0; i < n; i += 4)
            {
                x ^= x << 13; x ^= x >> 17; x ^= x << 5;
                const F4 l = __builtin_convertvector((I4)x, F4) * scale;
                const F4 r = __builtin_convertvector((I4)((x << 16) | (x >> 16)), F4) * scale;
                const F4 m = __builtin_convertvector((I4)((x << 8) | (x >> 24)), F4) * scale;
                std::memcpy(nW_ + i, &l, 16);
                std::memcpy(nWR_ + i, &r, 16);
                std::memcpy(nM_ + i, &m, 16);
            }
            v.noise = x;
            v.noiseLast = nM_[n - 1];
        }

        // The mix goes straight into this voice's filter lane.
        FilterLanes& fl = lanes_[vi >> 2];
        const int l = vi & 3;
        float* const mixL = fl.inL[l];
        float* const mixR = fl.inR[l];
        clearChunk(mixL);
        clearChunk(mixR);

        // Frequency headroom for the copies: no copy may advance half a cycle in one sample.
        // ---- Osc 3 (first: it is a source for the others)
        float* o3 = nullptr;
        const bool runO3 = audible[2] || o3AsSource;
        float rMax = 0.0f;
        if (runO3)
        {
            // Its own audio-rate modulation from Osc 3 uses the value at the chunk start.
            float* oct = nullptr;
            if (osc3Key_ && audioMix(n, 2.0f * aN[kDstPitch], 2.0f * aO[kDstPitch], nM_, nullptr, v.o3Last, oct_)) oct = oct_;
            const float r3max = phaseAdvance(n, s.r3, e.r3, oct, S3_);
            const float* posA = audioMix(n, aN[kDstPos3], aO[kDstPos3], nM_, nullptr, v.o3Last, posA_) ? posA_ : nullptr;
            OscChunk oc;
            oc.n = n;
            oc.S = S3_;
            positions(n, s.pos[2], e.pos[2], posA, oc, frame_[2], weight_[2]);
            float* lvl = nullptr;
            if (audioMix(n, aN[kDstLevel3], aO[kDstLevel3], nM_, nullptr, v.o3Last, lvlA_))
            {
                const float dl = (e.level[2] - s.level[2]) * inv;
                for (int i = 0; i < n; ++i) lvlA_[i] = clampf(s.level[2] + (float)(i + 1) * dl + lvlA_[i], 0.0f, 1.0f);
                lvl = lvlA_;
            }
            const int copies = audible[2] ? osc_[2].copies : 1;
            multLimit_ = 0.45f / std::max(r3max, 1.0e-9f);
            stepDrift(v, 2, copies, n);
            renderOsc(v, 2, n, oc, osc_[2].centre * r3max * kCopySpan, 0.0f, s.warp[2], e.warp[2], audible[2] ? s.level[2] : 0.0f,
                      audible[2] ? e.level[2] : 0.0f, audible[2] ? lvl : nullptr, copies, o3buf_, mixL, mixR);
            o3 = o3buf_;
            v.o3Last = o3[n - 1];
        }
        else
        {
            clearChunk(o3buf_);
            o3 = o3buf_;
            v.o3Last = 0.0f;
        }

        // ---- the fundamental's phase advance for Osc 1, Osc 2 and Sub
        const bool subOn = smS_[sSub] > 0.0f || smV_[sSub] > 0.0f;
        if (audible[0] || audible[1] || subOn)
        {
            float* oct = audioMix(n, 2.0f * aN[kDstPitch], 2.0f * aO[kDstPitch], nM_, o3, 0.0f, oct_) ? oct_ : nullptr;
            rMax = phaseAdvance(n, s.r, e.r, oct, S_);
        }
        multLimit_ = 0.45f / std::max(rMax, 1.0e-9f);

        // Osc 3's fastest swing, for the mip choice of the oscillators it phase-modulates.
        float o3Slope = 0.0f;
        if (o3AsSource)
        {
            // Largest |o3[i] - o3[i - 1]|, four at a time.
            int i = 1;
            if (n >= 5)
            {
                F4 mv = splat(0.0f);
                for (; i + 4 <= n; i += 4)
                {
                    F4 a, b;
                    std::memcpy(&a, o3 + i, 16);
                    std::memcpy(&b, o3 + i - 1, 16);
                    const F4 d = a - b;
                    mv = vmax(mv, vmax(d, -d));
                }
                o3Slope = std::max(std::max(mv[0], mv[1]), std::max(mv[2], mv[3]));
            }
            for (; i < n; ++i) o3Slope = std::max(o3Slope, std::fabs(o3[i] - o3[i - 1]));
        }

        // ---- Osc 1 and Osc 2
        for (int o = 0; o < 2; ++o)
        {
            if (!audible[o]) continue;
            OscChunk oc;
            oc.n = n;
            oc.S = S_;
            const float* posA = audioMix(n, aN[kDstPos1 + o], aO[kDstPos1 + o], nM_, o3, 0.0f, posA_) ? posA_ : nullptr;
            positions(n, s.pos[o], e.pos[o], posA, oc, frame_[o], weight_[o]);

            // FM from Osc 3: offset in cycles = index x Osc 3 (100 % = one cycle, 2 pi rad).
            float fmMax = 0.0f;
            if (o == 0)
            {
                const float df = (e.fm31 - s.fm31) * inv;
                if (audioMix(n, aN[kDstFm31], aO[kDstFm31], nM_, o3, 0.0f, fmA_))
                {
                    for (int i = 0; i < n; ++i)
                    {
                        const float idx = clampf(s.fm31 + (float)(i + 1) * df + fmA_[i], 0.0f, 1.0f);
                        fmA_[i] = idx * o3[i];
                    }
                    fmMax = 1.0f;
                    oc.fm = fmA_;
                }
                else if (s.fm31 > 0.0f || e.fm31 > 0.0f)
                {
                    for (int i = 0; i < n; ++i) fmA_[i] = (s.fm31 + (float)(i + 1) * df) * o3[i];
                    fmMax = std::max(s.fm31, e.fm31);
                    oc.fm = fmA_;
                }
            }
            else if (smS_[sFm32] > 0.0f || smV_[sFm32] > 0.0f)
            {
                const float f0 = smS_[sFm32], df = (smV_[sFm32] - f0) * inv;
                for (int i = 0; i < n; ++i) fmA_[i] = (f0 + (float)(i + 1) * df) * o3[i];
                fmMax = std::max(f0, smV_[sFm32]);
                oc.fm = fmA_;
            }

            // Level per sample: audio-rate level modulation, and Ring 1x3 on Osc 1.
            float* lvl = nullptr;
            const float dl = (e.level[o] - s.level[o]) * inv;
            if (audioMix(n, aN[kDstLevel1 + o], aO[kDstLevel1 + o], nM_, o3, 0.0f, lvlA_))
            {
                for (int i = 0; i < n; ++i) lvlA_[i] = clampf(s.level[o] + (float)(i + 1) * dl + lvlA_[i], 0.0f, 1.0f);
                lvl = lvlA_;
            }
            if (o == 0 && (smS_[sRing] > 0.0f || smV_[sRing] > 0.0f))
            {
                const float r0 = smS_[sRing], dr = (smV_[sRing] - r0) * inv;
                for (int i = 0; i < n; ++i)
                {
                    const float ring = r0 + (float)(i + 1) * dr;
                    const float level = lvl != nullptr ? lvl[i] : s.level[o] + (float)(i + 1) * dl;
                    lvlA_[i] = level * (1.0f - ring + ring * o3[i]);
                }
                lvl = lvlA_;
            }
            stepDrift(v, o, osc_[o].copies, n);
            renderOsc(v, o, n, oc, osc_[o].centre * rMax * kCopySpan, fmMax * o3Slope, s.warp[o], e.warp[o], s.level[o],
                      e.level[o], lvl, osc_[o].copies, nullptr, mixL, mixR);
        }

        // ---- Sub: Osc 1's pitch an octave down, sine or square (crossfaded)
        if (subOn)
        {
            const float mult = std::min(0.5f * osc_[0].centre, multLimit_);
            OscChunk oc;
            oc.n = n;
            oc.S = S_;
            const float w0 = smS_[sSubWave], dw = (smV_[sSubWave] - w0) * inv;
            oc.fixed = true;
            oc.frame0 = 0;
            oc.w0 = w0 + dw;
            oc.dw = dw;
            oc.level[0] = oc.level[1] = levelRef(bank_->sub, mipLevel(mult * rMax));
            const float g0 = 0.70710678f * smS_[sSub], g1 = 0.70710678f * smV_[sSub], dg = (g1 - g0) * inv;
            renderPlainFixed<false, false>(oc, v.sub, mult, g0 + dg, dg, g0 + dg, dg, mixL, mixR, nullptr);
        }

        // ---- Noise: stereo, coloured, RMS kept at white noise's
        if (noiseAudible)
        {
            float lvl[kChunk];
            const float dn = (e.noise - s.noise) * inv;
            for (int i = 0; i < n; ++i) lvl[i] = s.noise + (float)(i + 1) * dn;
            if (audioMix(n, aN[kDstNoise], aO[kDstNoise], nM_, o3, 0.0f, lvlA_))
                for (int i = 0; i < n; ++i) lvl[i] = clampf(lvl[i] + lvlA_[i], 0.0f, 1.0f);
            const float a = noiseA_, norm = noiseNorm_ * 0.57735f;
            float lpL = v.nLpL, lpR = v.nLpR;
            for (int i = 0; i < n; ++i)
            {
                lpL += a * (nW_[i] - lpL);
                lpR += a * (nWR_[i] - lpR);
                const float yl = noiseHp_ ? nW_[i] - lpL : lpL;
                const float yr = noiseHp_ ? nWR_[i] - lpR : lpR;
                mixL[i] += yl * lvl[i] * norm;
                mixR[i] += yr * lvl[i] * norm;
            }
            v.nLpL = lpL;
            v.nLpR = lpR;
        }

        // ---- into the filter lanes: input, cutoff, damping, amp (envelope x velocity x mods x pan)
        // The amp envelope steps per chunk like the others and is ramped across it.
        const float env0 = v.amp.level(), env1 = v.amp.advance(n);
        const float vg0 = v.velGainPrev * kVoiceGain, vg1 = v.velGain * kVoiceGain;
        v.velGainPrev = v.velGain;
        const float dg = (e.g - s.g) * inv;
        fl.setRamps(l, inv, s.g, e.g, s.k, e.k);
        if (!lanesArrays_)
        {
            const float aL0 = env0 * vg0 * s.amp * s.balL, aL1 = env1 * vg1 * e.amp * e.balL;
            const float aR0 = env0 * vg0 * s.amp * s.balR, aR1 = env1 * vg1 * e.amp * e.balR;
            const float daL = (aL1 - aL0) * inv, daR = (aR1 - aR0) * inv;
            fl.aL0[l] = aL0 + daL;
            fl.daL[l] = daL;
            fl.aR0[l] = aR0 + daR;
            fl.daR[l] = daR;
            return;
        }
        // An audio-rate source drives the cutoff or the amp (of some voice): per-sample values.
        const bool cutAudio = audioMix(n, 5.0f * aN[kDstCutoff], 5.0f * aO[kDstCutoff], nM_, o3, 0.0f, cutA_);
        const bool ampAudio = audioMix(n, aN[kDstAmp], aO[kDstAmp], nM_, o3, 0.0f, ampA_);
        const float dLog = (e.logCut - s.logCut) * inv;
        const float da = (e.amp - s.amp) * inv, dbl = (e.balL - s.balL) * inv, dbr = (e.balR - s.balR) * inv;
        const float denv = (env1 * vg1 - env0 * vg0) * inv;
        // Four samples at a time (the lane buffers hold a whole chunk, so a last partial four
        // writes past n into samples the filter never reads).
        const F4 iota = {1.0f, 2.0f, 3.0f, 4.0f}, zero = splat(0.0f), two = splat(2.0f);
        for (int i = 0; i < n; i += 4)
        {
            const F4 fi = iota + splat((float)i);
            F4 g;
            if (cutAudio)
            {
                F4 c;
                std::memcpy(&c, cutA_ + i, 16);
                g = tan_.lookup4(splat(s.logCut) + fi * splat(dLog) + c);
            }
            else g = splat(s.g) + fi * splat(dg);
            F4 amp = splat(s.amp) + fi * splat(da);
            if (ampAudio)
            {
                F4 m;
                std::memcpy(&m, ampA_ + i, 16);
                amp = vmin(vmax(amp + m, zero), two);
            }
            const F4 env = (splat(env0 * vg0) + fi * splat(denv)) * amp;
            const F4 aL = env * (splat(s.balL) + fi * splat(dbl)), aR = env * (splat(s.balR) + fi * splat(dbr));
            std::memcpy(fl.g[l] + i, &g, 16);
            std::memcpy(fl.ampL[l] + i, &aL, 16);
            std::memcpy(fl.ampR[l] + i, &aR, 16);
        }
    }

    // ------------------------------------------------------------------------------- programs

    void addPrograms();

    // ------------------------------------------------------------------------------- dice

    // What the Dice may roll and over what range (shared/peacock/dice.h). Never Output, the
    // voice Mode, Steal, Bend or the dice's own two controls.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        for (int o = 0; o < kNumOscs; ++o)
        {
            const int b = kOsc1 + o * kOscBlock;
            d.pick(b + kTable, kDiceSound, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15});
            d.lin(b + kPos, kDiceSound, 0, 100);
            d.lin(b + kWarp, kDiceSound, 0, 70).rest(0, 0.4f);
            d.pick(b + kWarpMode, kDiceSound, {0, 1, 2, 3});
            if (o == 0) d.pick(b + kCoarse, kDiceSound, {0, 0, 0, -12, 12});
            else if (o == 1) d.pick(b + kCoarse, kDiceSound, {0, 0, 7, 12, -12, 5, 19});
            else d.pick(b + kCoarse, kDiceSound, {0, -12, 12, 7, 19, 24, -24});
            d.lin(b + kFine, kDiceSound, o == 0 ? -6 : -15, o == 0 ? 6 : 15).rest(0, 0.5f);
            if (o == 0) d.lin(b + kLevel, kDiceSound, 55, 90);
            else d.lin(b + kLevel, kDiceSound, 15, 80).rest(0, o == 1 ? 0.35f : 0.5f);
            d.lin(b + kPan, kDiceSound, -40, 40).rest(0, 0.5f);
        }
        d.pick(kUnison, kDiceSound, {1, 1, 2, 2, 3, 4});
        d.lin(kDetune, kDiceSound, 3, 35);
        d.lin(kWidth, kDiceSound, 20, 100);
        d.lin(kDrift, kDiceSound, 0, 40);
        d.lin(kNoise, kDiceSound, 2, 30).rest(0, 0.6f);
        d.lin(kNoiseColor, kDiceSound, -100, 100);
        d.lin(kSubLevel, kDiceSound, 10, 60).rest(0, 0.5f);
        d.pick(kSubWave, kDiceSound, {0, 1});
        d.lin(kFm31, kDiceSound, 5, 60).rest(0, 0.6f);
        d.lin(kFm32, kDiceSound, 5, 50).rest(0, 0.7f);
        d.lin(kRing, kDiceSound, 10, 70).rest(0, 0.75f);
        d.pick(kOsc3Key, kDiceSound, {1, 1, 1, 0});
        d.log(kCutoff, kDiceSound, 250, 12000);
        d.lin(kResonance, kDiceSound, 0, 65);
        d.pick(kFilterType, kDiceSound, {kLp24, kLp24, kLp12, kLp12, kBp, kHp, kNotch});
        d.lin(kDrive, kDiceSound, 0, 50);
        d.lin(kEnvAmt, kDiceSound, -30, 70);
        d.lin(kKeyTrack, kDiceSound, 0, 100);
        d.lin(kVelFilter, kDiceSound, 0, 60);
        d.log(kFAttack, kDiceSound, 0.5f, 800);
        d.log(kFDecay, kDiceSound, 50, 3000);
        d.lin(kFSustain, kDiceSound, 0, 80);
        d.log(kFRelease, kDiceSound, 50, 3000);
        d.log(kAttack, kDiceSound, 0.5f, 1500);
        d.log(kDecay, kDiceSound, 80, 4000);
        d.lin(kSustain, kDiceSound, 0, 100);
        d.log(kRelease, kDiceSound, 30, 4000);
        d.lin(kGlide, kDiceSound, 10, 250).rest(0, 0.8f);
        d.lin(kVelSens, kDiceSound, 20, 80);

        const float divs[] = {mpc::dsp::kDivisionSixteenth, mpc::dsp::kDivisionEighth, 9, mpc::dsp::kDivisionQuarter,
                              mpc::dsp::kDivisionHalf, mpc::dsp::kDivisionBar, 16};
        for (int l = 0; l < 2; ++l)
        {
            const int b = l == 0 ? kLfo1Sync : kLfo2Sync;
            d.pick(b, kDiceMotion, {0, 0, 1});
            d.log(b + 1, kDiceMotion, l == 0 ? 0.15f : 0.05f, l == 0 ? 8.0f : 3.0f);
            d.pick(b + 2, kDiceMotion, {divs[0], divs[1], divs[2], divs[3], divs[4], divs[5], divs[6]});
            d.pick(b + 3, kDiceMotion, {0, 0, 1, 1, 2, 3, 4, 5});
        }
        d.log(kModAttack, kDiceMotion, 1, 1500);
        d.log(kModDecay, kDiceMotion, 50, 3000);
        d.lin(kModSustain, kDiceMotion, 0, 80);
        d.log(kModRelease, kDiceMotion, 50, 3000);
        for (int k = 0; k < kSlots; ++k)
        {
            const int b = kSlot1 + 3 * k;
            d.pick(b, kDiceMotion, {kSrcOff, kSrcOff, kSrcOff, kSrcLfo1, kSrcLfo1, kSrcLfo2, kSrcLfo2, kSrcModEnv,
                                    kSrcModEnv, kSrcVelocity, kSrcKey, kSrcWheel, kSrcRandom, kSrcWander, kSrcJitter,
                                    kSrcGrit, kSrcNoise, kSrcOsc3});
            d.pick(b + 1, kDiceMotion, {kDstPitch, kDstPos1, kDstPos1, kDstPos2, kDstPosAll, kDstPosAll, kDstWarp1,
                                        kDstWarp2, kDstLevel2, kDstLevel3, kDstNoise, kDstCutoff, kDstCutoff, kDstCutoff,
                                        kDstRes, kDstFm31, kDstPan, kDstAmp, kDstLfo1Rate, kDstLfo2Rate});
            d.lin(b + 2, kDiceMotion, -60, 60);
        }
    }

    // A press of Dice (audio thread): roll, then keep the matrix musical: pitch moves by a few
    // semitones at most (an audio-rate source by less), the amp by half.
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = std::min(std::max(getInt(kDiceMode), 0), (int)peacock::kNumDiceModes - 1);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        if (mode == peacock::kDiceSoundOnly) return;
        for (int k = 0; k < kSlots; ++k)
        {
            const int b = kSlot1 + 3 * k, src = getInt(b), dst = getInt(b + 1);
            const bool audio = src == kSrcNoise || src == kSrcOsc3 || src == kSrcGrit;
            float lim = 100.0f;
            if (dst == kDstPitch) lim = audio ? 2.0f : (src == kSrcLfo1 || src == kSrcLfo2 ? 3.0f : 8.0f);
            else if (dst == kDstAmp) lim = 50.0f;
            else if (audio && (dst == kDstCutoff || dst == kDstFm31)) lim = 40.0f;
            const float a = get(b + 2);
            if (std::fabs(a) > lim)
            {
                set(b + 2, a < 0.0f ? -lim : lim);
                dice_.mark(b + 2);
            }
        }
    }

    // A program is Init (the defaults) with the named values changed and the routings in matrix
    // slots 1, 2, ... in order: a row lists only what differs, so it cannot be the wrong length.
    // The row ends before the Viz values (the plugin writes them) and before Steal, Dice and Dice
    // Mode (how the player plays): setProgram leaves every value past the row as it is.
    struct Route { int src, dst; float amt; };
    void program(const char* name, std::initializer_list<std::pair<int, float>> values,
                 std::initializer_list<Route> routes = {})
    {
        std::vector<float> row((size_t)kVizPos1);
        for (int i = 0; i < kVizPos1; ++i) row[(size_t)i] = param(i).def;
        for (const auto& v : values)
            if (v.first >= 0 && v.first < kSlot1) row[(size_t)v.first] = v.second;
            else mpc::log("Strata: program %s sets parameter %d, which is not a panel value", name, v.first);
        if (routes.size() > (size_t)kSlots) mpc::log("Strata: program %s has more routings than slots", name);
        size_t b = kSlot1;
        for (const Route& r : routes)
        {
            if (b >= (size_t)kVizPos1) break;
            row[b] = (float)r.src;
            row[b + 1] = (float)r.dst;
            row[b + 2] = r.amt;
            b += 3;
        }
        addProgram(name, std::move(row));
    }

    // ------------------------------------------------------------------------------- state

    std::shared_ptr<const Bank> bank_;
    float sr_ = 44100.0f, invSr_ = 1.0f / 44100.0f;
    TanTable tan_;
    ChunkCoef smooth_, fast_, lfoAlpha_;
    float driftRate_ = 1.0f / 6615.0f;
    Env ampShape_, fenvShape_, menvShape_;
    float envKey_[12] = {-1.0f};
    float glideKey_ = -1.0f, glideCoef_[kChunk + 1] = {};

    float smT_[kNumSm] = {}, smV_[kNumSm] = {}, smS_[kNumSm] = {};
    bool smMoving_ = true, capDirty_ = true;
    float uniOff_[kMaxCopies] = {}, uniPan_[kMaxCopies] = {}, uniGain_[kMaxCopies] = {};
    int unison_ = 2, uniEff_ = 2;    // the Unison parameter, and what the CPU guard lets play
    OscGlobal osc_[kNumOscs];
    bool osc3Key_ = true;
    int filterType_ = kLp24;
    float ftw_[kNumFilterTypes] = {1, 0, 0, 0, 0}, ftw0_[kNumFilterTypes] = {1, 0, 0, 0, 0};
    float drive_[2] = {1, 1}, post_[2] = {1, 1};
    float noiseA_ = 1.0f, noiseNorm_ = 1.0f;
    bool noiseHp_ = false;
    int curN_ = kChunk;

    int slotSrcT_[kSlots] = {}, slotDstT_[kSlots] = {};
    float slotAmtT_[kSlots] = {};
    Slot slot_[kSlots];
    bool slotsUseNoise_ = false, slotsUseOsc3_ = false;
    bool lanesArrays_ = false;     // some voice's cutoff or amp follows an audio-rate source
    bool slotsAny_ = false, slotsUseLfo1_ = false;
    bool useWander_ = false, useJitter_ = false, useGrit_ = false;
    ChunkCoef wanderC_, jitterC_, gritLpC_, gritHpC_;
    int wanderHold_ = 22050, jitterHold_ = 1764;
    float colorKey_ = 1.0e9f, kPanel_ = -1.0f;

    int lfo1Shape_ = 0, lfo2Shape_ = 1;
    bool lfo1Sync_ = false, lfo2Sync_ = false;
    float lfo1Beats_ = 0.5f, lfo2Beats_ = 8.0f, lfo1Rate_ = 5.0f, lfo2Rate_ = 0.15f;
    std::atomic<bool> dirty_{true};
    float lfo1Hz_ = 5.0f, lfo2Hz_ = 0.15f;
    Lfo lfo2_;
    float lfo2Out_ = 0.0f, lfo2RateMod_ = 0.0f;

    int voiceMode_ = kPoly;
    float bendRange_ = 2.0f, bend_ = 0.0f, bendTarget_ = 0.0f, bendSemis_ = 0.0f;
    float wheel_ = 0.0f, wheelTarget_ = 0.0f, chanPressure_ = 0.0f;
    peacock::Voices<kNumVoices> alloc_;
    peacock::Dice dice_;
    uint32_t frames_ = 0;
    int steal_ = peacock::kStealReleased;
    static constexpr int kStack = 16;
    int stack_[kStack] = {};
    int stackSize_ = 0;
    bool monoSustained_ = false;
    Voice voices_[kNumVoices];
    uint32_t orderCounter_ = 0;
    int newest_ = -1;
    FilterLanes lanes_[kNumVoices / 4];
    bool snapPending_ = false;

    float outGain_ = 1.0f, outTarget_ = 1.0f;
    float limGain_ = 1.0f, limAtk_ = 0.1f, limRel_ = 1.0e-4f;
    float dcR_ = 0.9993f, dcInL_ = 0.0f, dcInR_ = 0.0f, dcOutL_ = 0.0f, dcOutR_ = 0.0f;
    peacock::VizValue vizPos_[kNumOscs], vizLevel_, vizEnv_;

    // Per-chunk scratch (one voice at a time).
    float multLimit_ = 1.0f;
    alignas(16) float S_[kChunk] = {}, S3_[kChunk] = {}, oct_[kChunk] = {}, nW_[kChunk] = {}, nWR_[kChunk] = {}, nM_[kChunk] = {};
    alignas(16) float o3buf_[kChunk] = {}, rawOld_[kChunk] = {};
    alignas(16) float posA_[kChunk] = {}, lvlA_[kChunk] = {}, fmA_[kChunk] = {}, cutA_[kChunk] = {}, ampA_[kChunk] = {};
    alignas(16) float tmpL_[kChunk] = {}, tmpR_[kChunk] = {};
    alignas(16) float weight_[kNumOscs][kChunk] = {};
    int frame_[kNumOscs][kChunk] = {};
};

void Strata::addPrograms()
{
    // Sync divisions (mpc::dsp::kDivisions).
    constexpr float d32 = 2, d16T = 3, d16 = 4, d8 = 7, d4T = 8, d4 = 10, d2 = 13, d1 = 15;
    program("Init", {});

    program("BASS Fold Bass",
            {{kOutput, 6}, {kTable1, tbl::Fold}, {kPos1, 18}, {kCoarse1, -12}, {kLevel1, 85}, {kPos2, 55},
             {kCoarse2, -12}, {kFine2, -5}, {kLevel2, 30}, {kCoarse3, -12}, {kDetune, 0}, {kWidth, 0}, {kDrift, 10},
             {kSubLevel, 55}, {kCutoff, 420}, {kResonance, 25}, {kDrive, 35}, {kEnvAmt, 40}, {kKeyTrack, 40},
             {kVelFilter, 40}, {kFAttack, 0.5f}, {kFDecay, 240}, {kFSustain, 20}, {kFRelease, 150}, {kAttack, 1},
             {kDecay, 600}, {kSustain, 80}, {kRelease, 120}, {kVoiceMode, kMono}, {kVelSens, 45}, {kModAttack, 0.5f},
             {kModDecay, 200}, {kModRelease, 150}},
            {{kSrcModEnv, kDstPos1, 35}, {kSrcVelocity, kDstPos1, 20}, {kSrcWheel, kDstPos1, 50}});
    program("BASS Sub Floor",
            {{kOutput, 6.5f}, {kPos1, 10}, {kCoarse1, -12}, {kCutoff, 900}, {kKeyTrack, 50}, {kDrive, 30},
             {kVoiceMode, kMono}, {kGlide, 40}, {kAttack, 1}, {kRelease, 120}, {kVelSens, 25}});
    program("BASS Rubber Squelch",
            {{kOutput, 8}, {kCoarse1, -12}, {kCutoff, 180}, {kResonance, 45}, {kDrive, 25}, {kEnvAmt, 55},
             {kKeyTrack, 40}, {kVelFilter, 40}, {kFDecay, 600}, {kFSustain, 10}, {kFRelease, 150}, {kAttack, 1},
             {kDecay, 700}, {kSustain, 85}, {kRelease, 120}, {kVoiceMode, kMono}, {kGlide, 25}});
    program("BASS Detune Tread",
            {{kOutput, 2.5f}, {kCoarse1, -12}, {kLevel1, 70}, {kCoarse2, -12}, {kFine2, 14}, {kLevel2, 70},
             {kUnison, 2}, {kDetune, 22}, {kWidth, 40}, {kDrift, 15}, {kSubLevel, 25}, {kCutoff, 650}, {kResonance, 20},
             {kDrive, 40}, {kKeyTrack, 30}, {kVoiceMode, kLegato}, {kGlide, 60}, {kRelease, 150}},
            {{kSrcWander, kDstCutoff, 6}, {kSrcLfo2, kDstPosAll, 8}});
    program("BASS Pulse Punch",
            {{kOutput, 7}, {kTable1, tbl::Pulse}, {kPos1, 45}, {kCoarse1, -12}, {kSubLevel, 35}, {kSubWave, 1},
             {kCutoff, 380}, {kResonance, 25}, {kFilterType, kLp12}, {kEnvAmt, 45}, {kKeyTrack, 40}, {kVelFilter, 50},
             {kFDecay, 400}, {kAttack, 0.5f}, {kDecay, 450}, {kSustain, 75}, {kRelease, 100}, {kVoiceMode, kMono}});
    program("BASS FM Knock",
            {{kOutput, 5.5f}, {kPos1, 0}, {kCoarse1, -12}, {kFm31, 6}, {kCutoff, 4000}, {kKeyTrack, 50},
             {kAttack, 0.5f}, {kDecay, 900}, {kSustain, 70}, {kRelease, 110}, {kVoiceMode, kMono}, {kModAttack, 0.5f},
             {kModDecay, 250}, {kModRelease, 100}},
            {{kSrcModEnv, kDstFm31, 40}, {kSrcVelocity, kDstFm31, 10}});
    program("BASS Growl Wobble",
            {{kOutput, 8.5f}, {kTable1, tbl::Grit}, {kPos1, 30}, {kCoarse1, -12}, {kTable2, tbl::Fold}, {kPos2, 35},
             {kCoarse2, -12}, {kLevel2, 45}, {kCutoff, 320}, {kResonance, 40}, {kDrive, 45}, {kKeyTrack, 30},
             {kRelease, 120}, {kVoiceMode, kMono}, {kLfo1Sync, 1}, {kLfo1Div, d8}},
            {{kSrcLfo1, kDstCutoff, 38}, {kSrcGrit, kDstPos1, 12}, {kSrcLfo1, kDstPos2, 20}});
    program("BASS Bitcrush",
            {{kOutput, 7.5f}, {kTable1, tbl::Digital}, {kPos1, 45}, {kWarp1, 35}, {kWMode1, kCrush}, {kCoarse1, -12},
             {kSubLevel, 30}, {kCutoff, 1400}, {kResonance, 20}, {kFilterType, kLp12}, {kDrive, 35}, {kKeyTrack, 40},
             {kAttack, 0.5f}, {kRelease, 90}, {kVoiceMode, kMono}},
            {{kSrcVelocity, kDstWarp1, 25}, {kSrcJitter, kDstPos1, 6}});
    program("BASS Acid Slide",
            {{kOutput, 8}, {kCoarse1, -12}, {kCutoff, 300}, {kResonance, 72}, {kDrive, 35}, {kEnvAmt, 58},
             {kKeyTrack, 30}, {kVelFilter, 65}, {kFDecay, 450}, {kFRelease, 120}, {kAttack, 0.5f}, {kDecay, 400},
             {kSustain, 80}, {kRelease, 90}, {kVoiceMode, kLegato}, {kGlide, 70}},
            {{kSrcWheel, kDstCutoff, 25}});
    program("BASS Sync Bite",
            {{kOutput, 9}, {kTable1, tbl::HardSync}, {kPos1, 15}, {kCoarse1, -12}, {kSubLevel, 30}, {kCutoff, 2200},
             {kResonance, 10}, {kDrive, 20}, {kKeyTrack, 50}, {kAttack, 0.5f}, {kDecay, 800}, {kSustain, 80},
             {kRelease, 110}, {kVoiceMode, kMono}, {kModAttack, 0.5f}, {kModDecay, 500}, {kModRelease, 150}},
            {{kSrcModEnv, kDstPos1, 50}, {kSrcVelocity, kDstPos1, 15}});
    program("BASS Wood Thumb",
            {{kOutput, 7}, {kTable1, tbl::Additive}, {kPos1, 18}, {kCoarse1, -12}, {kNoiseColor, -40}, {kCutoff, 380},
             {kFilterType, kLp12}, {kEnvAmt, 30}, {kKeyTrack, 70}, {kVelFilter, 50}, {kFDecay, 260}, {kAttack, 1.5f},
             {kDecay, 2500}, {kSustain, 0}, {kRelease, 160}, {kVelSens, 55}, {kModAttack, 0.5f}, {kModDecay, 40},
             {kModRelease, 30}},
            {{kSrcModEnv, kDstNoise, 30}});
    program("BASS Vowel Wah",
            {{kOutput, 7.5f}, {kTable1, tbl::Vowel}, {kPos1, 40}, {kCoarse1, -12}, {kSubLevel, 30}, {kCutoff, 3000},
             {kFilterType, kLp12}, {kDrive, 25}, {kKeyTrack, 50}, {kRelease, 120}, {kVoiceMode, kMono}, {kGlide, 30},
             {kLfo1Sync, 1}, {kLfo1Div, d4}, {kLfo1Shape, Lfo::Triangle}},
            {{kSrcLfo1, kDstPos1, 35}, {kSrcWheel, kDstPos1, 40}});
    program("BASS Ring Iron",
            {{kOutput, 9}, {kCoarse1, -12}, {kLevel1, 100}, {kCoarse3, -5}, {kSubLevel, 50}, {kRing, 35},
             {kCutoff, 1100}, {kResonance, 15}, {kDrive, 40}, {kKeyTrack, 50}, {kAttack, 0.5f}, {kDecay, 600},
             {kSustain, 70}, {kRelease, 120}, {kVoiceMode, kMono}});
    program("BASS Hollow Square",
            {{kOutput, -2.5f}, {kTable1, tbl::Pulse}, {kPos1, 0}, {kCoarse1, -12}, {kSubLevel, 45}, {kCutoff, 700},
             {kResonance, 10}, {kKeyTrack, 40}, {kAttack, 1}, {kRelease, 160}, {kVelSens, 30}});
    program("BASS Fat Stack",
            {{kOutput, 5.5f}, {kCoarse1, -12}, {kUnison, 3}, {kDetune, 24}, {kWidth, 50}, {kDrift, 10}, {kSubLevel, 35},
             {kCutoff, 500}, {kResonance, 15}, {kDrive, 30}, {kEnvAmt, 40}, {kKeyTrack, 40}, {kFDecay, 600},
             {kFSustain, 20}, {kAttack, 0.5f}, {kRelease, 140}, {kVoiceMode, kMono}});
    program("BASS Mirror Grind",
            {{kOutput, 5}, {kPos1, 35}, {kWarp1, 30}, {kWMode1, kMirror}, {kCoarse1, -12}, {kCutoff, 1600},
             {kResonance, 25}, {kFilterType, kLp12}, {kDrive, 50}, {kKeyTrack, 40}, {kRelease, 100},
             {kVoiceMode, kMono}, {kLfo2Sync, 1}, {kLfo2Div, d2}, {kLfo2Shape, Lfo::Sine}},
            {{kSrcWheel, kDstWarp1, 60}, {kSrcLfo2, kDstWarp1, 15}});
    program("BASS Phase Snap",
            {{kOutput, 8}, {kTable1, tbl::PhaseDst}, {kPos1, 20}, {kCoarse1, -12}, {kSubLevel, 25}, {kCutoff, 2500},
             {kKeyTrack, 50}, {kAttack, 0.5f}, {kDecay, 500}, {kSustain, 65}, {kRelease, 110}, {kVoiceMode, kMono},
             {kGlide, 20}, {kModAttack, 0.5f}, {kModDecay, 400}, {kModRelease, 120}},
            {{kSrcModEnv, kDstPos1, 55}, {kSrcVelocity, kDstPos1, 10}});
    program("BASS Dark Matter",
            {{kOutput, 6}, {kTable1, tbl::Comb}, {kPos1, 30}, {kCoarse1, -12}, {kSubLevel, 55}, {kCutoff, 260},
             {kResonance, 30}, {kDrive, 60}, {kKeyTrack, 30}, {kAttack, 4}, {kRelease, 200}, {kVoiceMode, kMono}},
            {{kSrcJitter, kDstCutoff, 7}, {kSrcLfo2, kDstPos1, 20}});
    program("BASS Muted Pluck",
            {{kOutput, 5.5f}, {kPos1, 40}, {kCoarse1, -12}, {kCutoff, 160}, {kResonance, 15}, {kFilterType, kLp12},
             {kEnvAmt, 55}, {kKeyTrack, 50}, {kVelFilter, 50}, {kFDecay, 300}, {kFRelease, 100}, {kAttack, 0.5f},
             {kDecay, 700}, {kSustain, 0}, {kRelease, 140}, {kVelSens, 55}});
    program("BASS Boom Glide",
            {{kOutput, 7.5f}, {kPos1, 0}, {kCoarse1, -12}, {kCutoff, 3000}, {kDrive, 45}, {kAttack, 0.5f},
             {kDecay, 2800}, {kSustain, 0}, {kRelease, 300}, {kVoiceMode, kLegato}, {kGlide, 90}, {kVelSens, 30},
             {kModAttack, 0.5f}, {kModDecay, 90}, {kModRelease, 50}},
            {{kSrcModEnv, kDstPitch, 8}});

    program("LEAD Vowel Lead",
            {{kOutput, 7}, {kTable1, tbl::Vowel}, {kPos1, 20}, {kLevel1, 75}, {kTable2, tbl::Vowel}, {kPos2, 55},
             {kFine2, -6}, {kLevel2, 50}, {kCoarse3, -12}, {kUnison, 2}, {kDetune, 7}, {kWidth, 40}, {kDrift, 15},
             {kCutoff, 2600}, {kResonance, 25}, {kFilterType, kLp12}, {kDrive, 25}, {kEnvAmt, 25}, {kKeyTrack, 60},
             {kVelFilter, 30}, {kFAttack, 5}, {kFSustain, 40}, {kFRelease, 300}, {kAttack, 6}, {kDecay, 500},
             {kSustain, 85}, {kRelease, 260}, {kVoiceMode, kLegato}, {kGlide, 70}, {kVelSens, 35}, {kLfo1Rate, 5.5f},
             {kLfo2Rate, 0.35f}, {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo1, kDstPitch, 1}, {kSrcLfo2, kDstPosAll, 30}, {kSrcWheel, kDstPos1, 60},
             {kSrcPressure, kDstCutoff, 30}});
    program("LEAD Sync Lead",
            {{kOutput, 6}, {kWarp1, 25}, {kWMode1, kSync}, {kLevel1, 75}, {kCoarse2, -12}, {kFine2, 6}, {kLevel2, 40},
             {kCoarse3, -12}, {kUnison, 2}, {kDetune, 10}, {kWidth, 40}, {kDrift, 15}, {kCutoff, 4500},
             {kResonance, 20}, {kDrive, 30}, {kEnvAmt, 20}, {kKeyTrack, 50}, {kVelFilter, 30}, {kFAttack, 2},
             {kFDecay, 500}, {kFSustain, 50}, {kAttack, 3}, {kDecay, 400}, {kSustain, 90}, {kRelease, 220},
             {kVoiceMode, kLegato}, {kGlide, 45}, {kVelSens, 30}, {kLfo1Rate, 5.5f}, {kModAttack, 1}, {kModDecay, 700},
             {kModSustain, 20}, {kModRelease, 300}},
            {{kSrcModEnv, kDstWarp1, 45}, {kSrcWheel, kDstWarp1, 40}, {kSrcLfo1, kDstPitch, 1},
             {kSrcPressure, kDstCutoff, 30}});
    program("LEAD Hyper Stack",
            {{kOutput, 1}, {kLevel1, 70}, {kCoarse2, 12}, {kFine2, -4}, {kLevel2, 40}, {kCoarse3, -12}, {kUnison, 4},
             {kDetune, 30}, {kWidth, 100}, {kDrift, 30}, {kCutoff, 6000}, {kResonance, 10}, {kDrive, 15}, {kEnvAmt, 15},
             {kKeyTrack, 50}, {kVelFilter, 20}, {kFAttack, 5}, {kFDecay, 900}, {kFSustain, 60}, {kFRelease, 600},
             {kAttack, 8}, {kDecay, 900}, {kSustain, 85}, {kRelease, 600}, {kVelSens, 30}},
            {{kSrcWheel, kDstCutoff, -40}, {kSrcPressure, kDstCutoff, 25}});
    program("LEAD Saw Classic",
            {{kOutput, 4.5f}, {kLevel1, 70}, {kFine2, 8}, {kLevel2, 55}, {kCutoff, 3200}, {kResonance, 18},
             {kDrive, 20}, {kEnvAmt, 25}, {kKeyTrack, 50}, {kFDecay, 500}, {kFSustain, 40}, {kAttack, 3},
             {kRelease, 220}, {kVoiceMode, kLegato}, {kGlide, 45}, {kLfo1Rate, 5.5f}},
            {{kSrcLfo1, kDstPitch, 0.6f}, {kSrcWheel, kDstCutoff, 30}, {kSrcPressure, kDstCutoff, 20}});
    program("LEAD Square Pipe",
            {{kOutput, 4.5f}, {kTable1, tbl::Pulse}, {kPos1, 12}, {kCutoff, 4500}, {kFilterType, kLp12},
             {kKeyTrack, 40}, {kAttack, 8}, {kRelease, 180}, {kVoiceMode, kLegato}, {kGlide, 35}},
            {{kSrcLfo1, kDstPitch, 0.5f}, {kSrcWheel, kDstPos1, 50}});
    program("LEAD Bend Scream",
            {{kOutput, 5.5f}, {kWarp1, 40}, {kFine2, -6}, {kCoarse2, 12}, {kLevel2, 40}, {kCutoff, 2600},
             {kResonance, 30}, {kDrive, 50}, {kKeyTrack, 40}, {kRelease, 250}, {kVoiceMode, kLegato}, {kGlide, 30},
             {kBendRange, 7}},
            {{kSrcWheel, kDstWarp1, 50}, {kSrcPressure, kDstCutoff, 25}, {kSrcLfo1, kDstPitch, 0.5f}});
    program("LEAD FM Solo",
            {{kOutput, 4.5f}, {kPos1, 0}, {kCoarse3, 12}, {kFm31, 22}, {kCutoff, 9000}, {kAttack, 15}, {kRelease, 260},
             {kVoiceMode, kLegato}, {kGlide, 60}, {kLfo1Rate, 6}, {kModAttack, 0.5f}, {kModDecay, 400},
             {kModSustain, 30}},
            {{kSrcModEnv, kDstFm31, 25}, {kSrcLfo1, kDstPitch, 0.4f}, {kSrcWheel, kDstFm31, 30}});
    program("LEAD Fold Siren",
            {{kOutput, 5}, {kTable1, tbl::Fold}, {kPos1, 35}, {kCutoff, 5000}, {kFilterType, kLp12}, {kDrive, 20},
             {kKeyTrack, 30}, {kAttack, 4}, {kRelease, 200}, {kVoiceMode, kMono}, {kGlide, 80}, {kLfo2Sync, 1},
             {kLfo2Div, d2}, {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo2, kDstPos1, 30}, {kSrcPressure, kDstPos1, 40}});
    program("LEAD Ether Sine",
            {{kOutput, 5.5f}, {kPos1, 4}, {kDrift, 30}, {kCutoff, 6000}, {kAttack, 60}, {kRelease, 600},
             {kVoiceMode, kLegato}, {kGlide, 180}, {kVelSens, 20}, {kLfo1Rate, 5.2f}},
            {{kSrcLfo1, kDstPitch, 0.7f}, {kSrcWander, kDstPitch, 0.25f}, {kSrcPressure, kDstAmp, 30}});
    program("LEAD Fuzz Grit",
            {{kOutput, 8.5f}, {kTable1, tbl::Grit}, {kPos1, 45}, {kLevel1, 90}, {kCoarse2, -12}, {kLevel2, 60},
             {kCutoff, 3000}, {kResonance, 25}, {kFilterType, kLp12}, {kDrive, 72}, {kKeyTrack, 30}, {kRelease, 200},
             {kVoiceMode, kLegato}, {kGlide, 25}},
            {{kSrcGrit, kDstCutoff, 8}, {kSrcWheel, kDstPos1, 40}});
    program("LEAD Ring Robot",
            {{kOutput, 9}, {kTable1, tbl::Pulse}, {kPos1, 20}, {kCoarse3, 24}, {kRing, 70}, {kOsc3Key, 0},
             {kCutoff, 4000}, {kFilterType, kLp12}, {kRelease, 150}, {kVoiceMode, kMono}, {kGlide, 40}},
            {{kSrcJitter, kDstPos1, 15}, {kSrcWheel, kDstCutoff, 25}});
    program("LEAD Pixel Hero",
            {{kOutput, 5.5f}, {kTable1, tbl::Pulse}, {kPos1, 25}, {kWarp1, 45}, {kWMode1, kCrush}, {kCutoff, 8000},
             {kAttack, 1}, {kRelease, 120}, {kVoiceMode, kMono}, {kLfo1Rate, 7}, {kModAttack, 0.5f}, {kModDecay, 120}},
            {{kSrcLfo1, kDstPitch, 1}, {kSrcModEnv, kDstPitch, 4}});
    program("LEAD Yah Formant",
            {{kOutput, 4.5f}, {kTable1, tbl::Choir}, {kPos1, 0}, {kTable2, tbl::Vowel}, {kPos2, 10}, {kFine2, 6},
             {kLevel2, 50}, {kCutoff, 5000}, {kFilterType, kLp12}, {kAttack, 10}, {kRelease, 250},
             {kVoiceMode, kLegato}, {kGlide, 50}, {kModAttack, 150}, {kModDecay, 600}, {kModSustain, 40}},
            {{kSrcModEnv, kDstPosAll, 55}, {kSrcLfo1, kDstPitch, 0.5f}, {kSrcWheel, kDstPosAll, 30}});
    program("LEAD Comb Flange",
            {{kOutput, 6.5f}, {kTable1, tbl::Comb}, {kPos1, 40}, {kUnison, 2}, {kDetune, 10}, {kWidth, 60},
             {kCutoff, 6000}, {kFilterType, kLp12}, {kDrive, 15}, {kRelease, 220}, {kVoiceMode, kLegato}, {kGlide, 40},
             {kLfo2Rate, 0.3f}, {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo2, kDstPos1, 35}, {kSrcLfo1, kDstPitch, 0.4f}});
    program("LEAD Flute Breath",
            {{kOutput, 8}, {kTable1, tbl::Additive}, {kPos1, 6}, {kNoise, 12}, {kNoiseColor, 30}, {kCutoff, 3500},
             {kFilterType, kLp12}, {kKeyTrack, 60}, {kAttack, 45}, {kRelease, 160}, {kVoiceMode, kLegato}, {kGlide, 25},
             {kVelSens, 50}, {kLfo1Rate, 4.8f}},
            {{kSrcLfo1, kDstPitch, 0.35f}, {kSrcPressure, kDstNoise, 20}, {kSrcLfo1, kDstAmp, 6}});
    program("LEAD Glitch Pulse",
            {{kOutput, 3.5f}, {kTable1, tbl::Pulse}, {kPos1, 35}, {kTable2, tbl::Digital}, {kPos2, 30}, {kCoarse2, 12},
             {kLevel2, 40}, {kCutoff, 5000}, {kResonance, 20}, {kFilterType, kLp12}, {kRelease, 150},
             {kVoiceMode, kMono}},
            {{kSrcJitter, kDstPos1, 30}, {kSrcJitter, kDstCutoff, 12}, {kSrcWheel, kDstPos2, 50}});
    program("LEAD Octave Glide",
            {{kOutput, 4}, {kLevel1, 65}, {kCoarse2, -12}, {kFine2, 5}, {kLevel2, 60}, {kUnison, 2}, {kDetune, 14},
             {kCutoff, 2400}, {kResonance, 20}, {kDrive, 25}, {kEnvAmt, 30}, {kKeyTrack, 40}, {kFDecay, 700},
             {kFSustain, 50}, {kRelease, 200}, {kVoiceMode, kLegato}, {kGlide, 160}},
            {{kSrcWheel, kDstCutoff, 30}, {kSrcLfo1, kDstPitch, 0.5f}});
    program("LEAD Mirror Horn",
            {{kOutput, 8.5f}, {kWarp1, 25}, {kWMode1, kMirror}, {kCutoff, 900}, {kResonance, 10}, {kEnvAmt, 40},
             {kKeyTrack, 50}, {kVelFilter, 50}, {kFAttack, 60}, {kFDecay, 700}, {kFSustain, 50}, {kAttack, 25},
             {kRelease, 200}, {kVoiceMode, kLegato}, {kGlide, 30}, {kLfo1Rate, 5.5f}},
            {{kSrcLfo1, kDstPitch, 0.4f}, {kSrcPressure, kDstWarp1, 40}, {kSrcWheel, kDstCutoff, 30}});

    program("PAD Strata Pad",
            {{kPos1, 30}, {kTable2, tbl::Choir}, {kPos2, 40}, {kFine2, 7}, {kCoarse3, -12}, {kUnison, 2}, {kDrift, 20},
             {kCutoff, 3000}, {kResonance, 15}, {kFilterType, kLp12}, {kDrive, 10}, {kEnvAmt, 20}, {kKeyTrack, 50},
             {kVelFilter, 30}, {kFAttack, 400}, {kFDecay, 2500}, {kFSustain, 50}, {kFRelease, 1500}, {kAttack, 300},
             {kDecay, 2000}, {kSustain, 85}, {kRelease, 1500}},
            {{kSrcLfo2, kDstPos1, 25}, {kSrcWheel, kDstCutoff, 40}, {kSrcPressure, kDstPos1, 25}});
    program("PAD Choir Ahh",
            {{kOutput, 2}, {kTable1, tbl::Choir}, {kPos1, 50}, {kLevel1, 70}, {kTable2, tbl::Choir}, {kPos2, 70},
             {kFine2, -8}, {kLevel2, 50}, {kCoarse3, -12}, {kUnison, 3}, {kWidth, 80}, {kDrift, 40}, {kCutoff, 4200},
             {kResonance, 10}, {kDrive, 5}, {kEnvAmt, 10}, {kKeyTrack, 50}, {kVelFilter, 20}, {kFAttack, 200},
             {kFDecay, 1500}, {kFSustain, 70}, {kFRelease, 1200}, {kAttack, 260}, {kDecay, 1500}, {kSustain, 90},
             {kRelease, 1300}, {kVelSens, 30}, {kLfo1Rate, 4.8f}, {kLfo2Rate, 0.2f}, {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo1, kDstPitch, 1}, {kSrcLfo2, kDstPos1, 15}, {kSrcWheel, kDstPosAll, -40},
             {kSrcPressure, kDstAmp, 20}});
    program("PAD Warm Strings",
            {{kOutput, 2}, {kUnison, 3}, {kDetune, 18}, {kWidth, 90}, {kDrift, 25}, {kCutoff, 2200}, {kResonance, 8},
             {kFilterType, kLp12}, {kKeyTrack, 40}, {kAttack, 450}, {kDecay, 2000}, {kSustain, 90}, {kRelease, 1400},
             {kLfo2Rate, 0.2f}},
            {{kSrcLfo2, kDstCutoff, 6}, {kSrcWheel, kDstCutoff, 30}});
    program("PAD Glass Sheen",
            {{kOutput, 2.5f}, {kTable1, tbl::Glass}, {kPos1, 30}, {kPos2, 0}, {kCoarse2, 12}, {kLevel2, 40},
             {kUnison, 2}, {kDetune, 10}, {kWidth, 100}, {kDrift, 20}, {kCutoff, 300}, {kFilterType, kHp},
             {kAttack, 700}, {kDecay, 2000}, {kSustain, 85}, {kRelease, 2500}, {kLfo2Rate, 0.08f},
             {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo2, kDstPos1, 35}});
    program("PAD Wander Vowels",
            {{kOutput, 2}, {kTable1, tbl::Vowel}, {kPos1, 50}, {kLevel1, 60}, {kTable2, tbl::Vowel}, {kPos2, 50},
             {kFine2, -9}, {kLevel2, 55}, {kDrift, 30}, {kCutoff, 3500}, {kFilterType, kLp12}, {kAttack, 600},
             {kDecay, 2000}, {kSustain, 90}, {kRelease, 1800}},
            {{kSrcWander, kDstPos1, 40}, {kSrcWander, kDstPos2, -40}, {kSrcWheel, kDstCutoff, 20}});
    program("PAD Organ Haze",
            {{kOutput, 1.5f}, {kTable1, tbl::Organ}, {kPos1, 60}, {kUnison, 2}, {kDetune, 8}, {kWidth, 80},
             {kDrift, 20}, {kNoise, 6}, {kNoiseColor, -50}, {kCutoff, 2800}, {kFilterType, kLp12}, {kAttack, 300},
             {kRelease, 1200}, {kLfo1Rate, 5.8f}},
            {{kSrcLfo1, kDstPan, 25}, {kSrcLfo1, kDstPitch, 0.15f}, {kSrcLfo2, kDstPos1, 15}});
    program("PAD Harmonic Bloom",
            {{kOutput, 3.5f}, {kTable1, tbl::Additive}, {kPos1, 5}, {kUnison, 2}, {kDetune, 12}, {kWidth, 85},
             {kDrift, 15}, {kCutoff, 8000}, {kFilterType, kLp12}, {kAttack, 800}, {kDecay, 2500}, {kSustain, 90},
             {kRelease, 2200}, {kModAttack, 3500}, {kModDecay, 2000}, {kModSustain, 100}, {kModRelease, 2000}},
            {{kSrcModEnv, kDstPos1, 60}, {kSrcVelocity, kDstPos1, 10}});
    program("PAD Low Reso",
            {{kOutput, 5.5f}, {kTable1, tbl::Reso}, {kPos1, 25}, {kUnison, 2}, {kDetune, 14}, {kDrift, 20},
             {kCutoff, 900}, {kResonance, 30}, {kKeyTrack, 50}, {kAttack, 500}, {kDecay, 2000}, {kSustain, 85},
             {kRelease, 1600}, {kLfo2Rate, 0.12f}, {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo2, kDstPos1, 25}, {kSrcWander, kDstCutoff, 8}});
    program("PAD Comb Shimmer",
            {{kOutput, 2.5f}, {kTable1, tbl::Comb}, {kPos1, 60}, {kCoarse1, 12}, {kLevel1, 60}, {kPos2, 20},
             {kLevel2, 50}, {kUnison, 2}, {kDetune, 14}, {kWidth, 100}, {kCutoff, 250}, {kResonance, 15},
             {kFilterType, kHp}, {kAttack, 900}, {kDecay, 2000}, {kSustain, 90}, {kRelease, 2500}, {kLfo2Rate, 0.25f},
             {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo2, kDstPos1, 30}, {kSrcJitter, kDstPan, 15}});
    program("PAD Crystal Bed",
            {{kOutput, 2}, {kTable1, tbl::Bell}, {kPos1, 40}, {kLevel1, 55}, {kPos2, 25}, {kFine2, 5}, {kLevel2, 55},
             {kUnison, 2}, {kDetune, 10}, {kWidth, 100}, {kCutoff, 5000}, {kFilterType, kLp12}, {kAttack, 250},
             {kDecay, 2500}, {kSustain, 70}, {kRelease, 2000}, {kVelSens, 50}},
            {{kSrcLfo2, kDstPos1, 20}});
    program("PAD PWM Ensemble",
            {{kOutput, -1}, {kTable1, tbl::Pulse}, {kPos1, 30}, {kLevel1, 60}, {kPan1, -40}, {kTable2, tbl::Pulse},
             {kPos2, 30}, {kFine2, 9}, {kLevel2, 60}, {kPan2, 40}, {kDrift, 15}, {kCutoff, 2600}, {kFilterType, kLp12},
             {kKeyTrack, 30}, {kAttack, 350}, {kDecay, 2000}, {kSustain, 90}, {kRelease, 1200}, {kLfo1Rate, 0.7f},
             {kLfo1Shape, Lfo::Triangle}, {kLfo2Rate, 0.43f}},
            {{kSrcLfo1, kDstPos1, 25}, {kSrcLfo2, kDstPos2, 25}});
    program("PAD Breathing Choir",
            {{kOutput, 0.5f}, {kTable1, tbl::Choir}, {kPos1, 20}, {kUnison, 3}, {kDetune, 14}, {kWidth, 80},
             {kDrift, 35}, {kNoise, 10}, {kNoiseColor, 40}, {kCutoff, 4500}, {kFilterType, kLp12}, {kAttack, 700},
             {kDecay, 2000}, {kSustain, 90}, {kRelease, 1600}, {kLfo2Rate, 0.18f}, {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo2, kDstNoise, 8}, {kSrcLfo2, kDstPos1, 20}, {kSrcWander, kDstPitch, 0.15f}});
    program("PAD Sync Sweep",
            {{kOutput, 1}, {kTable1, tbl::HardSync}, {kPos1, 45}, {kUnison, 2}, {kDetune, 12}, {kWidth, 90},
             {kDrift, 15}, {kCutoff, 3000}, {kResonance, 15}, {kFilterType, kLp12}, {kAttack, 400}, {kDecay, 2000},
             {kSustain, 90}, {kRelease, 1500}, {kLfo2Rate, 0.05f}, {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo2, kDstPos1, 40}, {kSrcWheel, kDstCutoff, 30}});
    program("PAD FM Clouds",
            {{kOutput, 0.5f}, {kTable1, tbl::FM}, {kPos1, 25}, {kLevel1, 65}, {kTable2, tbl::FM}, {kPos2, 40},
             {kCoarse2, 12}, {kLevel2, 35}, {kUnison, 2}, {kDetune, 12}, {kWidth, 100}, {kDrift, 25}, {kCutoff, 4000},
             {kFilterType, kLp12}, {kAttack, 900}, {kDecay, 2000}, {kSustain, 90}, {kRelease, 2400}},
            {{kSrcWander, kDstPos1, 25}, {kSrcWander, kDstPos2, 20}});
    program("PAD Phase Silk",
            {{kOutput, -2}, {kTable1, tbl::PhaseDst}, {kPos1, 30}, {kUnison, 3}, {kDetune, 10}, {kWidth, 100},
             {kDrift, 20}, {kCutoff, 3000}, {kFilterType, kLp12}, {kAttack, 500}, {kDecay, 2000}, {kSustain, 85},
             {kRelease, 1800}, {kLfo1Rate, 0.3f}},
            {{kSrcLfo1, kDstPos1, 20}, {kSrcVelocity, kDstCutoff, 15}});
    program("PAD Digital Dusk",
            {{kOutput, -1}, {kTable1, tbl::Digital}, {kPos1, 20}, {kWarp1, 20}, {kWMode1, kCrush}, {kPos2, 10},
             {kCoarse2, -12}, {kLevel2, 45}, {kUnison, 2}, {kCutoff, 1200}, {kResonance, 25}, {kKeyTrack, 40},
             {kAttack, 600}, {kDecay, 2000}, {kSustain, 85}, {kRelease, 1800}, {kLfo2Rate, 0.1f}},
            {{kSrcLfo2, kDstWarp1, 20}, {kSrcLfo2, kDstCutoff, 10}});
    program("PAD Fold Swell",
            {{kTable1, tbl::Fold}, {kPos1, 5}, {kUnison, 2}, {kDetune, 14}, {kWidth, 80}, {kDrift, 20}, {kCutoff, 6000},
             {kFilterType, kLp12}, {kAttack, 1200}, {kDecay, 2000}, {kSustain, 95}, {kRelease, 2000},
             {kModAttack, 2500}, {kModDecay, 1000}, {kModSustain, 80}, {kModRelease, 2000}},
            {{kSrcModEnv, kDstPos1, 45}, {kSrcWheel, kDstPos1, 30}});
    program("PAD Notch Phaser",
            {{kOutput, -0.5f}, {kPos2, 20}, {kCoarse2, 12}, {kLevel2, 50}, {kUnison, 2}, {kDetune, 18}, {kWidth, 100},
             {kDrift, 20}, {kCutoff, 1200}, {kResonance, 20}, {kFilterType, kNotch}, {kAttack, 400}, {kDecay, 2000},
             {kSustain, 90}, {kRelease, 1500}, {kLfo2Rate, 0.12f}, {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo2, kDstCutoff, 35}});
    program("PAD Slow Swell",
            {{kOutput, -2}, {kPos1, 30}, {kTable2, tbl::Choir}, {kPos2, 60}, {kFine2, 7}, {kLevel2, 45}, {kUnison, 2},
             {kDetune, 14}, {kDrift, 20}, {kCutoff, 1800}, {kFilterType, kLp12}, {kKeyTrack, 40}, {kAttack, 1800},
             {kDecay, 3000}, {kRelease, 3500}, {kVoiceMode, kPoly2}, {kModAttack, 2500}, {kModDecay, 3000},
             {kModSustain, 50}, {kModRelease, 3000}},
            {{kSrcModEnv, kDstCutoff, 20}});
    program("PAD Sand Strings",
            {{kOutput, 4.5f}, {kTable1, tbl::Grit}, {kPos1, 15}, {kFine2, 8}, {kLevel2, 50}, {kUnison, 2},
             {kDetune, 20}, {kWidth, 90}, {kDrift, 25}, {kCutoff, 1600}, {kResonance, 10}, {kKeyTrack, 40},
             {kAttack, 550}, {kDecay, 2000}, {kSustain, 90}, {kRelease, 1500}},
            {{kSrcLfo2, kDstPos1, 12}, {kSrcWander, kDstCutoff, 6}});

    program("KEYS Tine Piano",
            {{kOutput, 3}, {kPos1, 0}, {kDrift, 10}, {kFm31, 5}, {kCutoff, 6000}, {kFilterType, kLp12}, {kKeyTrack, 30},
             {kAttack, 1}, {kDecay, 3500}, {kSustain, 0}, {kRelease, 350}, {kVelSens, 60}, {kLfo2Rate, 2.5f},
             {kLfo2Shape, Lfo::Sine}, {kModAttack, 0.5f}, {kModDecay, 700}, {kModRelease, 300}},
            {{kSrcModEnv, kDstFm31, 22}, {kSrcVelocity, kDstFm31, 12}, {kSrcLfo2, kDstPan, 20}});
    program("KEYS Drawbars",
            {{kOutput, 2.5f}, {kTable1, tbl::Organ}, {kPos1, 75}, {kCutoff, 9000}, {kFilterType, kLp12}, {kDrive, 20},
             {kAttack, 3}, {kRelease, 40}, {kVelSens, 0}, {kLfo1Rate, 0.8f}},
            {{kSrcLfo1, kDstPitch, 0.12f}, {kSrcLfo1, kDstPan, 30}, {kSrcWheel, kDstLfo1Rate, 100}});
    program("KEYS Click Organ",
            {{kTable1, tbl::Organ}, {kPos1, 45}, {kNoiseColor, 60}, {kCutoff, 7000}, {kFilterType, kLp12}, {kDrive, 35},
             {kAttack, 1}, {kRelease, 30}, {kVelSens, 0}, {kLfo1Rate, 6.2f}, {kModAttack, 0.5f}, {kModDecay, 25},
             {kModRelease, 10}},
            {{kSrcModEnv, kDstNoise, 30}, {kSrcLfo1, kDstPitch, 0.1f}});
    program("KEYS Funk Snap",
            {{kOutput, 4}, {kTable1, tbl::Pulse}, {kPos1, 65}, {kCutoff, 800}, {kResonance, 30}, {kFilterType, kLp12},
             {kEnvAmt, 45}, {kKeyTrack, 60}, {kVelFilter, 60}, {kFDecay, 450}, {kAttack, 1.5f}, {kDecay, 900},
             {kSustain, 25}, {kRelease, 70}, {kVelSens, 60}});
    program("KEYS Harpsi Pluck",
            {{kOutput, 3.5f}, {kTable1, tbl::Pulse}, {kPos1, 80}, {kCoarse2, 12}, {kLevel2, 40}, {kCutoff, 2500},
             {kFilterType, kLp12}, {kEnvAmt, 30}, {kKeyTrack, 60}, {kFDecay, 700}, {kAttack, 1.5f}, {kDecay, 2200},
             {kSustain, 0}, {kRelease, 300}, {kVelSens, 15}});
    program("KEYS Synth Brass",
            {{kOutput, -0.5f}, {kLevel1, 65}, {kFine2, -9}, {kLevel2, 60}, {kUnison, 2}, {kDetune, 10}, {kCutoff, 600},
             {kResonance, 12}, {kDrive, 20}, {kEnvAmt, 38}, {kKeyTrack, 50}, {kVelFilter, 45}, {kFAttack, 70},
             {kFDecay, 700}, {kFSustain, 55}, {kFRelease, 300}, {kAttack, 20}, {kRelease, 260}},
            {{kSrcWheel, kDstCutoff, 25}});
    program("KEYS Rave Stab",
            {{kOutput, 5}, {kLevel1, 65}, {kCoarse2, 7}, {kLevel2, 55}, {kUnison, 3}, {kDetune, 22}, {kWidth, 100},
             {kCutoff, 2400}, {kResonance, 20}, {kFilterType, kLp12}, {kEnvAmt, 35}, {kKeyTrack, 40}, {kFDecay, 500},
             {kAttack, 0.5f}, {kDecay, 900}, {kSustain, 0}, {kRelease, 220}});
    program("KEYS Reed Piano",
            {{kOutput, 1.5f}, {kPos1, 32}, {kCutoff, 3200}, {kFilterType, kLp12}, {kDrive, 45}, {kKeyTrack, 40},
             {kAttack, 1}, {kDecay, 2600}, {kSustain, 0}, {kRelease, 250}, {kVelSens, 60}, {kLfo2Rate, 5},
             {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo2, kDstAmp, 18}, {kSrcVelocity, kDstCutoff, 15}});
    program("KEYS Glass Keys",
            {{kOutput, 2.5f}, {kTable1, tbl::Glass}, {kPos1, 15}, {kPos2, 0}, {kCoarse2, 12}, {kLevel2, 40},
             {kDrift, 10}, {kCutoff, 5000}, {kFilterType, kLp12}, {kKeyTrack, 40}, {kAttack, 1}, {kDecay, 2200},
             {kSustain, 30}, {kRelease, 600}, {kVelSens, 55}, {kModAttack, 0.5f}, {kModDecay, 500}, {kModRelease, 300}},
            {{kSrcVelocity, kDstPos1, 25}, {kSrcModEnv, kDstPos1, 20}});
    program("KEYS Soft Poly",
            {{kOutput, -1.5f}, {kPos1, 22}, {kPos2, 50}, {kFine2, 6}, {kLevel2, 45}, {kCutoff, 1500},
             {kFilterType, kLp12}, {kEnvAmt, 20}, {kKeyTrack, 50}, {kVelFilter, 50}, {kFDecay, 900}, {kFSustain, 30},
             {kAttack, 8}, {kDecay, 1500}, {kSustain, 60}, {kRelease, 600}, {kLfo2Rate, 0.5f}},
            {{kSrcLfo2, kDstPitch, 0.1f}});
    program("KEYS FM Keys",
            {{kOutput, -1}, {kTable1, tbl::FM}, {kPos1, 15}, {kPos2, 0}, {kLevel2, 45}, {kFm32, 18}, {kCutoff, 7000},
             {kFilterType, kLp12}, {kKeyTrack, 30}, {kAttack, 1}, {kDecay, 2000}, {kSustain, 20}, {kRelease, 400},
             {kVelSens, 55}, {kModAttack, 0.5f}, {kModDecay, 900}, {kModRelease, 400}},
            {{kSrcModEnv, kDstPos1, 35}, {kSrcVelocity, kDstPos1, 15}});
    program("KEYS Vocal Keys",
            {{kOutput, 1.5f}, {kTable1, tbl::Choir}, {kPos1, 55}, {kPos2, 10}, {kLevel2, 40}, {kCutoff, 4000},
             {kFilterType, kLp12}, {kAttack, 4}, {kDecay, 1800}, {kSustain, 40}, {kRelease, 700}, {kVelSens, 45},
             {kModAttack, 0.5f}, {kModDecay, 400}, {kModRelease, 200}},
            {{kSrcModEnv, kDstPos1, -30}});
    program("KEYS Reso Poly",
            {{kOutput, 4}, {kTable1, tbl::Reso}, {kPos1, 45}, {kPos2, 30}, {kLevel2, 40}, {kUnison, 2}, {kDetune, 12},
             {kCutoff, 3500}, {kFilterType, kLp12}, {kKeyTrack, 40}, {kAttack, 3}, {kDecay, 1600}, {kSustain, 50},
             {kRelease, 500}},
            {{kSrcVelocity, kDstPos1, 30}, {kSrcKey, kDstPos1, 20}});
    program("KEYS Mirror Keys",
            {{kOutput, 3.5f}, {kPos1, 20}, {kWarp1, 20}, {kWMode1, kMirror}, {kCutoff, 4000}, {kFilterType, kLp12},
             {kAttack, 1}, {kDecay, 1500}, {kSustain, 40}, {kRelease, 400}, {kVelSens, 55}, {kModAttack, 0.5f},
             {kModDecay, 350}, {kModRelease, 200}},
            {{kSrcVelocity, kDstWarp1, 35}, {kSrcModEnv, kDstWarp1, 20}});

    program("PLK Glass Pluck",
            {{kOutput, 5}, {kPos1, 62}, {kTable2, tbl::Pulse}, {kPos2, 30}, {kCoarse2, 12}, {kLevel2, 35},
             {kCoarse3, -12}, {kUnison, 2}, {kDetune, 8}, {kWidth, 60}, {kDrift, 10}, {kCutoff, 700}, {kResonance, 30},
             {kDrive, 15}, {kEnvAmt, 55}, {kKeyTrack, 60}, {kVelFilter, 50}, {kFAttack, 0.5f}, {kFDecay, 320},
             {kFRelease, 300}, {kAttack, 0.5f}, {kDecay, 900}, {kSustain, 0}, {kRelease, 350}, {kVelSens, 60},
             {kModAttack, 0.5f}, {kModDecay, 260}, {kModRelease, 200}},
            {{kSrcModEnv, kDstPos1, -35}, {kSrcVelocity, kDstPos2, 40}, {kSrcWheel, kDstCutoff, 40}});
    program("PLK Nylon Pick",
            {{kOutput, 7}, {kTable1, tbl::Additive}, {kPos1, 40}, {kCutoff, 900}, {kFilterType, kLp12}, {kEnvAmt, 40},
             {kKeyTrack, 70}, {kVelFilter, 50}, {kFDecay, 600}, {kAttack, 0.5f}, {kDecay, 2400}, {kSustain, 0},
             {kRelease, 400}, {kVelSens, 55}});
    program("PLK Pizz Strings",
            {{kOutput, 9}, {kUnison, 2}, {kDetune, 12}, {kWidth, 80}, {kCutoff, 1000}, {kFilterType, kLp12},
             {kEnvAmt, 40}, {kKeyTrack, 60}, {kFDecay, 350}, {kAttack, 0.5f}, {kDecay, 700}, {kSustain, 0},
             {kRelease, 280}, {kVelSens, 50}});
    program("PLK Harp Strum",
            {{kOutput, 1.5f}, {kPos1, 15}, {kTable2, tbl::Glass}, {kPos2, 10}, {kCoarse2, 12}, {kLevel2, 35},
             {kCutoff, 3000}, {kFilterType, kLp12}, {kEnvAmt, 20}, {kKeyTrack, 50}, {kFDecay, 600}, {kAttack, 0.5f},
             {kDecay, 3000}, {kSustain, 0}, {kRelease, 1500}, {kVelSens, 45}});
    program("PLK Koto Bend",
            {{kOutput, 7}, {kTable1, tbl::Comb}, {kPos1, 35}, {kCutoff, 2000}, {kFilterType, kLp12}, {kEnvAmt, 30},
             {kKeyTrack, 60}, {kFDecay, 300}, {kAttack, 0.5f}, {kDecay, 2000}, {kSustain, 0}, {kRelease, 500},
             {kModAttack, 0.5f}, {kModDecay, 150}, {kModRelease, 100}},
            {{kSrcModEnv, kDstPitch, -1.2f}, {kSrcWheel, kDstPitch, 8}});
    program("PLK House Pluck",
            {{kOutput, 4}, {kLevel1, 65}, {kFine2, 10}, {kLevel2, 60}, {kUnison, 2}, {kDetune, 14}, {kWidth, 90},
             {kCutoff, 400}, {kResonance, 28}, {kEnvAmt, 55}, {kKeyTrack, 40}, {kVelFilter, 40}, {kFDecay, 400},
             {kAttack, 0.5f}, {kDecay, 900}, {kSustain, 0}, {kRelease, 300}});
    program("PLK Byte Pluck",
            {{kOutput, 7.5f}, {kTable1, tbl::Digital}, {kPos1, 60}, {kWarp1, 25}, {kWMode1, kCrush}, {kCutoff, 1800},
             {kFilterType, kLp12}, {kEnvAmt, 35}, {kFDecay, 350}, {kAttack, 1.5f}, {kDecay, 900}, {kSustain, 0},
             {kRelease, 200}, {kModAttack, 0.5f}, {kModDecay, 400}, {kModRelease, 100}},
            {{kSrcModEnv, kDstWarp1, 40}});
    program("PLK Fold Snap",
            {{kOutput, 4.5f}, {kTable1, tbl::Fold}, {kPos1, 10}, {kCutoff, 5000}, {kFilterType, kLp12}, {kAttack, 0.5f},
             {kDecay, 1100}, {kSustain, 0}, {kRelease, 250}, {kVelSens, 50}, {kModAttack, 0.5f}, {kModDecay, 300},
             {kModRelease, 100}},
            {{kSrcModEnv, kDstPos1, 55}, {kSrcVelocity, kDstPos1, 20}});
    program("PLK Reso Ping",
            {{kOutput, 9}, {kTable1, tbl::Reso}, {kPos1, 20}, {kCutoff, 8000}, {kFilterType, kLp12}, {kAttack, 0.5f},
             {kDecay, 1400}, {kSustain, 0}, {kRelease, 350}, {kModAttack, 0.5f}, {kModDecay, 500}, {kModRelease, 200}},
            {{kSrcModEnv, kDstPos1, 60}});
    program("PLK Sync Zap",
            {{kOutput, 6}, {kTable1, tbl::HardSync}, {kPos1, 5}, {kUnison, 2}, {kDetune, 10}, {kCutoff, 6000},
             {kFilterType, kLp12}, {kAttack, 0.5f}, {kDecay, 900}, {kSustain, 0}, {kRelease, 200}, {kModAttack, 0.5f},
             {kModDecay, 350}, {kModRelease, 100}},
            {{kSrcModEnv, kDstPos1, 70}});
    program("PLK Noise Pick",
            {{kOutput, 3}, {kPos1, 45}, {kNoiseColor, 50}, {kCutoff, 2500}, {kFilterType, kLp12}, {kKeyTrack, 50},
             {kAttack, 0.5f}, {kDecay, 1200}, {kSustain, 0}, {kRelease, 300}, {kModAttack, 0.5f}, {kModDecay, 80},
             {kModRelease, 40}},
            {{kSrcModEnv, kDstNoise, 50}, {kSrcModEnv, kDstCutoff, 20}});
    program("PLK Phase Drop",
            {{kOutput, 3.5f}, {kTable1, tbl::PhaseDst}, {kPos1, 70}, {kCutoff, 4000}, {kFilterType, kLp12},
             {kAttack, 0.5f}, {kDecay, 1000}, {kSustain, 0}, {kRelease, 260}, {kModAttack, 0.5f}, {kModDecay, 400},
             {kModRelease, 150}},
            {{kSrcModEnv, kDstPos1, -50}, {kSrcModEnv, kDstPitch, 1}});
    program("PLK Vowel Plink",
            {{kOutput, 8.5f}, {kTable1, tbl::Vowel}, {kPos1, 70}, {kCutoff, 3000}, {kFilterType, kLp12},
             {kKeyTrack, 40}, {kAttack, 0.5f}, {kDecay, 900}, {kSustain, 0}, {kRelease, 220}, {kModAttack, 0.5f},
             {kModDecay, 450}, {kModRelease, 100}},
            {{kSrcModEnv, kDstPos1, -60}});
    program("PLK Ring Pluck",
            {{kOutput, 8.5f}, {kLevel1, 100}, {kCoarse3, 12}, {kFine3, 30}, {kRing, 50}, {kCutoff, 3500},
             {kFilterType, kLp12}, {kAttack, 0.5f}, {kDecay, 1300}, {kSustain, 0}, {kRelease, 300},
             {kVoiceMode, kPoly2}});

    program("BELL Digi Bells",
            {{kOutput, 4}, {kTable1, tbl::Bell}, {kPos1, 35}, {kLevel1, 70}, {kPan1, -20}, {kTable2, tbl::Glass},
             {kPos2, 30}, {kCoarse2, 19}, {kLevel2, 30}, {kPan2, 25}, {kCoarse3, 12}, {kDetune, 0}, {kWidth, 0},
             {kDrift, 5}, {kFm31, 15}, {kCutoff, 9000}, {kResonance, 5}, {kFilterType, kLp12}, {kEnvAmt, 10},
             {kKeyTrack, 50}, {kVelFilter, 40}, {kFAttack, 0.5f}, {kFDecay, 1500}, {kFRelease, 1500}, {kAttack, 0.5f},
             {kDecay, 2600}, {kSustain, 0}, {kRelease, 1800}, {kVelSens, 55}, {kModAttack, 0.5f}, {kModDecay, 500},
             {kModRelease, 500}},
            {{kSrcModEnv, kDstFm31, 35}, {kSrcVelocity, kDstPos1, 30}, {kSrcRandom, kDstPos2, 30}});
    program("BELL Tower",
            {{kOutput, 3}, {kTable1, tbl::Bell}, {kPos1, 70}, {kTable2, tbl::Bell}, {kPos2, 20}, {kCoarse2, -12},
             {kFine2, -8}, {kLevel2, 35}, {kCutoff, 7000}, {kFilterType, kLp12}, {kAttack, 0.5f}, {kDecay, 6000},
             {kSustain, 0}, {kRelease, 4000}, {kVelSens, 50}},
            {{kSrcModEnv, kDstPos1, 15}});
    program("BELL Glass Bowl",
            {{kOutput, 0.5f}, {kTable1, tbl::Glass}, {kPos1, 50}, {kPos2, 0}, {kCoarse2, 12}, {kFine2, 4},
             {kLevel2, 45}, {kCutoff, 6000}, {kFilterType, kLp12}, {kAttack, 80}, {kDecay, 4000}, {kSustain, 30},
             {kRelease, 3000}, {kLfo1Rate, 3.5f}},
            {{kSrcLfo1, kDstAmp, 12}, {kSrcLfo2, kDstPos1, 10}});
    program("BELL FM Chime",
            {{kOutput, -0.5f}, {kPos1, 0}, {kPos2, 0}, {kCoarse2, 12}, {kLevel2, 35}, {kCoarse3, 19}, {kFine3, 25},
             {kFm31, 10}, {kFm32, 12}, {kCutoff, 10000}, {kAttack, 0.5f}, {kDecay, 3000}, {kSustain, 0},
             {kRelease, 2000}, {kVelSens, 50}, {kModAttack, 0.5f}, {kModDecay, 1500}, {kModRelease, 800}},
            {{kSrcModEnv, kDstFm31, 25}, {kSrcVelocity, kDstFm31, 10}});
    program("BELL Gong Ring",
            {{kOutput, 3.5f}, {kPos1, 0}, {kCoarse1, -12}, {kPos2, 0}, {kCoarse2, 7}, {kFine2, -20}, {kLevel2, 30},
             {kCoarse3, 5}, {kFine3, 35}, {kRing, 65}, {kCutoff, 3500}, {kFilterType, kLp12}, {kAttack, 3},
             {kDecay, 7000}, {kSustain, 0}, {kRelease, 5000}, {kLfo1Rate, 1.7f}},
            {{kSrcLfo1, kDstAmp, 8}});
    program("BELL Wood Mallet",
            {{kOutput, 3.5f}, {kPos1, 0}, {kPos2, 0}, {kCoarse2, 24}, {kCutoff, 4000}, {kFilterType, kLp12},
             {kKeyTrack, 40}, {kAttack, 0.5f}, {kDecay, 1000}, {kSustain, 0}, {kRelease, 200}, {kVelSens, 55},
             {kModAttack, 0.5f}, {kModDecay, 150}, {kModRelease, 60}},
            {{kSrcModEnv, kDstLevel2, 35}, {kSrcModEnv, kDstNoise, 10}});
    program("BELL Vibes Trem",
            {{kOutput, -1}, {kPos1, 0}, {kPos2, 0}, {kCoarse2, 24}, {kLevel2, 20}, {kCutoff, 6000},
             {kFilterType, kLp12}, {kAttack, 0.5f}, {kDecay, 4000}, {kSustain, 0}, {kRelease, 1500}, {kVelSens, 50},
             {kLfo2Rate, 4.5f}, {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo2, kDstAmp, 25}});
    program("BELL Kalimba",
            {{kOutput, 5.5f}, {kTable1, tbl::Glass}, {kPos1, 0}, {kPos2, 0}, {kCoarse2, 12}, {kCutoff, 5000},
             {kFilterType, kLp12}, {kAttack, 1.5f}, {kDecay, 1800}, {kSustain, 0}, {kRelease, 600}, {kVelSens, 55},
             {kModAttack, 0.5f}, {kModDecay, 150}},
            {{kSrcModEnv, kDstLevel2, 40}});
    program("BELL Music Box",
            {{kOutput, 4}, {kTable1, tbl::Glass}, {kPos1, 70}, {kCoarse1, 12}, {kPos2, 0}, {kCoarse2, 24},
             {kLevel2, 30}, {kCutoff, 9000}, {kFilterType, kLp12}, {kAttack, 0.5f}, {kDecay, 1800}, {kSustain, 0},
             {kRelease, 1200}, {kVelSens, 35}},
            {{kSrcRandom, kDstPitch, 0.1f}});
    program("BELL Comb Chimes",
            {{kOutput, 7}, {kTable1, tbl::Comb}, {kPos1, 80}, {kCoarse1, 12}, {kUnison, 2}, {kDetune, 8}, {kWidth, 100},
             {kCutoff, 400}, {kFilterType, kHp}, {kAttack, 0.5f}, {kDecay, 3500}, {kSustain, 0}, {kRelease, 3000}},
            {{kSrcRandom, kDstPos1, 15}, {kSrcLfo2, kDstPan, 30}});
    program("BELL Steel Pan",
            {{kOutput, -1.5f}, {kPos1, 0}, {kPos2, 0}, {kCoarse2, 12}, {kFine2, 6}, {kLevel2, 45}, {kCoarse3, 19},
             {kFm31, 6}, {kCutoff, 5000}, {kFilterType, kLp12}, {kAttack, 0.5f}, {kDecay, 1600}, {kSustain, 0},
             {kRelease, 700}, {kModAttack, 0.5f}, {kModDecay, 300}},
            {{kSrcModEnv, kDstFm31, 15}, {kSrcModEnv, kDstPitch, 0.5f}});

    program("SEQ Trance Gate",
            {{kOutput, -3.5f}, {kLevel1, 65}, {kFine2, 8}, {kLevel2, 55}, {kUnison, 3}, {kDetune, 22}, {kWidth, 100},
             {kCutoff, 3500}, {kResonance, 15}, {kFilterType, kLp12}, {kAttack, 5}, {kRelease, 400}, {kLfo2Sync, 1},
             {kLfo2Div, d16}, {kLfo2Shape, Lfo::Square}},
            {{kSrcLfo2, kDstAmp, 100}});
    program("SEQ Dub Wobble",
            {{kOutput, 4.5f}, {kPos1, 80}, {kCoarse1, -12}, {kSubLevel, 40}, {kCutoff, 400}, {kResonance, 45},
             {kDrive, 35}, {kKeyTrack, 30}, {kRelease, 120}, {kVoiceMode, kMono}, {kLfo2Sync, 1}, {kLfo2Div, d4T},
             {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo2, kDstCutoff, 40}, {kSrcWheel, kDstRes, 30}});
    program("SEQ Random Filter",
            {{kOutput, -4}, {kPos1, 70}, {kPos2, 0}, {kCoarse2, 12}, {kLevel2, 50}, {kCutoff, 900}, {kResonance, 55},
             {kFilterType, kLp12}, {kKeyTrack, 40}, {kRelease, 300}, {kLfo2Sync, 1}, {kLfo2Div, d16},
             {kLfo2Shape, Lfo::SampleHold}},
            {{kSrcLfo2, kDstCutoff, 30}});
    program("SEQ PWM Pulse",
            {{kOutput, 3}, {kTable1, tbl::Pulse}, {kPos1, 45}, {kCutoff, 2200}, {kResonance, 25}, {kFilterType, kLp12},
             {kEnvAmt, 30}, {kFDecay, 300}, {kAttack, 1.5f}, {kDecay, 300}, {kSustain, 40}, {kRelease, 200},
             {kLfo1Sync, 1}, {kLfo1Div, d16}, {kLfo1Shape, Lfo::Saw}},
            {{kSrcLfo1, kDstPos1, 40}});
    program("SEQ Vowel Chop",
            {{kTable1, tbl::Vowel}, {kPos1, 40}, {kTable2, tbl::Vowel}, {kPos2, 40}, {kCoarse2, -12}, {kLevel2, 40},
             {kCutoff, 5000}, {kFilterType, kLp12}, {kRelease, 250}, {kLfo2Sync, 1}, {kLfo2Div, d8},
             {kLfo2Shape, Lfo::Square}},
            {{kSrcLfo2, kDstPosAll, 35}, {kSrcLfo2, kDstAmp, 30}});
    program("SEQ Sync Steps",
            {{kOutput, -0.5f}, {kTable1, tbl::HardSync}, {kPos1, 40}, {kCutoff, 4000}, {kResonance, 15},
             {kFilterType, kLp12}, {kDrive, 30}, {kAttack, 1}, {kRelease, 250}, {kLfo2Sync, 1}, {kLfo2Div, d8},
             {kLfo2Shape, Lfo::SampleHold}},
            {{kSrcLfo2, kDstPos1, 40}});
    program("SEQ Tremolo Keys",
            {{kOutput, -1.5f}, {kTable1, tbl::Organ}, {kPos1, 20}, {kPos2, 30}, {kLevel2, 40}, {kCutoff, 3000},
             {kFilterType, kLp12}, {kDecay, 2500}, {kSustain, 50}, {kRelease, 500}, {kLfo2Sync, 1}, {kLfo2Div, d8},
             {kLfo2Shape, Lfo::Triangle}},
            {{kSrcLfo2, kDstAmp, 40}, {kSrcLfo2, kDstPan, 40}});
    program("SEQ Glitch Bits",
            {{kOutput, 4.5f}, {kTable1, tbl::Digital}, {kPos1, 30}, {kWarp1, 30}, {kWMode1, kCrush}, {kCutoff, 6000},
             {kFilterType, kLp12}, {kAttack, 1}, {kRelease, 150}, {kVoiceMode, kMono}, {kLfo1Sync, 1}, {kLfo1Div, d32},
             {kLfo1Shape, Lfo::SampleHold}},
            {{kSrcLfo1, kDstPos1, 30}, {kSrcLfo1, kDstWarp1, 25}, {kSrcJitter, kDstPitch, 0.3f}});
    program("SEQ Pump Pad",
            {{kOutput, -2.5f}, {kPos2, 30}, {kCoarse2, 12}, {kLevel2, 45}, {kUnison, 3}, {kDetune, 18}, {kWidth, 100},
             {kCutoff, 2800}, {kFilterType, kLp12}, {kAttack, 30}, {kRelease, 600}, {kLfo2Sync, 1}, {kLfo2Div, d4},
             {kLfo2Shape, Lfo::Saw}},
            {{kSrcLfo2, kDstAmp, 60}, {kSrcLfo2, kDstCutoff, 8}});
    program("SEQ Comb Sweep",
            {{kOutput, 2}, {kTable1, tbl::Comb}, {kPos1, 50}, {kUnison, 2}, {kDetune, 12}, {kCutoff, 5000},
             {kFilterType, kLp12}, {kAttack, 5}, {kRelease, 400}, {kLfo2Sync, 1}, {kLfo2Div, d1},
             {kLfo2Shape, Lfo::Triangle}},
            {{kSrcLfo2, kDstPos1, 45}});
    program("SEQ Pan Ping",
            {{kOutput, 7}, {kTable1, tbl::Glass}, {kPos1, 25}, {kPos2, 20}, {kLevel2, 50}, {kCutoff, 6000},
             {kFilterType, kLp12}, {kAttack, 1.5f}, {kDecay, 1200}, {kSustain, 0}, {kRelease, 350}, {kLfo2Sync, 1},
             {kLfo2Div, d8}, {kLfo2Shape, Lfo::Square}},
            {{kSrcLfo2, kDstPan, 70}, {kSrcRandom, kDstPos1, 30}});
    program("SEQ Crush Pulse",
            {{kOutput, -2}, {kPos1, 85}, {kWarp1, 40}, {kWMode1, kCrush}, {kSubLevel, 30}, {kCutoff, 2000},
             {kResonance, 30}, {kAttack, 1}, {kRelease, 200}, {kLfo1Sync, 1}, {kLfo1Div, d16},
             {kLfo1Shape, Lfo::Square}, {kLfo2Sync, 1}, {kLfo2Div, d16T}, {kLfo2Shape, Lfo::SampleHold}},
            {{kSrcLfo1, kDstCutoff, 25}, {kSrcLfo2, kDstWarp1, 30}});

    program("FX Wind Tunnel",
            {{kOutput, 5}, {kTable1, tbl::Grit}, {kLevel1, 15}, {kPos2, 0}, {kCoarse3, -12}, {kDetune, 0}, {kWidth, 0},
             {kNoise, 100}, {kCutoff, 900}, {kResonance, 55}, {kFilterType, kLp12}, {kDrive, 10}, {kEnvAmt, 15},
             {kKeyTrack, 50}, {kVelFilter, 10}, {kFAttack, 1500}, {kFDecay, 4000}, {kFSustain, 60}, {kFRelease, 2500},
             {kAttack, 700}, {kDecay, 3000}, {kSustain, 90}, {kRelease, 2500}, {kVelSens, 20}, {kLfo1Rate, 0.4f},
             {kLfo1Shape, Lfo::Drift}, {kLfo2Rate, 0.11f}, {kLfo2Shape, Lfo::Drift}},
            {{kSrcNoise, kDstCutoff, 10}, {kSrcLfo2, kDstCutoff, 50}, {kSrcLfo1, kDstCutoff, 15},
             {kSrcLfo2, kDstPan, 35}, {kSrcWheel, kDstRes, 30}});
    program("FX Riser Up",
            {{kOutput, -1.5f}, {kTable1, tbl::HardSync}, {kPos1, 20}, {kUnison, 3}, {kDetune, 30}, {kWidth, 100},
             {kNoise, 40}, {kNoiseColor, 40}, {kCutoff, 400}, {kResonance, 20}, {kFilterType, kLp12}, {kAttack, 2500},
             {kRelease, 1500}, {kModAttack, 4000}, {kModDecay, 1000}, {kModSustain, 100}, {kModRelease, 1500}},
            {{kSrcModEnv, kDstPitch, 50}, {kSrcModEnv, kDstCutoff, 80}, {kSrcModEnv, kDstPos1, 60}});
    program("FX Fall Down",
            {{kOutput, 4}, {kUnison, 3}, {kDetune, 25}, {kWidth, 100}, {kNoise, 20}, {kCutoff, 6000},
             {kFilterType, kLp12}, {kAttack, 5}, {kDecay, 4500}, {kSustain, 0}, {kRelease, 800}, {kModAttack, 4000},
             {kModSustain, 100}, {kModRelease, 1000}},
            {{kSrcModEnv, kDstPitch, -100}, {kSrcModEnv, kDstCutoff, -50}});
    program("FX Laser Zap",
            {{kOutput, 4.5f}, {kPos1, 85}, {kCoarse3, 7}, {kFm31, 20}, {kCutoff, 8000}, {kAttack, 0.5f}, {kDecay, 600},
             {kSustain, 0}, {kRelease, 150}, {kModAttack, 0.5f}, {kModDecay, 350}, {kModRelease, 100}},
            {{kSrcModEnv, kDstPitch, 100}, {kSrcModEnv, kDstFm31, 30}});
    program("FX Robot Talk",
            {{kOutput, 9.5f}, {kTable1, tbl::Vowel}, {kPos1, 50}, {kLevel1, 100}, {kCoarse3, 12}, {kRing, 40},
             {kOsc3Key, 0}, {kCutoff, 5000}, {kFilterType, kLp12}, {kRelease, 150}, {kVoiceMode, kMono}, {kLfo1Rate, 7},
             {kLfo1Shape, Lfo::SampleHold}},
            {{kSrcLfo1, kDstPos1, 45}, {kSrcJitter, kDstPitch, 1}});
    program("FX Surf Wash",
            {{kOutput, 4}, {kLevel1, 0}, {kNoise, 70}, {kNoiseColor, -20}, {kCutoff, 1200}, {kResonance, 10},
             {kFilterType, kLp12}, {kAttack, 1500}, {kRelease, 3000}, {kLfo2Rate, 0.09f}, {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo2, kDstCutoff, 35}, {kSrcLfo2, kDstAmp, 40}, {kSrcWander, kDstPan, 40}});
    program("FX Deep Drone",
            {{kOutput, 1.5f}, {kTable1, tbl::Comb}, {kPos1, 20}, {kCoarse1, -12}, {kTable3, tbl::Reso}, {kPos3, 40},
             {kCoarse3, 12}, {kLevel3, 50}, {kUnison, 2}, {kDetune, 10}, {kDrift, 40}, {kFm31, 5}, {kOsc3Key, 0},
             {kCutoff, 700}, {kResonance, 25}, {kAttack, 2000}, {kRelease, 4000}},
            {{kSrcWander, kDstPos1, 25}, {kSrcWander, kDstCutoff, 10}, {kSrcLfo2, kDstPos3, 30}});
    program("FX Alien Chimes",
            {{kOutput, 7.5f}, {kTable1, tbl::Bell}, {kPos1, 85}, {kCoarse3, 11}, {kFine3, 40}, {kRing, 40},
             {kCutoff, 9000}, {kFilterType, kLp12}, {kAttack, 0.5f}, {kDecay, 2500}, {kSustain, 0}, {kRelease, 2500}},
            {{kSrcRandom, kDstPos1, 40}, {kSrcLfo2, kDstPan, 50}});
    program("FX Static Field",
            {{kOutput, 9}, {kTable1, tbl::Grit}, {kPos1, 90}, {kLevel1, 80}, {kNoise, 50}, {kNoiseColor, 60},
             {kCutoff, 2500}, {kResonance, 25}, {kFilterType, kBp}, {kAttack, 300}, {kRelease, 1200}},
            {{kSrcJitter, kDstCutoff, 30}, {kSrcGrit, kDstAmp, 40}});
    program("FX Siren",
            {{kOutput, 7}, {kPos1, 20}, {kCutoff, 5000}, {kFilterType, kLp12}, {kAttack, 50}, {kRelease, 600},
             {kVoiceMode, kMono}, {kLfo1Rate, 0.45f}, {kLfo1Shape, Lfo::Triangle}},
            {{kSrcLfo1, kDstPitch, 25}});
    program("FX Space Pulse",
            {{kOutput, -7}, {kTable1, tbl::FM}, {kPos1, 60}, {kCutoff, 1500}, {kResonance, 45}, {kAttack, 10},
             {kRelease, 1500}, {kLfo1Sync, 1}, {kLfo1Div, d8}, {kLfo1Shape, Lfo::Square}, {kLfo2Rate, 0.07f},
             {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo1, kDstAmp, 45}, {kSrcLfo2, kDstCutoff, 30}, {kSrcLfo2, kDstPos1, 30}});
    program("FX Thunder Roll",
            {{kOutput, 8}, {kLevel1, 0}, {kNoise, 100}, {kNoiseColor, -80}, {kCutoff, 250}, {kResonance, 15},
             {kDrive, 55}, {kAttack, 400}, {kDecay, 5000}, {kSustain, 0}, {kRelease, 3000}},
            {{kSrcGrit, kDstAmp, 60}, {kSrcWander, kDstCutoff, 25}, {kSrcVelocity, kDstCutoff, 20}});
    program("FX Computer Bleeps",
            {{kOutput, 3.5f}, {kTable1, tbl::Pulse}, {kPos1, 0}, {kCutoff, 7000}, {kFilterType, kLp12}, {kAttack, 1},
             {kRelease, 80}, {kVoiceMode, kMono}, {kLfo1Rate, 11}, {kLfo1Shape, Lfo::SampleHold}},
            {{kSrcLfo1, kDstPitch, 25}});
    program("FX Dive Bomb",
            {{kOutput, 6.5f}, {kWarp1, 30}, {kWMode1, kSync}, {kCutoff, 4000}, {kResonance, 20}, {kDrive, 50},
             {kRelease, 400}, {kVoiceMode, kMono}, {kGlide, 600}, {kBendRange, 12}},
            {{kSrcWheel, kDstPitch, -100}, {kSrcModEnv, kDstWarp1, 40}});
    program("FX Shimmer Air",
            {{kOutput, 4}, {kTable1, tbl::Glass}, {kPos1, 40}, {kCoarse1, 12}, {kUnison, 3}, {kDetune, 14},
             {kWidth, 100}, {kDrift, 40}, {kNoise, 12}, {kNoiseColor, 50}, {kCutoff, 600}, {kFilterType, kHp},
             {kAttack, 1500}, {kRelease, 3500}},
            {{kSrcWander, kDstPos1, 30}, {kSrcJitter, kDstPan, 30}});
    program("FX Bowed Metal",
            {{kOutput, 9}, {kTable1, tbl::Bell}, {kPos1, 50}, {kTable2, tbl::Comb}, {kPos2, 60}, {kFine2, 12},
             {kLevel2, 40}, {kNoise, 8}, {kCutoff, 1800}, {kResonance, 35}, {kFilterType, kBp}, {kKeyTrack, 80},
             {kAttack, 900}, {kRelease, 2500}},
            {{kSrcGrit, kDstPos1, 6}, {kSrcLfo1, kDstCutoff, 4}});
    program("FX Ghost Voices",
            {{kOutput, 3.5f}, {kTable1, tbl::Choir}, {kPos1, 30}, {kLevel1, 60}, {kTable2, tbl::Vowel}, {kPos2, 70},
             {kCoarse2, 12}, {kLevel2, 45}, {kUnison, 2}, {kDetune, 30}, {kDrift, 60}, {kCutoff, 3000},
             {kFilterType, kLp12}, {kAttack, 1200}, {kRelease, 3000}},
            {{kSrcWander, kDstPosAll, 35}, {kSrcWander, kDstPitch, 1.2f}, {kSrcLfo2, kDstPan, 40}});
    program("FX Warp Engine",
            {{kCoarse1, -12}, {kWarp1, 50}, {kWMode1, kSync}, {kFm31, 15}, {kOsc3Key, 0}, {kCutoff, 1200},
             {kResonance, 35}, {kDrive, 40}, {kAttack, 800}, {kRelease, 2500}, {kLfo2Rate, 0.06f},
             {kLfo2Shape, Lfo::Sine}},
            {{kSrcLfo2, kDstWarp1, 40}, {kSrcLfo2, kDstCutoff, 20}});
}

MPC_PLUGIN_ENTRY(Strata)
