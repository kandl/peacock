// mirage_engine.h - Mirage's voices: voice cards on the shared analog core, their modulation,
// and the instability (Drift, Vintage, Wobble).
//
// SPDX-License-Identifier: MIT
//
// The engine knows nothing about MIDI or parameters. The plugin hands it a Settings snapshot
// once per block and tells it which voice to start, release or kill; the engine renders.
//
// Data shape. A note is a voice (8, peacock::Voices<8> picks them). A voice plays on 1 to 4
// voice cards (Unison), the way an old poly stacks its cards on one key. A card is one lane:
// two oscillators, a sub, noise, the one-pole high pass, a Ladder or SVF filter, two
// envelopes and a VCA with its own pan. 32 lanes in four banks of eight; a bank runs (all eight
// lanes in one f8 vector) while any of its lanes sounds, so the cost is the number of busy banks.
// New cards fill the lowest banks, round-robin inside them, so successive notes land on
// different cards.
//
// Each card keeps its own character for good (Vintage): a tuning offset, a cutoff offset, an
// envelope speed and a pulse width offset, drawn once from its lane number. Each oscillator of
// each card wanders on its own (Drift, the core's Drift<T>). Wobble is one tape for all cards:
// wow (a periodic sweep with a slowly wandering depth) and flutter (a fast irregular wander).
//
// Cost model. A bank costs about the same whatever plays in it, and bankCost() estimates that
// cost from what the settings switch on (fitted to the render harness: Unison 2 minus Unison 1,
// eight notes, per feature). setBankCap() takes how many banks the budget allows. A new note
// gets min(Unison, 8 x banks / notes) cards, and when a bank would be needed past the cap the
// voices with the most cards give up the one in the highest bank (a 40 ms fade): copies go
// before voices.
// A voice's cards are scaled by 1 / sqrt(cards), gliding over 40 ms when it gains or loses one,
// so its loudness holds.
//
// Rates:
//   control  every 16 samples (a chunk): envelopes, LFOs, glide, drift, wobble, the matrix and
//            every value they produce (oscillator increments, pulse widths, levels, cutoff,
//            resonance, VCA and pan). Each is a target the audio loop ramps to linearly.
//   audio    every sample, a bank at a time: oscillators, sub, noise, high pass, filter, VCA.
//            Poly Mod's Osc 2 source and the matrix's Noise into Pitch and Cutoff are per sample.

#ifndef MIRAGE_ENGINE_H
#define MIRAGE_ENGINE_H

#include "mirage_dsp.h"

#include <cmath>
#include <cstdint>

namespace mirage {

using namespace peacock::analog;

enum Source { kSrcOff = 0, kSrcLfo1, kSrcLfo2, kSrcFEnv, kSrcAEnv, kSrcVelocity, kSrcKey, kSrcWheel, kSrcPressure,
              kSrcRandom, kSrcNoise, kSrcWander, kSrcJitter, kNumSources };
enum Dest { kDstPitch = 0, kDstPitch2, kDstPw1, kDstPw2, kDstSub, kDstNoise, kDstCutoff, kDstReso, kDstMorph,
            kDstPolyMod, kDstDrift, kDstPan, kDstAmp, kDstLfo1Rate, kDstLfo2Rate, kNumDests };
enum FilterType { kLp24 = 0, kLp12, kSvf, kNumFilterTypes };
enum { kSlots = 8, kVoices = 8, kBanks = 4, kCards = kBanks * kLanes, kMaxCopies = 4 };

struct OscSettings
{
    float saw = 1.0f, pulse = 0.0f, pw = 0.5f, level = 1.0f;   // 0..1, pw is the duty cycle
    float semis = 0.0f;                                         // octave x 12 + semitones + cents / 100
};

struct LfoSettings
{
    bool sync = false;
    float hz = 1.0f;
    float beats = 1.0f;          // one cycle per this many quarter notes when synced
    int shape = kLfoSine;
};

struct Slot
{
    int src = kSrcOff, dst = kDstPitch;
    float amt = 0.0f;            // -1..1
};

struct Settings
{
    OscSettings osc[2];
    bool sync = false, osc2Key = true;
    float sub = 0.0f, noise = 0.0f;
    int subWave = 0;                                  // 0 square, 1 sine
    float pmEnv = 0.0f, pmOsc = 0.0f;                 // -1..1, 0..1
    bool pmPitch = true, pmPw = false, pmFilter = false;
    int unison = 1;
    float detune = 16.0f, spread = 0.6f;              // cents between the outer copies, 0..1
    float drift = 0.0f, vintage = 0.0f, wobble = 0.0f, flutter = 0.0f;
    bool wobSync = false;
    float wobHz = 0.5f, wobBeats = 4.0f;
    int ftype = kLp24;
    float morph = 0.0f, cutoffHz = 20000.0f, res = 0.0f, drive = 0.0f, hpfHz = 20.0f;
    float envAmt = 0.0f, keyTrack = 0.0f, velFilter = 0.0f;
    float fA = 1.0f, fD = 600.0f, fS = 0.0f, fR = 250.0f;
    float aA = 2.0f, aD = 1000.0f, aS = 1.0f, aR = 250.0f;
    float velSens = 0.4f, glideMs = 0.0f, bendRange = 2.0f;
    LfoSettings lfo[2];
    float lfo1DelayMs = 0.0f;
    Slot slot[kSlots];
};

struct Transport
{
    double bpm = 120.0, ppq = 0.0;
    bool playing = false;
};

// Instability scales.
constexpr float kDriftCents = 25.0f;    // Drift 100 %: each oscillator's wander, about 10 ct RMS
constexpr float kDriftOct = 0.15f;      // and the cutoff's, in octaves
constexpr float kVintCents = 15.0f;     // Vintage 100 %: a card's tuning offset, at most
constexpr float kVintOct = 0.35f;       // its cutoff offset
constexpr float kVintTime = 0.45f;      // its envelope speed, in octaves of time (x0.73..x1.37)
constexpr float kVintPw = 0.05f;        // its pulse width offset
constexpr float kWowSemis = 0.6f;       // Wobble 100 %: wow peak
constexpr float kFlutterSemis = 0.3f;   // Flutter 100 %: flutter scale (the wander's RMS is 0.4)
constexpr float kDriftHz = 0.35f;       // the oscillators' wander corner
constexpr float kPmEnvSemis = 36.0f;    // Poly Mod at 100 %: filter envelope into Osc 1's pitch
constexpr float kPmIndex = 1.5f;        //   Osc 2 into Osc 1's frequency (linear FM index)
constexpr float kPmToPw = 0.45f;          //   into the pulse width
constexpr float kPmOct = 5.0f;          //   filter envelope into the cutoff, octaves
constexpr float kPmOscOct = 3.0f;       //   Osc 2 into the cutoff, octaves
constexpr float kCompensation = 0.35f;  // the Ladder's bass make-up under resonance
constexpr float kStealMs = 40.0f;       // a card that gives way, or a dropped unison copy
constexpr float kKillMs = 8.0f;         // program change, all sound off, mode change

// Unison copies: detune (fraction of Detune) and pan (fraction of Spread), by count. With 3
// copies the first is the centre one.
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

class Engine
{
public:
    static constexpr float kVoiceGain = 0.2f;     // see README: Init's 4-note chord peaks near -6 dBFS

    void prepare(double sampleRate)
    {
        sr_ = (float)sampleRate;
        const float n = (float)kChunk;
        cSmooth10_ = 1.0f - std::exp(-n / (0.010f * sr_));
        cSmooth5_ = 1.0f - std::exp(-n / (0.005f * sr_));
        cSmooth40_ = 1.0f - std::exp(-n / (0.040f * sr_));
        cDest_ = 1.0f - std::exp(-n / (0.002f * sr_));
        wanderC_ = 1.0f - std::exp(-n / (0.25f * sr_));
        jitterC_ = 1.0f - std::exp(-n / (0.02f * sr_));
        wanderHold_ = (int)(0.5f * sr_);
        jitterHold_ = (int)(0.04f * sr_);
        fadeStep_ = n / (0.010f * sr_);
        glideIn_ = -1.0f;
        for (int b = 0; b < kBanks; ++b)
        {
            Bank& B = banks_[b];
            B.lad.prepare(sr_);
            B.svf.prepare(sr_);
            B.hpf.prepare(sr_);
            B.lad.setCompensation(vf(kCompensation));
            B.d1.setRate(kDriftHz, sr_ / n);
            B.d2.setRate(kDriftHz * 1.13f, sr_ / n);
            for (int l = 0; l < kLanes; ++l)
            {
                const uint32_t lane = (uint32_t)(b * kLanes + l);
                B.d1.seed(l, 0x51ED270Bu + 977u * lane);
                B.d2.seed(l, 0x2545F491u + 1013u * lane);
                // A card's character, fixed for good: four draws from its lane number.
                uint32_t h = hashSeed(0xC0FFEEu + 7919u * lane);
                float r[4];
                for (float& x : r)
                {
                    h ^= h << 13; h ^= h >> 17; h ^= h << 5;
                    x = (float)(int32_t)h * (1.0f / 2147483648.0f);
                }
                B.vTune[l] = r[0];
                B.vCut[l] = r[1];
                B.vTime[l] = r[2];
                B.vPw[l] = r[3];
                laneRng_[lane] = hashSeed(0xA5A5A5u + 104729u * lane);
            }
            const uv seeds = {0x9E3779B9u, 0x7F4A7C15u, 0x85EBCA6Bu, 0xC2B2AE35u, 0x27D4EB2Fu, 0x165667B1u, 0xD3A2646Cu, 0xFD7046C5u};
            B.nrng = seeds * (uint32_t)(2 * b + 1);
            B.mrng = seeds * (uint32_t)(2 * b + 9);
            B.frng = seeds * (uint32_t)(2 * b + 17);
        }
        for (int v = 0; v < kVoices; ++v)
        {
            voices_[v].lfo1.rng = 0x2545F491u + 0x9E3779B9u * (uint32_t)(v + 1);
            voices_[v].rng = 0x1234567u * (uint32_t)(v + 3);
        }
        lfo2_.rng = 0xB5297A4Du;
        wowWander_.seed(0, 0x3C6EF372u);
        wowWander_.setRate(0.12f, sr_ / n);
        flutter_.seed(0, 0xA54FF53Au);
        flutter_.setRate(1.8f, sr_ / n);
        reset();
    }

    void reset()
    {
        for (int c = 0; c < kCards; ++c) freeLane(c);
        for (int v = 0; v < kVoices; ++v) { voices_[v].active = false; voices_[v].copies = 0; }
        for (Bank& B : banks_)
        {
            B.o1.reset();
            B.o2.reset();
            B.lad.reset();
            B.svf.reset();
            B.hpf.reset();
            B.fenv = LaneEnv();
            B.aenv = LaneEnv();
            B.subPh = fv{};
            B.o2prev = fv{};
            for (fv& d : B.dest) d = fv{};
            B.panS = fv{};
        }
        lfo2_.restart();
        lfo2Value_ = 0.0f;
        wowPhase_ = 0.0;
        haveSettings_ = false;
        finished_ = 0;
        for (int& r : rrLane_) r = 0;
    }

    // Once per block, before render(). The first call after prepare/reset snaps every smoothed
    // value to its target.
    void setSettings(const Settings& s, const Transport& t)
    {
        set_ = s;
        set_.unison = s.unison < 1 ? 1 : (s.unison > kMaxCopies ? kMaxCopies : s.unison);
        transport_ = t;
        if (s.cutoffHz != cutIn_) { cutIn_ = s.cutoffHz; cutLogT_ = std::log2(s.cutoffHz); }
        if (s.glideMs != glideIn_)
        {
            glideIn_ = s.glideMs;
            cGlide_ = s.glideMs <= 0.0f ? 1.0f : 1.0f - std::exp(-(float)kChunk * 3.0f / (s.glideMs * 0.001f * sr_));
        }
        if (s.hpfHz != hpfIn_) { hpfIn_ = s.hpfHz; hpfLogT_ = std::log2(s.hpfHz); }
        if (!haveSettings_)
        {
            snapGlobals();
            haveSettings_ = true;
        }
        envTimes(false);
    }

    void setBend(float bipolar) { bendRaw_ = bipolar; }
    void setWheel(float v01) { wheelTarget_ = v01; }
    void setChannelPressure(float v01)
    {
        for (Voice& V : voices_) V.pressTarget = v01;
        channelPressure_ = v01;
    }
    void setPolyPressure(int note, float v01)
    {
        for (Voice& V : voices_)
            if (V.active && V.note == note) V.pressTarget = v01;
    }
    // How many banks of eight cards the CPU budget allows (1..4), once per block after
    // setSettings(); then every voice moves toward its share (arrange()).
    void setBankCap(int banks)
    {
        capBanks_ = banks < 1 ? 1 : (banks > kBanks ? kBanks : banks);
        arrange();
    }

    // Start (or restart) voice v on a note. legato keeps its envelopes and LFO running; glide
    // starts the pitch from where the voice is (only if it is sounding). A voice still sounding
    // (Mono, Legato, a stolen voice, Poly 2's repeated key) carries on into the new note on the
    // same cards, its envelopes restarting from where they are, as a hardware poly steals.
    void start(int v, int note, float velocity01, bool legato, bool glide)
    {
        Voice& V = voices_[v];
        const bool sounding = V.active && V.copies > 0;
        V.note = note;
        V.target = (float)note;
        if (!(glide && sounding)) V.pitch = (float)note;
        V.vel = velocity01;
        V.key = clampf(((float)note - 60.0f) / 48.0f, -1.0f, 1.0f);
        V.rnd = V.random01();
        V.pressTarget = channelPressure_;
        if (!sounding) V.press = channelPressure_;
        V.order = ++order_;
        V.released = false;
        newest_ = v;
        const bool retrigger = !legato || !sounding;
        if (retrigger)
        {
            V.lfo1.restart();
            V.lfo1Y = 0.0f;
            V.age = 0.0f;
            V.wander.start(wanderHold_, [&V] { return V.random01(); });
            V.jitter.start(jitterHold_, [&V] { return V.random01(); });
        }
        if (sounding)
        {
            for (int c = 0; c < V.copies; ++c)
            {
                const int lane = V.card[c];
                gateTarget_[lane] = 1.0f;
                if (retrigger)
                {
                    bankOf(lane).fenv.trigger(lane & 7);
                    bankOf(lane).aenv.trigger(lane & 7);
                }
            }
            return;
        }
        V.copies = 0;
        V.active = true;
        const int want = targetCopies(v);
        makeRoom(v, want);
        for (int c = 0; c < want; ++c)
        {
            const int lane = takeLane(c == 0);
            if (lane < 0) break;
            attach(v, lane, V.copies++);
            startLane(lane, 1.0f);
        }
        V.gain = V.gainTarget = gainFor(V.copies);
    }

    void release(int v)
    {
        Voice& V = voices_[v];
        if (!V.active) return;
        V.released = true;
        for (int c = 0; c < V.copies; ++c)
        {
            const int lane = V.card[c];
            bankOf(lane).fenv.release(lane & 7);
            bankOf(lane).aenv.release(lane & 7);
        }
    }

    // Fade a voice out over ms and free it (program change, All Sound Off, mode change, a voice
    // the allocator cut).
    void kill(int v, float ms = kKillMs)
    {
        Voice& V = voices_[v];
        if (!V.active) return;
        for (int c = 0; c < V.copies; ++c) fadeLane(V.card[c], ms);
    }
    void killAll() { for (int v = 0; v < kVoices; ++v) kill(v); }

    bool active(int v) const { return voices_[v].active; }
    int newest() const { return newest_; }
    int numActive() const { int n = 0; for (const Voice& V : voices_) n += V.active ? 1 : 0; return n; }
    int cardsInUse() const { int n = 0; for (int c = 0; c < kCards; ++c) n += laneActive_[c] ? 1 : 0; return n; }
    int copiesOf(int v) const { return voices_[v].active ? voices_[v].copies : 0; }
    // How loud a voice is now, for Steal's Quietest and for which released voice gives way.
    float loudness(int v) const
    {
        const Voice& V = voices_[v];
        float m = 0.0f;
        for (int c = 0; c < V.copies; ++c)
        {
            const int lane = V.card[c];
            const float y = banks_[lane >> 3].aenv.y[lane & 7] * gate_[lane];
            m = y > m ? y : m;
        }
        return m * V.vel;
    }
    // The amp envelope of the newest voice, and each voice's pitch offset from its note (cents:
    // drift, vintage, wobble, unison, glide, bend and pitch modulation), for the visualiser.
    float vizCents(int v) const { return voices_[v].vizCents; }

    // Voices that finished since the last call, as a bit mask (the plugin frees their slots).
    uint32_t takeFinished() { const uint32_t f = finished_; finished_ = 0; return f; }

    void beginBlock() { blockPos_ = 0; }

    // What one busy bank costs, in ns per sample on the render harness (an M1 Max core), first
    // fitted to Unison 4 with eight notes (four banks) with one feature on at a time, then
    // refitted where Unison 2 minus Unison 1 (eight notes, so one bank more) measured more:
    // Init 40; Osc 2 +12 (synced +14.5); Poly Mod from Osc 2 into pitch or PW +2.5, into the
    // cutoff +5; the sine sub +5; Noise +2.5; the high pass +1; SVF +1; Drift or Vintage +2.5;
    // any matrix slot +2; the matrix's Noise into Pitch +8, into Cutoff +9 (per sample).
    float bankCost() const
    {
        const Settings& s = set_;
        const bool osc2 = osc2On();
        float c = 40.0f;
        if (osc2) c += s.sync ? 14.5f : 12.0f;
        if (osc2 && s.pmOsc > 0.0f)
        {
            if (s.pmPitch || s.pmPw) c += 2.5f;
            if (s.pmFilter) c += 5.0f;
        }
        if (s.subWave == 1 && s.sub > 0.0f) c += 5.0f;
        if (s.noise > 0.0f) c += 2.5f;
        if (s.hpfHz > 20.5f) c += 1.0f;   // (bankCost reads the knob, not the glide)
        if (s.ftype == kSvf) c += 1.0f;
        if (s.drift > 0.0f || s.vintage > 0.0f) c += 2.5f;
        bool slot = false, nzPitch = false, nzCut = false;
        for (const Slot& sl : s.slot)
        {
            if (sl.src == kSrcOff || sl.amt == 0.0f) continue;
            slot = true;
            nzPitch = nzPitch || (sl.src == kSrcNoise && sl.dst == kDstPitch);
            nzCut = nzCut || (sl.src == kSrcNoise && sl.dst == kDstCutoff);
        }
        return c + (slot ? 2.0f : 0.0f) + (nzPitch ? 8.0f : 0.0f) + (nzCut ? 9.0f : 0.0f);
    }

    // Adds frames [from, to) into L and R.
    void render(float* L, float* R, int from, int to)
    {
        while (from < to)
        {
            const int n = to - from < kChunk ? to - from : kChunk;
            controlChunk(n);
            audio(L + from, R + from, n);
            endChunk(n);
            from += n;
        }
    }

private:
    // A value ramped linearly across a chunk, from where the last chunk ended (end) to e; snap
    // lanes start at e. The audio passes step a copy of x, so nothing is written back.
    struct Ramp
    {
        fv x{}, dx{}, end{};
        void to(fv e, float inv, iv snap)
        {
            x = snap != 0 ? e : end;
            dx = (e - x) * inv;
            end = e;
        }
    };

    struct Bank
    {
        Osc<fv> o1, o2;
        Ladder<fv> lad;
        Svf<fv> svf;
        HighPass<fv> hpf;
        Drift<fv> d1, d2;
        LaneEnv fenv, aenv;
        fv subPh{}, o2prev{};
        fv vTune{}, vCut{}, vTime{}, vPw{};         // Vintage: each card's character, -1..1
        fv panS{}, uniS{};                          // the unison pan and detune, smoothed per lane (10 ms)
        fv dest[kNumDests]{};                       // the matrix, smoothed (2 ms) per lane
        // Per-voice values copied to the voice's cards each chunk (frozen once a card is orphaned).
        fv pitch{}, vel{}, key{}, rnd{}, press{}, lfo1{}, wander{}, jitter{}, vgain{}, uniCents{}, uniPan{};
        uint32_t destLive = 0;                      // destinations not yet back at zero
        uv nrng{}, mrng{}, frng{};                  // audible noise, the matrix's Noise (pitch, cutoff)
        Ramp inc1, inc2, pw1, pw2, sawA, pulA, subQ, subS, sawB, pulB, lvl2, noise;
        Ramp cut, res, morph, pmIdx, pmPw, pmCut, gL, gR;
        bool busy = false;                          // any lane sounding
    };

    struct Voice
    {
        bool active = false, released = false;
        int note = 60;
        float vel = 1.0f, key = 0.0f, rnd = 0.5f;
        float pitch = 60.0f, target = 60.0f;
        float press = 0.0f, pressTarget = 0.0f;
        Lfo lfo1;
        float lfo1Y = 0.0f, age = 0.0f;           // age: seconds since the note started (LFO1 Delay)
        SmoothRand wander, jitter;
        float wanderY = 0.0f, jitterY = 0.0f;
        int card[kMaxCopies] = {-1, -1, -1, -1};
        int copies = 0;
        float gain = 1.0f, gainTarget = 1.0f;
        uint32_t order = 0, rng = 1u;
        float vizCents = 0.0f;

        float random01()
        {
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            return (float)(rng >> 8) * (1.0f / 16777216.0f);
        }
    };

    struct Flags
    {
        bool osc2, subSine, noise, hpf, pmPitch, pmPw, pmCut, nzPitch, nzCut;
        fv w24, w12, wS, drive, dDrive, nzPitchAmt, nzCutAmt;
    };

    static float gainFor(int copies) { return copies <= 1 ? 1.0f : (copies == 2 ? 0.70710678f : (copies == 3 ? 0.57735027f : 0.5f)); }
    Bank& bankOf(int lane) { return banks_[lane >> 3]; }

    static bool approach(float& x, float target, float c, float eps)
    {
        if (x == target) return false;
        const float d = target - x;
        x = std::fabs(d) < eps ? target : x + d * c;
        return true;
    }

    bool osc2On() const
    {
        const Settings& s = set_;
        const bool shape = s.osc[1].saw > 0.0f || s.osc[1].pulse > 0.0f;
        return shape && (s.osc[1].level > 0.0f || (s.pmOsc > 0.0f && (s.pmPitch || s.pmPw || s.pmFilter)) || lvl2On_);
    }

    // ------------------------------------------------------------------ cards

    void freeLane(int lane)
    {
        laneActive_[lane] = false;
        laneVoice_[lane] = -1;
        gate_[lane] = gateTarget_[lane] = 1.0f;
        Bank& B = bankOf(lane);
        const int l = lane & 7;
        B.gL.end[l] = B.gR.end[l] = 0.0f;
        B.gL.x[l] = B.gR.x[l] = 0.0f;
        B.fenv.clear(l);
        B.aenv.clear(l);
    }

    void attach(int v, int lane, int copy)
    {
        voices_[v].card[copy] = lane;
        laneVoice_[lane] = (int8_t)v;
        laneCopy_[lane] = (uint8_t)copy;
    }

    // A card starts from silence: random oscillator phases (the oscillators of an old poly run
    // free), envelopes from zero, every ramp snapped. fadeIn < 1 starts its gate there.
    void startLane(int lane, float gate0)
    {
        Bank& B = bankOf(lane);
        const int l = lane & 7;
        laneActive_[lane] = true;
        fresh_[lane] = true;
        gate_[lane] = gate0;
        gateTarget_[lane] = 1.0f;
        gateStep_[lane] = (float)kChunk / (kStealMs * 0.001f * sr_);
        uint32_t& h = laneRng_[lane];
        h ^= h << 13; h ^= h >> 17; h ^= h << 5;
        B.o1.setPhase(l, (float)(h >> 8) * (1.0f / 16777216.0f));
        h ^= h << 13; h ^= h >> 17; h ^= h << 5;
        B.o2.setPhase(l, (float)(h >> 8) * (1.0f / 16777216.0f));
        B.subPh[l] = 0.0f;
        B.panS[l] = 0.0f;
        for (fv& d : B.dest) d[l] = 0.0f;
        B.fenv.clear(l);
        B.aenv.clear(l);
        B.fenv.trigger(l);
        B.aenv.trigger(l);
        B.busy = true;
    }

    void fadeLane(int lane, float ms)
    {
        gateTarget_[lane] = 0.0f;
        const float step = (float)kChunk / (ms * 0.001f * sr_);
        gateStep_[lane] = gateStep_[lane] > step && gate_[lane] < 1.0f ? gateStep_[lane] : step;
    }

    // A card leaves its voice and fades out on its own (frozen at its last values).
    void orphan(int lane, float ms)
    {
        laneVoice_[lane] = -1;
        fadeLane(lane, ms);
    }

    int liveCards(int except) const
    {
        int n = 0;
        for (int c = 0; c < kCards; ++c)
            if (laneActive_[c] && laneVoice_[c] >= 0 && laneVoice_[c] != except && gateTarget_[c] > 0.0f) ++n;
        return n;
    }

    // How many cards a held note gets: Unison, or its share of the cap (the cap split between
    // the keys held, counting v), at least one.
    int targetCopies(int v) const
    {
        const int U = set_.unison;
        int notes = 1;
        for (int w = 0; w < kVoices; ++w)
            if (w != v && voices_[w].active && !voices_[w].released && voices_[w].copies > 0) ++notes;
        const int fair = capBanks_ * kLanes / notes;
        return U < fair ? U : (fair < 1 ? 1 : fair);
    }

    // Takes one card from voice w: the one in the highest bank (so the higher banks empty first).
    // A card that has not been heard yet (started in this block, before any rendering) is freed
    // at once; one that has fades out over 40 ms on its own.
    void dropCard(int w)
    {
        Voice& W = voices_[w];
        int k = 0;
        for (int c = 1; c < W.copies; ++c)
            if (W.card[c] >= W.card[k]) k = c;
        const int lane = W.card[k];
        for (int c = k; c + 1 < W.copies; ++c)
        {
            W.card[c] = W.card[c + 1];
            laneCopy_[W.card[c]] = (uint8_t)c;
        }
        W.card[--W.copies] = -1;
        W.gainTarget = gainFor(W.copies);
        if (fresh_[lane]) freeLane(lane);
        else orphan(lane, kStealMs);
    }

    // Copies before voices: while the cards would pass the cap, the voice with the most cards
    // (more than `want`; the oldest of equals) gives one up.
    void makeRoom(int v, int want)
    {
        for (;;)
        {
            if (liveCards(v) + want <= capBanks_ * kLanes) return;
            int best = -1;
            for (int w = 0; w < kVoices; ++w)
            {
                const Voice& W = voices_[w];
                if (w == v || !W.active || W.copies <= want || W.copies <= 1) continue;
                if (best < 0 || W.copies > voices_[best].copies ||
                    (W.copies == voices_[best].copies && W.order < voices_[best].order)) best = w;
            }
            if (best < 0) return;
            dropCard(best);
        }
    }

    // A free lane in the lowest bank the cap allows that has one, round-robin inside the bank
    // (successive notes land on different cards, each with its own character). A note's first
    // card may go past the cap when nothing inside it is free (fading cards hold the lanes);
    // with no lane free at all it cuts the quietest fading card.
    int takeLane(bool anywhere)
    {
        for (int b = 0; b < (anywhere ? kBanks : capBanks_); ++b)
            for (int k = 1; k <= kLanes; ++k)
            {
                const int l = (rrLane_[b] + k) & (kLanes - 1), lane = b * kLanes + l;
                if (laneActive_[lane]) continue;
                rrLane_[b] = l;
                return lane;
            }
        if (!anywhere) return -1;
        int best = -1;
        float bestY = 0.0f;
        for (int c = 0; c < kCards; ++c)
        {
            if (laneVoice_[c] >= 0) continue;
            const float y = banks_[c >> 3].aenv.y[c & 7] * gate_[c];
            if (best < 0 || y < bestY) { best = c; bestY = y; }
        }
        if (best >= 0) freeLane(best);
        return best;
    }

    // Once per block: every voice moves toward its share. Cards beyond Unison, and cards in a bank
    // the cap no longer allows, fade out (a voice keeps one); then each held voice short of its
    // share (Unison raised, a note released, a card that found no lane at its note on) gains
    // cards in free lanes inside the cap, fewest first, each taking its envelopes from the voice's
    // first card and fading in over 40 ms.
    void arrange()
    {
        const int U = set_.unison;
        for (int v = 0; v < kVoices; ++v)
        {
            Voice& V = voices_[v];
            if (!V.active) continue;
            while (V.copies > U) dropCard(v);
            while (V.copies > 1)
            {
                int hi = 0;
                for (int c = 0; c < V.copies; ++c) hi = V.card[c] > hi ? V.card[c] : hi;
                if (hi < capBanks_ * kLanes) break;
                dropCard(v);
            }
        }
        for (;;)
        {
            int best = -1;
            for (int v = 0; v < kVoices; ++v)
            {
                const Voice& V = voices_[v];
                if (!V.active || V.released || V.copies == 0 || V.copies >= targetCopies(v)) continue;
                if (best < 0 || V.copies < voices_[best].copies ||
                    (V.copies == voices_[best].copies && V.order < voices_[best].order)) best = v;
            }
            if (best < 0 || liveCards(-1) >= capBanks_ * kLanes) return;
            const int lane = takeLane(false);
            if (lane < 0) return;
            Voice& V = voices_[best];
            const int src = V.card[0];
            attach(best, lane, V.copies++);
            startLane(lane, 0.0f);
            laneGain_[lane] = V.gain;
            Bank& S = bankOf(src);
            Bank& D = bankOf(lane);
            D.fenv.y[lane & 7] = S.fenv.y[src & 7];
            D.fenv.stage[lane & 7] = S.fenv.stage[src & 7];
            D.aenv.y[lane & 7] = S.aenv.y[src & 7];
            D.aenv.stage[lane & 7] = S.aenv.stage[src & 7];
            V.gainTarget = gainFor(V.copies);
        }
    }

    // ------------------------------------------------------------------ settings

    void snapGlobals()
    {
        const Settings& s = set_;
        for (int k = 0; k < 2; ++k) osc_[k] = s.osc[k];
        sub_ = s.sub; noise_ = s.noise;
        pmEnv_ = s.pmEnv; pmOsc_ = s.pmOsc;
        detune_ = s.detune; spread_ = s.spread;
        drift_ = s.drift; vint_ = s.vintage; wobble_ = s.wobble; flutterAmt_ = s.flutter;
        morph_ = s.morph; cutLog_ = cutLogT_; res_ = s.res; drive_ = drivePrev_ = s.drive;
        hpfLog_ = hpfLogT_;
        for (Bank& B : banks_) B.hpf.setCutoff(vf(std::exp2(hpfLog_)));
        envAmt_ = s.envAmt; keyTrack_ = s.keyTrack; velFilter_ = s.velFilter; velSens_ = s.velSens;
        bendNow_ = bendRaw_ * s.bendRange;
        wheel_ = wheelTarget_;
        for (int f = 0; f < kNumFilterTypes; ++f) fw_[f] = f == s.ftype ? 1.0f : 0.0f;
        fwFrom_[0] = fw_[0]; fwFrom_[1] = fw_[1]; fwFrom_[2] = fw_[2];
        fade_ = 1.0f;
        updateSlots(1.0f);
        for (int d = 0; d < kNumDests; ++d) noiseAmt_[d] = noiseTarget_[d];
        envTimes(true);
    }

    // Envelope times per lane (Vintage spreads them); only when an input moved.
    void envTimes(bool force)
    {
        const Settings& s = set_;
        const float in[10] = {s.fA, s.fD, s.fS, s.fR, s.aA, s.aD, s.aS, s.aR, vint_, sr_};
        bool same = !force;
        for (int k = 0; k < 10 && same; ++k) same = in[k] == envIn_[k];
        if (same) return;
        for (int k = 0; k < 10; ++k) envIn_[k] = in[k];
        for (Bank& B : banks_)
        {
            const fv scale = fastExp2(B.vTime * (kVintTime * vint_));
            B.fenv.set(s.fA, s.fD, s.fS, s.fR, scale, sr_);
            B.aenv.set(s.aA, s.aD, s.aS, s.aR, scale, sr_);
        }
    }

    // Matrix slots: a slot's amount moves in 10 ms; a slot whose source or destination changes
    // fades its old route out first and the new one in after. Noise into Pitch and Cutoff is
    // kept apart (it is applied per sample). c = 1 snaps.
    void updateSlots(float c)
    {
        numSlots_ = 0;
        lfo1Used_ = wanderUsed_ = jitterUsed_ = false;
        destUsed_ = srcUsed_ = 0;
        for (float& a : noiseTarget_) a = 0.0f;
        for (int i = 0; i < kSlots; ++i)
        {
            const Slot& sl = set_.slot[i];
            Slot& l = live_[i];
            const bool on = sl.src != kSrcOff && sl.src < kNumSources && sl.dst >= 0 && sl.dst < kNumDests;
            if (on && (c >= 1.0f || l.amt == 0.0f)) { l.src = sl.src; l.dst = sl.dst; }
            const float target = on && sl.src == l.src && sl.dst == l.dst ? sl.amt : 0.0f;
            if (c >= 1.0f) l.amt = target;
            else approach(l.amt, target, c, 1.0e-5f);
            if (l.amt == 0.0f) continue;
            if (l.src == kSrcNoise && (l.dst == kDstPitch || l.dst == kDstCutoff))
            {
                noiseTarget_[l.dst] += l.amt;
                continue;
            }
            slots_[numSlots_++] = l;
            if (l.src == kSrcLfo1) lfo1Used_ = true;
            if (l.src == kSrcWander) wanderUsed_ = true;
            if (l.src == kSrcJitter) jitterUsed_ = true;
            destUsed_ |= 1u << l.dst;
            srcUsed_ |= 1u << l.src;
        }
    }

    // ------------------------------------------------------------------ control rate

    void controlChunk(int n)
    {
        const Settings& s = set_;
        const bool full = n == kChunk;
        auto part = [&](float c) { return full ? c : 1.0f - std::pow(1.0f - c, (float)n / kChunk); };
        const float cs = part(cSmooth10_), cf = part(cSmooth5_), c40 = part(cSmooth40_), cg = part(cGlide_);

        for (int k = 0; k < 2; ++k)
        {
            approach(osc_[k].saw, s.osc[k].saw, cs, 1.0e-6f);
            approach(osc_[k].pulse, s.osc[k].pulse, cs, 1.0e-6f);
            approach(osc_[k].pw, s.osc[k].pw, cs, 1.0e-6f);
            approach(osc_[k].level, s.osc[k].level, cs, 1.0e-6f);
            approach(osc_[k].semis, s.osc[k].semis, cf, 1.0e-5f);
        }
        lvl2On_ = osc_[1].level > 0.0f;
        approach(sub_, s.sub, cs, 1.0e-6f);
        approach(noise_, s.noise, cs, 1.0e-6f);
        approach(pmEnv_, s.pmEnv, cs, 1.0e-6f);
        approach(pmOsc_, s.pmOsc, cs, 1.0e-6f);
        approach(detune_, s.detune, cs, 1.0e-4f);
        approach(spread_, s.spread, cs, 1.0e-6f);
        approach(drift_, s.drift, cs, 1.0e-6f);
        if (approach(vint_, s.vintage, cs, 1.0e-6f)) envTimes(false);
        approach(wobble_, s.wobble, cs, 1.0e-6f);
        approach(flutterAmt_, s.flutter, cs, 1.0e-6f);
        approach(morph_, s.morph, cs, 1.0e-6f);
        approach(cutLog_, cutLogT_, cs, 1.0e-5f);
        approach(res_, s.res, cs, 1.0e-6f);
        approach(drive_, s.drive, cs, 1.0e-6f);
        if (approach(hpfLog_, hpfLogT_, cs, 1.0e-4f))
            for (Bank& B : banks_) B.hpf.setCutoff(vf(std::exp2(hpfLog_)));
        approach(envAmt_, s.envAmt, cs, 1.0e-6f);
        approach(keyTrack_, s.keyTrack, cs, 1.0e-6f);
        approach(velFilter_, s.velFilter, cs, 1.0e-6f);
        approach(velSens_, s.velSens, cs, 1.0e-6f);
        approach(bendNow_, bendRaw_ * s.bendRange, cf, 1.0e-5f);
        approach(wheel_, wheelTarget_, cs, 1.0e-6f);
        updateSlots(cs);
        for (int d = 0; d < kNumDests; ++d) approach(noiseAmt_[d], noiseTarget_[d], cs, 1.0e-5f);

        // Filter type: a 10 ms S-curve crossfade from the weights it had to the new type's.
        if (fade_ >= 1.0f && fw_[s.ftype] < 1.0f)
        {
            for (int f = 0; f < kNumFilterTypes; ++f) fwFrom_[f] = fw_[f];
            fade_ = 0.0f;
            svfFresh_ = s.ftype == kSvf && fwFrom_[kSvf] == 0.0f;
            ladFresh_ = s.ftype != kSvf && fwFrom_[kLp24] + fwFrom_[kLp12] == 0.0f;
        }
        fwStart_[0] = fw_[0]; fwStart_[1] = fw_[1]; fwStart_[2] = fw_[2];
        if (fade_ < 1.0f)
        {
            fade_ = std::fmin(1.0f, fade_ + fadeStep_ * (float)n / kChunk);
            const float u = fade_ * fade_ * (3.0f - 2.0f * fade_);
            for (int f = 0; f < kNumFilterTypes; ++f) fw_[f] = fwFrom_[f] + ((f == s.ftype ? 1.0f : 0.0f) - fwFrom_[f]) * u;
        }

        // LFO 2: one for every voice. Synced and playing, it is locked to the song position.
        {
            const LfoSettings& L = s.lfo[1];
            const float m = newest_ >= 0 && voices_[newest_].copies > 0 ? laneDest(voices_[newest_].card[0], kDstLfo2Rate) : 0.0f;
            const double rateMod = m == 0.0f ? 1.0 : std::exp2(3.0 * (double)m);
            if (L.sync && transport_.playing && L.beats > 0.0f)
            {
                double ph = songBeats(n) / (double)L.beats;
                ph -= std::floor(ph);
                lfo2Value_ = lfo2_.setPhase(ph, L.shape);
            }
            else
            {
                const double hz = (L.sync ? 1.0 / ((double)L.beats * 60.0 / safeBpm()) : (double)L.hz) * rateMod;
                lfo2Value_ = lfo2_.advance(hz * n / sr_, L.shape);
            }
        }

        // Wobble: wow (a sweep whose depth wanders a little) and flutter, one tape for all.
        {
            if (s.wobSync && transport_.playing && s.wobBeats > 0.0f)
            {
                wowPhase_ = songBeats(n) / (double)s.wobBeats;
                wowPhase_ -= std::floor(wowPhase_);
            }
            else
            {
                const double hz = s.wobSync ? 1.0 / ((double)s.wobBeats * 60.0 / safeBpm()) : (double)s.wobHz;
                wowPhase_ += hz * n / sr_;
                wowPhase_ -= std::floor(wowPhase_);
            }
            float wow = 0.0f;
            if (wobble_ > 0.0f)
            {
                const float p = (float)wowPhase_;
                float q = 2.0f * p + 0.18f;
                q -= std::floor(q);
                wow = (sineTurns(p) + 0.22f * sineTurns(q)) * (1.0f + 0.3f * wowWander_.next());
            }
            const float flut = flutterAmt_ > 0.0f ? flutter_.next() : 0.0f;
            wobSemis_ = wobble_ * kWowSemis * wow + flutterAmt_ * kFlutterSemis * flut;
        }

        // Per voice: glide, pressure, gain, LFO 1 (with its fade-in), Wander and Jitter.
        const LfoSettings& L1 = s.lfo[0];
        const double lfo1Hz = L1.sync ? 1.0 / ((double)L1.beats * 60.0 / safeBpm()) : (double)L1.hz;
        const float dt = (float)n / sr_;
        const float delay = s.lfo1DelayMs * 0.001f;
        for (Voice& V : voices_)
        {
            if (!V.active) continue;
            V.pitch += (V.target - V.pitch) * cg;
            V.press += (V.pressTarget - V.press) * cs;
            approach(V.gain, V.gainTarget, c40, 1.0e-5f);
            V.age += dt;
            if (lfo1Used_)
            {
                const float m = V.copies > 0 ? laneDest(V.card[0], kDstLfo1Rate) : 0.0f;
                const double rateMod = m == 0.0f ? 1.0 : std::exp2(3.0 * (double)m);
                float y = V.lfo1.advance(lfo1Hz * rateMod * n / sr_, L1.shape);
                if (delay > 0.0f && V.age < delay)
                {
                    const float u = V.age / delay;
                    y *= u * u * (3.0f - 2.0f * u);
                }
                V.lfo1Y = y;
            }
            if (wanderUsed_) V.wanderY = V.wander.step(n, wanderHold_, 2 * wanderHold_, part(wanderC_), [&V] { return V.random01(); });
            if (jitterUsed_) V.jitterY = V.jitter.step(n, jitterHold_, 2 * jitterHold_, part(jitterC_), [&V] { return V.random01(); });
        }

        osc2Run_ = osc2On();
        pmRun_ = osc2Run_ && pmOsc_ > 0.0f;
        subSineRun_ = s.subWave == 1 && (sub_ > 0.0f || (destUsed_ >> kDstSub & 1u));
        noiseRun_ = noise_ > 0.0f || (destUsed_ >> kDstNoise & 1u);
        for (int b = 0; b < kBanks; ++b)
            if (banks_[b].busy) controlBank(b, n, part(cDest_), cs);
    }

    double songBeats(int n) const { return transport_.ppq + (double)(blockPos_ + n) / sr_ * transport_.bpm / 60.0; }
    double safeBpm() const { return transport_.bpm > 1.0 && transport_.bpm < 999.0 ? transport_.bpm : 120.0; }
    float laneDest(int lane, int d) const { return banks_[lane >> 3].dest[d][lane & 7]; }

    void controlBank(int b, int n, float cd, float cs)
    {
        const Settings& s = set_;
        Bank& B = banks_[b];
        const float inv = 1.0f / (float)n;
        const int U = s.unison;

        // The voices' values onto their cards; the gates.
        iv fresh{}, live{};
        for (int l = 0; l < kLanes; ++l)
        {
            const int lane = b * kLanes + l;
            if (!laneActive_[lane]) continue;
            live[l] = -1;
            fresh[l] = fresh_[lane] ? -1 : 0;
            float& g = gate_[lane];
            const float st = gateStep_[lane] * (float)n / kChunk;
            g = g < gateTarget_[lane] ? std::fmin(g + st, gateTarget_[lane]) : std::fmax(g - st, gateTarget_[lane]);
            const int v = laneVoice_[lane];
            if (v < 0) continue;
            const Voice& V = voices_[v];
            const int c = laneCopy_[lane];
            const int u = (V.copies < U ? V.copies : U) - 1;
            B.pitch[l] = V.pitch;
            B.vel[l] = V.vel;
            if (srcUsed_ & kPerVoiceSources)
            {
                B.key[l] = V.key;
                B.rnd[l] = V.rnd;
                B.press[l] = V.press;
                B.lfo1[l] = V.lfo1Y;
                B.wander[l] = V.wanderY;
                B.jitter[l] = V.jitterY;
            }
            laneGain_[lane] = V.gain;
            B.vgain[l] = V.gain * g;
            B.uniCents[l] = u < 0 ? 0.0f : kUniOffset[u][c] * detune_;
            B.uniPan[l] = u < 0 ? 0.0f : kUniPan[u][c];
        }
        // An orphaned card keeps the gain its voice gave it, times its own closing gate.
        for (int l = 0; l < kLanes; ++l)
        {
            const int lane = b * kLanes + l;
            if (laneActive_[lane] && laneVoice_[lane] < 0) B.vgain[l] = laneGain_[lane] * gate_[lane];
        }
        B.fenv.advance(n);
        B.aenv.advance(n);

        // Sources.
        const bool driftOn = drift_ > 0.0f || (destUsed_ >> kDstDrift & 1u);
        const fv dr1 = driftOn ? B.d1.next() : fv{}, dr2 = driftOn ? B.d2.next() : fv{};
        // Matrix, then a 2 ms smoother per destination: a square LFO moves things in a soft step.
        // Only the destinations a slot drives, or that are still settling back to zero, run.
        uint32_t dests = destUsed_ | B.destLive;
        if (dests != 0)
        {
            fv src[kNumSources];
            src[kSrcOff] = fv{};
            src[kSrcLfo1] = B.lfo1;
            src[kSrcLfo2] = vf(lfo2Value_);
            src[kSrcFEnv] = B.fenv.y;
            src[kSrcAEnv] = B.aenv.y;
            src[kSrcVelocity] = B.vel;
            src[kSrcKey] = B.key;
            src[kSrcWheel] = vf(wheel_);
            src[kSrcPressure] = B.press;
            src[kSrcRandom] = B.rnd;
            src[kSrcNoise] = srcUsed_ >> kSrcNoise & 1u ? bipolarNoise<fv>(B.mrng) : fv{};
            src[kSrcWander] = B.wander;
            src[kSrcJitter] = B.jitter;
            fv raw[kNumDests];
            for (fv& r : raw) r = fv{};
            for (int i = 0; i < numSlots_; ++i) raw[slots_[i].dst] += slots_[i].amt * src[slots_[i].src];
            B.destLive = 0;
            for (int d = 0; d < kNumDests; ++d)
            {
                if (!(dests >> d & 1u)) continue;
                fv cur = B.dest[d];
                cur += (raw[d] - cur) * cd;
                cur = ((raw[d] == 0.0f) & (vabs(cur) < 1.0e-6f)) != 0 ? fv{} : cur;
                cur = fresh != 0 ? raw[d] : cur;
                B.dest[d] = cur;
                if (any(cur != 0.0f)) B.destLive |= 1u << d;
            }
        }
        const fv* d = B.dest;

        // Pitch, semitones: the note (glided), bend, the tape, the card's trim, its drift, its
        // unison place and the matrix.
        const fv vint = vf(vint_);
        const fv driftAmt = clampv(drift_ + d[kDstDrift], 0.0f, 1.0f);
        B.uniS += (B.uniCents - B.uniS) * cs;
        B.uniS = fresh != 0 ? B.uniCents : B.uniS;
        const fv common = B.pitch + (bendNow_ + wobSemis_) + B.vTune * (vint * (kVintCents * 0.01f)) + B.uniS * 0.01f
                        + 24.0f * d[kDstPitch];
        const fv pmScale = clampv(1.0f + d[kDstPolyMod], 0.0f, 2.0f);
        const fv pmEnv = pmEnv_ * pmScale * B.fenv.y;
        fv semis1 = common + osc_[0].semis + driftAmt * dr1 * (kDriftCents * 0.01f);
        if (s.pmPitch) semis1 += kPmEnvSemis * pmEnv;
        const fv base2 = s.osc2Key ? common : common - B.pitch + 24.0f;
        const fv semis2 = base2 + osc_[1].semis + driftAmt * dr2 * (kDriftCents * 0.01f) + 24.0f * d[kDstPitch2];
        const float toInc = 440.0f / sr_;
        B.inc1.to(fastExp2((semis1 - 69.0f) * (1.0f / 12.0f)) * toInc, inv, fresh);
        if (osc2Run_) B.inc2.to(fastExp2((semis2 - 69.0f) * (1.0f / 12.0f)) * toInc, inv, fresh);

        // The pitch offset the visualiser shows: everything but the note and the oscillator's tuning.
        for (int l = 0; l < kLanes; ++l)
        {
            const int lane = b * kLanes + l;
            const int v = laneVoice_[lane];
            if (v >= 0 && laneCopy_[lane] == 0) voices_[v].vizCents = 100.0f * (semis1[l] - osc_[0].semis - voices_[v].target);
        }

        // Pulse widths, levels.
        const fv pwV = B.vPw * (vint * kVintPw);
        fv pw1 = osc_[0].pw + pwV + 0.5f * d[kDstPw1];
        if (s.pmPw) pw1 += kPmToPw * pmEnv;
        B.pw1.to(clampv(pw1, 0.04f, 0.96f), inv, fresh);
        const fv lv1 = vf(osc_[0].level);
        B.sawA.to(lv1 * osc_[0].saw, inv, fresh);
        B.pulA.to(lv1 * osc_[0].pulse, inv, fresh);
        const fv subL = clampv(sub_ + d[kDstSub], 0.0f, 1.0f);
        B.subQ.to(s.subWave == 0 ? subL : fv{}, inv, fresh);
        // What is off is not ramped (the audio passes skip it; switched on, it ramps from where it
        // was left, under a level that is itself coming up from zero).
        if (subSineRun_) B.subS.to(s.subWave == 0 ? fv{} : subL, inv, fresh);
        if (noiseRun_) B.noise.to(clampv(noise_ + d[kDstNoise], 0.0f, 1.0f), inv, fresh);
        if (osc2Run_)
        {
            B.pw2.to(clampv(osc_[1].pw - pwV + 0.5f * d[kDstPw2], 0.04f, 0.96f), inv, fresh);
            B.sawB.to(vf(osc_[1].saw), inv, fresh);
            B.pulB.to(vf(osc_[1].pulse), inv, fresh);
            B.lvl2.to(vf(osc_[1].level), inv, fresh);
        }
        if (pmRun_)
        {
            const fv pmO = pmOsc_ * pmScale;
            B.pmIdx.to(pmO * kPmIndex, inv, fresh);
            B.pmPw.to(pmO * kPmToPw, inv, fresh);
            B.pmCut.to(pmO * kPmOscOct, inv, fresh);
        }

        // Filter: cutoff in octaves (the knob, the envelope scaled by velocity, the key, the card's
        // trim and drift, the matrix, Poly Mod), resonance, morph.
        const fv velScale = 1.0f - velFilter_ * (1.0f - B.vel);
        fv oct = cutLog_ + (5.0f * envAmt_) * B.fenv.y * velScale + keyTrack_ * (B.pitch - 60.0f) * (1.0f / 12.0f)
               + B.vCut * (vint * kVintOct) + driftAmt * (dr1 - dr2) * (0.5f * kDriftOct) + 5.0f * d[kDstCutoff];
        if (s.pmFilter) oct += kPmOct * pmEnv;
        B.cut.to(clampv(fastExp2(oct), 20.0f, 20000.0f), inv, fresh);
        B.res.to(clampv(res_ + d[kDstReso], 0.0f, 1.0f), inv, fresh);
        B.morph.to(clampv(morph_ + d[kDstMorph], 0.0f, 1.0f), inv, fresh);

        // VCA: the amp envelope x velocity x the voice's gain (its copies, its fade) x Amp, then
        // the pan: unison place x Spread (smoothed per lane, 10 ms) and the matrix.
        const fv velGain = 1.0f - velSens_ * (1.0f - B.vel);
        const fv amp = B.aenv.y * velGain * B.vgain * clampv(1.0f + d[kDstAmp], 0.0f, 2.0f) * kVoiceGain;
        const fv liveF = live != 0 ? vf(1.0f) : fv{};
        B.panS += (B.uniPan * spread_ - B.panS) * cs;
        B.panS = fresh != 0 ? B.uniPan * spread_ : B.panS;
        const fv t = (clampv(B.panS + d[kDstPan], -1.0f, 1.0f) + 1.0f) * 0.5f;
        B.gL.to(amp * liveF * sinHalfPi(1.0f - t), inv, iv{});
        B.gR.to(amp * liveF * sinHalfPi(t), inv, iv{});

        for (int l = 0; l < kLanes; ++l) fresh_[b * kLanes + l] = false;
    }

    // After the audio of a chunk: free cards whose amp envelope has finished or whose gate has
    // closed, and voices left with no card.
    void endChunk(int n)
    {
        blockPos_ += n;
        for (int b = 0; b < kBanks; ++b)
        {
            Bank& B = banks_[b];
            if (!B.busy) continue;
            bool any = false;
            for (int l = 0; l < kLanes; ++l)
            {
                const int lane = b * kLanes + l;
                if (!laneActive_[lane]) continue;
                const bool done = B.aenv.idle(l) || (gateTarget_[lane] <= 0.0f && gate_[lane] <= 0.0f);
                if (!done) { any = true; continue; }
                const int v = laneVoice_[lane];
                freeLane(lane);
                if (v < 0) continue;
                Voice& V = voices_[v];
                int w = 0;
                for (int c = 0; c < V.copies; ++c)
                    if (V.card[c] != lane) { V.card[w] = V.card[c]; laneCopy_[V.card[c]] = (uint8_t)w; ++w; }
                for (int c = w; c < kMaxCopies; ++c) V.card[c] = -1;
                V.copies = w;
                if (w == 0)
                {
                    V.active = false;
                    finished_ |= 1u << v;
                }
                else V.gainTarget = gainFor(w);
            }
            B.busy = any;
            if (!any) clearBank(B);
        }
    }

    // A bank that falls silent: its filters' tails are let go (no denormal ring-down).
    static void clearBank(Bank& B)
    {
        B.lad.reset();
        B.svf.reset();
        B.hpf.reset();
    }

    // ------------------------------------------------------------------ audio rate

    // A chunk of one bank runs in passes over a 16-sample buffer: oscillators, high pass, filter,
    // VCA and pan. Each pass holds only its own ramps in registers (one loop over everything
    // held 40 vectors and spilled; measured: 51 ns a bank for Init against 24 in passes). The
    // passes are templates on what the settings switch on, so an unused ramp costs nothing.
    void audio(float* L, float* R, int n)
    {
        bool any = false;
        for (const Bank& B : banks_) any = any || B.busy;
        if (!any) return;
        const Settings& s = set_;
        Flags F;
        F.osc2 = osc2Run_;
        F.subSine = subSineRun_;
        F.noise = noiseRun_;
        F.hpf = hpfLog_ > kHpfOff;
        const bool pmOn = pmRun_;
        F.pmPitch = pmOn && s.pmPitch;
        F.pmPw = pmOn && s.pmPw;
        F.pmCut = pmOn && s.pmFilter;
        F.nzPitch = noiseAmt_[kDstPitch] != 0.0f;
        F.nzCut = noiseAmt_[kDstCutoff] != 0.0f;
        F.nzPitchAmt = vf(noiseAmt_[kDstPitch] * 2.0f);      // 24 st at 100 %, in octaves
        F.nzCutAmt = vf(noiseAmt_[kDstCutoff] * 5.0f);
        // Drive ramps across the chunk: stepped every 16 samples, a fast turn of it clicked
        // (measured: 6.8 x the steady high band, Drive 0 to 100 % on a dark pad).
        F.drive = vf(drivePrev_);
        F.dDrive = vf((drive_ - drivePrev_) / (float)n);
        drivePrev_ = drive_;
        F.w24 = vf(fw_[kLp24]);
        F.w12 = vf(fw_[kLp12]);
        F.wS = vf(fw_[kSvf]);
        const bool lad = fw_[kLp24] + fw_[kLp12] > 0.0f || fwStart_[kLp24] + fwStart_[kLp12] > 0.0f;
        const bool svf = fw_[kSvf] > 0.0f || fwStart_[kSvf] > 0.0f;
        if (svfFresh_) { for (Bank& B : banks_) B.svf.reset(); svfFresh_ = false; }
        if (ladFresh_) { for (Bank& B : banks_) B.lad.reset(); ladFresh_ = false; }
        const int osc = F.osc2 ? (s.sync ? 2 : 1) : 0;
        const bool pm = F.pmPitch || F.pmPw;
        const bool extra = F.subSine || F.noise || F.nzPitch;
        const bool cutMod = F.pmCut || F.nzCut;
        const int filt = lad && svf ? 2 : (svf ? 1 : 0);

        fv accL[kChunk], accR[kChunk], x[kChunk], o2[kChunk];
        for (int i = 0; i < n; ++i) accL[i] = accR[i] = fv{};
        for (Bank& B : banks_)
        {
            if (!B.busy) continue;
            fv* o2out = F.pmCut ? o2 : nullptr;
            if (osc == 0) { if (extra) oscPass<0, false, true>(B, F, x, o2out, n); else oscPass<0, false, false>(B, F, x, o2out, n); }
            else if (osc == 1)
            {
                if (pm) { if (extra) oscPass<1, true, true>(B, F, x, o2out, n); else oscPass<1, true, false>(B, F, x, o2out, n); }
                else { if (extra) oscPass<1, false, true>(B, F, x, o2out, n); else oscPass<1, false, false>(B, F, x, o2out, n); }
            }
            else
            {
                if (pm) { if (extra) oscPass<2, true, true>(B, F, x, o2out, n); else oscPass<2, true, false>(B, F, x, o2out, n); }
                else { if (extra) oscPass<2, false, true>(B, F, x, o2out, n); else oscPass<2, false, false>(B, F, x, o2out, n); }
            }
            if (F.hpf)
            {
                HighPass<fv> hp = B.hpf;
                for (int i = 0; i < n; ++i) x[i] = hp.process(x[i]);
                B.hpf = hp;
            }
            if (filt == 0) { if (cutMod) filterPass<0, true>(B, F, x, o2, n); else filterPass<0, false>(B, F, x, o2, n); }
            else if (filt == 1) { if (cutMod) filterPass<1, true>(B, F, x, o2, n); else filterPass<1, false>(B, F, x, o2, n); }
            else { if (cutMod) filterPass<2, true>(B, F, x, o2, n); else filterPass<2, false>(B, F, x, o2, n); }
            fv gL = B.gL.x, gR = B.gR.x;
            const fv dGL = B.gL.dx, dGR = B.gR.dx;
            for (int i = 0; i < n; ++i)
            {
                gL += dGL;
                gR += dGR;
                accL[i] += x[i] * gL;
                accR[i] += x[i] * gR;
            }
        }
        for (int i = 0; i < n; ++i)
        {
            L[i] += hsum(accL[i]);
            R[i] += hsum(accR[i]);
        }
    }

    // Oscillators into x. kOsc: 0 Osc 1 alone, 1 with Osc 2, 2 with Osc 2 synced to Osc 1.
    // kPm: Poly Mod's Osc 2 into Osc 1's pitch or pulse width. kExtra: the sine sub, noise, or
    // the matrix's Noise into pitch. o2out (Poly Mod into the cutoff) takes Osc 2 per sample.
    // The oscillators and filters run on local copies for the chunk: through the bank reference
    // the compiler cannot tell their state from the buffers written each sample, and reloaded
    // and stored it all every sample.
    template <int kOsc, bool kPm, bool kExtra>
    void oscPass(Bank& B, const Flags& F, fv* __restrict x, fv* __restrict o2out, int n)
    {
        Osc<fv> o1 = B.o1, o2 = B.o2;
        fv inc1 = B.inc1.x, pw1 = B.pw1.x, sawA = B.sawA.x, pulA = B.pulA.x, subQ = B.subQ.x;
        const fv dInc1 = B.inc1.dx, dPw1 = B.pw1.dx, dSawA = B.sawA.dx, dPulA = B.pulA.dx, dSubQ = B.subQ.dx;
        fv inc2 = B.inc2.x, pw2 = B.pw2.x, sawB = B.sawB.x, pulB = B.pulB.x, lvl2 = B.lvl2.x;
        const fv dInc2 = B.inc2.dx, dPw2 = B.pw2.dx, dSawB = B.sawB.dx, dPulB = B.pulB.dx, dLvl2 = B.lvl2.dx;
        fv pmIdx = B.pmIdx.x, pmPw = B.pmPw.x, subS = B.subS.x, nz = B.noise.x;
        const fv dPmIdx = B.pmIdx.dx, dPmPw = B.pmPw.dx, dSubS = B.subS.dx, dNz = B.noise.dx;
        fv o2p = B.o2prev, sp = B.subPh;
        uv nr = B.nrng, mr = B.mrng;
        for (int i = 0; i < n; ++i)
        {
            inc1 += dInc1; pw1 += dPw1; sawA += dSawA; pulA += dPulA; subQ += dSubQ;
            fv i1 = inc1, p1 = pw1;
            if constexpr (kPm)
            {
                pmIdx += dPmIdx;
                pmPw += dPmPw;
                if (F.pmPitch) i1 = vmax(i1 * (1.0f + pmIdx * o2p), fv{});
                if (F.pmPw) p1 += pmPw * o2p;
            }
            if constexpr (kExtra)
                if (F.nzPitch) i1 *= fastExp2(F.nzPitchAmt * bipolarNoise<fv>(mr));
            Mix<fv> m1;
            m1.saw = sawA;
            m1.pulse = pulA;
            m1.sub = subQ;
            fv s = o1.next(i1, p1, m1);
            if constexpr (kOsc > 0)
            {
                inc2 += dInc2; pw2 += dPw2; sawB += dSawB; pulB += dPulB; lvl2 += dLvl2;
                Mix<fv> m2;
                m2.saw = sawB;
                m2.pulse = pulB;
                const fv y2 = kOsc == 2 ? o2.next(inc2, pw2, m2, o1) : o2.next(inc2, pw2, m2);
                o2p = y2;
                s += lvl2 * y2;
                if (o2out) o2out[i] = y2;
            }
            if constexpr (kExtra)
            {
                subS += dSubS;
                nz += dNz;
                if (F.subSine)
                {
                    sp += 0.5f * i1;
                    sp = sp >= 1.0f ? sp - 1.0f : sp;
                    s += subS * sinTurns(sp);
                }
                if (F.noise) s += nz * bipolarNoise<fv>(nr);
            }
            x[i] = s;
        }
        B.o1 = o1;
        if constexpr (kOsc > 0) B.o2 = o2;
        B.o2prev = o2p;
        B.subPh = sp;
        B.nrng = nr;
        B.mrng = mr;
    }

    // The filter, in place on x. kFilt: 0 Ladder, 1 SVF, 2 both (a type change's crossfade).
    // kCutMod: Poly Mod's Osc 2 or the matrix's Noise into the cutoff, per sample.
    template <int kFilt, bool kCutMod>
    void filterPass(Bank& B, const Flags& F, fv* __restrict x, const fv* __restrict o2, int n)
    {
        Ladder<fv> lad = B.lad;
        Svf<fv> svf = B.svf;
        fv cut = B.cut.x, res = B.res.x, morph = B.morph.x, pmCut = B.pmCut.x;
        const fv dCut = B.cut.dx, dRes = B.res.dx, dMorph = B.morph.dx, dPmCut = B.pmCut.dx;
        fv drive = F.drive;
        const fv dDrive = F.dDrive;
        uv fr = B.frng;
        for (int i = 0; i < n; ++i)
        {
            cut += dCut;
            res += dRes;
            drive += dDrive;
            fv c = cut;
            if constexpr (kCutMod)
            {
                pmCut += dPmCut;
                if (F.pmCut) c *= fastExp2(pmCut * o2[i]);
                if (F.nzCut) c *= fastExp2(F.nzCutAmt * bipolarNoise<fv>(fr));
            }
            if constexpr (kFilt == 0)
            {
                const LadderOut<fv> l = lad.process(x[i], c, res, drive);
                x[i] = F.w24 * l.lp24 + F.w12 * l.lp12;
            }
            else if constexpr (kFilt == 1)
            {
                morph += dMorph;
                x[i] = svf.process(x[i], c, res, drive).morph(morph);
            }
            else
            {
                morph += dMorph;
                const LadderOut<fv> l = lad.process(x[i], c, res, drive);
                x[i] = F.w24 * l.lp24 + F.w12 * l.lp12 + F.wS * svf.process(x[i], c, res, drive).morph(morph);
            }
        }
        B.frng = fr;
        if constexpr (kFilt != 1) B.lad = lad;
        if constexpr (kFilt != 0) B.svf = svf;
    }

    // ------------------------------------------------------------------ state

    Settings set_;
    Transport transport_;
    Bank banks_[kBanks];
    Voice voices_[kVoices];
    bool laneActive_[kCards] = {}, fresh_[kCards] = {};
    int8_t laneVoice_[kCards] = {};
    uint8_t laneCopy_[kCards] = {};
    float gate_[kCards] = {}, gateTarget_[kCards] = {}, gateStep_[kCards] = {}, laneGain_[kCards] = {};
    uint32_t laneRng_[kCards] = {};
    int capBanks_ = kBanks, newest_ = 0;
    int rrLane_[kBanks] = {};
    uint32_t order_ = 0, finished_ = 0;
    int blockPos_ = 0;

    float sr_ = 44100.0f;
    float cSmooth10_ = 0.0f, cSmooth5_ = 0.0f, cSmooth40_ = 0.0f, cDest_ = 0.0f, cGlide_ = 1.0f, glideIn_ = -1.0f;
    float wanderC_ = 0.0f, jitterC_ = 0.0f, fadeStep_ = 0.0f;
    int wanderHold_ = 22050, jitterHold_ = 1764;
    bool haveSettings_ = false;

    // Smoothed globals.
    OscSettings osc_[2];
    bool lvl2On_ = false;
    float sub_ = 0.0f, noise_ = 0.0f, pmEnv_ = 0.0f, pmOsc_ = 0.0f, detune_ = 0.0f, spread_ = 0.0f;
    float drift_ = 0.0f, vint_ = 0.0f, wobble_ = 0.0f, flutterAmt_ = 0.0f;
    float morph_ = 0.0f, cutLog_ = 14.0f, cutLogT_ = 14.0f, cutIn_ = -1.0f, res_ = 0.0f, drive_ = 0.0f, drivePrev_ = 0.0f;
    float hpfLog_ = 4.33f, hpfLogT_ = 4.33f;
    static constexpr float kHpfOff = 4.3576f;     // log2(20.5 Hz): the HPF at its bottom is skipped
    float envAmt_ = 0.0f, keyTrack_ = 0.0f, velFilter_ = 0.0f, velSens_ = 0.0f, hpfIn_ = -1.0f;
    float bendRaw_ = 0.0f, bendNow_ = 0.0f, wheel_ = 0.0f, wheelTarget_ = 0.0f, channelPressure_ = 0.0f;
    float envIn_[10] = {};
    float fw_[kNumFilterTypes] = {1.0f, 0.0f, 0.0f}, fwFrom_[kNumFilterTypes] = {1.0f, 0.0f, 0.0f};
    float fwStart_[kNumFilterTypes] = {1.0f, 0.0f, 0.0f}, fade_ = 1.0f;
    bool svfFresh_ = false, ladFresh_ = false;
    bool osc2Run_ = false, pmRun_ = false, subSineRun_ = false, noiseRun_ = false;   // this chunk

    // Matrix.
    Slot live_[kSlots], slots_[kSlots];
    int numSlots_ = 0;
    bool lfo1Used_ = false, wanderUsed_ = false, jitterUsed_ = false;
    uint32_t destUsed_ = 0, srcUsed_ = 0;
    static constexpr uint32_t kPerVoiceSources = 1u << kSrcKey | 1u << kSrcRandom | 1u << kSrcPressure | 1u << kSrcLfo1 |
                                                 1u << kSrcWander | 1u << kSrcJitter;
    float noiseAmt_[kNumDests] = {}, noiseTarget_[kNumDests] = {};

    // Modulators shared by every voice.
    Lfo lfo2_;
    float lfo2Value_ = 0.0f;
    double wowPhase_ = 0.0;
    Drift<float> wowWander_, flutter_;
    float wobSemis_ = 0.0f;
};

} // namespace mirage

#endif // MIRAGE_ENGINE_H
