// Glass - physical-modelling synth for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Objects that do not exist, struck, plucked, bowed and blown: a voice is sixteen modal partials
// (glass_engine.h) whose ratios, loudness and damping come from a Material (Skin, Wood, Stone,
// Glass, Metal, Bell, morphing from one to the next), excited by a mallet, a pluck, a bow or a
// breath, with an optional tube resonator after it. Each partial can drift on its own and beat
// against a close twin, so a held note breathes.
//
// Signal flow per voice:
//
//   Exciter (Strike | Pluck | Bow | Blow; Hardness, Pressure, Noise)
//     -> 16 partials (Material, Inharm, Position, Decay, Damping, Damper; Drift, Beat, Sag)
//     -> Width (partials across the stereo field) -> Tube (a closed pipe at Tube Tune) -> voice sum
//   all voices: post filter (LP / BP / HP) -> DC blocker -> Output -> safety soft clip
//
// Parameters (order and ids are permanent; docs/DESIGN.md "Glass" has the table):
//    0 out       Output        -24..12 dB
//    1 exc       Exciter       Strike, Pluck, Bow, Blow
//    2 hard      Hardness      0..100 %      mallet (6 ms felt .. 0.07 ms steel), pluck tilt, breath tone
//    3 press     Pressure      0..100 %      bounce / dead stroke, pluck snap, bow pressure, breath
//    4 noise     Noise         0..100 %      mallet noise, rosin, air
//    5 matl      Material      0..100        Skin 0, Wood 20, Stone 40, Glass 60, Metal 80, Bell 100
//    6 inharm    Inharm        0..100 %      0 harmonic, 50 the material's own, 100 twice as far
//    7 pos       Position      0..100 %      where it is played: the edge .. the centre
//    8 decay     Decay         50..30000 ms  the note's own partial, T60 at middle C
//    9 damping   Damping       0..100 %      how much faster the upper partials die (50 % the material's law)
//   10 damper    Damper        0..100 %      after release: none (rings out) .. 50 ms
//   11 drift     Drift         0..100 %      each partial wanders on its own (up to +-35 ct)
//   12 beat      Beat          0..100 %      each partial split into a beating pair (up to 12 ct)
//   13 sag       Sag           -12..12 st    the pitch starts this far off and settles as the note rings
//   14 width     Width         0..100 %      partials and voices across the stereo field
//   15 tube      Tube          0..100 %      how much of the voice goes through the tube
//   16 ttune     Tube Tune     -24..24 st    the tube's tuning against the note
//   17 cut       Cutoff        20..20000 Hz  post filter
//   18 res       Resonance     0..100 %      Q 0.71 .. 25
//   19 ftype     Filter        LP, BP, HP
//   20 atk       Attack        0.5..10000 ms the swell (bow and breath: their push)
//   21 vel       Vel Sens      0..100 %
//   22..28       LFO           Sync, Rate, Div, Shape, LFO>Pos, LFO>Matl, LFO>Pitch (one per voice)
//   29 vmode     Mode          Poly, Mono, Legato, Poly 2
//   30 glide     Glide         0..2000 ms
//   31 trans     Transpose     -24..24 st
//   32 bend      Bend          0..12 st
//   33 steal     Steal         which voice gives way when all eight are busy
//   34..41       Viz           P1..P6 (partial groups), Exc, Level: written by the plugin
//   42 dice      Dice          momentary
//   43 dicemode  Dice Mode     All, Sound, Motion, Nudge
//
// The defaults are Init, program 0: a soft mallet on a glass bar, nothing moving. A program holds
// parameters 0..32 (the sound): a change keeps Steal, the Viz values and the dice's two.

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/midi_cc.h"
#include "dsp/smoother.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/voices.h"

#include "glass_engine.h"

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using namespace mpc::dsp;

namespace {

enum ParamIndex
{
    kOut = 0, kExc, kHard, kPress, kNoise, kMatl, kInharm, kPos, kDecay, kDamping, kDamper,
    kDrift, kBeat, kSag, kWidth, kTube, kTubeTune, kCut, kRes, kFtype, kAtk, kVel,
    kLsync, kLrate, kLdiv, kLshape, kLpos, kLmatl, kLpitch,
    kVmode, kGlide, kTrans, kBend,
    kSteal,
    kVizP1, kVizExc = kVizP1 + glass::kBands, kVizLvl,
    kDice, kDiceMode,
    kNumParams
};
static_assert(kLsync == 22 && kVmode == 29 && kSteal == 33 && kVizP1 == 34 && kVizLvl == 41 && kDice == 42 &&
              kNumParams == 44, "parameter indices must match docs/DESIGN.md");

enum VoiceMode { kPoly = 0, kMono, kLegato, kPoly2 };

constexpr float kStealMs = 40.0f;   // a voice that gives way to a new note

// Set level. Struck bodies that ring down read quiet on an integrated meter: measured on the
// set's shared phrase Glass's bank played 5.0 LU under the other instruments' and Init, at
// Output 0, 5.6 LU under theirs. Output is offset by this much, so Init sits on the set's Init
// and the bank where the rest of the set does (each program's Output is 5.5 dB under what it
// was with +4 dB, so the bank sounds as it did). It is not a parameter: Output still reads what
// the panel shows, and +9.5 dB is the same for every program.
constexpr float kOutputTrimDb = 9.5f;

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
// A program is the Init patch with these parameters changed.
struct Set
{
    int index;
    V value;
};

} // namespace

class Glass : public mpc::Plugin
{
public:
    Glass() : mpc::Plugin(makeInfo())
    {
        using mpc::boolParam;
        using mpc::choiceParam;
        using mpc::floatParam;
        using mpc::intParam;
        using mpc::logParam;
        glass::materials();   // the tables are built here, never on the audio thread

        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(choiceParam("exc", "Exciter", {"Strike", "Pluck", "Bow", "Blow"}, glass::kStrike));
        addParam(floatParam("hard", "Hardness", 0.0f, 100.0f, 55.0f, "%", 0));
        addParam(floatParam("press", "Pressure", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("noise", "Noise", 0.0f, 100.0f, 10.0f, "%", 0));
        addParam(floatParam("matl", "Material", 0.0f, 100.0f, 60.0f, "", 0));
        addParam(floatParam("inharm", "Inharm", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("pos", "Position", 0.0f, 100.0f, 30.0f, "%", 0));
        addParam(logParam("decay", "Decay", 50.0f, 30000.0f, 2500.0f, "ms", 0));
        addParam(floatParam("damping", "Damping", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("damper", "Damper", 0.0f, 100.0f, 30.0f, "%", 0));
        addParam(floatParam("drift", "Drift", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("beat", "Beat", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("sag", "Sag", -12.0f, 12.0f, 0.0f, "st", 2));
        addParam(floatParam("width", "Width", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("tube", "Tube", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("ttune", "Tube Tune", -24.0f, 24.0f, 0.0f, "st", 1));
        addParam(logParam("cut", "Cutoff", 20.0f, 20000.0f, 20000.0f, "Hz", 0));
        addParam(floatParam("res", "Resonance", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("ftype", "Filter", {"LP", "BP", "HP"}, glass::kLp));
        addParam(logParam("atk", "Attack", 0.5f, 10000.0f, 0.5f, "ms", 1));
        addParam(floatParam("vel", "Vel Sens", 0.0f, 100.0f, 60.0f, "%", 0));
        addParam(boolParam("lsync", "LFO Sync", false));
        addParam(logParam("lrate", "LFO Rate", 0.02f, 40.0f, 3.0f, "Hz", 2));
        addParam(choiceParam("ldiv", "LFO Div", divisionNames(), kDivisionQuarter));
        addParam(choiceParam("lshape", "LFO Shape", {"Sine", "Triangle", "Saw", "Square", "S&H", "Drift"}, glass::kLfoSine));
        addParam(floatParam("lpos", "LFO>Pos", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("lmatl", "LFO>Matl", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("lpitch", "LFO>Pitch", -12.0f, 12.0f, 0.0f, "st", 2));
        addParam(choiceParam("vmode", "Mode", {"Poly", "Mono", "Legato", "Poly 2"}, kPoly));
        addParam(floatParam("glide", "Glide", 0.0f, 2000.0f, 0.0f, "ms", 0, 0.4f));
        addParam(intParam("trans", "Transpose", -24, 24, 0, "st"));
        addParam(intParam("bend", "Bend", 0, 12, 2, "st"));
        // Which voice gives way when all eight are busy (shared/peacock/voices.h); Released never
        // cuts a held key.
        addParam(choiceParam("steal", "Steal", peacock::stealLabels(), peacock::kStealReleased));
        for (int b = 0; b < glass::kBands; ++b)
        {
            const std::string n = std::to_string(b + 1);
            addParam(peacock::vizParam(("vp" + n).c_str(), ("Viz P" + n).c_str()));
        }
        addParam(peacock::vizParam("vexc", "Viz Exc"));
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dicemode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Glass: parameter count mismatch");

        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        engine_.prepare(sampleRate);
        gain_.setTime(20.0f, sampleRate);
        for (float& x : norm_) x = -1.0f;
        refreshParams();
        outDb_ = plain_[kOut];
        gain_.snap(dbToGain(outDb_ + kOutputTrimDb));
        settings_ = readSettings();
        engine_.setSettings(settings_, glass::Transport());
        vizLevel_.prepare(sampleRate, 300.0f);
        vizExc_.prepare(sampleRate, 200.0f);
        for (peacock::VizValue& v : vizBand_) v.prepare(sampleRate, 250.0f);
        resetMidi();
    }

    // Resume, program change, state load: every sounding voice fades out over 25 ms on the old
    // settings (a ringing bowl cut faster clicks), and the next note plays the new ones.
    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);
        engine_.killAll(25.0f);
        holdForFade_ = engine_.numActive() > 0;
        resetMidi();
        vizLevel_.reset();
        vizExc_.reset();
        for (peacock::VizValue& v : vizBand_) v.reset();
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        if (index == kMatl)
        {
            // "Glass" on a material, "Glass 40" 40 % of the way to the next (Metal).
            static const char* names[glass::kMaterials] = {"Skin", "Wood", "Stone", "Glass", "Metal", "Bell"};
            const float x = std::fmin(std::fmax(plainValue, 0.0f), 100.0f) * 0.05f;
            int i = (int)std::floor(x + 1e-4f);
            int pct = (int)std::lround((x - (float)i) * 100.0f);
            if (pct >= 100) { ++i; pct = 0; }
            if (i >= glass::kMaterials - 1) { i = glass::kMaterials - 1; pct = 0; }
            char buf[24];
            if (pct == 0) std::snprintf(buf, sizeof buf, "%s", names[i]);
            else std::snprintf(buf, sizeof buf, "%s %d", names[i], pct);
            out = buf;
            return true;
        }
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

        steal_ = std::min(std::max(pInt(kSteal), 0), (int)peacock::kNumSteal - 1);
        const int mode = std::min(std::max(pInt(kVmode), 0), 3);
        if (mode != voiceMode_)
        {
            for (int v = 0; v < glass::kVoices; ++v) engine_.release(v);
            resetMidi();
            voiceMode_ = mode;
        }

        glass::Transport t;
        t.bpm = ctx.transport.tempoValid ? ctx.transport.bpm : 120.0;
        t.ppq = ctx.transport.ppqValid ? ctx.transport.ppqPos : 0.0;
        t.playing = ctx.transport.playing && ctx.transport.ppqValid;
        if (holdForFade_ && (engine_.numActive() == 0 || hasNoteOn(ctx))) holdForFade_ = false;
        if (!holdForFade_) settings_ = readSettings();
        engine_.setSettings(settings_, t);
        engine_.beginBlock();

        // The engine adds into L and R (one buffer on a mono host: it gets both channels).
        int pos = 0;
        for (int e = 0; e < ctx.numMidiEvents; ++e)
        {
            const mpc::MidiEvent& ev = ctx.midi[e];
            const int at = std::min(std::max(ev.sampleOffset, 0), n);
            if (at > pos) { engine_.render(L, R, pos, at); pos = at; freeFinished(); }
            handleMidi(ev);
        }
        if (pos < n) engine_.render(L, R, pos, n);
        freeFinished();

        if (!holdForFade_ && plain_[kOut] != outDb_) { outDb_ = plain_[kOut]; gain_.setTarget(dbToGain(outDb_ + kOutputTrimDb)); }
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

        for (int b = 0; b < glass::kBands; ++b)
            vizBand_[b].update(*this, kVizP1 + b, peacock::levelToUnit(engine_.vizBand(b) * gain_.value() * 1.5f), n);
        vizExc_.update(*this, kVizExc, std::fmin(engine_.vizExciter(), 1.0f), n);
        vizLevel_.update(*this, kVizLvl, peacock::levelToUnit(peak), n);
        dice_.publish(n, (float)ctx.sampleRate, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Glass";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'g', 'L', 's');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = true;
        info.numInputs = 0;
        info.numOutputs = 2;
        info.tailSamples = 0;
        return info;
    }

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

    // The output ceiling, -1.0 dBFS: the set's peak rule, held by the shape of the clip rather
    // than by each program's level, so it holds at any velocity and polyphony. A struck body has
    // a 20 dB crest factor, so the level the set asks for lands on the strike's first
    // millisecond: eight hard notes on one sample reach +6 dB over full scale before this.
    // A limiter cannot catch that without lookahead (a 0.2 ms attack passes the whole transient,
    // measured), so the shoulder does it, tape-style: unity slope up to kClipFrom (-4.4 dBFS),
    // then a tanh that cannot pass kCeiling. fastTanh is bounded by 1, so neither can this.
    static constexpr float kClipFrom = 0.6f;
    static constexpr float kCeiling = 0.891f;   // -1.0 dBFS
    static float safetyClip(float x)
    {
        const float a = std::fabs(x);
        if (a <= kClipFrom) return x;
        const float span = kCeiling - kClipFrom;
        const float y = kClipFrom + span * fastTanh((a - kClipFrom) / span);
        return x < 0.0f ? -y : y;
    }

    static float peakOf(const float* x, int n)
    {
        float peak = 0.0f;
        for (int i = 0; i < n; ++i) peak = std::fmax(peak, std::fabs(x[i]));
        return peak;
    }

    static bool hasNoteOn(const mpc::ProcessContext& ctx)
    {
        for (int e = 0; e < ctx.numMidiEvents; ++e)
            if (ctx.midi[e].isNoteOn()) return true;
        return false;
    }

    glass::Settings readSettings()
    {
        glass::Settings s;
        s.exciter = std::min(std::max(pInt(kExc), 0), (int)glass::kNumExciters - 1);
        s.hard = p(kHard) * 0.01f;
        s.press = p(kPress) * 0.01f;
        s.noise = p(kNoise) * 0.01f;
        s.matl = p(kMatl);
        s.inharm = p(kInharm) * 0.01f;
        s.pos = p(kPos) * 0.01f;
        s.decayMs = p(kDecay);
        s.damping = p(kDamping) * 0.01f;
        s.damper = p(kDamper) * 0.01f;
        s.drift = p(kDrift) * 0.01f;
        s.beat = p(kBeat) * 0.01f;
        s.sagSt = p(kSag);
        s.width = p(kWidth) * 0.01f;
        s.tube = p(kTube) * 0.01f;
        s.tubeSt = p(kTubeTune);
        s.cutHz = p(kCut);
        s.res = p(kRes) * 0.01f;
        s.ftype = std::min(std::max(pInt(kFtype), 0), 2);
        s.atkMs = p(kAtk);
        s.velSens = p(kVel) * 0.01f;
        s.lsync = pBool(kLsync);
        s.lrateHz = p(kLrate);
        s.lbeats = divisionBeats(std::min(std::max(pInt(kLdiv), 0), kNumDivisions - 1));
        s.lshape = std::min(std::max(pInt(kLshape), 0), 5);
        s.lpos = p(kLpos) * 0.01f;
        s.lmatl = p(kLmatl) * 0.01f;
        s.lpitch = p(kLpitch);
        s.glideMs = p(kGlide);
        s.transpose = (float)pInt(kTrans);
        s.bendRange = (float)pInt(kBend);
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
        for (int v = 0; v < glass::kVoices; ++v)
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
                // CC 123 releases (the objects ring out under the Damper); CC 120 (all sound off)
                // fades every voice out in 8 ms.
                if (ev.controller() == 120) engine_.killAll();
                else for (int v = 0; v < glass::kVoices; ++v) engine_.release(v);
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
            // Twelve lanes for eight notes: a voice that gives way fades out over kStealMs in its
            // own lane while the new note starts in a free one.
            auto level = [this](int v) { return engine_.loudness(v); };
            const auto pick = alloc_.noteOn(note, steal_, voiceMode_ == kPoly2, glass::kPolyphony, level);
            float from = -1.0f;
            if (pick.cut >= 0)
            {
                if (glideOn()) from = engine_.pitchOf(pick.cut);
                engine_.kill(pick.cut, kStealMs);
            }
            if (pick.voice < 0) return;
            engine_.start(pick.voice, note, vel, false, glideOn() && pick.stolen, from);
            for (int vi; (vi = alloc_.over(glass::kPolyphony, steal_, pick.voice, level)) >= 0;) engine_.kill(vi, kStealMs);
            return;
        }
        // Mono and Legato: voice 0, last-note priority over the keys still held. Mono strikes
        // again (the object keeps ringing into the new note); Legato only moves the pitch.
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
            engine_.start(0, heldNote_[held_ - 1], heldVel_[held_ - 1], voiceMode_ == kLegato, glideOn());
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

    // The Init patch (the defaults) with `overrides` changed, for the sound parameters only (the
    // row stops before Steal). A name longer than the 24 characters VST2 keeps does not compile.
    template <size_t N>
    void program(const char (&name)[N], std::initializer_list<Set> overrides)
    {
        static_assert(N <= 25, "a program name has at most 24 characters");
        std::vector<float> values((size_t)kSteal);
        for (int i = 0; i < kSteal; ++i) values[(size_t)i] = param(i).def;
        for (const Set& o : overrides)
        {
            if (o.index >= kSteal) { mpc::log("Glass: program \"%s\" sets parameter %d, past the sound", name, o.index); continue; }
            values[(size_t)o.index] = valueOf(o.index, o.value);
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
        mpc::log("Glass: program value \"%s\" is not a choice of %s", v.label, pr.name.c_str());
        return pr.def;
    }

    void addPrograms();

    // ------------------------------------------------------------------ dice

    // Sound: the exciter and its three controls, the material, Inharm, Position, Decay, Damping,
    // Damper, the tube, Width, the filter, Attack and Vel Sens. Motion: Drift, Beat, Sag and the
    // LFO. Never rolled: Output, Mode, Glide, Transpose, Bend, Steal, the Viz values, the dice's two.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.pick(kExc, kDiceSound, {glass::kStrike, glass::kStrike, glass::kStrike, glass::kStrike, glass::kPluck,
                                  glass::kPluck, glass::kBow, glass::kBow, glass::kBlow, glass::kBlow});
        d.lin(kHard, kDiceSound, 15, 90);
        d.lin(kPress, kDiceSound, 20, 85).rest(50, 0.35f);
        d.lin(kNoise, kDiceSound, 0, 45);
        d.lin(kMatl, kDiceSound, 0, 100);
        d.lin(kInharm, kDiceSound, 25, 75).rest(50, 0.35f);
        d.lin(kPos, kDiceSound, 5, 95);
        d.log(kDecay, kDiceSound, 300, 12000);
        d.lin(kDamping, kDiceSound, 20, 80);
        d.lin(kDamper, kDiceSound, 10, 75);
        d.lin(kTube, kDiceSound, 0, 70).rest(0, 0.6f);
        d.pick(kTubeTune, kDiceSound, {-12, -5, 0, 0, 0, 7, 12, 19});
        d.lin(kWidth, kDiceSound, 20, 90);
        d.log(kCut, kDiceSound, 1500, 20000);
        d.lin(kRes, kDiceSound, 0, 40);
        d.pick(kFtype, kDiceSound, {glass::kLp, glass::kLp, glass::kLp, glass::kLp, glass::kLp, glass::kBp, glass::kHp});
        d.log(kAtk, kDiceSound, 0.5f, 800.0f).rest(0.5f, 0.5f);
        d.lin(kVel, kDiceSound, 30, 90);

        d.lin(kDrift, kDiceMotion, 0, 60).rest(0, 0.3f);
        d.lin(kBeat, kDiceMotion, 0, 70).rest(0, 0.3f);
        d.lin(kSag, kDiceMotion, -1.5f, 1.5f).rest(0, 0.6f);
        d.pick(kLsync, kDiceMotion, {0, 0, 1});
        d.log(kLrate, kDiceMotion, 0.05f, 6.0f);
        d.pick(kLdiv, kDiceMotion, {kDivisionEighth, kDivisionQuarter, kDivisionHalf, kDivisionBar, kDivisionBar + 1});
        d.pick(kLshape, kDiceMotion, {glass::kLfoSine, glass::kLfoSine, glass::kLfoTriangle, glass::kLfoSaw,
                                      glass::kLfoSquare, glass::kLfoSH, glass::kLfoDrift, glass::kLfoDrift});
        d.lin(kLpos, kDiceMotion, -50, 50).rest(0, 0.4f);
        d.lin(kLmatl, kDiceMotion, -30, 30).rest(0, 0.6f);
        d.lin(kLpitch, kDiceMotion, -0.3f, 0.3f).rest(0, 0.7f);
    }

    // A press of Dice (audio thread): roll, then keep the roll playable. An HP filter stays a
    // thinning (Cutoff under 400 Hz), a BP one sits in the middle (300 Hz to 4 kHz).
    void takeDice()
    {
        using namespace peacock;
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = std::min(std::max(getInt(kDiceMode), 0), (int)kNumDiceModes - 1);
        auto put = [this](int i, float v) { set(i, v); dice_.mark(i); };
        const float ftWas = get(kFtype);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        if (mode == kDiceMotionOnly) return;
        // A nudge keeps the filter's type: HP or BP in place of LP is a new patch, not a variation.
        if (mode == kDiceNudge)
        {
            if (get(kFtype) != ftWas) put(kFtype, ftWas);
            return;
        }
        // A rolled HP or BP gets a cutoff it can be heard through.
        const int ft = getInt(kFtype);
        if (ft == glass::kHp && get(kCut) > 400.0f) put(kCut, 40.0f * std::pow(10.0f, dice_.random01()));
        if (ft == glass::kBp && (get(kCut) < 300.0f || get(kCut) > 2500.0f))
            put(kCut, 300.0f * std::pow(2500.0f / 300.0f, dice_.random01()));
    }

    peacock::Dice dice_;
    uint32_t frames_ = 0;
    glass::Engine engine_;
    peacock::Voices<glass::kVoices> alloc_;
    int steal_ = peacock::kStealReleased;
    Smoother gain_;
    float outDb_ = 0.0f;
    float norm_[kNumParams] = {}, plain_[kNumParams] = {};
    int voiceMode_ = kPoly;
    glass::Settings settings_;
    bool holdForFade_ = false;

    static constexpr int kMaxHeld = 16;
    int heldNote_[kMaxHeld] = {};
    float heldVel_[kMaxHeld] = {};
    int held_ = 0;
    bool monoSustained_ = false;

    peacock::VizValue vizBand_[glass::kBands], vizExc_, vizLevel_;
};

#include "glass_programs.h"

MPC_PLUGIN_ENTRY(Glass)
