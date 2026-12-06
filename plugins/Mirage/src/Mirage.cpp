// Mirage - virtual-analog polysynth for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Eight voices of an old polysynth whose soul is instability: every voice card has its own
// character (Vintage), every oscillator wanders on its own (Drift), and the whole machine sits
// on a tape that is never quite at speed (Wobble, Flutter). After the voices, a BBD ensemble.
//
// Signal flow per voice card (mirage_engine.h; a note plays on 1..4 cards, Unison):
//
//   Osc 1 (saw + pulse + square sub) <- Poly Mod (F Env, Osc 2 into pitch, PW, cutoff)
//   Osc 2 (saw + pulse, hard sync to Osc 1)    Sub sine    Noise
//     -> one-pole high pass (Low Cut) -> Ladder LP 24 / LP 12 or SVF (Morph LP-notch-HP)
//     -> amp envelope x velocity -> pan (unison place x Spread, matrix)
//   -> card sum -> Ensemble (Off, I, II, I+II, Drift) -> DC blocker -> Output -> limiter
//   -> safety soft clip -> out
//
// The oscillators, filters, high pass and drift are the shared analog core's
// (shared/peacock/analog.h); mirage_dsp.h has what the core lacks (per-lane envelope times for
// Vintage, the LFOs, Wander and Jitter, the ensemble).
//
// Rates: control (every 16 samples, shorter at MIDI events): envelopes, LFOs, drift, wobble,
// glide, the matrix and all smoothing, ramped linearly across the chunk; audio: the cards.
//
// CPU guard: a card bank (eight cards on one SIMD vector) costs bankCost() whatever plays in it,
// so the guard caps the number of cards. A note gets min(Unison, cap / notes) cards; when the
// cap is reached the voices with the most cards give one up each (copies go before voices).
//
// Parameters (order and ids are permanent; docs/DESIGN.md "Mirage" has the table):
//    0 out        Output                      -24..12 dB
//    1..7         Osc 1: Saw 1, Pulse 1, PW 1, Level 1, Octave 1, Semi 1, Fine 1
//    8..16        Osc 2: Saw 2, Pulse 2, PW 2, Level 2, Octave 2, Semi 2, Fine 2, Sync, Osc2 Key
//   17..19        Sub, Sub Wave, Noise
//   20..24        Poly Mod: PM Env, PM Osc 2, PM>Pitch, PM>PW, PM>Filter
//   25..27        Unison, Detune, Spread
//   28..34        Drift, Vintage, Wobble, Wob Sync, Wob Rate, Wob Div, Flutter
//   35..43        Filter, Morph, Cutoff, Resonance, Drive, Low Cut, Env Amt, Key Track, Vel>Filter
//   44..47        Filter envelope: F Attack, F Decay, F Sustain, F Release
//   48..52        Amp envelope: Attack, Decay, Sustain, Release; Vel Sens
//   53..55        Mode, Glide, Bend
//   56..64        LFO 1: Sync, Rate, Div, Shape, Delay; LFO 2: Sync, Rate, Div, Shape
//   65..88        Mod 1..8: Src, Dst, Amt
//   89..90        Ensemble, Ens Mix
//   91..99        Viz Voice 1..8, Viz Level (written by the plugin for the skin)
//  100 steal      Steal
//  101 dice       Dice
//  102 dicemode   Dice Mode
//
// The defaults are the Init patch, program 0: Osc 1's saw through the open ladder, nothing
// drifting, the ensemble off. A program holds parameters 0..90, the sound: a program change
// leaves the Viz values, Steal, Dice and Dice Mode as they are.

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/midi_cc.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/voices.h"

#include "mirage_dsp.h"
#include "mirage_engine.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using namespace mpc::dsp;

namespace {

enum ParamIndex
{
    kOut = 0,
    kSaw1, kPul1, kPw1, kLvl1, kOct1, kSemi1, kFine1,
    kSaw2, kPul2, kPw2, kLvl2, kOct2, kSemi2, kFine2, kSync, kO2Key,
    kSub, kSubWave, kNoise,
    kPmEnv, kPmOsc, kPmPitch, kPmPw, kPmFilt,
    kUnison, kDetune, kSpread,
    kDrift, kVintage, kWobble, kWobSync, kWobRate, kWobDiv, kFlutter,
    kFtype, kMorph, kCut, kRes, kDrive, kHpf, kFenv, kKtrack, kVelFilt,
    kFAtk, kFDec, kFSus, kFRel,
    kAtk, kDec, kSus, kRel, kVelSens,
    kVmode, kGlide, kBend,
    kL1Sync, kL1Rate, kL1Div, kL1Shape, kL1Delay,
    kL2Sync, kL2Rate, kL2Div, kL2Shape,
    kModBase,
    kEns = kModBase + 3 * mirage::kSlots,
    kEnsMix,
    kVizVoice,
    kVizLvl = kVizVoice + mirage::kVoices,
    kSteal,
    kDice,
    kDiceMode,
    kNumParams
};
static_assert(kSaw2 == 8 && kSub == 17 && kPmEnv == 20 && kUnison == 25 && kDrift == 28 && kFtype == 35 && kFAtk == 44 &&
              kAtk == 48 && kVmode == 53 && kL1Sync == 56 && kL2Sync == 61 && kModBase == 65 && kEns == 89 &&
              kVizVoice == 91 && kVizLvl == 99 && kSteal == 100 && kDice == 101 && kNumParams == 103,
              "parameter indices are permanent: docs/DESIGN.md lists them");

enum VoiceMode { kPoly = 0, kMono, kLegato, kPoly2 };

// One program value: a number, or a choice label looked up on its parameter when the program is
// added (a label that does not exist is logged and fails tests/check.py's recall check).
struct V
{
    const char* label = nullptr;
    float x = 0.0f;
    V(int v) : x((float)v) {}
    V(float v) : x(v) {}
    V(double v) : x((float)v) {}
    V(const char* s) : label(s) {}
};
// A program is the Init patch with these parameters changed...
struct Set
{
    int index;
    V value;
};
// ...and these matrix slots, from Mod 1 on.
struct M
{
    V src, dst, amt;
};

// CPU guard, in ns per sample on the render harness (an M1 Max core; README "CPU"). Fixed is what
// runs with no card sounding (control rate, output stage, the idle ensemble); a busy bank costs
// Engine::bankCost(); the ensemble, running, its own. The budget is 0.58 % of real time (131 ns
// at 44.1 kHz), under the 0.60 % ceiling by the measurements' scatter.
constexpr float kGuardBudget = 131.0f;
constexpr float kGuardFixed = 9.0f;
constexpr float kGuardEnsemble = 17.0f;

constexpr float kLimit = 0.75f;          // the output limiter's ceiling (-2.5 dBFS), under the safety clip's 0.8

} // namespace

class Mirage : public mpc::Plugin
{
public:
    Mirage() : mpc::Plugin(makeInfo())
    {
        using mpc::boolParam;
        using mpc::choiceParam;
        using mpc::floatParam;
        using mpc::intParam;
        using mpc::logParam;

        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        for (int k = 1; k <= 2; ++k)
        {
            const std::string n = std::to_string(k);
            auto id = [&n](const char* s) { return std::string(s) + n; };
            auto nm = [&n](const char* s) { return std::string(s) + " " + n; };
            addParam(floatParam(id("saw").c_str(), nm("Saw").c_str(), 0.0f, 100.0f, 100.0f, "%", 0));
            addParam(floatParam(id("pul").c_str(), nm("Pulse").c_str(), 0.0f, 100.0f, 0.0f, "%", 0));
            addParam(floatParam(id("pw").c_str(), nm("PW").c_str(), 5.0f, 95.0f, 50.0f, "%", 0));
            addParam(floatParam(id("lvl").c_str(), nm("Level").c_str(), 0.0f, 100.0f, k == 1 ? 100.0f : 0.0f, "%", 0));
            addParam(intParam(id("oct").c_str(), nm("Octave").c_str(), -2, 2, 0, ""));
            addParam(intParam(id("semi").c_str(), nm("Semi").c_str(), -12, 12, 0, "st"));
            addParam(floatParam(id("fine").c_str(), nm("Fine").c_str(), -50.0f, 50.0f, 0.0f, "ct", 0));
            if (k == 2)
            {
                addParam(boolParam("sync", "Sync", false));
                addParam(boolParam("o2key", "Osc2 Key", true));
            }
        }
        addParam(floatParam("sub", "Sub", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("subwave", "Sub Wave", {"Square", "Sine"}, 0));
        addParam(floatParam("noise", "Noise", 0.0f, 100.0f, 0.0f, "%", 0));

        addParam(floatParam("pmenv", "PM Env", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("pmosc", "PM Osc 2", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(boolParam("pmpitch", "PM>Pitch", true));
        addParam(boolParam("pmpw", "PM>PW", false));
        addParam(boolParam("pmfilt", "PM>Filter", false));

        addParam(intParam("unison", "Unison", 1, 4, 1, ""));
        addParam(floatParam("detune", "Detune", 0.0f, 100.0f, 16.0f, "ct", 0));
        addParam(floatParam("spread", "Spread", 0.0f, 100.0f, 60.0f, "%", 0));

        addParam(floatParam("drift", "Drift", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("vintage", "Vintage", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("wobble", "Wobble", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(boolParam("wobsync", "Wob Sync", false));
        addParam(logParam("wobrate", "Wob Rate", 0.05f, 10.0f, 0.6f, "Hz", 2));
        addParam(choiceParam("wobdiv", "Wob Div", divisionNames(), kDivisionBar));
        addParam(floatParam("flutter", "Flutter", 0.0f, 100.0f, 0.0f, "%", 0));

        addParam(choiceParam("ftype", "Filter", {"LP 24", "LP 12", "SVF"}, mirage::kLp24));
        addParam(floatParam("morph", "Morph", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("cut", "Cutoff", 20.0f, 20000.0f, 20000.0f, "Hz", 0));
        addParam(floatParam("res", "Resonance", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("drive", "Drive", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("hpf", "Low Cut", 20.0f, 2000.0f, 20.0f, "Hz", 0));
        addParam(floatParam("fenv", "Env Amt", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("ktrack", "Key Track", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("velfilt", "Vel>Filter", 0.0f, 100.0f, 0.0f, "%", 0));

        addParam(logParam("fatk", "F Attack", 0.5f, 10000.0f, 1.0f, "ms", 1));
        addParam(logParam("fdec", "F Decay", 5.0f, 10000.0f, 600.0f, "ms", 0));
        addParam(floatParam("fsus", "F Sustain", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("frel", "F Release", 5.0f, 20000.0f, 250.0f, "ms", 0));
        addParam(logParam("atk", "Attack", 0.5f, 10000.0f, 2.0f, "ms", 1));
        addParam(logParam("dec", "Decay", 5.0f, 10000.0f, 1000.0f, "ms", 0));
        addParam(floatParam("sus", "Sustain", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(logParam("rel", "Release", 5.0f, 20000.0f, 250.0f, "ms", 0));
        addParam(floatParam("velsens", "Vel Sens", 0.0f, 100.0f, 40.0f, "%", 0));

        addParam(choiceParam("vmode", "Mode", {"Poly", "Mono", "Legato", "Poly 2"}, kPoly));
        addParam(floatParam("glide", "Glide", 0.0f, 2000.0f, 0.0f, "ms", 0, 0.4f));
        addParam(intParam("bend", "Bend", 0, 12, 2, "st"));

        const std::vector<std::string> shapes = {"Sine", "Triangle", "Saw", "Square", "S&H", "Drift"};
        addParam(boolParam("l1sync", "LFO1 Sync", false));
        addParam(logParam("l1rate", "LFO1 Rate", 0.02f, 40.0f, 5.0f, "Hz", 2));
        addParam(choiceParam("l1div", "LFO1 Div", divisionNames(), kDivisionEighth));
        addParam(choiceParam("l1shape", "LFO1 Shape", shapes, mirage::kLfoSine));
        addParam(floatParam("l1delay", "LFO1 Delay", 0.0f, 5000.0f, 0.0f, "ms", 0, 0.4f));
        addParam(boolParam("l2sync", "LFO2 Sync", false));
        addParam(logParam("l2rate", "LFO2 Rate", 0.02f, 40.0f, 0.15f, "Hz", 2));
        addParam(choiceParam("l2div", "LFO2 Div", divisionNames(), kDivisionBar + 1));
        addParam(choiceParam("l2shape", "LFO2 Shape", shapes, mirage::kLfoTriangle));

        const std::vector<std::string> sources = {"Off", "LFO 1", "LFO 2", "F Env", "Amp Env", "Velocity", "Key",
                                                  "Wheel", "Pressure", "Random", "Noise", "Wander", "Jitter"};
        const std::vector<std::string> dests = {"Pitch", "Pitch 2", "PW 1", "PW 2", "Sub", "Noise", "Cutoff", "Reso",
                                                "Morph", "PolyMod", "Drift", "Pan", "Amp", "LFO1 Rate", "LFO2 Rate"};
        for (int s = 1; s <= mirage::kSlots; ++s)
        {
            const std::string n = std::to_string(s);
            addParam(choiceParam(("m" + n + "src").c_str(), ("Mod " + n + " Src").c_str(), sources, mirage::kSrcOff));
            addParam(choiceParam(("m" + n + "dst").c_str(), ("Mod " + n + " Dst").c_str(), dests, mirage::kDstPitch));
            addParam(floatParam(("m" + n + "amt").c_str(), ("Mod " + n + " Amt").c_str(), -100.0f, 100.0f, 0.0f, "%", 0));
        }

        addParam(choiceParam("ens", "Ensemble", {"Off", "I", "II", "I+II", "Drift"}, mirage::kEnsOff));
        addParam(floatParam("ensmix", "Ens Mix", 0.0f, 100.0f, 70.0f, "%", 0));

        for (int v = 1; v <= mirage::kVoices; ++v)
        {
            const std::string n = std::to_string(v);
            addParam(peacock::vizParam(("vvoice" + n).c_str(), ("Viz Voice " + n).c_str()));
        }
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        // Which voice gives way when all eight are busy (shared/peacock/voices.h); Released never
        // cuts a held key.
        addParam(choiceParam("steal", "Steal", peacock::stealLabels(), peacock::kStealReleased));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dicemode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Mirage: parameter count mismatch");

        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = (float)sampleRate;
        engine_.prepare(sampleRate);
        ensemble_.prepare(sr_);
        for (float& x : norm_) x = -1.0f;      // every parameter converts on the first block
        refreshParams();
        outGain_ = outTarget_ = dbToGain(plain_[kOut]);
        dcR_ = 1.0f - 6.2831853f * 5.0f / sr_;
        dcInL_ = dcInR_ = dcOutL_ = dcOutR_ = 0.0f;
        limGain_ = 1.0f;
        limAtk_ = 1.0f - std::exp(-1.0f / (0.0002f * sr_));
        limRel_ = 1.0f - std::exp(-1.0f / (0.150f * sr_));
        settings_ = readSettings();
        ensMode_ = pInt(kEns);
        ensMix_ = p(kEnsMix) * 0.01f;
        ensemble_.set(ensMode_, ensMix_, true);
        vizLevel_.prepare(sampleRate, 300.0f);
        for (peacock::VizValue& v : vizVoice_) v.prepare(sampleRate, 0.0f);
        voiceMode_ = pInt(kVmode);
        resetMidi();
    }

    // Resume, program change, state load: every sounding voice fades out over 8 ms (no click),
    // and the next note plays the new settings. The fading voices keep the old settings, the old
    // ensemble and the old Output until the fade is done (or a note arrives).
    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
        engine_.killAll();
        holdForFade_ = engine_.numActive() > 0;
        resetMidi();
        vizLevel_.reset();
        for (peacock::VizValue& v : vizVoice_) v.reset();
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        return peacock::valueWithUnit(param(index), plainValue, out);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        float* L = ctx.outputs[0];
        float* R = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        std::memset(L, 0, sizeof(float) * (size_t)n);
        if (R != L) std::memset(R, 0, sizeof(float) * (size_t)n);

        takeDice();
        frames_ += (uint32_t)n;
        refreshParams();

        // Mode changes release everything: a held chord has no single voice to become.
        steal_ = std::min(std::max(pInt(kSteal), 0), (int)peacock::kNumSteal - 1);
        const int mode = pInt(kVmode);
        if (mode != voiceMode_)
        {
            for (int v = 0; v < mirage::kVoices; ++v) engine_.release(v);
            resetMidi();
            voiceMode_ = mode;
        }

        mirage::Transport t;
        t.bpm = ctx.transport.tempoValid ? ctx.transport.bpm : 120.0;
        t.ppq = ctx.transport.ppqValid ? ctx.transport.ppqPos : 0.0;
        t.playing = ctx.transport.playing && ctx.transport.ppqValid;
        // The hold ends when the fade has finished, or at once if a note arrives.
        if (holdForFade_ && (engine_.numActive() == 0 || hasNoteOn(ctx))) holdForFade_ = false;
        if (!holdForFade_)
        {
            settings_ = readSettings();
            ensMode_ = pInt(kEns);
            ensMix_ = p(kEnsMix) * 0.01f;
            outTarget_ = dbToGain(plain_[kOut]);
        }
        engine_.setSettings(settings_, t);
        const bool ensOn = ensMode_ != mirage::kEnsOff || ensemble_.active();
        engine_.setBankCap(bankCap(ensOn));
        engine_.beginBlock();

        int pos = 0;
        for (int e = 0; e < ctx.numMidiEvents; ++e)
        {
            const mpc::MidiEvent& ev = ctx.midi[e];
            const int at = std::min(std::max(ev.sampleOffset, pos), n);
            if (at > pos) { engine_.render(L, R, pos, at); pos = at; freeFinished(); }
            handleMidi(ev);
        }
        if (pos < n) engine_.render(L, R, pos, n);
        freeFinished();

        ensemble_.set(ensMode_, ensMix_, false);
        if (ensemble_.active()) ensemble_.process(L, R, n);
        else ensemble_.feed(L, R, n);

        const float peak = outputStage(L, R, n);

        for (int v = 0; v < mirage::kVoices; ++v)
        {
            float x = 0.0f;
            if (engine_.active(v))
            {
                const float bend = 0.5f + 0.5f * std::tanh(engine_.vizCents(v) * (1.0f / 35.0f));
                x = (1.0f + 30.0f * bend) / 31.0f;
            }
            vizVoice_[v].update(*this, kVizVoice + v, x, n);
        }
        vizLevel_.update(*this, kVizLvl, peacock::levelToUnit(peak), n);
        dice_.publish(n, sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Mirage";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'm', 'R', 'g');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = true;
        info.numInputs = 0;
        info.numOutputs = 2;
        info.tailSamples = 0;
        return info;
    }

    // Parameter values in plain units, converted only when the host value moved.
    void refreshParams()
    {
        for (int i = 0; i < kNumParams; ++i)
        {
            const float norm = getNormalised(i);
            if (norm == norm_[i]) continue;
            norm_[i] = norm;
            plain_[i] = param(i).toPlain(norm);
        }
    }
    float p(int i) const { return plain_[i]; }
    int pInt(int i) const { return (int)std::lround(plain_[i]); }
    bool pBool(int i) const { return plain_[i] >= 0.5f; }

    // How many banks of eight cards the CPU budget allows.
    int bankCap(bool ensemble) const
    {
        const float avail = kGuardBudget - kGuardFixed - (ensemble ? kGuardEnsemble : 0.0f);
        return std::min(std::max((int)(avail / engine_.bankCost()), 1), (int)mirage::kBanks);
    }

    // DC blocker (5 Hz), Output (a 20 ms glide), the limiter, the safety clip. Returns the peak.
    // The two recursions run side by side with their state in locals; the peak is a separate,
    // vectorised pass (inside the loop it chained every sample on the one before).
    float outputStage(float* L, float* R, int nf)
    {
        const float r = dcR_, target = outTarget_;
        const bool gliding = std::fabs(target - outGain_) > 1.0e-6f * target;
        const float a = gliding ? 1.0f - std::exp(-1.0f / (0.02f * sr_)) : 0.0f;
        float g = gliding ? outGain_ : target;
        float inL = dcInL_, outL = dcOutL_, inR = dcInR_, outR = dcOutR_;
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
            }
        else
            for (int i = 0; i < nf; ++i)
            {
                const float xl = L[i];
                outL = xl - inL + r * outL;
                inL = xl;
                g += a * (target - g);
                L[i] = outL * g;
            }
        dcInL_ = inL;
        dcInR_ = inR;
        dcOutL_ = std::fabs(outL) < 1.0e-15f ? 0.0f : outL;     // silence decays here, not into denormals
        dcOutR_ = std::fabs(outR) < 1.0e-15f ? 0.0f : outR;
        outGain_ = g;
        float peak = std::fmax(peakOf(L, nf), R != L ? peakOf(R, nf) : 0.0f);
        // Limiter: a loud stack is held at kLimit by a gain that falls in 0.2 ms and recovers
        // over 150 ms, instead of crackling in the safety clip.
        if (peak > kLimit || limGain_ < 1.0f)
        {
            limGain_ = R != L ? limit<true>(L, R, nf, peak) : limit<false>(L, R, nf, peak);
            if (limGain_ > 0.99999f) limGain_ = 1.0f;
        }
        if (peak > kClipFrom)
        {
            for (int i = 0; i < nf; ++i)
            {
                L[i] = safetyClip(L[i]);
                if (R != L) R[i] = safetyClip(R[i]);
            }
            peak = safetyClip(peak);
        }
        return peak;
    }

    // The gain's recursion is the only chain: both candidate steps are computed beside the
    // comparison, and the division (kLimit over the louder side) stays off it.
    template <bool kStereo>
    float limit(float* L, float* R, int nf, float& peak) const
    {
        const float atk = limAtk_, rel = limRel_;
        float lg = limGain_, pmax = 0.0f;
        for (int i = 0; i < nf; ++i)
        {
            const float pk = kStereo ? std::fmax(std::fabs(L[i]), std::fabs(R[i])) : std::fabs(L[i]);
            const float t = kLimit / std::fmax(pk, kLimit);
            const float d = t - lg;
            lg = t < lg ? lg + atk * d : lg + rel * d;
            L[i] *= lg;
            if (kStereo) R[i] *= lg;
            pmax = std::fmax(pmax, pk * lg);
        }
        peak = pmax;
        return lg;
    }

    static float peakOf(const float* x, int n)
    {
        typedef float f4 __attribute__((vector_size(16)));
        f4 m = {0.0f, 0.0f, 0.0f, 0.0f};
        int i = 0;
        for (; i + 4 <= n; i += 4)
        {
            f4 v;
            std::memcpy(&v, x + i, sizeof v);
            v = v < 0.0f ? -v : v;
            m = v > m ? v : m;
        }
        float peak = std::fmax(std::fmax(m[0], m[1]), std::fmax(m[2], m[3]));
        for (; i < n; ++i) peak = std::fmax(peak, std::fabs(x[i]));
        return peak;
    }

    // Safety soft clip: transparent up to -1.9 dBFS, then a tanh shoulder that never passes 0 dBFS.
    static constexpr float kClipFrom = 0.8f;
    static float safetyClip(float x)
    {
        const float a = std::fabs(x);
        if (a <= kClipFrom) return x;
        const float y = kClipFrom + (1.0f - kClipFrom) * fastTanh((a - kClipFrom) * 5.0f);
        return x < 0.0f ? -y : y;
    }

    static bool hasNoteOn(const mpc::ProcessContext& ctx)
    {
        for (int e = 0; e < ctx.numMidiEvents; ++e)
            if (ctx.midi[e].isNoteOn()) return true;
        return false;
    }

    mirage::Settings readSettings()
    {
        mirage::Settings s;
        for (int k = 0; k < 2; ++k)
        {
            const int b = k == 0 ? kSaw1 : kSaw2;
            mirage::OscSettings& o = s.osc[k];
            o.saw = p(b) * 0.01f;
            o.pulse = p(b + 1) * 0.01f;
            o.pw = p(b + 2) * 0.01f;
            o.level = p(b + 3) * 0.01f;
            o.semis = 12.0f * (float)pInt(b + 4) + (float)pInt(b + 5) + p(b + 6) * 0.01f;
        }
        s.sync = pBool(kSync);
        s.osc2Key = pBool(kO2Key);
        s.sub = p(kSub) * 0.01f;
        s.subWave = pInt(kSubWave);
        s.noise = p(kNoise) * 0.01f;
        s.pmEnv = p(kPmEnv) * 0.01f;
        s.pmOsc = p(kPmOsc) * 0.01f;
        s.pmPitch = pBool(kPmPitch);
        s.pmPw = pBool(kPmPw);
        s.pmFilter = pBool(kPmFilt);
        s.unison = pInt(kUnison);
        s.detune = p(kDetune);
        s.spread = p(kSpread) * 0.01f;
        s.drift = p(kDrift) * 0.01f;
        s.vintage = p(kVintage) * 0.01f;
        s.wobble = p(kWobble) * 0.01f;
        s.wobSync = pBool(kWobSync);
        s.wobHz = p(kWobRate);
        s.wobBeats = divisionBeats(pInt(kWobDiv));
        s.flutter = p(kFlutter) * 0.01f;
        s.ftype = std::min(std::max(pInt(kFtype), 0), (int)mirage::kNumFilterTypes - 1);
        s.morph = p(kMorph) * 0.01f;
        s.cutoffHz = p(kCut);
        s.res = p(kRes) * 0.01f;
        s.drive = p(kDrive) * 0.01f;
        s.hpfHz = p(kHpf);
        s.envAmt = p(kFenv) * 0.01f;
        s.keyTrack = p(kKtrack) * 0.01f;
        s.velFilter = p(kVelFilt) * 0.01f;
        s.fA = p(kFAtk);
        s.fD = p(kFDec);
        s.fS = p(kFSus) * 0.01f;
        s.fR = p(kFRel);
        s.aA = p(kAtk);
        s.aD = p(kDec);
        s.aS = p(kSus) * 0.01f;
        s.aR = p(kRel);
        s.velSens = p(kVelSens) * 0.01f;
        s.glideMs = p(kGlide);
        s.bendRange = (float)pInt(kBend);
        for (int i = 0; i < 2; ++i)
        {
            const int b = i == 0 ? kL1Sync : kL2Sync;
            s.lfo[i].sync = pBool(b);
            s.lfo[i].hz = p(b + 1);
            s.lfo[i].beats = divisionBeats(pInt(b + 2));
            s.lfo[i].shape = pInt(b + 3);
        }
        s.lfo1DelayMs = p(kL1Delay);
        for (int i = 0; i < mirage::kSlots; ++i)
        {
            s.slot[i].src = pInt(kModBase + 3 * i);
            s.slot[i].dst = pInt(kModBase + 3 * i + 1);
            s.slot[i].amt = p(kModBase + 3 * i + 2) * 0.01f;
        }
        return s;
    }

    // ------------------------------------------------------------------ MIDI

    void resetMidi()
    {
        alloc_.reset();
        held_ = 0;
        monoSustained_ = false;
    }

    void freeFinished()
    {
        const uint32_t f = engine_.takeFinished();
        for (int v = 0; v < mirage::kVoices; ++v)
            if ((f >> v) & 1u) alloc_.voiceFinished(v);
    }

    void handleMidi(const mpc::MidiEvent& ev)
    {
        const int status = ev.status();
        if (ev.isNoteOn()) noteOn(ev.note(), ev.velocity());
        else if (ev.isNoteOff()) noteOff(ev.note());
        else if (ev.isController())
        {
            if (ev.controller() == cc::Sustain) sustain(ev.controllerValue() >= 64);
            else if (ev.controller() == cc::ModWheel) engine_.setWheel((float)ev.controllerValue() / 127.0f);
            else if (ev.isAllNotesOff())
            {
                // CC 123 releases normally; CC 120 (all sound off) fades every voice out in 8 ms.
                if (ev.controller() == 120) engine_.killAll();
                else for (int v = 0; v < mirage::kVoices; ++v) engine_.release(v);
                resetMidi();
            }
        }
        else if (ev.isPitchBend()) engine_.setBend((float)ev.pitchBend() / 8192.0f);
        else if (status == 0xD0) engine_.setChannelPressure((float)ev.data[1] / 127.0f);
        else if (status == 0xA0) engine_.setPolyPressure(ev.note(), (float)ev.data[2] / 127.0f);
    }

    bool glideOn() const { return p(kGlide) > 0.0f; }
    bool isPoly() const { return voiceMode_ == kPoly || voiceMode_ == kPoly2; }

    void noteOn(int note, int velocity)
    {
        const float vel = (float)velocity / 127.0f;
        if (isPoly())
        {
            // Steal picks the voice that gives way (shared/peacock/voices.h). A taken voice that
            // still sounds carries on into the new note on its cards (mirage_engine.h).
            const auto pick = alloc_.noteOn(note, steal_, voiceMode_ == kPoly2, mirage::kVoices,
                                            [this](int v) { return engine_.loudness(v); });
            if (pick.cut >= 0) engine_.kill(pick.cut, mirage::kStealMs);
            if (pick.voice < 0) return;
            engine_.start(pick.voice, note, vel, false, glideOn() && pick.stolen);
            return;
        }
        // Mono and Legato: one voice, last-note priority over the keys still held.
        const bool othersHeld = held_ > 0;
        removeHeld(note);
        if (held_ < kMaxHeld) { heldNote_[held_] = note; heldVel_[held_] = vel; ++held_; }
        monoSustained_ = false;
        engine_.start(0, note, vel, voiceMode_ == kLegato && othersHeld, glideOn());
    }

    void noteOff(int note)
    {
        if (isPoly())
        {
            const int v = alloc_.noteOff(note);
            if (v >= 0) engine_.release(v);
            return;
        }
        const bool wasTop = held_ > 0 && heldNote_[held_ - 1] == note;
        removeHeld(note);
        if (!wasTop) return;
        if (held_ > 0)
        {
            // Back to the key still held: Mono articulates it, Legato glides on.
            engine_.start(0, heldNote_[held_ - 1], heldVel_[held_ - 1], voiceMode_ == kLegato, glideOn());
        }
        else if (alloc_.sustain()) monoSustained_ = true;
        else engine_.release(0);
    }

    void sustain(bool down)
    {
        if (isPoly())
        {
            alloc_.setSustain(down, [this](int v) { engine_.release(v); });
            return;
        }
        alloc_.setSustain(down, [](int) {});
        if (!down && monoSustained_ && held_ == 0) engine_.release(0);
        if (!down) monoSustained_ = false;
    }

    void removeHeld(int note)
    {
        int w = 0;
        for (int i = 0; i < held_; ++i)
            if (heldNote_[i] != note) { heldNote_[w] = heldNote_[i]; heldVel_[w] = heldVel_[i]; ++w; }
        held_ = w;
    }

    // ------------------------------------------------------------------ programs

    // The Init patch (the defaults) with `overrides` changed and `mods` in the matrix from slot 1,
    // for the sound parameters only. A name longer than the 24 characters VST2 keeps does not
    // compile.
    template <size_t N>
    void program(const char (&name)[N], std::initializer_list<Set> overrides, std::initializer_list<M> mods = {})
    {
        static_assert(N <= 25, "a program name has at most 24 characters");
        // The sound only: the vector stops before the Viz parameters (the plugin writes them),
        // Steal (how the player plays), Dice and Dice Mode, so a program change keeps those.
        std::vector<float> values((size_t)kVizVoice);
        for (int i = 0; i < kVizVoice; ++i) values[(size_t)i] = param(i).def;
        for (const Set& o : overrides)
        {
            if (o.index >= kVizVoice) { mpc::log("Mirage: program \"%s\" sets parameter %d, past the sound", name, o.index); continue; }
            values[(size_t)o.index] = valueOf(o.index, o.value);
        }
        int b = kModBase;
        for (const M& m : mods)
        {
            if (b >= kEns) { mpc::log("Mirage: program \"%s\" has more than 8 matrix slots", name); break; }
            values[(size_t)b] = valueOf(b, m.src);
            values[(size_t)b + 1] = valueOf(b + 1, m.dst);
            values[(size_t)b + 2] = valueOf(b + 2, m.amt);
            b += 3;
        }
        addProgram(name, std::move(values));
    }

    float valueOf(int i, const V& v) const
    {
        if (v.label == nullptr) return v.x;
        const mpc::Param& pr = param(i);
        if (pr.kind == mpc::Param::Kind::Bool)
        {
            if (std::strcmp(v.label, "On") == 0) return 1.0f;
            if (std::strcmp(v.label, "Off") == 0) return 0.0f;
        }
        for (size_t c = 0; c < pr.choices.size(); ++c)
            if (pr.choices[c] == v.label) return (float)c;
        mpc::log("Mirage: program value \"%s\" is not a choice of %s", v.label, pr.name.c_str());
        return pr.def;
    }

    void addPrograms();

    // ------------------------------------------------------------------ dice

    // What the Dice may roll (shared/peacock/dice.h). Sound: the oscillators, sub, noise, Poly
    // Mod, unison, the filter and both envelopes, Glide, the velocity amounts, Vintage and the
    // ensemble. Motion: Drift, Wobble and Flutter, the LFOs and the matrix. Never rolled: Output,
    // Mode, Bend, Steal, the Viz parameters and the dice's own two controls.
    void setupDice()
    {
        using namespace peacock;
        using namespace mirage;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.lin(kSaw1, kDiceSound, 0, 100).rest(100, 0.4f);
        d.lin(kPul1, kDiceSound, 0, 100).rest(0, 0.5f);
        d.lin(kPw1, kDiceSound, 12, 50);
        d.lin(kLvl1, kDiceSound, 60, 100);
        d.pick(kOct1, kDiceSound, {0, 0, 0, 0, -1});
        d.pick(kSemi1, kDiceSound, {0});
        d.lin(kFine1, kDiceSound, -6, 6).rest(0, 0.6f);
        d.lin(kSaw2, kDiceSound, 0, 100).rest(100, 0.4f);
        d.lin(kPul2, kDiceSound, 0, 100).rest(0, 0.5f);
        d.lin(kPw2, kDiceSound, 12, 50);
        d.lin(kLvl2, kDiceSound, 0, 90).rest(0, 0.3f);
        d.pick(kOct2, kDiceSound, {0, 0, 0, 0, -1, 1});
        d.pick(kSemi2, kDiceSound, {0, 0, 0, 0, 0, 0, 7, 7, 5, 12, -5, 3, 4});
        d.lin(kFine2, kDiceSound, -14, 14);
        d.pick(kSync, kDiceSound, {0, 0, 0, 0, 0, 1});
        d.pick(kO2Key, kDiceSound, {1});
        d.lin(kSub, kDiceSound, 0, 70).rest(0, 0.5f);
        d.pick(kSubWave, kDiceSound, {0, 1});
        d.lin(kNoise, kDiceSound, 0, 25).rest(0, 0.7f);
        d.lin(kPmEnv, kDiceSound, -40, 60).rest(0, 0.75f);
        d.lin(kPmOsc, kDiceSound, 0, 50).rest(0, 0.7f);
        d.pick(kPmPitch, kDiceSound, {0, 1, 1});
        d.pick(kPmPw, kDiceSound, {0, 0, 1});
        d.pick(kPmFilt, kDiceSound, {0, 0, 1});
        d.pick(kUnison, kDiceSound, {1, 1, 1, 2, 2, 3, 4});
        d.lin(kDetune, kDiceSound, 4, 40);
        d.lin(kSpread, kDiceSound, 20, 100);
        d.pick(kFtype, kDiceSound, {kLp24, kLp24, kLp24, kLp12, kLp12, kSvf, kSvf});
        d.lin(kMorph, kDiceSound, 0, 60).rest(0, 0.5f);
        d.log(kCut, kDiceSound, 300, 12000);
        d.lin(kRes, kDiceSound, 0, 70);
        d.lin(kDrive, kDiceSound, 0, 60).rest(0, 0.4f);
        d.log(kHpf, kDiceSound, 20, 400).rest(20, 0.6f);
        d.lin(kFenv, kDiceSound, -20, 70).rest(0, 0.2f);
        d.lin(kKtrack, kDiceSound, 0, 100);
        d.lin(kVelFilt, kDiceSound, 0, 70);
        d.log(kFAtk, kDiceSound, 0.5f, 3000);
        d.log(kFDec, kDiceSound, 80, 6000);
        d.lin(kFSus, kDiceSound, 0, 80);
        d.log(kFRel, kDiceSound, 40, 4000);
        d.log(kAtk, kDiceSound, 0.5f, 2500);
        d.log(kDec, kDiceSound, 200, 8000);
        d.lin(kSus, kDiceSound, 30, 100).rest(100, 0.3f);
        d.log(kRel, kDiceSound, 40, 5000);
        d.lin(kVelSens, kDiceSound, 0, 80);
        d.lin(kGlide, kDiceSound, 10, 200).rest(0, 0.85f);
        d.pick(kEns, kDiceSound, {kEnsOff, kEnsI, kEnsI, kEnsII, kEnsII, kEnsI2, kEnsDrift, kEnsDrift});
        d.lin(kEnsMix, kDiceSound, 40, 100);
        // Vintage is what each voice card is, not what moves it: Sound, as Age and Wear
        // are in Ferro, Loom and Relic.
        d.lin(kVintage, kDiceSound, 0, 80);

        d.lin(kDrift, kDiceMotion, 0, 70);
        d.lin(kWobble, kDiceMotion, 0, 50).rest(0, 0.5f);
        d.pick(kWobSync, kDiceMotion, {0, 0, 1});
        d.log(kWobRate, kDiceMotion, 0.15f, 3.0f);
        d.pick(kWobDiv, kDiceMotion, {kDivisionHalf, kDivisionBar, kDivisionBar + 1});
        d.lin(kFlutter, kDiceMotion, 0, 40).rest(0, 0.5f);
        for (int l = 0; l < 2; ++l)
        {
            const int b = l == 0 ? kL1Sync : kL2Sync;
            d.pick(b, kDiceMotion, {0, 0, 1});
            d.log(b + 1, kDiceMotion, l == 0 ? 0.2f : 0.04f, l == 0 ? 8.0f : 2.0f);
            d.pick(b + 2, kDiceMotion, {kDivisionSixteenth, kDivisionEighth, kDivisionEighth + 1, kDivisionQuarter,
                                        kDivisionHalf, kDivisionBar, kDivisionBar + 1});
            d.pick(b + 3, kDiceMotion, {kLfoSine, kLfoSine, kLfoTriangle, kLfoTriangle, kLfoSaw, kLfoSquare, kLfoSH,
                                        kLfoDrift, kLfoDrift});
        }
        d.log(kL1Delay, kDiceMotion, 50, 2500).rest(0, 0.5f);
        for (int s = 0; s < kSlots; ++s)
        {
            const int b = kModBase + 3 * s;
            d.pick(b, kDiceMotion, {kSrcOff, kSrcOff, kSrcOff, kSrcOff, kSrcOff, kSrcOff, kSrcOff, kSrcLfo1, kSrcLfo1,
                                    kSrcLfo2, kSrcLfo2, kSrcFEnv, kSrcAEnv, kSrcVelocity, kSrcKey, kSrcWheel,
                                    kSrcPressure, kSrcRandom, kSrcNoise, kSrcWander, kSrcWander, kSrcJitter});
            d.pick(b + 1, kDiceMotion, {kDstPitch, kDstPitch2, kDstPw1, kDstPw1, kDstPw2, kDstSub, kDstNoise, kDstCutoff,
                                        kDstCutoff, kDstCutoff, kDstReso, kDstMorph, kDstPolyMod, kDstDrift, kDstPan,
                                        kDstPan, kDstAmp, kDstLfo1Rate, kDstLfo2Rate});
            d.lin(b + 2, kDiceMotion, -60, 60);
        }
    }

    // How far a rolled matrix slot may go: pitch by a little (a vibrato by a quarter tone at
    // most, a constant offset by a few cents), the amp by half, Noise by a little anywhere.
    static float diceLimit(int src, int dst)
    {
        using namespace mirage;
        if (dst == kDstPitch || dst == kDstPitch2)
        {
            if (src == kSrcFEnv || src == kSrcAEnv) return 8.0f;          // 1.9 st blip
            if (src == kSrcWheel || src == kSrcPressure) return 4.0f;     // 1 st under the hand
            if (src == kSrcLfo1 || src == kSrcLfo2) return 1.0f;          // 0.24 st vibrato
            if (src == kSrcWander || src == kSrcJitter) return 0.6f;      // 14 ct of wander
            return 0.3f;                                                  // 7 ct detune
        }
        if (src == kSrcNoise) return 10.0f;
        if (dst == kDstAmp || dst == kDstSub || dst == kDstNoise) return 50.0f;
        if (dst == kDstCutoff || dst == kDstReso) return 40.0f;          // 2 octaves
        if (dst == kDstPw1 || dst == kDstPw2) return 60.0f;
        return 100.0f;
    }

    // A press of Dice (audio thread): roll, then make the roll playable. Something must be heard
    // (Osc 1 with a wave, at 60 % or more); Osc 2 off-key is kept on key; the matrix is held to
    // diceLimit() per route and per destination; Env Amt never swings the filter shut.
    void takeDice()
    {
        using namespace peacock;
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = std::min(std::max(getInt(kDiceMode), 0), (int)kNumDiceModes - 1);
        const float ftypeBefore = get(kFtype);
        float slotBefore[3 * mirage::kSlots];
        for (int i = 0; i < 3 * mirage::kSlots; ++i) slotBefore[i] = get(kModBase + i);
        const bool shutBefore = envEdge() != 0.0f;
        auto put = [this](int i, float v) { set(i, v); dice_.mark(i); };
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });

        const bool motion = mode != kDiceSoundOnly;
        if (mode == kDiceNudge) put(kFtype, ftypeBefore);
        if (mode != kDiceMotionOnly)
        {
            if (get(kSaw1) + get(kPul1) < 60.0f) put(kSaw1, 100.0f);
            // A sync sweep needs Osc 2 to be heard and above Osc 1.
            if (getInt(kSync) == 1 && (get(kLvl2) < 40.0f || getInt(kOct2) * 12 + getInt(kSemi2) <= 0)) put(kSync, 0.0f);
        }
        if (motion)
            for (int s = 0; s < mirage::kSlots; ++s)
            {
                const int b = kModBase + 3 * s;
                const bool same = getInt(b) == (int)slotBefore[3 * s] && getInt(b + 1) == (int)slotBefore[3 * s + 1];
                float lim = diceLimit(getInt(b), getInt(b + 1));
                if (mode == kDiceNudge && same) lim = std::fmax(lim, std::fabs(slotBefore[3 * s + 2]));
                const float a = get(b + 2);
                if (std::fabs(a) > lim) put(b + 2, a < 0.0f ? -lim : lim);
            }
        // The routes into one destination add up: together they stay inside the destination's
        // widest limit, scaled down evenly. A Nudge keeps a total the patch already had.
        if (motion)
        {
            float total[mirage::kNumDests] = {}, before[mirage::kNumDests] = {};
            for (int s = 0; s < mirage::kSlots; ++s)
            {
                const int b = kModBase + 3 * s;
                if (getInt(b) != mirage::kSrcOff) total[getInt(b + 1)] += std::fabs(get(b + 2));
                if ((int)slotBefore[3 * s] != mirage::kSrcOff) before[(int)slotBefore[3 * s + 1]] += std::fabs(slotBefore[3 * s + 2]);
            }
            for (int d = 0; d < mirage::kNumDests; ++d)
            {
                float cap = diceLimit(mirage::kSrcFEnv, d);
                if (mode == kDiceNudge) cap = std::fmax(cap, before[d]);
                if (total[d] <= cap) continue;
                for (int s = 0; s < mirage::kSlots; ++s)
                {
                    const int b = kModBase + 3 * s;
                    if (getInt(b) != mirage::kSrcOff && getInt(b + 1) == d) put(b + 2, get(b + 2) * cap / total[d]);
                }
            }
        }
        // Env Amt must not swing the filter shut (both are Sound, but a Nudge moves one).
        const float edge = envEdge();
        if (edge != 0.0f && !(mode == kDiceNudge && shutBefore))
            put(kFenv, std::fmin(0.0f, 20.0f * std::log2(edge / get(kCut))));
    }

    // Env Amt moves the cutoff by up to 5 octaves (0.05 octave per %). Pulled down below 400 Hz
    // the filter shuts: returns that edge, or 0 where the swing is fine.
    float envEdge()
    {
        const float env = get(kFenv), reach = get(kCut) * std::exp2(0.05f * env);
        return env < 0.0f && reach < 400.0f ? 400.0f : 0.0f;
    }

    // ------------------------------------------------------------------ state

    peacock::Dice dice_;
    uint32_t frames_ = 0;
    mirage::Engine engine_;
    mirage::Ensemble ensemble_;
    peacock::Voices<mirage::kVoices> alloc_;
    int steal_ = peacock::kStealReleased;
    float sr_ = 44100.0f;
    float norm_[kNumParams] = {}, plain_[kNumParams] = {};
    int voiceMode_ = kPoly;
    mirage::Settings settings_;
    int ensMode_ = mirage::kEnsOff;
    float ensMix_ = 0.0f;
    bool holdForFade_ = false;

    float outGain_ = 1.0f, outTarget_ = 1.0f;
    float dcR_ = 0.9993f, dcInL_ = 0.0f, dcInR_ = 0.0f, dcOutL_ = 0.0f, dcOutR_ = 0.0f;
    float limGain_ = 1.0f, limAtk_ = 0.0f, limRel_ = 0.0f;

    static constexpr int kMaxHeld = 16;
    int heldNote_[kMaxHeld] = {};
    float heldVel_[kMaxHeld] = {};
    int held_ = 0;
    bool monoSustained_ = false;

    peacock::VizValue vizVoice_[mirage::kVoices], vizLevel_;
};

#include "mirage_programs.h"

MPC_PLUGIN_ENTRY(Mirage)
