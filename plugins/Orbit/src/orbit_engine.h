// orbit_engine.h - Orbit's eight voices: operators, filter, envelopes, LFOs and the matrix.
//
// SPDX-License-Identifier: MIT
//
// The engine knows nothing about MIDI or parameters. The plugin hands it a Settings snapshot
// once per block and tells it which voice to start, release or kill; the engine renders.
//
// Two rates:
//
//   control  every 16 samples (a chunk), all voices at once: envelopes, LFOs, glide, the
//            matrix and every value derived from them (operator frequencies and amplitudes,
//            filter cutoff and damping, pan). The end-of-chunk value of each is a target; the
//            audio loops ramp linearly to it, so nothing steps.
//   audio    every sample, all eight voices in one vector, in two passes per chunk: the
//            operators (phases, the four operators in algorithm order, carriers summed to
//            stereo), then the stereo filter and the voice gain. The matrix's Noise source is
//            added per sample to every destination it feeds (except the LFO rates, which only
//            exist at control rate).
//
// Without Noise in the matrix the operator pass runs on amplitudes formed at control rate
// (envelope x level for a carrier, x index for a modulator) and is compiled once per
// algorithm, so the routing is fixed in the code; the filter pass is compiled once per filter
// type. Noise needs the factors apart, per sample, and takes other loops. They all meet at
// every chunk boundary on the same values, so switching between them is seamless.
//
// Changing the algorithm, a wave or an operator mode changes the structure the operators are
// wired into. The new structure fades in over 10 ms while the old one, with its own copy of
// D's feedback memory, fades out. Changing the filter type crossfades the outputs the same way.
//
// Drift: every operator of every voice wanders in pitch on its own slow path (the shared analog
// core's Drift<T>, one per operator, one lane per voice), so the ratios between the operators
// move and the FM timbre beats and breathes. At 0 nothing of it runs and the engine renders
// exactly what it rendered before Drift existed.

#ifndef ORBIT_ENGINE_H
#define ORBIT_ENGINE_H

#include "orbit_dsp.h"
#include "../../../shared/peacock/analog.h"

#include <cmath>
#include <cstdint>

namespace orbit {

enum Source { kSrcOff = 0, kSrcLfo1, kSrcLfo2, kSrcModEnv, kSrcVelocity, kSrcKey, kSrcWheel, kSrcPressure,
              kSrcRandom, kSrcNoise, kNumSources };
enum Dest { kDstPitch = 0, kDstIndex, kDstFeedback, kDstLevelA, kDstLevelB, kDstLevelC, kDstLevelD, kDstCutoff,
            kDstReso, kDstPan, kDstAmp, kDstLfo1Rate, kDstLfo2Rate, kNumDests };
enum FilterType { kLp24 = 0, kLp12, kBp, kHp, kNumFilterTypes };
enum { kSlots = 8 };

struct OpSettings
{
    float ratio = 1.0f;          // ratio x 2^(Fine / 1200)
    float level = 1.0f;          // 0..1
    int wave = kSine;
    int mode = kModeFM;
    float velSens = 0.0f;        // 0..1
    float keyScale = 0.0f;       // -1..1
    float pan = 0.0f;            // -1..1
    float atkMs = 2.0f, decMs = 1000.0f, sus = 0.5f, relMs = 600.0f;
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
    int algo = 3;
    float fb = 0.2f, index = 1.0f, spread = 0.3f;
    float cutoffHz = 18000.0f, res = 0.1f, envAmt = 0.0f;
    int ftype = kLp24;
    float glideMs = 0.0f, transpose = 0.0f, bendRange = 2.0f;
    OpSettings op[kOps];
    LfoSettings lfo[2];
    float matkMs = 5.0f, mdecMs = 600.0f, msus = 0.0f, mrelMs = 400.0f;
    Slot slot[kSlots];
    float drift = 0.0f;          // 0..1: each operator wanders up to kDriftCents
};

// Drift at 100 %: the core's Drift<T> (about -1..1, RMS 0.4) scaled to 25 ct, so 10 ct RMS, the
// set's Drift (Mirage, Ember). The four operators' paths turn at slightly different speeds
// around Mirage's 0.35 Hz.
constexpr float kDriftCents = 25.0f;
constexpr float kDriftHz = 0.35f;
constexpr float kDriftSpeed[kOps] = {1.0f, 1.13f, 0.89f, 1.27f};

struct Transport
{
    double bpm = 120.0, ppq = 0.0;
    bool playing = false;
};

class Engine
{
public:
    static constexpr float kVoiceGain = 0.12f;     // see README: the default 4-note chord peaks near -6 dBFS
    // D's feedback: 1.5 rad peak, averaged over two samples, in phase units (2^32 per turn).
    // |h1 + h2| <= 2.4 keeps it under 0.3 turn, inside an int32.
    static constexpr float kFbScale = 1.5f / kTwoPi * 0.5f * 4294967296.0f;

    void prepare(double sampleRate)
    {
        sr_ = (float)sampleRate;
        tables_ = &WaveTables::get();
        const float n = (float)kChunk;
        cSmooth10_ = 1.0f - std::exp(-n / (0.010f * sr_));
        cSmooth5_ = 1.0f - std::exp(-n / (0.005f * sr_));
        cDest_ = 1.0f - std::exp(-n / (0.002f * sr_));
        gateStep_ = n / (0.008f * sr_);
        fadeStep_ = 1.0f / (0.010f * sr_);
        glideIn_ = -1.0f;
        for (int v = 0; v < kVoices; ++v)
        {
            lfo1_[v].rng = 0x2545F491u + 0x9E3779B9u * (uint32_t)(v + 1);
            rngVoice_[v] = 0x1234567u * (uint32_t)(v + 3);
        }
        lfo2_.rng = 0xB5297A4Du;
        const uv seeds = {0x9E3779B9u, 0x7F4A7C15u, 0x85EBCA6Bu, 0xC2B2AE35u,
                          0x27D4EB2Fu, 0x165667B1u, 0xD3A2646Cu, 0xFD7046C5u};
        for (int k = 0; k < kOps; ++k) S_.nz[k].rng = seeds * (uint32_t)(2 * k + 1);   // odd: never zero
        S_.mrng = seeds * 0x2545F491u;
        for (int k = 0; k < kOps; ++k)
        {
            drift_[k].setRate(kDriftHz * kDriftSpeed[k], sr_ / n);
            for (int l = 0; l < kLanes; ++l) drift_[k].seed(l, 0x5EED0000u + (uint32_t)(k * kLanes + l));
        }
        reset();
    }

    void reset()
    {
        for (int v = 0; v < kVoices; ++v) clearVoice(v);
        lfo2_.restart();
        lfo2Value_ = 0.0f;
        structFade_ = 1.0f;
        haveSettings_ = false;
    }

    // Once per block, before render(). The first call after prepare/reset snaps every smoothed
    // value to its target.
    void setSettings(const Settings& s, const Transport& t)
    {
        set_ = s;
        transport_ = t;
        for (int k = 0; k < kOps; ++k)
        {
            const OpSettings& o = s.op[k];
            env_[k].set(o.atkMs, o.decMs, o.sus, o.relMs, sr_);
            if (o.ratio != ratioIn_[k]) { ratioIn_[k] = o.ratio; ratioLogT_[k] = std::log2(o.ratio); }
        }
        if (s.cutoffHz != cutIn_) { cutIn_ = s.cutoffHz; cutLogT_ = std::log2(s.cutoffHz); }
        menv_.set(s.matkMs, s.mdecMs, s.msus, s.mrelMs, sr_);
        if (s.glideMs != glideIn_)
        {
            glideIn_ = s.glideMs;
            cGlide_ = s.glideMs <= 0.0f ? 1.0f : 1.0f - std::exp(-(float)kChunk * 3.0f / (s.glideMs * 0.001f * sr_));
        }

        Structure st{(uint8_t)s.algo, {}, {}};
        for (int k = 0; k < kOps; ++k) { st.wave[k] = (uint8_t)s.op[k].wave; st.mode[k] = (uint8_t)s.op[k].mode; }
        if (!haveSettings_)
        {
            cur_ = old_ = st;
            structFade_ = 1.0f;
            updateSlots(1.0f);
            snapGlobals();
            for (int f = 0; f < kNumFilterTypes; ++f) fw_[f] = f == s.ftype ? 1.0f : 0.0f;
            haveSettings_ = true;
        }
        else if (!(st == cur_) && structFade_ >= 1.0f)
        {
            old_ = cur_;
            cur_ = st;
            structFade_ = 0.0f;
            S_.g1 = S_.h1;
            S_.g2 = S_.h2;
            for (int k = 0; k < kOps; ++k) S_.gnz[k] = S_.nz[k];
        }
    }

    float bendSemitones() const { return bendNow_; }
    void setBend(float bipolar) { bendRaw_ = bipolar; }
    void setWheel(float v01) { wheelTarget_ = v01; }
    void setChannelPressure(float v01)
    {
        channelPressure_ = v01;
        for (float& p : pressTarget_) p = v01;
    }
    void setPolyPressure(int note, float v01)
    {
        for (int v = 0; v < kVoices; ++v)
            if (active_[v] && note_[v] == note) pressTarget_[v] = v01;
    }

    // Start (or restart) voice v on a note. legato keeps its envelopes and LFO running; glide
    // starts the pitch from where the voice is (only if it is sounding).
    void start(int v, int note, float velocity01, bool legato, bool glide)
    {
        const bool sounding = active_[v];
        if (!sounding) freshVoice(v);
        note_[v] = note;
        target_[v] = (float)note;
        if (!(glide && sounding)) pitch_[v] = (float)note;
        vel_[v] = velocity01;
        key_[v] = clampf(((float)note - 60.0f) / 48.0f, -1.0f, 1.0f);
        rnd_[v] = 0.5f * (voiceRandom(v) + 1.0f);
        pressTarget_[v] = channelPressure_;
        if (!sounding) press_[v] = channelPressure_;
        gateTarget_[v] = 1.0f;
        active_[v] = true;
        newest_ = v;
        if (!legato || !sounding)
        {
            for (int k = 0; k < kOps; ++k) env_v_[k].trigger(v);
            menv_v_.trigger(v);
            lfo1_[v].restart();
            lfo1Y_[v] = 0.0f;
        }
    }

    void release(int v)
    {
        if (!active_[v]) return;
        for (int k = 0; k < kOps; ++k) env_v_[k].release(v);
        menv_v_.release(v);
    }

    // Fade out over 8 ms and free the voice (program change, All Sound Off, mode change).
    void kill(int v)
    {
        if (active_[v]) gateTarget_[v] = 0.0f;
    }
    void killAll() { for (int v = 0; v < kVoices; ++v) kill(v); }

    bool active(int v) const { return active_[v]; }
    float pitchOf(int v) const { return pitch_[v]; }
    int newest() const { return newest_; }
    float envOf(int v, int k) const { return active_[v] ? env_v_[k].y[v] : 0.0f; }
    // How loud a voice is now, for Steal's Quietest and for which released voice gives way:
    // its loudest operator envelope x velocity x its gate.
    float loudness(int v) const
    {
        if (!active_[v]) return 0.0f;
        float m = 0.0f;
        for (int k = 0; k < kOps; ++k) m = m > env_v_[k].y[v] ? m : env_v_[k].y[v];
        return m * vel_[v] * gate_[v];
    }
    int numActive() const { int n = 0; for (bool a : active_) n += a ? 1 : 0; return n; }

    // Voices that finished since the last call, as a bit mask (the plugin frees their slots).
    uint32_t takeFinished() { const uint32_t f = finished_; finished_ = 0; return f; }

    void beginBlock() { blockPos_ = 0; }

    // Adds frames [from, to) into L and R.
    void render(float* L, float* R, int from, int to)
    {
        while (from < to)
        {
            const int n = to - from < kChunk ? to - from : kChunk;
            const bool any = numActive() > 0;
            controlChunk(n, any);
            if (any) audio(L + from, R + from, n);
            else
            {
                // Nothing sounds: fades have nothing to fade.
                structFade_ = 1.0f;
                for (int f = 0; f < kNumFilterTypes; ++f) fw_[f] = f == set_.ftype ? 1.0f : 0.0f;
            }
            endChunk(n);
            from += n;
        }
    }

private:
    struct Structure
    {
        uint8_t algo;
        uint8_t wave[kOps];
        uint8_t mode[kOps];
        bool operator==(const Structure& o) const
        {
            return algo == o.algo && std::memcmp(wave, o.wave, kOps) == 0 && std::memcmp(mode, o.mode, kOps) == 0;
        }
    };

    // A value ramped across one chunk: the value at its start, the per-sample step, and the
    // target it reaches at its end (where the next chunk starts).
    struct Ramp
    {
        fv x = {}, dx = {}, end = {};
    };

    // The state of the eight lanes.
    struct Lanes
    {
        uv ph[kOps] = {};
        Ramp inc[kOps];                       // phase increment, 2^32 per turn
        Ramp car[kOps];                       // envelope x level: a carrier's amplitude
        Ramp mod[kOps];                       // envelope x level x index: a modulator's depth
        Ramp evk[kOps], lvl[kOps], idx;       // the factors apart, for Noise. evk = envelope x
                                              // velocity x key x anti-alias fade
        Ramp fb;                              // D feedback, phase units per unit of history
        fv h1 = {}, h2 = {}, g1 = {}, g2 = {}; // D's last two raw samples (new, old structure)
        NoiseOsc nz[kOps], gnz[kOps];
        uv mrng = {};                         // the matrix Noise source
        Ramp g, k;                            // filter tan(pi fc / sr) and damping
        fv a1 = {}, b1 = {};                  // the sections' 1 / (1 + g (g + k)), last sample
        fv sL1 = {}, sL2 = {}, sR1 = {}, sR2 = {};   // first section state
        fv tL1 = {}, tL2 = {}, tR1 = {}, tR2 = {};   // second section (LP 24)
        Ramp balL, balR;                      // gate x voice gain x amp x balance
        Ramp pan, amp, gv;                    // the factors apart, for Noise
        const float* tab[kOps][kLanes] = {};  // wave tables of the current structure
        const float* otab[kOps][kLanes] = {}; // and of the one fading out
    };

    static float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

    // Moves x towards target by the fraction c, landing on it once within eps. True if x moved.
    static bool approach(float& x, float target, float c, float eps)
    {
        if (x == target) return false;
        const float d = target - x;
        x = std::fabs(d) < eps ? target : x + d * c;
        return true;
    }

    float voiceRandom(int v)
    {
        uint32_t& s = rngVoice_[v];
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        return (float)(int32_t)s * (1.0f / 2147483648.0f);
    }

    void clearVoice(int v)
    {
        active_[v] = false;
        fresh_[v] = true;
        for (int k = 0; k < kOps; ++k) env_v_[k].clear(v);
        menv_v_.clear(v);
        gate_[v] = 1.0f;
        gateTarget_[v] = 1.0f;
        lfo1Y_[v] = 0.0f;
        for (int d = 0; d < kNumDests; ++d) dest_[d][v] = 0.0f;
        Lanes& S = S_;
        // The ramps that start from where they ended (not snapped for a fresh voice) start
        // from silence.
        for (int k = 0; k < kOps; ++k)
        {
            S.evk[k].end[v] = 0.0f; S.car[k].end[v] = 0.0f; S.mod[k].end[v] = 0.0f;
        }
        S.gv.end[v] = S.balL.end[v] = S.balR.end[v] = 0.0f;
        S.sL1[v] = S.sL2[v] = S.sR1[v] = S.sR2[v] = 0.0f;
        S.tL1[v] = S.tL2[v] = S.tR1[v] = S.tR2[v] = 0.0f;
        S.h1[v] = S.h2[v] = S.g1[v] = S.g2[v] = 0.0f;
    }

    // A voice about to sound from silence: phases from zero, so every note of a patch starts the
    // same way, and its ramps snap instead of sliding from whatever the lane held before.
    void freshVoice(int v)
    {
        clearVoice(v);
        for (int k = 0; k < kOps; ++k) S_.ph[k][v] = 0u;
    }

    void snapGlobals()
    {
        const Settings& s = set_;
        for (int k = 0; k < kOps; ++k)
        {
            ratioLog_[k] = ratioLogT_[k];
            ratioMul_[k] = s.op[k].ratio;
            level_[k] = s.op[k].level;
            velSens_[k] = s.op[k].velSens;
            keyScale_[k] = s.op[k].keyScale;
            opPan_[k] = s.op[k].pan;
            panGains(k);
        }
        panLStart_ = panLEnd_;
        panRStart_ = panREnd_;
        index_ = s.index; fb_ = s.fb; spread_ = s.spread;
        cutLog_ = cutLogT_; res_ = s.res; envAmt_ = s.envAmt;
        transpose_ = s.transpose;
        driftAmt_ = s.drift;
        bendNow_ = bendRaw_ * s.bendRange;
        wheel_ = wheelTarget_;
        for (int d = 0; d < kNumDests; ++d) noiseAmt_[d] = noiseTarget_[d];
    }

    // Matrix slots. A slot's amount moves in 10 ms; a slot whose source or destination changes
    // fades its old route out first and the new one in after, so switching a sounding route
    // never steps (measured before: Mod 2 LFO 2 -> Pan switched Off, a 10x click ratio). The
    // live routes go to slots_, Noise apart in noiseTarget_ (it is added per sample). c = 1
    // snaps.
    void updateSlots(float c)
    {
        numSlots_ = 0;
        lfo1Used_ = false;
        for (float& a : noiseTarget_) a = 0.0f;
        for (int i = 0; i < kSlots; ++i)
        {
            const Slot& sl = set_.slot[i];
            Slot& l = live_[i];
            const bool on = sl.src != kSrcOff && sl.dst >= 0 && sl.dst < kNumDests;
            if (on && (c >= 1.0f || l.amt == 0.0f)) { l.src = sl.src; l.dst = sl.dst; }
            const float target = on && sl.src == l.src && sl.dst == l.dst ? sl.amt : 0.0f;
            if (c >= 1.0f) l.amt = target;
            else approach(l.amt, target, c, 1.0e-5f);
            if (l.amt == 0.0f) continue;
            if (l.src == kSrcNoise) noiseTarget_[l.dst] += l.amt;
            else slots_[numSlots_++] = l;
            if (l.src == kSrcLfo1) lfo1Used_ = true;
        }
    }

    // Equal-power gains for an operator's pan.
    void panGains(int k)
    {
        const float t = (opPan_[k] + 1.0f) * 0.25f * 3.14159265f;
        panLEnd_[k] = std::cos(t);
        panREnd_[k] = std::sin(t);
    }

    // ------------------------------------------------------------------ control rate

    void controlChunk(int n, bool any)
    {
        const Settings& s = set_;
        const bool full = n == kChunk;
        auto part = [&](float c) { return full ? c : 1.0f - std::pow(1.0f - c, (float)n / kChunk); };
        const float cs = part(cSmooth10_), cf = part(cSmooth5_), cd = part(cDest_), cg = part(cGlide_);

        // Global smoothing (10 ms; pitch-like values 5 ms). Exponentials and trig only while
        // a value moves.
        panLStart_ = panLEnd_;
        panRStart_ = panREnd_;
        for (int k = 0; k < kOps; ++k)
        {
            if (approach(ratioLog_[k], ratioLogT_[k], cf, 1.0e-6f)) ratioMul_[k] = std::exp2(ratioLog_[k]);
            approach(level_[k], s.op[k].level, cs, 1.0e-6f);
            approach(velSens_[k], s.op[k].velSens, cs, 1.0e-6f);
            approach(keyScale_[k], s.op[k].keyScale, cs, 1.0e-6f);
            if (approach(opPan_[k], s.op[k].pan, cs, 1.0e-6f)) panGains(k);
        }
        approach(index_, s.index, cs, 1.0e-6f);
        approach(fb_, s.fb, cs, 1.0e-6f);
        approach(spread_, s.spread, cs, 1.0e-6f);
        approach(cutLog_, cutLogT_, cs, 1.0e-5f);
        approach(res_, s.res, cs, 1.0e-6f);
        approach(envAmt_, s.envAmt, cs, 1.0e-6f);
        approach(transpose_, s.transpose, cf, 1.0e-5f);
        approach(driftAmt_, s.drift, cs, 1.0e-6f);
        approach(bendNow_, bendRaw_ * s.bendRange, cf, 1.0e-5f);
        approach(wheel_, wheelTarget_, cs, 1.0e-6f);
        updateSlots(cs);
        anyNoise_ = false;
        for (int d = 0; d < kNumDests; ++d)
        {
            approach(noiseAmt_[d], noiseTarget_[d], cs, 1.0e-5f);
            if (noiseAmt_[d] != 0.0f) anyNoise_ = true;
        }

        // LFO 2: one for every voice. Synced and playing, it is locked to the song position.
        {
            const LfoSettings& L = s.lfo[1];
            const float m = dest_[kDstLfo2Rate][newest_];
            const double rateMod = m == 0.0f ? 1.0 : std::exp2(3.0 * (double)m);
            if (L.sync && transport_.playing && L.beats > 0.0f)
            {
                const double ppq = transport_.ppq + (double)(blockPos_ + n) / sr_ * transport_.bpm / 60.0;
                double ph = ppq / (double)L.beats;
                ph -= std::floor(ph);
                lfo2Value_ = lfo2_.setPhase(ph, L.shape);
            }
            else
            {
                const double hz = (L.sync ? 1.0 / ((double)L.beats * 60.0 / safeBpm()) : (double)L.hz) * rateMod;
                lfo2Value_ = lfo2_.advance(hz * n / sr_, L.shape);
            }
        }
        if (!any) return;

        // Envelopes, glide, pressure and the kill gate, all voices at once.
        for (int k = 0; k < kOps; ++k) env_v_[k].advance(env_[k], n);
        menv_v_.advance(menv_, n);
        vstore(pitch_, vload(pitch_) + (vload(target_) - vload(pitch_)) * cg);
        vstore(press_, vload(press_) + (vload(pressTarget_) - vload(press_)) * cs);
        {
            const float gs = gateStep_ * (float)n / kChunk;
            const fv g = vload(gate_), t = vload(gateTarget_);
            vstore(gate_, g < t ? vmin(g + gs, t) : vmax(g - gs, t));
        }

        // LFO 1, one per voice, only while a slot listens to it (it restarts with each note).
        if (lfo1Used_)
        {
            const LfoSettings& L1 = s.lfo[0];
            const double lfo1Hz = L1.sync ? 1.0 / ((double)L1.beats * 60.0 / safeBpm()) : (double)L1.hz;
            for (int v = 0; v < kVoices; ++v)
            {
                if (!active_[v]) continue;
                const float m = dest_[kDstLfo1Rate][v];
                const double rateMod = m == 0.0f ? 1.0 : std::exp2(3.0 * (double)m);
                lfo1Y_[v] = lfo1_[v].advance(lfo1Hz * rateMod * n / sr_, L1.shape);
            }
        }
        controlLanes(n, cd);
    }

    double safeBpm() const { return transport_.bpm > 1.0 && transport_.bpm < 999.0 ? transport_.bpm : 120.0; }

    // Sets a ramp from where it ended (or, in `snap` lanes, from `end` itself: voices that have
    // just started from silence) to `end` over the chunk.
    static void ramp(Ramp& r, fv end, float invN, iv snap)
    {
        r.x = snap != 0 ? end : r.end;
        r.dx = (end - r.x) * invN;
        r.end = end;
    }

    // Vector part of the control step: matrix, then every ramp target.
    void controlLanes(int n, float cd)
    {
        Lanes& S = S_;
        const float inv = 1.0f / (float)n;
        iv fresh;
        fv live;
        for (int l = 0; l < kLanes; ++l)
        {
            fresh[l] = fresh_[l] ? -1 : 0;
            live[l] = active_[l] ? 1.0f : 0.0f;
        }
        const iv none = {};

        // Sources.
        fv src[kNumSources];
        src[kSrcOff] = vf(0.0f);
        src[kSrcLfo1] = vload(lfo1Y_);
        src[kSrcLfo2] = vf(lfo2Value_);
        src[kSrcModEnv] = menv_v_.y;
        src[kSrcVelocity] = vload(vel_);
        src[kSrcKey] = vload(key_);
        src[kSrcWheel] = vf(wheel_);
        src[kSrcPressure] = vload(press_);
        src[kSrcRandom] = vload(rnd_);
        src[kSrcNoise] = vf(0.0f);

        // Matrix, then a 2 ms smoother per destination (a square LFO or a slot switched on then
        // moves a level in a soft step, not a click). A destination that nothing feeds settles
        // on exactly zero, so the LFO rates can skip their exponential.
        fv raw[kNumDests];
        for (fv& r : raw) r = vf(0.0f);
        for (int i = 0; i < numSlots_; ++i) raw[slots_[i].dst] += slots_[i].amt * src[slots_[i].src];
        fv d[kNumDests];
        for (int k = 0; k < kNumDests; ++k)
        {
            fv cur = vload(dest_[k]);
            cur += (raw[k] - cur) * cd;
            cur = ((raw[k] == 0.0f) & (vabs(cur) < 1.0e-6f)) != 0 ? vf(0.0f) : cur;
            vstore(dest_[k], cur);
            d[k] = cur;
        }

        // Pitch: note (glided) + bend + transpose + spread detune + matrix (24 st at 100 %).
        const fv spreadSign = {1.0f, -1.0f, 1.0f, -1.0f, 1.0f, -1.0f, 1.0f, -1.0f};
        const fv spreadPan = spreadSign * (0.6f * spread_);
        const fv semis = vload(pitch_) + (bendNow_ + transpose_) + spreadSign * (0.15f * spread_) + 24.0f * d[kDstPitch];
        const fv fVoice = 440.0f * exp2v((semis - 69.0f) * (1.0f / 12.0f));

        const fv vel = vload(vel_);
        const fv noteOct = (vload(target_) - 60.0f) * (1.0f / 12.0f);
        const float incScale = 4294967296.0f / sr_;
        const fv idx = vclamp(index_ + d[kDstIndex], 0.0f, 2.0f);
        const bool fading = structFade_ < 1.0f;
        const bool drifting = driftAmt_ > 0.0f;
        const float driftOct = driftAmt_ * (kDriftCents / 1200.0f);
        for (int k = 0; k < kOps; ++k)
        {
            fv hz = fVoice * ratioMul_[k];
            if (drifting) hz *= exp2v(drift_[k].next() * driftOct);
            const fv incEnd = vmin(hz * incScale, vf(0.49f * 4294967296.0f));
            const fv aa = vclamp((22000.0f - hz) * (1.0f / 4000.0f), 0.0f, 1.0f);
            // Vel Sens: level x (1 - VelSens x (1 - velocity)). Key Scale: 6 dB per octave
            // from MIDI 60 at 100 %, at most +12 dB.
            const fv velGain = 1.0f - velSens_[k] * (1.0f - vel);
            const fv keyGain = keyScale_[k] == 0.0f ? vf(1.0f) : vmin(exp2v(noteOct * (keyScale_[k] * 0.99657843f)), vf(4.0f));
            const fv evkEnd = env_v_[k].y * velGain * keyGain * aa * live;
            const fv lvlEnd = vclamp(level_[k] + d[kDstLevelA + k], 0.0f, 1.0f);
            const bool table = isTable(cur_.wave[k]), otable = fading && isTable(old_.wave[k]);
            if (table || otable)
            {
                const iv band = toInt(vmax(2.0f * fastLog2(hz * (1.0f / WaveTables::kBaseHz)), vf(0.0f)));
                for (int l = 0; l < kLanes; ++l)
                {
                    if (table) S.tab[k][l] = tables_->band(cur_.wave[k], band[l]);
                    if (otable) S.otab[k][l] = tables_->band(old_.wave[k], band[l]);
                }
            }
            ramp(S.inc[k], incEnd, inv, fresh);
            ramp(S.evk[k], evkEnd, inv, none);
            ramp(S.lvl[k], lvlEnd, inv, fresh);
            const fv a = evkEnd * lvlEnd;
            ramp(S.car[k], a, inv, none);
            ramp(S.mod[k], a * idx, inv, none);
        }
        ramp(S.idx, idx, inv, fresh);
        ramp(S.fb, vclamp(fb_ + d[kDstFeedback], 0.0f, 1.0f) * kFbScale, inv, fresh);

        // Filter: cutoff in octaves, Env Amt moves it +-5 octaves with the mod envelope, the
        // matrix +-5 octaves. g = tan(pi fc / sr) from the polynomial sine.
        const fv oct = cutLog_ + (5.0f * envAmt_) * menv_v_.y + 5.0f * d[kDstCutoff];
        const fv fc = vclamp(exp2v(oct), 20.0f, 0.45f * sr_);
        const uv phase = (uv)toInt(fc * (2147483648.0f / sr_));          // pi fc / sr rad = fc / (2 sr) turns
        const fv gEnd = sineOf(phase) * rcpv(sineOf(phase + 0x40000000u));
        const fv r = vclamp(res_ + d[kDstReso], 0.0f, 1.0f);
        const fv kEnd = 2.0f * exp2v(r * -6.64385619f);                   // 2 x 0.01^res: Q 0.5 .. 50
        // A fresh lane's coefficient seeds start exact (see filterPass). So do those of a lane
        // that does not sound: it filters zeros, but its g froze through the last silence and
        // would otherwise cover the distance to the new cutoff within the next chunk, however
        // short, too fast for the seeds to follow.
        const iv snap = fresh | (live == 0.0f);
        ramp(S.g, gEnd, inv, snap);
        ramp(S.k, kEnd, inv, snap);
        S.a1 = snap != 0 ? rcpv(1.0f + gEnd * (gEnd + kEnd)) : S.a1;
        S.b1 = snap != 0 ? rcpv(1.0f + gEnd * (gEnd + kSecondK)) : S.b1;

        // Voice output: balance (spread + matrix Pan), Amp (1 + m), the kill gate and voice gain.
        const fv panEnd = vclamp(spreadPan + d[kDstPan], -1.0f, 1.0f);
        const fv ampEnd = vclamp(1.0f + d[kDstAmp], 0.0f, 2.0f);
        const fv gvEnd = vload(gate_) * kVoiceGain * live;
        ramp(S.pan, panEnd, inv, fresh);
        ramp(S.amp, ampEnd, inv, fresh);
        ramp(S.gv, gvEnd, inv, none);
        const fv gain = gvEnd * ampEnd;
        ramp(S.balL, gain * (1.0f - vmax(panEnd, vf(0.0f))), inv, none);
        ramp(S.balR, gain * (1.0f + vmin(panEnd, vf(0.0f))), inv, none);

        for (bool& f : fresh_) f = false;
    }

    static bool isTable(int wave) { return wave >= kTri && wave <= kHalf; }

    // The second LP 24 section: Q 0.707, never peaks.
    static constexpr float kSecondK = 1.41421356f;

    // After the audio of a chunk: finish voices whose carriers have all gone quiet (those of
    // both structures while they crossfade) and voices the kill gate has closed.
    void endChunk(int n)
    {
        blockPos_ += n;
        uint8_t carriers = kAlgorithms[cur_.algo].carriers;
        if (structFade_ < 1.0f) carriers |= kAlgorithms[old_.algo].carriers;
        iv silent = vf(0.0f) == 0.0f;
        for (int k = 0; k < kOps; ++k)
            if ((carriers >> k) & 1) silent &= env_v_[k].idleMask();
        const iv done = silent | ((vload(gateTarget_) <= 0.0f) & (vload(gate_) <= 0.0f));
        for (int v = 0; v < kVoices; ++v)
        {
            if (!active_[v] || done[v] == 0) continue;
            clearVoice(v);
            finished_ |= 1u << v;
        }
    }

    // ------------------------------------------------------------------ audio rate

    // One chunk: the operator pass into a stereo buffer, the filter pass into another, then each
    // sample's eight voices summed into the output.
    void audio(float* L, float* R, int n)
    {
        fv carL[kChunk], carR[kChunk], noise[kChunk], outL[kChunk], outR[kChunk];
        const bool noisy = anyNoise_;
        if (structFade_ < 1.0f)
        {
            if (noisy) operators<-1, true>(carL, carR, noise, n); else operators<-1, false>(carL, carR, noise, n);
        }
        else
        {
            switch (cur_.algo)
            {
                case 0: operatorsSettled<0>(noisy, carL, carR, noise, n); break;
                case 1: operatorsSettled<1>(noisy, carL, carR, noise, n); break;
                case 2: operatorsSettled<2>(noisy, carL, carR, noise, n); break;
                case 3: operatorsSettled<3>(noisy, carL, carR, noise, n); break;
                case 4: operatorsSettled<4>(noisy, carL, carR, noise, n); break;
                case 5: operatorsSettled<5>(noisy, carL, carR, noise, n); break;
                case 6: operatorsSettled<6>(noisy, carL, carR, noise, n); break;
                default: operatorsSettled<7>(noisy, carL, carR, noise, n); break;
            }
        }

        const bool noisyFilter = noisy && (noiseAmt_[kDstCutoff] != 0.0f || noiseAmt_[kDstReso] != 0.0f
                                           || noiseAmt_[kDstPan] != 0.0f || noiseAmt_[kDstAmp] != 0.0f);
        bool settled = true;
        for (int f = 0; f < kNumFilterTypes; ++f) settled = settled && fw_[f] == (f == set_.ftype ? 1.0f : 0.0f);
        switch (settled ? set_.ftype : -1)
        {
            case kLp24: filterTyped<kLp24>(noisyFilter, carL, carR, noise, outL, outR, n); break;
            case kLp12: filterTyped<kLp12>(noisyFilter, carL, carR, noise, outL, outR, n); break;
            case kBp: filterTyped<kBp>(noisyFilter, carL, carR, noise, outL, outR, n); break;
            case kHp: filterTyped<kHp>(noisyFilter, carL, carR, noise, outL, outR, n); break;
            default: filterTyped<-1>(noisyFilter, carL, carR, noise, outL, outR, n); break;
        }

        // Each sample's lanes summed, four samples at a time.
        int i = 0;
        for (; i + 4 <= n; i += 4)
        {
            const f4 sl = hsum4(outL[i], outL[i + 1], outL[i + 2], outL[i + 3]);
            const f4 sr = hsum4(outR[i], outR[i + 1], outR[i + 2], outR[i + 3]);
            f4 l, r;
            std::memcpy(&l, L + i, sizeof l);
            std::memcpy(&r, R + i, sizeof r);
            l += sl;
            r += sr;
            std::memcpy(L + i, &l, sizeof l);
            std::memcpy(R + i, &r, sizeof r);
        }
        for (; i < n; ++i) { L[i] += hsum(outL[i]); R[i] += hsum(outR[i]); }
    }

    template <int Algo>
    void operatorsSettled(bool noisy, fv* carL, fv* carR, fv* noise, int n)
    {
        if (noisy) operators<Algo, true>(carL, carR, noise, n); else operators<Algo, false>(carL, carR, noise, n);
    }

    template <int FT>
    void filterTyped(bool noisy, const fv* inL, const fv* inR, const fv* noise, fv* outL, fv* outR, int n)
    {
        if (noisy) filterPass<FT, true>(inL, inR, noise, outL, outR, n);
        else filterPass<FT, false>(inL, inR, noise, outL, outR, n);
    }

    __attribute__((always_inline)) static inline fv wave(int w, int k, uv p, uv inc, NoiseOsc* nz,
                                                         const float* const (*tab)[kLanes])
    {
        switch (w)
        {
            case kSine: return sineOf(p);
            case kNoise: return nz[k].next(p, (iv)inc > (1 << 30));
            default: return tableRead(tab[k], p);
        }
    }

    // Operator K (C, B or A) of one structure, after the operators that can modulate it.
    // Every operator's raw output stays within +-4 (waves within 1.2, Fold within 1, Ring
    // clamped) and a modulator's depth within 8 (level 1 x index 2 x key scale 4), so the
    // phase modulation of three modulators stays under 100 turns: withPm needs no clamp.
    template <int K>
    __attribute__((always_inline)) static inline void opStep(
        const Algorithm& al, const Structure& st, const uv (&ph)[kOps], const uv (&inc)[kOps],
        const fv (&mA)[kOps], const fv (&cA)[kOps], f4 pl, f4 pr, NoiseOsc* nz,
        const float* const (*tab)[kLanes], fv (&y)[kOps], fv& l, fv& r)
    {
        const uint8_t from = al.into[K];
        fv raw;
        if (!from)
            raw = wave(st.wave[K], K, ph[K], inc[K], nz, tab);
        else
        {
            fv in = vf(0.0f);
            for (int j = K + 1; j < kOps; ++j)
                if ((from >> j) & 1) in += y[j];
            switch (st.mode[K])
            {
                case kModeRing: raw = vclamp(wave(st.wave[K], K, ph[K], inc[K], nz, tab) * in, -4.0f, 4.0f); break;
                case kModeFold: raw = foldTri(wave(st.wave[K], K, ph[K], inc[K], nz, tab) + in); break;
                default: raw = wave(st.wave[K], K, withPm(ph[K], in), inc[K], nz, tab); break;
            }
        }
        if ((al.carriers >> K) & 1)
        {
            const fv c = raw * cA[K];
            l += c * pl[K];
            r += c * pr[K];
        }
        else y[K] = raw * mA[K];
    }

    // One sample of one structure: D (with feedback), then C, B, A. A carrier goes straight into
    // the stereo sum, a modulator into the operators it feeds. (No algorithm has an operator
    // that is both.)
    __attribute__((always_inline)) static inline void evalStructure(
        const Algorithm& al, const Structure& st, const uv (&ph)[kOps], const uv (&inc)[kOps],
        const fv (&mA)[kOps], const fv (&cA)[kOps], f4 pl, f4 pr, fv fb, fv& h1, fv& h2,
        NoiseOsc* nz, const float* const (*tab)[kLanes], fv& outL, fv& outR)
    {
        fv y[kOps];
        fv l = vf(0.0f), r = vf(0.0f);
        {
            // fb x h2 is ready a sample early, so the feedback path is one multiply-add, a
            // conversion, the phase offset and the wave.
            const fv pm = fb * h1 + fb * h2;
            const fv raw = wave(st.wave[3], 3, ph[3] + (uv)toInt(pm), inc[3], nz, tab);
            h2 = h1;
            h1 = raw;
            if (al.carriers & kD)
            {
                const fv c = raw * cA[3];
                l += c * pl[3];
                r += c * pr[3];
            }
            else y[3] = raw * mA[3];
        }
        opStep<2>(al, st, ph, inc, mA, cA, pl, pr, nz, tab, y, l, r);
        opStep<1>(al, st, ph, inc, mA, cA, pl, pr, nz, tab, y, l, r);
        opStep<0>(al, st, ph, inc, mA, cA, pl, pr, nz, tab, y, l, r);
        outL = l;
        outR = r;
    }

    // The operator pass. Algo >= 0: that algorithm, settled. Algo < 0: the current and the old
    // structure crossfading. Noisy: the matrix's Noise source feeds something; its samples go
    // to `noise` for the filter pass.
    template <int Algo, bool Noisy>
    void operators(fv* outL, fv* outR, fv* noise, int n)
    {
        constexpr bool Fading = Algo < 0;
        Lanes& S = S_;
        const Algorithm& al = kAlgorithms[Fading ? cur_.algo : Algo];
        const Algorithm& ao = kAlgorithms[old_.algo];
        const uint8_t carMask = Fading ? (uint8_t)(al.carriers | ao.carriers) : al.carriers;
        const uint8_t modMask = Fading ? (uint8_t)0xF : (uint8_t)(~al.carriers & 0xF);
        const float invN = 1.0f / (float)n;

        // Ramps into locals. Phase increments step in integers unless Noise moves the pitch.
        uv ph[kOps], incI[kOps], dincI[kOps];
        fv incF[kOps], dincF[kOps], car[kOps], dcar[kOps], mod[kOps], dmod[kOps];
        fv evk[kOps], devk[kOps], lvl[kOps], dlvl[kOps];
        for (int k = 0; k < kOps; ++k)
        {
            ph[k] = S.ph[k];
            incF[k] = S.inc[k].x; dincF[k] = S.inc[k].dx;
            incI[k] = (uv)toInt(incF[k]); dincI[k] = (uv)toInt(dincF[k]);
            car[k] = S.car[k].x; dcar[k] = S.car[k].dx;
            mod[k] = S.mod[k].x; dmod[k] = S.mod[k].dx;
            evk[k] = S.evk[k].x; devk[k] = S.evk[k].dx;
            lvl[k] = S.lvl[k].x; dlvl[k] = S.lvl[k].dx;
        }
        fv idx = S.idx.x, didx = S.idx.dx, fb = S.fb.x, dfb = S.fb.dx;
        fv h1 = S.h1, h2 = S.h2, g1 = S.g1, g2 = S.g2;
        f4 pl = panLStart_, pr = panRStart_;
        const f4 dpl = (panLEnd_ - panLStart_) * invN, dpr = (panREnd_ - panRStart_) * invN;
        float xf = structFade_;

        float nLvl[kOps];
        for (int k = 0; k < kOps; ++k) nLvl[k] = noiseAmt_[kDstLevelA + k];
        const float nPitch = noiseAmt_[kDstPitch], nIdx = noiseAmt_[kDstIndex];
        const float nFb = noiseAmt_[kDstFeedback] * kFbScale;

        for (int i = 0; i < n; ++i)
        {
            fv nzv = vf(0.0f);
            if (Noisy) { nzv = noiseNext(S.mrng); noise[i] = nzv; }

            // Phases.
            uv incNow[kOps];
            if (Noisy && nPitch != 0.0f)
            {
                const fv pf = exp2v(nzv * (2.0f * nPitch));
                for (int k = 0; k < kOps; ++k)
                {
                    incF[k] += dincF[k];
                    incNow[k] = (uv)toInt(vmin(incF[k] * pf, vf(0.49f * 4294967296.0f)));
                    ph[k] += incNow[k];
                }
            }
            else
            {
                for (int k = 0; k < kOps; ++k)
                {
                    incI[k] += dincI[k];
                    incNow[k] = incI[k];
                    ph[k] += incI[k];
                }
            }

            // Carrier amplitudes and modulator depths.
            fv mA[kOps], cA[kOps];
            pl += dpl;
            pr += dpr;
            fb += dfb;
            fv fbNow = fb;
            if (!Noisy)
            {
                for (int k = 0; k < kOps; ++k)
                {
                    if ((carMask >> k) & 1) { car[k] += dcar[k]; cA[k] = car[k]; }
                    if ((modMask >> k) & 1) { mod[k] += dmod[k]; mA[k] = mod[k]; }
                }
            }
            else
            {
                idx += didx;
                const fv idxNow = nIdx != 0.0f ? vclamp(idx + nzv * nIdx, 0.0f, 2.0f) : idx;
                for (int k = 0; k < kOps; ++k)
                {
                    evk[k] += devk[k];
                    lvl[k] += dlvl[k];
                    const fv lv = nLvl[k] != 0.0f ? vclamp(lvl[k] + nzv * nLvl[k], 0.0f, 1.0f) : lvl[k];
                    cA[k] = evk[k] * lv;
                    mA[k] = cA[k] * idxNow;
                }
                if (nFb != 0.0f) fbNow = vclamp(fb + nzv * nFb, 0.0f, kFbScale);
            }

            fv cL, cR;
            evalStructure(al, cur_, ph, incNow, mA, cA, pl, pr, fbNow, h1, h2, S.nz, S.tab, cL, cR);
            if (Fading)
            {
                fv oL, oR;
                evalStructure(ao, old_, ph, incNow, mA, cA, pl, pr, fbNow, g1, g2, S.gnz, S.otab, oL, oR);
                xf = std::fmin(xf + fadeStep_, 1.0f);
                const float w = xf * xf * (3.0f - 2.0f * xf);     // no corners at either end
                cL = oL + (cL - oL) * w;
                cR = oR + (cR - oR) * w;
            }
            outL[i] = cL;
            outR[i] = cR;
        }

        for (int k = 0; k < kOps; ++k) S.ph[k] = ph[k];
        S.h1 = h1; S.h2 = h2; S.g1 = g1; S.g2 = g2;
        if (Fading) structFade_ = xf;
    }

    // The filter pass: two TPT state-variable sections per side (the second only for LP 24),
    // then the voice gain and balance. FT is the filter type, or -1 while two types crossfade.
    //
    // The coefficient 1 / (1 + g (g + k)) is refined each sample by two Newton steps from the
    // last sample's value (g and k move little between samples). Newton's reciprocal always
    // lands at or below the true value, which can only add damping, never remove it, as long as
    // the last value is under twice the new one; past that it diverges, so the second section's
    // coefficient follows g whatever the type, ready for LP 24 to come back on. Noise into the
    // cutoff moves g at random, so there the full reciprocal is taken.
    template <int FT, bool Noisy>
    void filterPass(const fv* inL, const fv* inR, const fv* noise, fv* outL, fv* outR, int n)
    {
        Lanes& S = S_;
        fv g = S.g.x, dg = S.g.dx, kk = S.k.x, dk = S.k.dx;
        fv a1 = S.a1, b1 = S.b1;
        fv sL1 = S.sL1, sL2 = S.sL2, sR1 = S.sR1, sR2 = S.sR2;
        fv tL1 = S.tL1, tL2 = S.tL2, tR1 = S.tR1, tR2 = S.tR2;
        fv balL = S.balL.x, dbalL = S.balL.dx, balR = S.balR.x, dbalR = S.balR.dx;
        fv pan = S.pan.x, dpan = S.pan.dx, amp = S.amp.x, damp = S.amp.dx, gv = S.gv.x, dgv = S.gv.dx;

        const float invN = 1.0f / (float)n;
        // Type weights move linearly over 10 ms (fw_); the mix uses them through an S-curve, so
        // the fade has no corners (two weights still sum to 1).
        auto sCurve = [](float x) { return x * x * (3.0f - 2.0f * x); };
        float fw[kNumFilterTypes], dfw[kNumFilterTypes], fwEnd[kNumFilterTypes];
        for (int f = 0; f < kNumFilterTypes; ++f)
        {
            const float target = f == set_.ftype ? 1.0f : 0.0f;
            fwEnd[f] = fw_[f] < target ? std::fmin(fw_[f] + fadeStep_ * n, target) : std::fmax(fw_[f] - fadeStep_ * n, target);
            fw[f] = sCurve(fw_[f]);
            dfw[f] = (sCurve(fwEnd[f]) - fw[f]) * invN;
        }
        const bool lp24 = FT == kLp24 || (FT < 0 && (fw_[kLp24] > 0.0f || set_.ftype == kLp24));
        const float nCut = noiseAmt_[kDstCutoff], nRes = noiseAmt_[kDstReso];
        const float nPan = noiseAmt_[kDstPan], nAmp = noiseAmt_[kDstAmp];
        const bool noiseCoef = nCut != 0.0f || nRes != 0.0f, noiseOut = nPan != 0.0f || nAmp != 0.0f;

        for (int i = 0; i < n; ++i)
        {
            g += dg;
            kk += dk;
            fv gg = g, kNow = kk;
            if (Noisy && noiseCoef)
            {
                const fv nzv = noise[i];
                if (nCut != 0.0f) gg = vclamp(gg * exp2v(nzv * (5.0f * nCut)), 0.0014f, 6.3f);
                if (nRes != 0.0f)
                {
                    // k back to resonance (log), noise added there, then forward again.
                    const fv rr = vclamp(-0.150515f * fastLog2(kk * 0.5f) + nzv * nRes, 0.0f, 1.0f);
                    kNow = 2.0f * exp2v(rr * -6.64385619f);
                }
                a1 = rcpv(1.0f + gg * (gg + kNow));
                b1 = rcpv(1.0f + gg * (gg + kSecondK));
            }
            else
            {
                const fv d = 1.0f + gg * (gg + kNow);
                a1 = a1 * (2.0f - d * a1);
                a1 = a1 * (2.0f - d * a1);
                const fv e = 1.0f + gg * (gg + kSecondK);
                b1 = b1 * (2.0f - e * b1);
                b1 = b1 * (2.0f - e * b1);
            }
            const fv a2 = gg * a1, a3 = gg * a2;
            const fv xL = inL[i], xR = inR[i];

            // First section; the knee on its band state bounds resonance 100 % instead of
            // letting a loud input ring it up to 34 dB over.
            const fv v3 = xL - sL2;
            const fv v1 = a1 * sL1 + a2 * v3;
            const fv v2 = sL2 + a2 * sL1 + a3 * v3;
            sL1 = knee(2.0f * v1 - sL1, 8.0f);
            sL2 = 2.0f * v2 - sL2;
            const fv w3 = xR - sR2;
            const fv w1 = a1 * sR1 + a2 * w3;
            const fv w2 = sR2 + a2 * sR1 + a3 * w3;
            sR1 = knee(2.0f * w1 - sR1, 8.0f);
            sR2 = 2.0f * w2 - sR2;

            fv fL = vf(0.0f), fR = vf(0.0f);
            if (FT == kLp12) { fL = v2; fR = w2; }
            else if (FT == kBp) { fL = 2.0f * v1; fR = 2.0f * w1; }
            else if (FT == kHp) { fL = xL - kNow * v1 - v2; fR = xR - kNow * w1 - w2; }
            else if (FT < 0)
            {
                fL = fw[kLp12] * v2 + fw[kBp] * (2.0f * v1) + fw[kHp] * (xL - kNow * v1 - v2);
                fR = fw[kLp12] * w2 + fw[kBp] * (2.0f * w1) + fw[kHp] * (xR - kNow * w1 - w2);
            }
            if (lp24)
            {
                const fv b2 = gg * b1, b3 = gg * b2;
                const fv u3 = v2 - tL2;
                const fv u1 = b1 * tL1 + b2 * u3;
                const fv u2 = tL2 + b2 * tL1 + b3 * u3;
                tL1 = 2.0f * u1 - tL1;
                tL2 = 2.0f * u2 - tL2;
                const fv x3 = w2 - tR2;
                const fv x1 = b1 * tR1 + b2 * x3;
                const fv x2 = tR2 + b2 * tR1 + b3 * x3;
                tR1 = 2.0f * x1 - tR1;
                tR2 = 2.0f * x2 - tR2;
                if (FT == kLp24) { fL = u2; fR = x2; }
                else if (FT < 0) { fL += fw[kLp24] * u2; fR += fw[kLp24] * x2; }
            }
            if (FT < 0) for (int f = 0; f < kNumFilterTypes; ++f) fw[f] += dfw[f];

            // Voice gain and balance.
            fv bl, br;
            if (Noisy && noiseOut)
            {
                const fv nzv = noise[i];
                pan += dpan; amp += damp; gv += dgv;
                const fv p = nPan != 0.0f ? vclamp(pan + nzv * nPan, -1.0f, 1.0f) : pan;
                const fv a = nAmp != 0.0f ? vclamp(amp + nzv * nAmp, 0.0f, 2.0f) : amp;
                const fv gain = gv * a;
                bl = gain * (1.0f - vmax(p, vf(0.0f)));
                br = gain * (1.0f + vmin(p, vf(0.0f)));
            }
            else
            {
                balL += dbalL; balR += dbalR;
                bl = balL; br = balR;
            }
            outL[i] = fL * bl;
            outR[i] = fR * br;
        }

        S.a1 = a1; S.b1 = b1;
        // A state ringing down with nothing coming in reaches zero here, 300 dB down, instead of
        // passing through the denormal range on its way (the CPU flushes denormals; a host that
        // counts tiny samples still sees them).
        auto flush = [](fv x) { return vabs(x) < vf(1.0e-15f) ? vf(0.0f) : x; };
        S.sL1 = flush(sL1); S.sL2 = flush(sL2); S.sR1 = flush(sR1); S.sR2 = flush(sR2);
        S.tL1 = flush(tL1); S.tL2 = flush(tL2); S.tR1 = flush(tR1); S.tR2 = flush(tR2);
        for (int f = 0; f < kNumFilterTypes; ++f)
        {
            fw_[f] = FT < 0 ? fwEnd[f] : (f == FT ? 1.0f : 0.0f);
        }
    }

    static fv fastLog2(fv x)
    {
        const iv bits = (iv)x;
        const fv e = toFloat(((bits >> 23) & 0xff) - 127);
        const fv m = (fv)((bits & 0x007fffff) | 0x3f800000);
        return e + (m - 1.0f) * (1.3465552f - 0.3465552f * m);
    }

    // ------------------------------------------------------------------ state

    float sr_ = 44100.0f;
    const WaveTables* tables_ = nullptr;
    Settings set_;
    Transport transport_;
    bool haveSettings_ = false;
    Structure cur_{3, {}, {}}, old_{3, {}, {}};
    float structFade_ = 1.0f, fadeStep_ = 1.0f / 441.0f;
    float fw_[kNumFilterTypes] = {1, 0, 0, 0};

    EnvShape env_[kOps], menv_;
    float cSmooth10_ = 0.0f, cSmooth5_ = 0.0f, cDest_ = 0.0f, cGlide_ = 1.0f, gateStep_ = 0.05f;

    // Smoothed globals, and the targets that need a log (recomputed only when their input moves).
    float ratioIn_[kOps] = {-1, -1, -1, -1}, ratioLogT_[kOps] = {}, ratioLog_[kOps] = {}, ratioMul_[kOps] = {1, 1, 1, 1};
    float cutIn_ = -1.0f, cutLogT_ = 14.0f, glideIn_ = -1.0f;
    float level_[kOps] = {}, opPan_[kOps] = {}, velSens_[kOps] = {}, keyScale_[kOps] = {};
    f4 panLStart_ = {}, panRStart_ = {}, panLEnd_ = {}, panREnd_ = {};
    float index_ = 1.0f, fb_ = 0.0f, spread_ = 0.0f, cutLog_ = 14.0f, res_ = 0.0f, envAmt_ = 0.0f;
    float transpose_ = 0.0f, bendRaw_ = 0.0f, bendNow_ = 0.0f, wheelTarget_ = 0.0f, wheel_ = 0.0f;
    float driftAmt_ = 0.0f;                     // Drift, smoothed: exactly 0 turns it off
    peacock::analog::Drift<fv> drift_[kOps];    // one per operator, a lane per voice
    float channelPressure_ = 0.0f;
    float noiseTarget_[kNumDests] = {}, noiseAmt_[kNumDests] = {};
    bool anyNoise_ = false, lfo1Used_ = false;
    Slot slots_[kSlots];
    Slot live_[kSlots];
    int numSlots_ = 0;
    int blockPos_ = 0;

    Lfo lfo2_;
    float lfo2Value_ = 0.0f;

    // Per voice.
    bool active_[kVoices] = {}, fresh_[kVoices] = {};
    int note_[kVoices] = {}, newest_ = 0;
    EnvBank env_v_[kOps], menv_v_;
    Lfo lfo1_[kVoices];
    uint32_t rngVoice_[kVoices] = {};
    alignas(32) float lfo1Y_[kVoices] = {};
    alignas(32) float vel_[kVoices] = {}, key_[kVoices] = {}, rnd_[kVoices] = {};
    alignas(32) float press_[kVoices] = {}, pressTarget_[kVoices] = {};
    alignas(32) float pitch_[kVoices] = {}, target_[kVoices] = {};
    alignas(32) float gate_[kVoices] = {}, gateTarget_[kVoices] = {};
    alignas(32) float dest_[kNumDests][kVoices] = {};
    uint32_t finished_ = 0;

    Lanes S_;
};

} // namespace orbit

#endif // ORBIT_ENGINE_H
