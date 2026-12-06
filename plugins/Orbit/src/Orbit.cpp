// Orbit - FM synth for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Four operators (A, B, C, D) wired into one of eight algorithms. Each operator is a
// phase-modulated oscillator with its own ratio, wave, envelope and mode; the algorithm's
// carriers sum, panned, into the voice filter. Their envelopes are the amp envelope.
//
// Signal flow per voice:
//
//   D (self-feedback) -> C -> B -> A in algorithm order -> carriers x Pan -> SVF
//     -> Spread pan and detune, matrix Pan and Amp -> voice sum -> Output -> safety soft clip
//
// Operator i: phase += note Hz x Ratio x 2^(Fine / 1200). Its input (the sum of the operators
// that modulate it, each already scaled by its Level, envelope and Index) is used by Mode:
//   FM    wave(phase + input)              a modulator at 100 % x 100 % deviates by 2 pi rad
//   Ring  wave(phase) x input              sidebands without the carrier
//   Fold  fold(wave(phase) + input)        mirrored at +-1, once more per unit of input
// An operator with nothing routed into it plays its plain wave in every mode.
//
// Modulation: LFO 1 per voice (key sync), LFO 2 shared, a mod envelope per voice, and an
// 8-slot matrix of Source -> Dest x Amount. orbit_engine.h holds the voices; this file holds
// the parameters, MIDI and programs.
//
// Parameters (order and ids are permanent; docs/DESIGN.md "Orbit" has the table):
//    0 out       Output        -24..12 dB     master level (the host nudges it on load: harmless)
//    1 algo      Algorithm     8 choices      how the operators modulate each other
//    2 fb        Feedback      0..100 %       D's self-modulation, 1.5 rad peak at 100 %
//    3 index     Index         0..200 %       scales every modulator (not carriers)
//    4 spread    Spread        0..100 %       voices alternate +-15 ct and +-60 % pan at 100 %
//    5 cut       Cutoff        20..20000 Hz   voice filter
//    6 res       Resonance     0..100 %       Q 0.5 .. 50, bounded by a knee in the loop
//    7 ftype     Filter        LP 24, LP 12, BP, HP
//    8 fenv      Env Amt       -100..100 %    Mod Env -> cutoff, +-5 octaves
//    9 vmode     Mode          Poly, Mono, Legato
//   10 glide     Glide         0..2000 ms     95 % of the way in this time
//   11 trans     Transpose     -24..24 st
//   12 bend      Bend          0..12 st       pitch-bend range
//   13..60       Op A..D       Ratio, Fine, Level, Wave, Attack, Decay, Sustain, Release, Mode,
//                              Vel Sens, Key Scale, Pan (12 each)
//   61..68       LFO 1, LFO 2  Sync, Rate, Div, Shape
//   69..72       Mod Env       Attack, Decay, Sustain, Release
//   73..96       Mod 1..8      Src, Dst, Amt
//   97..102      Viz           Env A..D, Level, Voices (written by the plugin for the skin)
//  103 steal     Steal         which voice gives way when all eight are busy
//  104 dice      Dice          momentary: rolls a random patch (shared/peacock/dice.h)
//  105 dicemode  Dice Mode     All, Sound, Motion, Nudge
//  106 drift     Drift         0..100 %       every operator of every voice wanders in pitch on its
//                                             own, 25 ct peak (10 ct RMS) at 100 %; appended after
//                                             1.0.0, so at 0 Orbit plays exactly as 1.0.0 did
//
// The defaults are the Init patch, program 0: one sine (A) with Stack's modulators turned down.
// The factory bank is orbit_programs.h. A program holds parameters 0..96, the sound: a program
// change leaves the Viz values, Steal, Dice, Dice Mode and Drift as they are (the bank was made
// before Drift, so Drift lies over whichever program plays).

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/midi_cc.h"
#include "dsp/smoother.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/voices.h"

#include "orbit_dsp.h"
#include "orbit_engine.h"

#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using namespace mpc::dsp;

namespace {

enum ParamIndex
{
    kOut = 0, kAlgo, kFb, kIndex, kSpread, kCut, kRes, kFtype, kFenv, kVmode, kGlide, kTrans, kBend,
    kOpBase,                                   // 13, 25, 37, 49
    kL1Sync = kOpBase + 4 * 12, kL1Rate, kL1Div, kL1Shape, kL2Sync, kL2Rate, kL2Div, kL2Shape,
    kMatk, kMdec, kMsus, kMrel,
    kModBase,                                  // 73: Src, Dst, Amt per slot
    kVizEnv = kModBase + 3 * orbit::kSlots,    // 97..100
    kVizLvl = kVizEnv + 4, kVizVoices,
    kSteal,                                    // 103, appended: ids and order are permanent
    kDice, kDiceMode,                          // 104, 105: the Dice button (momentary) and what it rolls
    kDrift,                                    // 106, appended after 1.0.0
    kNumParams
};
static_assert(kOpBase == 13 && kL1Sync == 61 && kMatk == 69 && kModBase == 73 && kVizEnv == 97 && kSteal == 103 &&
              kDice == 104 && kDrift == 106 && kNumParams == 107,
              "parameter indices must match docs/DESIGN.md");

enum OpParam { kRatio = 0, kFine, kLevel, kWave, kAtk, kDec, kSus, kRel, kMode, kVel, kKey, kPan, kOpParams };

// Every operator parameter by name, for the programs: aRatio is Ratio A, dPan is Pan D.
enum OpParamIndex
{
    aRatio = kOpBase, aFine, aLvl, aWave, aAtk, aDec, aSus, aRel, aMode, aVel, aKey, aPan,
    bRatio, bFine, bLvl, bWave, bAtk, bDec, bSus, bRel, bMode, bVel, bKey, bPan,
    cRatio, cFine, cLvl, cWave, cAtk, cDec, cSus, cRel, cMode, cVel, cKey, cPan,
    dRatio, dFine, dLvl, dWave, dAtk, dDec, dSus, dRel, dMode, dVel, dKey, dPan
};
static_assert(aFine == kOpBase + kFine && bRatio == kOpBase + kOpParams && dPan == kL1Sync - 1,
              "operator names follow the parameter order");
enum VoiceMode { kPoly = 0, kMono, kLegato, kPoly2 };

constexpr float kRatios[] = {0.25f, 0.5f, 0.75f, 1, 1.5f, 2, 2.5f, 3, 3.5f, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
constexpr int kNumRatios = (int)(sizeof(kRatios) / sizeof(kRatios[0]));
enum RatioIndex { kX05 = 1, kX1 = 3, kX15, kX2, kX3 = 7, kX35, kX4, kX5, kX7 = 12, kX9 = 14 };
constexpr char kLetters[] = "ABCD";

std::vector<std::string> ratioNames()
{
    // "x1" rather than "1": the SDK's parameter dump reads a choice list made only of numbers
    // as a float parameter, which would take the list away from the skin.
    std::vector<std::string> v;
    for (float r : kRatios)
    {
        char buf[16];
        std::snprintf(buf, sizeof buf, "x%g", (double)r);
        v.push_back(buf);
    }
    return v;
}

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

} // namespace

class Orbit : public mpc::Plugin
{
public:
    Orbit() : mpc::Plugin(makeInfo())
    {
        using mpc::boolParam;
        using mpc::choiceParam;
        using mpc::floatParam;
        using mpc::intParam;
        using mpc::logParam;
        orbit::WaveTables::get();   // build the shared tables here, never on the audio thread

        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(choiceParam("algo", "Algorithm", {"Stack", "Pair", "Fork", "Twins", "Crown", "Trio", "Tower", "Organ"}, 0));
        addParam(floatParam("fb", "Feedback", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("index", "Index", 0.0f, 200.0f, 100.0f, "%", 0));
        addParam(floatParam("spread", "Spread", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("cut", "Cutoff", 20.0f, 20000.0f, 20000.0f, "Hz", 0));
        addParam(floatParam("res", "Resonance", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("ftype", "Filter", {"LP 24", "LP 12", "BP", "HP"}, 0));
        addParam(floatParam("fenv", "Env Amt", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("vmode", "Mode", {"Poly", "Mono", "Legato", "Poly 2"}, 0));
        addParam(floatParam("glide", "Glide", 0.0f, 2000.0f, 0.0f, "ms", 0, 0.4f));
        addParam(intParam("trans", "Transpose", -24, 24, 0, "st"));
        addParam(intParam("bend", "Bend", 0, 12, 2, "st"));

        // Init: A sounds alone, a plain sine; turning up B, C or D (all x1, sustained) adds FM.
        for (int k = 0; k < orbit::kOps; ++k)
        {
            const char L = kLetters[k], l = (char)(L - 'A' + 'a');
            auto id = [l](const char* s) { return std::string(1, l) + s; };
            auto nm = [L](const char* s) { return std::string(s) + " " + L; };
            addParam(choiceParam(id("ratio").c_str(), nm("Ratio").c_str(), ratioNames(), 3));
            addParam(floatParam(id("fine").c_str(), nm("Fine").c_str(), -1200.0f, 1200.0f, 0.0f, "ct", 0));
            addParam(floatParam(id("lvl").c_str(), nm("Level").c_str(), 0.0f, 100.0f, k == 0 ? 100.0f : 0.0f, "%", 0));
            addParam(choiceParam(id("wave").c_str(), nm("Wave").c_str(), {"Sine", "Tri", "Saw", "Square", "Half", "Noise"}, 0));
            addParam(logParam(id("atk").c_str(), nm("Attack").c_str(), 0.5f, 10000.0f, 2.0f, "ms", 1));
            addParam(logParam(id("dec").c_str(), nm("Decay").c_str(), 5.0f, 10000.0f, 1000.0f, "ms", 0));
            addParam(floatParam(id("sus").c_str(), nm("Sustain").c_str(), 0.0f, 100.0f, 100.0f, "%", 0));
            addParam(logParam(id("rel").c_str(), nm("Release").c_str(), 5.0f, 20000.0f, 200.0f, "ms", 0));
            addParam(choiceParam(id("mode").c_str(), nm("Mode").c_str(), {"FM", "Ring", "Fold"}, 0));
            addParam(floatParam(id("vel").c_str(), nm("Vel Sens").c_str(), 0.0f, 100.0f, 0.0f, "%", 0));
            addParam(floatParam(id("key").c_str(), nm("Key Scale").c_str(), -100.0f, 100.0f, 0.0f, "%", 0));
            addParam(floatParam(id("pan").c_str(), nm("Pan").c_str(), -100.0f, 100.0f, 0.0f, "%", 0));
        }

        const std::vector<std::string> shapes = {"Sine", "Triangle", "Saw", "Square", "S&H", "Drift"};
        addParam(boolParam("l1sync", "LFO1 Sync", false));
        addParam(logParam("l1rate", "LFO1 Rate", 0.02f, 40.0f, 4.0f, "Hz", 2));
        addParam(choiceParam("l1div", "LFO1 Div", divisionNames(), kDivisionEighth));
        addParam(choiceParam("l1shape", "LFO1 Shape", shapes, orbit::kLfoSine));
        addParam(boolParam("l2sync", "LFO2 Sync", false));
        addParam(logParam("l2rate", "LFO2 Rate", 0.02f, 40.0f, 0.3f, "Hz", 2));
        addParam(choiceParam("l2div", "LFO2 Div", divisionNames(), kDivisionBar));
        addParam(choiceParam("l2shape", "LFO2 Shape", shapes, orbit::kLfoTriangle));

        addParam(logParam("matk", "Mod Attack", 0.5f, 10000.0f, 5.0f, "ms", 1));
        addParam(logParam("mdec", "Mod Decay", 5.0f, 10000.0f, 600.0f, "ms", 0));
        addParam(floatParam("msus", "Mod Sustain", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("mrel", "Mod Release", 5.0f, 20000.0f, 400.0f, "ms", 0));

        const std::vector<std::string> sources = {"Off", "LFO 1", "LFO 2", "Mod Env", "Velocity", "Key", "Wheel",
                                                  "Pressure", "Random", "Noise"};
        const std::vector<std::string> dests = {"Pitch", "Index", "Feedback", "Level A", "Level B", "Level C", "Level D",
                                                "Cutoff", "Reso", "Pan", "Amp", "LFO1 Rate", "LFO2 Rate"};
        for (int s = 1; s <= orbit::kSlots; ++s)
        {
            const std::string n = std::to_string(s);
            addParam(choiceParam(("m" + n + "src").c_str(), ("Mod " + n + " Src").c_str(), sources, orbit::kSrcOff));
            addParam(choiceParam(("m" + n + "dst").c_str(), ("Mod " + n + " Dst").c_str(), dests, orbit::kDstPitch));
            addParam(floatParam(("m" + n + "amt").c_str(), ("Mod " + n + " Amt").c_str(), -100.0f, 100.0f, 0.0f, "%", 0));
        }

        for (int k = 0; k < orbit::kOps; ++k)
        {
            const char L = kLetters[k];
            addParam(peacock::vizParam((std::string("venv") + (char)(L - 'A' + 'a')).c_str(), (std::string("Viz Env ") + L).c_str()));
        }
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(peacock::vizParam("vvoice", "Viz Voices"));
        // Which voice gives way when all eight are busy (shared/peacock/voices.h); Released never
        // cuts a held key.
        addParam(choiceParam("steal", "Steal", peacock::stealLabels(), peacock::kStealReleased));
        addParam(boolParam("dice", "Dice", false));
        // Not "dmode": that id is Mode D's (operator ids are the letter + the knob's id).
        addParam(choiceParam("dicemode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        // Each operator of each voice wanders in pitch on its own (orbit_engine.h). Last, after
        // 1.0.0's parameters, and 0 by default: at 0 nothing of it runs.
        addParam(floatParam("drift", "Drift", 0.0f, 100.0f, 0.0f, "%", 0));
        if (numParams() != kNumParams) mpc::log("Orbit: parameter count mismatch");

        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        engine_.prepare(sampleRate);
        gain_.setTime(20.0f, sampleRate);
        for (float& x : norm_) x = -1.0f;      // every parameter converts on the first block
        refreshParams();
        outDb_ = plain_[kOut];
        gain_.snap(dbToGain(outDb_));
        vizLevel_.prepare(sampleRate, 300.0f);
        vizVoices_.prepare(sampleRate, 200.0f);
        for (peacock::VizValue& v : vizEnv_) v.prepare(sampleRate, 0.0f);
        resetMidi();
    }

    // Resume, program change, state load: every sounding voice fades out over 8 ms (no click),
    // and the next note plays the new settings. The fading voices keep the old settings (and the
    // old Output): fed the new program, an 8 ms fade of a dark patch turns into a burst of the
    // new one's brightness (measured: -32 dB re signal above 9 kHz, Brass Rise to Drawbars).
    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
        engine_.killAll();
        holdForFade_ = engine_.numActive() > 0;
        resetMidi();
        vizLevel_.reset();
        vizVoices_.reset();
        for (peacock::VizValue& v : vizEnv_) v.reset();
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
            for (int v = 0; v < orbit::kVoices; ++v) engine_.release(v);
            resetMidi();
            voiceMode_ = mode;
        }

        orbit::Transport t;
        t.bpm = ctx.transport.tempoValid ? ctx.transport.bpm : 120.0;
        t.ppq = ctx.transport.ppqValid ? ctx.transport.ppqPos : 0.0;
        t.playing = ctx.transport.playing && ctx.transport.ppqValid;
        // The hold ends when the fade has finished, or at once if a note arrives.
        if (holdForFade_ && (engine_.numActive() == 0 || hasNoteOn(ctx))) holdForFade_ = false;
        if (!holdForFade_) settings_ = readSettings();
        engine_.setSettings(settings_, t);
        engine_.beginBlock();

        int pos = 0;
        for (int e = 0; e < ctx.numMidiEvents; ++e)
        {
            const mpc::MidiEvent& ev = ctx.midi[e];
            if (ev.sampleOffset > pos) { engine_.render(L, R, pos, ev.sampleOffset); pos = ev.sampleOffset; freeFinished(); }
            handleMidi(ev);
        }
        if (pos < n) engine_.render(L, R, pos, n);
        freeFinished();

        if (!holdForFade_ && plain_[kOut] != outDb_) { outDb_ = plain_[kOut]; gain_.setTarget(dbToGain(outDb_)); }
        if (gain_.isSmoothing())
        {
            for (int i = 0; i < n; ++i)
            {
                const float g = gain_.process();
                L[i] *= g;
                if (R != L) R[i] *= g;
            }
        }
        else
        {
            const float g = gain_.value();
            for (int i = 0; i < n; ++i) L[i] *= g;
            if (R != L) for (int i = 0; i < n; ++i) R[i] *= g;
        }
        float peak = std::fmax(peakOf(L, n), R != L ? peakOf(R, n) : 0.0f);
        if (peak > kClipFrom)
        {
            for (int i = 0; i < n; ++i) L[i] = safetyClip(L[i]);
            if (R != L) for (int i = 0; i < n; ++i) R[i] = safetyClip(R[i]);
            peak = safetyClip(peak);
        }

        const int nv = engine_.newest();
        for (int k = 0; k < orbit::kOps; ++k)
            vizEnv_[k].update(*this, kVizEnv + k, std::fmin(engine_.envOf(nv, k), 1.0f), n);
        vizLevel_.update(*this, kVizLvl, peacock::levelToUnit(peak), n);
        vizVoices_.update(*this, kVizVoices, (float)engine_.numActive() / (float)orbit::kVoices, n);
        dice_.publish(n, (float)ctx.sampleRate, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Orbit";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'o', 'R', 'b');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = true;
        info.numInputs = 0;
        info.numOutputs = 2;
        info.tailSamples = 0;
        return info;
    }

    // Parameter values in plain units, converted only when the host value moved (toPlain takes a
    // pow for every logarithmic parameter, and there are 103 of them per block).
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

    // Safety soft clip, as Plume: transparent up to -1.9 dBFS, then a tanh shoulder that never
    // passes 0 dBFS. Only blocks that reach it pay for it.
    static constexpr float kClipFrom = 0.8f;
    static float safetyClip(float x)
    {
        const float a = std::fabs(x);
        if (a <= kClipFrom) return x;
        const float y = kClipFrom + (1.0f - kClipFrom) * fastTanh((a - kClipFrom) * 5.0f);
        return x < 0.0f ? -y : y;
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

    static bool hasNoteOn(const mpc::ProcessContext& ctx)
    {
        for (int e = 0; e < ctx.numMidiEvents; ++e)
            if (ctx.midi[e].isNoteOn()) return true;
        return false;
    }

    orbit::Settings readSettings()
    {
        orbit::Settings s;
        s.algo = pInt(kAlgo);
        s.fb = p(kFb) * 0.01f;
        s.index = p(kIndex) * 0.01f;
        s.spread = p(kSpread) * 0.01f;
        s.cutoffHz = p(kCut);
        s.res = p(kRes) * 0.01f;
        s.ftype = pInt(kFtype);
        s.envAmt = p(kFenv) * 0.01f;
        s.glideMs = p(kGlide);
        s.transpose = (float)pInt(kTrans);
        s.bendRange = (float)pInt(kBend);
        for (int k = 0; k < orbit::kOps; ++k)
        {
            const int b = kOpBase + k * kOpParams;
            orbit::OpSettings& o = s.op[k];
            int r = pInt(b + kRatio);
            r = r < 0 ? 0 : (r >= kNumRatios ? kNumRatios - 1 : r);
            o.ratio = kRatios[r] * std::exp2(p(b + kFine) / 1200.0f);
            o.level = p(b + kLevel) * 0.01f;
            o.wave = pInt(b + kWave);
            o.atkMs = p(b + kAtk);
            o.decMs = p(b + kDec);
            o.sus = p(b + kSus) * 0.01f;
            o.relMs = p(b + kRel);
            o.mode = pInt(b + kMode);
            o.velSens = p(b + kVel) * 0.01f;
            o.keyScale = p(b + kKey) * 0.01f;
            o.pan = p(b + kPan) * 0.01f;
        }
        for (int i = 0; i < 2; ++i)
        {
            const int b = kL1Sync + 4 * i;
            s.lfo[i].sync = pBool(b);
            s.lfo[i].hz = p(b + 1);
            s.lfo[i].beats = divisionBeats(pInt(b + 2));
            s.lfo[i].shape = pInt(b + 3);
        }
        s.matkMs = p(kMatk);
        s.mdecMs = p(kMdec);
        s.msus = p(kMsus) * 0.01f;
        s.mrelMs = p(kMrel);
        for (int i = 0; i < orbit::kSlots; ++i)
        {
            s.slot[i].src = pInt(kModBase + 3 * i);
            s.slot[i].dst = pInt(kModBase + 3 * i + 1);
            s.slot[i].amt = p(kModBase + 3 * i + 2) * 0.01f;
        }
        s.drift = p(kDrift) * 0.01f;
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
        uint32_t f = engine_.takeFinished();
        for (int v = 0; v < orbit::kVoices; ++v)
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
                else for (int v = 0; v < orbit::kVoices; ++v) engine_.release(v);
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
            // Steal picks the voice that gives way (shared/peacock/voices.h). All eight voices
            // play, so a taken voice carries on into the new note: its envelopes restart from
            // where they are and the matrix's destinations glide over 2 ms (orbit_engine.h).
            const auto pick = alloc_.noteOn(note, steal_, voiceMode_ == kPoly2, orbit::kVoices,
                                             [this](int v) { return engine_.loudness(v); });
            if (pick.cut >= 0) engine_.kill(pick.cut);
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
        std::vector<float> values((size_t)kVizEnv);
        for (int i = 0; i < kVizEnv; ++i) values[(size_t)i] = param(i).def;
        for (const Set& o : overrides)
        {
            if (o.index >= kVizEnv) { mpc::log("Orbit: program \"%s\" sets parameter %d, past the sound", name, o.index); continue; }
            values[(size_t)o.index] = valueOf(o.index, o.value);
        }
        int b = kModBase;
        for (const M& m : mods)
        {
            if (b >= kVizEnv) { mpc::log("Orbit: program \"%s\" has more than 8 matrix slots", name); break; }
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
        const mpc::Param& p = param(i);
        if (p.kind == mpc::Param::Kind::Bool)
        {
            if (std::strcmp(v.label, "On") == 0) return 1.0f;
            if (std::strcmp(v.label, "Off") == 0) return 0.0f;
        }
        for (size_t c = 0; c < p.choices.size(); ++c)
            if (p.choices[c] == v.label) return (float)c;
        mpc::log("Orbit: program value \"%s\" is not a choice of %s", v.label, p.name.c_str());
        return p.def;
    }

    void addPrograms();

    // ------------------------------------------------------------------ dice

    // What the Dice may roll and over what range (shared/peacock/dice.h). Sound: the algorithm,
    // Feedback, Index, Spread, the filter, Glide and the operators. Motion: the LFOs, the mod
    // envelope, Env Amt (the mod envelope's depth on the cutoff), the matrix and Drift. Never rolled:
    // Output, Mode, Transpose, Bend, Steal, the Viz parameters and the dice's own two controls.
    //
    // A is a carrier in every algorithm; B, C and D carry in some and modulate in others. Their
    // Ratio and Level rules span both roles (so Nudge never drags a value in from outside its
    // rule); takeDice() then draws them again by the role the rolled algorithm gives them.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.pick(kAlgo, kDiceSound, {0, 0, 1, 2, 2, 3, 3, 4, 5, 6, 7});
        d.lin(kFb, kDiceSound, 0, 80).rest(0, 0.35f);
        d.lin(kIndex, kDiceSound, 40, 130);
        d.lin(kSpread, kDiceSound, 0, 60).rest(0, 0.3f);
        d.log(kCut, kDiceSound, 700, 20000);
        d.lin(kRes, kDiceSound, 0, 55);
        d.pick(kFtype, kDiceSound, {orbit::kLp24, orbit::kLp24, orbit::kLp24, orbit::kLp12, orbit::kLp12, orbit::kHp});
        d.lin(kGlide, kDiceSound, 10, 150).rest(0, 0.85f);
        for (int k = 0; k < orbit::kOps; ++k)
        {
            const int b = kOpBase + k * kOpParams;
            const bool a = k == 0;
            if (a) d.pick(b + kRatio, kDiceSound, {kX1, kX1, kX1, kX1, kX1, kX1, kX05, kX05, kX2, kX2});
            else d.pick(b + kRatio, kDiceSound, {kX05, kX1, kX1, kX1, kX2, kX2, kX2, kX3, kX3, kX4, kX4, kX5, kX7, kX15, kX35, kX9});
            d.lin(b + kFine, kDiceSound, -7, 7).rest(0, 0.7f);
            d.lin(b + kLevel, kDiceSound, a ? 40 : 0, 100);
            if (k == 3) d.pick(b + kWave, kDiceSound, {0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5});
            else d.pick(b + kWave, kDiceSound, {0, 0, 0, 0, 0, 0, 1, 2, 3, 4});
            d.log(b + kAtk, kDiceSound, 0.5f, a ? 800.0f : 1500.0f);
            d.log(b + kDec, kDiceSound, a ? 250.0f : 60.0f, 6000.0f);
            if (a) d.lin(b + kSus, kDiceSound, 25, 100).rest(0, 0.25f);
            else d.lin(b + kSus, kDiceSound, 0, 100);
            d.log(b + kRel, kDiceSound, 30, 3000);
            d.pick(b + kMode, kDiceSound, {orbit::kModeFM, orbit::kModeFM, orbit::kModeFM, orbit::kModeFM, orbit::kModeFM,
                                          orbit::kModeFM, orbit::kModeFM, orbit::kModeFM, orbit::kModeRing, orbit::kModeFold});
            d.lin(b + kVel, kDiceSound, 0, 80);
            d.lin(b + kKey, kDiceSound, -40, 20).rest(0, 0.6f);
            d.lin(b + kPan, kDiceSound, -40, 40).rest(0, 0.5f);
        }

        using namespace mpc::dsp;
        for (int l = 0; l < 2; ++l)
        {
            const int b = kL1Sync + 4 * l;
            d.pick(b, kDiceMotion, {0, 0, 1});
            d.log(b + 1, kDiceMotion, l == 0 ? 0.15f : 0.05f, l == 0 ? 9.0f : 4.0f);
            d.pick(b + 2, kDiceMotion, {kDivisionSixteenth, kDivisionEighth, kDivisionEighth + 1, kDivisionQuarter,
                                        kDivisionHalf, kDivisionBar, kDivisionBar + 1});
            d.pick(b + 3, kDiceMotion, {orbit::kLfoSine, orbit::kLfoSine, orbit::kLfoTriangle, orbit::kLfoTriangle,
                                        orbit::kLfoSaw, orbit::kLfoSquare, orbit::kLfoSH, orbit::kLfoDrift});
        }
        d.log(kMatk, kDiceMotion, 0.5f, 1500);
        d.log(kMdec, kDiceMotion, 50, 3000);
        d.lin(kMsus, kDiceMotion, 0, 80);
        d.log(kMrel, kDiceMotion, 50, 3000);
        d.lin(kFenv, kDiceMotion, -40, 70).rest(0, 0.4f);
        for (int s = 0; s < orbit::kSlots; ++s)
        {
            const int b = kModBase + 3 * s;
            using namespace orbit;
            d.pick(b, kDiceMotion, {kSrcOff, kSrcOff, kSrcOff, kSrcOff, kSrcOff, kSrcOff, kSrcOff, kSrcLfo1, kSrcLfo1,
                                    kSrcLfo2, kSrcLfo2, kSrcModEnv, kSrcModEnv, kSrcVelocity, kSrcKey, kSrcWheel,
                                    kSrcPressure, kSrcRandom, kSrcNoise});
            d.pick(b + 1, kDiceMotion, {kDstPitch, kDstIndex, kDstIndex, kDstIndex, kDstFeedback, kDstLevelB, kDstLevelC,
                                        kDstLevelD, kDstCutoff, kDstCutoff, kDstCutoff, kDstReso, kDstPan, kDstPan,
                                        kDstAmp, kDstLfo1Rate, kDstLfo2Rate});
            d.lin(b + 2, kDiceMotion, -60, 60);
        }
        // Up to 4.5 ct RMS: the operators beat against each other without bending a bell sour.
        // Last, so the rules before it draw what they drew before Drift.
        d.lin(kDrift, kDiceMotion, 0, 45).rest(0, 0.35f);
    }

    // How far a rolled matrix slot may go: pitch by a few semitones at most (a vibrato by half
    // of one, a constant offset by a quarter), the amp by half, Noise by a little anywhere.
    static float diceLimit(int src, int dst)
    {
        using namespace orbit;
        if (dst == kDstPitch)
        {
            if (src == kSrcModEnv) return 12.0f;                          // 2.9 st blip
            if (src == kSrcWheel || src == kSrcPressure) return 8.0f;     // 1.9 st under the hand
            if (src == kSrcLfo1 || src == kSrcLfo2) return 2.0f;          // 0.48 st vibrato
            return 1.0f;                                                  // 0.24 st detune
        }
        if (src == kSrcNoise) return 15.0f;
        if (dst == kDstAmp || dst == kDstLevelA || dst == kDstLevelB || dst == kDstLevelC || dst == kDstLevelD) return 50.0f;
        if (dst == kDstCutoff || dst == kDstReso) return 40.0f;          // 2 octaves
        return 100.0f;
    }

    bool isCarrier(int algo, int k) const { return (orbit::kAlgorithms[algo].carriers >> k) & 1; }

    // A press of Dice (audio thread): roll, then make the roll playable. All and Sound draw the
    // levels again by role (A 60..100, another carrier 40..85, a modulator 8..65 or off) and the
    // ratios of B, C and D where they carry (x0.5..x4), keep Ring off the carriers (a ring
    // carrier's level would hang on its modulators'), scale the carriers to sum no louder than
    // one at 100 %, and keep an HP filter to thinning (Cutoff under 250 Hz). Nudge keeps the
    // algorithm, the filter type, every operator's Mode and the carriers' Ratio: changing those
    // is a new patch, not a variation. Then an operator in Ring needs something audible coming
    // in, the matrix is held to diceLimit() per route and per destination, and Env Amt never
    // swings the filter shut (envEdge()).
    void takeDice()
    {
        using namespace peacock;
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = std::min(std::max(getInt(kDiceMode), 0), (int)kNumDiceModes - 1);
        const int algoBefore = std::min(std::max(getInt(kAlgo), 0), orbit::kNumAlgorithms - 1);
        const float ftypeBefore = get(kFtype);
        float ratioBefore[orbit::kOps], modeBefore[orbit::kOps];
        for (int k = 0; k < orbit::kOps; ++k)
        {
            ratioBefore[k] = get(kOpBase + k * kOpParams + kRatio);
            modeBefore[k] = get(kOpBase + k * kOpParams + kMode);
        }
        float slotBefore[3 * orbit::kSlots];
        for (int i = 0; i < 3 * orbit::kSlots; ++i) slotBefore[i] = get(kModBase + i);
        const bool shutBefore = envEdge() != 0.0f;
        auto put = [this](int i, float v) { set(i, v); dice_.mark(i); };
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });

        const bool motion = mode != kDiceSoundOnly;
        if (mode == kDiceNudge)
        {
            put(kAlgo, (float)algoBefore);
            put(kFtype, ftypeBefore);
            for (int k = 0; k < orbit::kOps; ++k)
            {
                put(kOpBase + k * kOpParams + kMode, modeBefore[k]);
                if (isCarrier(algoBefore, k)) put(kOpBase + k * kOpParams + kRatio, ratioBefore[k]);
            }
        }
        const int algo = std::min(std::max(getInt(kAlgo), 0), orbit::kNumAlgorithms - 1);
        if (mode == kDiceAll || mode == kDiceSoundOnly)
        {
            static const float carrierRatios[] = {kX1, kX1, kX1, kX05, kX2, kX2, kX3, kX4};
            float power = 0.0f;
            for (int k = 0; k < orbit::kOps; ++k)
            {
                const int b = kOpBase + k * kOpParams;
                float level;
                if (k == 0) level = 60.0f + 40.0f * dice_.random01();
                else if (isCarrier(algo, k))
                {
                    put(b + kRatio, carrierRatios[(int)(dice_.random01() * 8.0f) & 7]);
                    level = 40.0f + 45.0f * dice_.random01();
                }
                else level = dice_.random01() < 0.2f ? 0.0f : 8.0f + 57.0f * dice_.random01();
                put(b + kLevel, level);
                if (isCarrier(algo, k)) power += level * level;
            }
            if (power > 100.0f * 100.0f)
            {
                const float g = 100.0f / std::sqrt(power);
                for (int k = 0; k < orbit::kOps; ++k)
                    if (isCarrier(algo, k)) put(kOpBase + k * kOpParams + kLevel, get(kOpBase + k * kOpParams + kLevel) * g);
            }
            for (int k = 0; k < orbit::kOps; ++k)
                if (isCarrier(algo, k) && getInt(kOpBase + k * kOpParams + kMode) == orbit::kModeRing)
                    put(kOpBase + k * kOpParams + kMode, orbit::kModeFM);
            if (getInt(kFtype) == orbit::kHp && get(kCut) > 250.0f) put(kCut, 30.0f * std::pow(250.0f / 30.0f, dice_.random01()));
        }
        // Ring passes only what comes in: an operator in Ring that nothing audible feeds would
        // silence its whole branch, so it plays FM.
        if (mode != kDiceMotionOnly)
            for (int k = 0; k < orbit::kOps; ++k)
            {
                bool fed = false;
                for (int j = 0; j < orbit::kOps; ++j)
                    if (((orbit::kAlgorithms[algo].into[k] >> j) & 1) && get(kOpBase + j * kOpParams + kLevel) > 0.0f)
                        fed = true;
                if (!fed && getInt(kOpBase + k * kOpParams + kMode) == orbit::kModeRing)
                    put(kOpBase + k * kOpParams + kMode, orbit::kModeFM);
            }
        // Matrix amounts within each route's limit. A Nudge keeps a route it left alone as deep as
        // the patch had it: only a new source or destination, or a deeper amount, is held back.
        if (motion)
            for (int s = 0; s < orbit::kSlots; ++s)
            {
                const int b = kModBase + 3 * s;
                const bool same = getInt(b) == (int)slotBefore[3 * s] && getInt(b + 1) == (int)slotBefore[3 * s + 1];
                float lim = diceLimit(getInt(b), getInt(b + 1));
                if (mode == kDiceNudge && same) lim = std::fmax(lim, std::fabs(slotBefore[3 * s + 2]));
                const float a = get(b + 2);
                if (std::fabs(a) > lim) put(b + 2, a < 0.0f ? -lim : lim);
            }
        // The routes into one destination add up: together they stay inside the destination's
        // widest limit (two slots on Amp at -50 % would close it), scaled down evenly. A Nudge
        // keeps a total the patch already had.
        if (motion)
        {
            float total[orbit::kNumDests] = {}, before[orbit::kNumDests] = {};
            for (int s = 0; s < orbit::kSlots; ++s)
            {
                const int b = kModBase + 3 * s;
                if (getInt(b) != orbit::kSrcOff) total[getInt(b + 1)] += std::fabs(get(b + 2));
                if ((int)slotBefore[3 * s] != orbit::kSrcOff) before[(int)slotBefore[3 * s + 1]] += std::fabs(slotBefore[3 * s + 2]);
            }
            for (int d = 0; d < orbit::kNumDests; ++d)
            {
                float cap = diceLimit(orbit::kSrcModEnv, d);
                if (mode == kDiceNudge) cap = std::fmax(cap, before[d]);
                if (total[d] <= cap) continue;
                for (int s = 0; s < orbit::kSlots; ++s)
                {
                    const int b = kModBase + 3 * s;
                    if (getInt(b) != orbit::kSrcOff && getInt(b + 1) == d) put(b + 2, get(b + 2) * cap / total[d]);
                }
            }
        }
        // Env Amt must not swing the filter shut, through whichever of the two this press rolled
        // (Env Amt is Motion, Cutoff is Sound). A Nudge leaves a patch that already did as it was.
        const float edge = envEdge();
        if (edge != 0.0f && !(mode == kDiceNudge && shutBefore))
        {
            const float env = get(kFenv), cut = get(kCut);
            const float reaching = 20.0f * std::log2(edge / cut);               // the Env Amt that reaches the edge
            if (motion) put(kFenv, env < 0.0f ? std::fmin(0.0f, reaching) : std::fmax(0.0f, reaching));
            else put(kCut, std::fmin(20000.0f, std::fmax(20.0f, edge * std::exp2(-0.05f * env))));
        }
    }

    // Env Amt moves the cutoff by up to 5 octaves (0.05 octave per %). The edge that swing would
    // cross shutting the filter: 400 Hz for an LP or BP pulled down, 8 kHz for an HP or BP pushed
    // up; 0 where the swing is fine.
    float envEdge()
    {
        const int ft = getInt(kFtype);
        const float env = get(kFenv), reach = get(kCut) * std::exp2(0.05f * env);
        if (env < 0.0f && ft != orbit::kHp && reach < 400.0f) return 400.0f;
        if (env > 0.0f && (ft == orbit::kHp || ft == orbit::kBp) && reach > 8000.0f) return 8000.0f;
        return 0.0f;
    }

    peacock::Dice dice_;
    uint32_t frames_ = 0;
    orbit::Engine engine_;
    peacock::Voices<orbit::kVoices> alloc_;
    int steal_ = peacock::kStealReleased;
    Smoother gain_;
    float outDb_ = 0.0f;
    float norm_[kNumParams] = {}, plain_[kNumParams] = {};
    int voiceMode_ = kPoly;
    orbit::Settings settings_;
    bool holdForFade_ = false;

    static constexpr int kMaxHeld = 16;
    int heldNote_[kMaxHeld] = {};
    float heldVel_[kMaxHeld] = {};
    int held_ = 0;
    bool monoSustained_ = false;

    peacock::VizValue vizEnv_[orbit::kOps], vizLevel_, vizVoices_;
};

#include "orbit_programs.h"

MPC_PLUGIN_ENTRY(Orbit)
