// Felt - worn keys for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Synthesised keys that have lived a life: a felt-damped upright recorded close, a tine piano
// that opens up when it is hit hard, a reed piano with grit, and toy metal rods. No samples:
// every model is sixteen modal partials struck by a hammer (felt_engine.h), slightly out of
// tune, drifting, through a worn tape.
//
// Signal flow:
//
//   hammer (Model, Hardness; the contact time falls with Hardness and with velocity)
//     -> 16 partials (the model's ratios, Stretch; Decay, Damper, the release tilt;
//        String Beat: two or three strings beating; Drift, Detune, Wow and Flutter in the pitch)
//     -> the pickup (Bark: the tine's even-order swing, the reed's odd-order grit)
//     -> the voice's place across the keyboard (Width)  -> mix
//   mechanics (key thump, hammer felt, the damper landing) -> mix
//   mix -> body (two resonances: the soundboard, the tone bar) -> Tone tilt
//       -> Age (high loss, hiss, dropouts) -> Tremolo and auto-pan -> DC blocker
//       -> Output -> safety clip
//
// Parameters (order and ids are permanent; docs/DESIGN.md "Felt" has the table):
//    0 out       Output      -24..12 dB
//    1 model     Model       Felt, Tine, Reed, Toy
//    2 hard      Hardness    0..100 %      the hammer: 6 ms of felt .. a hard tip
//    3 unison    String Beat 0..50 ct      how far a note's strings sit apart (they beat)
//    4 bark      Bark        0..100 %      the pickup driven: the tine's bark, the reed's grit
//    5 body      Body        0..100 %      the box the strings sit in
//    6 mech      Mechanics   0..100 %      key thump, hammer felt, the damper landing
//    7 decay     Decay       200..30000 ms T60 of the note's own partial at middle C
//    8 damper    Damper      0..100 %      how fast the damper stops a released note
//    9 stretch   Stretch     0..100 %      0 harmonic, 50 the instrument's own, 100 twice as far
//   10 tone      Tone        -100..100 %   tilt round 700 Hz
//   11 atk       Attack      0.5..10000 ms the swell
//   12 vel       Vel Sens    0..100 %
//   13 drift     Drift       0..100 %      each voice wanders on its own (up to 30 ct)
//   14 detune    Detune      0..100 ct     a seeded offset per key: the stretch and a few out
//   15 seed      Seed        0..99         which keyboard
//   16 wow       Wow         0..100 %      one tape for every voice
//   17 wrate     Wow Rate    0.05..5 Hz
//   18 flutter   Flutter     0..100 %
//   19 age       Age         0..100 %      highs lost, hiss, the odd dropout
//   20 trem      Tremolo     0..100 %
//   21 tsync     Trem Sync   Off / On
//   22 trate     Trem Rate   0.02..40 Hz
//   23 tdiv      Trem Div    1/64 .. 2/1
//   24 tpan      Trem Pan    0..100 %      volume .. auto-pan
//   25 width     Width       0..100 %      the keyboard across the stereo field
//   26 vmode     Mode        Poly, Mono, Legato, Poly 2
//   27 glide     Glide       0..2000 ms
//   28 trans     Transpose   -24..24 st
//   29 bend      Bend        0..12 st
//   30 steal     Steal       which voice gives way when all sixteen are busy
//   31..44       Viz         K1..K12 (key bands), Wow, Level: written by the plugin
//   45 dice      Dice        momentary
//   46 dmode     Dice Mode   All, Sound, Motion, Nudge
//
// The defaults are Init, program 0: a felt piano, close, Mechanics moderate, nothing worn. A
// program holds parameters 0..29 (the sound): a change keeps Steal, the Viz values and the
// dice's two.

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/midi_cc.h"
#include "dsp/smoother.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/voices.h"

#include "felt_engine.h"

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using namespace mpc::dsp;

namespace {

enum ParamIndex
{
    kOut = 0, kModel, kHard, kUnison, kBark, kBody, kMech, kDecay, kDamper, kStretch, kTone, kAtk, kVel,
    kDrift, kDetune, kSeed, kWow, kWrate, kFlutter, kAge,
    kTrem, kTsync, kTrate, kTdiv, kTpan, kWidth,
    kVmode, kGlide, kTrans, kBend,
    kSteal,
    kVizK1, kVizWow = kVizK1 + felt::kBands, kVizLvl,
    kDice, kDiceMode,
    kNumParams
};
static_assert(kDrift == 13 && kTrem == 20 && kVmode == 26 && kSteal == 30 && kVizK1 == 31 &&
              kVizWow == 43 && kVizLvl == 44 && kDice == 45 && kNumParams == 47,
              "parameter indices must match docs/DESIGN.md");

enum VoiceMode { kPoly = 0, kMono, kLegato, kPoly2 };

constexpr float kStealMs = 40.0f;   // a voice that gives way to a new note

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

class Felt : public mpc::Plugin
{
public:
    Felt() : mpc::Plugin(makeInfo())
    {
        using mpc::boolParam;
        using mpc::choiceParam;
        using mpc::floatParam;
        using mpc::intParam;
        using mpc::logParam;
        felt::models();   // the tables are built here, never on the audio thread

        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(choiceParam("model", "Model", {"Felt", "Tine", "Reed", "Toy"}, felt::kFelt));
        addParam(floatParam("hard", "Hardness", 0.0f, 100.0f, 45.0f, "%", 0));
        addParam(floatParam("unison", "String Beat", 0.0f, 50.0f, 6.0f, "ct", 1));
        addParam(floatParam("bark", "Bark", 0.0f, 100.0f, 30.0f, "%", 0));
        addParam(floatParam("body", "Body", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("mech", "Mechanics", 0.0f, 100.0f, 35.0f, "%", 0));
        addParam(logParam("decay", "Decay", 200.0f, 30000.0f, 7000.0f, "ms", 0));
        addParam(floatParam("damper", "Damper", 0.0f, 100.0f, 70.0f, "%", 0));
        addParam(floatParam("stretch", "Stretch", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("tone", "Tone", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("atk", "Attack", 0.5f, 10000.0f, 0.5f, "ms", 1));
        addParam(floatParam("vel", "Vel Sens", 0.0f, 100.0f, 60.0f, "%", 0));
        addParam(floatParam("drift", "Drift", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("detune", "Detune", 0.0f, 100.0f, 0.0f, "ct", 0));
        addParam(intParam("seed", "Seed", 0, 99, 7, ""));
        addParam(floatParam("wow", "Wow", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("wrate", "Wow Rate", 0.05f, 5.0f, 0.60f, "Hz", 2));
        addParam(floatParam("flutter", "Flutter", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("age", "Age", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("trem", "Tremolo", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(boolParam("tsync", "Trem Sync", false));
        addParam(logParam("trate", "Trem Rate", 0.02f, 40.0f, 5.5f, "Hz", 2));
        addParam(choiceParam("tdiv", "Trem Div", divisionNames(), kDivisionEighth));
        addParam(floatParam("tpan", "Trem Pan", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("width", "Width", 0.0f, 100.0f, 40.0f, "%", 0));
        addParam(choiceParam("vmode", "Mode", {"Poly", "Mono", "Legato", "Poly 2"}, kPoly));
        addParam(floatParam("glide", "Glide", 0.0f, 2000.0f, 0.0f, "ms", 0, 0.4f));
        addParam(intParam("trans", "Transpose", -24, 24, 0, "st"));
        addParam(intParam("bend", "Bend", 0, 12, 2, "st"));
        // Which voice gives way when all sixteen are busy (shared/peacock/voices.h); Released
        // never cuts a held key.
        addParam(choiceParam("steal", "Steal", peacock::stealLabels(), peacock::kStealReleased));
        for (int b = 0; b < felt::kBands; ++b)
        {
            const std::string n = std::to_string(b + 1);
            addParam(peacock::vizParam(("vk" + n).c_str(), ("Viz K" + n).c_str()));
        }
        addParam(peacock::vizParam("vwow", "Viz Wow"));
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Felt: parameter count mismatch");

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
        gain_.snap(dbToGain(outDb_));
        settings_ = readSettings();
        engine_.setSettings(settings_, felt::Transport());
        vizLevel_.prepare(sampleRate, 300.0f);
        vizWow_.prepare(sampleRate, 60.0f);
        for (peacock::VizValue& v : vizBand_) v.prepare(sampleRate, 250.0f);
        resetMidi();
    }

    // Resume, program change, state load: every sounding voice fades out over 25 ms on the old
    // settings (a ringing string cut faster clicks), and the next note plays the new ones.
    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);
        engine_.killAll(25.0f);
        holdForFade_ = engine_.numActive() > 0;
        resetMidi();
        vizLevel_.reset();
        vizWow_.reset();
        for (peacock::VizValue& v : vizBand_) v.reset();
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

        takeDice();
        frames_ += (uint32_t)n;
        refreshParams();

        steal_ = std::min(std::max(pInt(kSteal), 0), (int)peacock::kNumSteal - 1);
        const int mode = std::min(std::max(pInt(kVmode), 0), 3);
        if (mode != voiceMode_)
        {
            for (int v = 0; v < felt::kVoices; ++v) engine_.release(v);
            resetMidi();
            voiceMode_ = mode;
        }

        felt::Transport t;
        t.bpm = ctx.transport.tempoValid ? ctx.transport.bpm : 120.0;
        t.ppq = ctx.transport.ppqValid ? ctx.transport.ppqPos : 0.0;
        t.playing = ctx.transport.playing && ctx.transport.ppqValid;
        if (holdForFade_ && (engine_.numActive() == 0 || hasNoteOn(ctx))) holdForFade_ = false;
        if (!holdForFade_) settings_ = readSettings();
        engine_.setSettings(settings_, t);
        engine_.beginBlock();

        // The engine writes its range of L and R (one buffer on a mono host: it gets the sum).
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

        for (int b = 0; b < felt::kBands; ++b)
            vizBand_[b].update(*this, kVizK1 + b, peacock::levelToUnit(engine_.vizBand(b) * gain_.value() * 2.2f), n);
        vizWow_.update(*this, kVizWow, engine_.vizWow(), n);
        vizLevel_.update(*this, kVizLvl, peacock::levelToUnit(peak), n);
        dice_.publish(n, (float)ctx.sampleRate, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Felt";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'f', 'E', 't');   // == "uid" in plugin.json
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

    // The set's ceiling, held by the shape of the clip and not by each program's level, so it
    // holds at any velocity and polyphony: unity to -4.4 dBFS, then a tanh shoulder onto an
    // asymptote of -1.0 dBFS. A struck string has a 20 dB crest factor and sixteen hammers can
    // land on one sample, which no limiter without lookahead catches, so the shoulder does it.
    // The slope is 1 / (to - from), which leaves the curve's slope at 1 where it takes over.
    static constexpr float kClipFrom = 0.60f;                 // -4.44 dBFS
    static constexpr float kClipTo = 0.89125094f;             // -1.00 dBFS
    static float safetyClip(float x)
    {
        const float a = std::fabs(x);
        if (a <= kClipFrom) return x;
        const float y = kClipFrom + (kClipTo - kClipFrom) * fastTanh((a - kClipFrom) / (kClipTo - kClipFrom));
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

    felt::Settings readSettings()
    {
        felt::Settings s;
        s.model = std::min(std::max(pInt(kModel), 0), (int)felt::kNumModels - 1);
        s.hard = p(kHard) * 0.01f;
        s.unisonCt = p(kUnison);
        s.bark = p(kBark) * 0.01f;
        s.body = p(kBody) * 0.01f;
        s.mech = p(kMech) * 0.01f;
        s.decayMs = p(kDecay);
        s.damper = p(kDamper) * 0.01f;
        s.stretch = p(kStretch) * 0.01f;
        s.tone = p(kTone) * 0.01f;
        s.atkMs = p(kAtk);
        s.velSens = p(kVel) * 0.01f;
        s.drift = p(kDrift) * 0.01f;
        s.detuneCt = p(kDetune);
        s.seed = pInt(kSeed);
        s.wow = p(kWow) * 0.01f;
        s.wowHz = p(kWrate);
        s.flutter = p(kFlutter) * 0.01f;
        s.age = p(kAge) * 0.01f;
        s.trem = p(kTrem) * 0.01f;
        s.tsync = pBool(kTsync);
        s.trateHz = p(kTrate);
        s.tbeats = divisionBeats(std::min(std::max(pInt(kTdiv), 0), kNumDivisions - 1));
        s.tpan = p(kTpan) * 0.01f;
        s.width = p(kWidth) * 0.01f;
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
        for (int v = 0; v < felt::kVoices; ++v)
            if ((f >> v) & 1u) alloc_.voiceFinished(v);
    }

    void handleMidi(const mpc::MidiEvent& ev)
    {
        if (ev.isNoteOn()) noteOn(ev.note(), ev.velocity());
        else if (ev.isNoteOff()) noteOff(ev.note(), ev.status() == 0x80 ? ev.data[2] : 0);
        else if (ev.isController())
        {
            if (ev.controller() == cc::Sustain) sustain(ev.controllerValue() >= 64);
            else if (ev.controller() == cc::ModWheel) engine_.setWheel((float)ev.controllerValue() / 127.0f);
            else if (ev.isAllNotesOff())
            {
                // CC 123 releases (the strings ring out under the Damper); CC 120 (all sound off)
                // fades every voice out in 8 ms.
                if (ev.controller() == 120) engine_.killAll();
                else for (int v = 0; v < felt::kVoices; ++v) engine_.release(v, 0.5f);
                resetMidi();
            }
        }
        else if (ev.isPitchBend()) engine_.setBend((float)ev.pitchBend() / 8192.0f);
        else if (ev.status() == 0xD0) engine_.setChannelPressure((float)ev.data[1] / 127.0f);
    }

    bool glideOn() const { return p(kGlide) > 0.0f; }
    bool isPoly() const { return voiceMode_ == kPoly || voiceMode_ == kPoly2; }

    void noteOn(int note, int velocity)
    {
        const float vel = (float)velocity / 127.0f;
        if (isPoly())
        {
            // Twenty lanes for sixteen notes: a voice that gives way fades out over kStealMs in
            // its own lane while the new note starts in a free one.
            auto level = [this](int v) { return engine_.loudness(v); };
            const auto pick = alloc_.noteOn(note, steal_, voiceMode_ == kPoly2, felt::kPolyphony, level);
            float from = -1.0f;
            if (pick.cut >= 0)
            {
                if (glideOn()) from = engine_.pitchOf(pick.cut);
                engine_.kill(pick.cut, kStealMs);
            }
            if (pick.voice < 0) return;
            engine_.start(pick.voice, note, vel, false, glideOn() && pick.stolen, from);
            for (int vi; (vi = alloc_.over(felt::kPolyphony, steal_, pick.voice, level)) >= 0;)
                engine_.kill(vi, kStealMs);
            return;
        }
        // Mono and Legato: voice 0, last-note priority over the keys still held. Mono strikes
        // again (the string keeps ringing into the new note); Legato only moves the pitch.
        const bool othersHeld = held_ > 0;
        removeHeld(note);
        if (held_ < kMaxHeld) { heldNote_[held_] = note; heldVel_[held_] = vel; ++held_; }
        monoSustained_ = false;
        engine_.start(0, note, vel, voiceMode_ == kLegato && othersHeld, glideOn());
    }

    void noteOff(int note, int relVelocity)
    {
        const float rv = relVelocity > 0 ? (float)relVelocity / 127.0f : 0.5f;
        if (isPoly())
        {
            const int v = alloc_.noteOff(note);
            if (v >= 0) engine_.release(v, rv);
            return;
        }
        const bool wasTop = held_ > 0 && heldNote_[held_ - 1] == note;
        removeHeld(note);
        if (!wasTop) return;
        if (held_ > 0)
            engine_.start(0, heldNote_[held_ - 1], heldVel_[held_ - 1], voiceMode_ == kLegato, glideOn());
        else if (alloc_.sustain()) monoSustained_ = true;
        else engine_.release(0, rv);
    }

    void sustain(bool down)
    {
        if (isPoly())
        {
            alloc_.setSustain(down, [this](int v) { engine_.release(v, 0.5f); });
            return;
        }
        alloc_.setSustain(down, [](int) {});
        if (!down && monoSustained_ && held_ == 0) engine_.release(0, 0.5f);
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
            if (o.index >= kSteal)
            {
                mpc::log("Felt: program \"%s\" sets parameter %d, past the sound", name, o.index);
                continue;
            }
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
        mpc::log("Felt: program value \"%s\" is not a choice of %s", v.label, pr.name.c_str());
        return pr.def;
    }

    void addPrograms();

    // ------------------------------------------------------------------ dice

    // Sound: the model and what it is made of (Hardness, String Beat, Bark, Body, Mechanics, Decay,
    // Damper, Stretch, Tone, Attack, Width, Vel Sens) and Age, the tape's loss, which the set rolls
    // with the sound (Ferro, Loom, Relic, Mirage). Motion: the wear that moves and the tremolo
    // (Drift, Detune, Seed, Wow, Wow Rate, Flutter, Tremolo and its clock, Trem Pan). Never rolled:
    // Output, Mode, Glide, Transpose, Bend, Steal, the Viz values, the dice's two.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.pick(kModel, kDiceSound, {felt::kFelt, felt::kFelt, felt::kFelt, felt::kFelt, felt::kTine,
                                    felt::kTine, felt::kTine, felt::kReed, felt::kReed, felt::kToy});
        d.lin(kHard, kDiceSound, 10, 90);
        d.lin(kUnison, kDiceSound, 0, 26).rest(0, 0.15f);
        d.lin(kBark, kDiceSound, 0, 85);
        d.lin(kBody, kDiceSound, 15, 95);
        d.lin(kMech, kDiceSound, 0, 75);
        d.log(kDecay, kDiceSound, 700, 20000);
        d.lin(kDamper, kDiceSound, 20, 95);
        d.lin(kStretch, kDiceSound, 15, 90).rest(50, 0.3f);
        d.lin(kTone, kDiceSound, -60, 60).rest(0, 0.3f);
        d.log(kAtk, kDiceSound, 0.5f, 700.0f).rest(0.5f, 0.5f);
        d.lin(kWidth, kDiceSound, 10, 85);
        d.lin(kVel, kDiceSound, 30, 90);
        d.lin(kAge, kDiceSound, 0, 75).rest(0, 0.2f);

        d.lin(kDrift, kDiceMotion, 0, 55).rest(0, 0.25f);
        d.lin(kDetune, kDiceMotion, 0, 35).rest(0, 0.3f);
        d.lin(kSeed, kDiceMotion, 0, 99);
        d.lin(kWow, kDiceMotion, 0, 70).rest(0, 0.25f);
        d.log(kWrate, kDiceMotion, 0.1f, 2.5f);
        d.lin(kFlutter, kDiceMotion, 0, 60).rest(0, 0.3f);
        d.lin(kTrem, kDiceMotion, 0, 70).rest(0, 0.4f);
        d.pick(kTsync, kDiceMotion, {0, 0, 1});
        d.log(kTrate, kDiceMotion, 1.5f, 9.0f);
        d.pick(kTdiv, kDiceMotion, {kDivisionSixteenth, kDivisionEighth, kDivisionEighth, kDivisionQuarter});
        d.lin(kTpan, kDiceMotion, 0, 100).rest(0, 0.5f);
    }

    // A press of Dice (audio thread): roll, then keep the roll playable. A Toy with a long decay
    // is a bell, not a toy piano, and a reed with no bark is a dull sine, so each model gets the
    // corner of the panel it lives in.
    void takeDice()
    {
        using namespace peacock;
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = std::min(std::max(getInt(kDiceMode), 0), (int)kNumDiceModes - 1);
        auto put = [this](int i, float v) { set(i, v); dice_.mark(i); };
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        if (mode == kDiceMotionOnly || mode == kDiceNudge) return;
        const int model = getInt(kModel);
        if (model == felt::kToy && get(kDecay) > 6000.0f) put(kDecay, 700.0f + 5000.0f * dice_.random01());
        if (model == felt::kReed && get(kBark) < 25.0f) put(kBark, 25.0f + 55.0f * dice_.random01());
        if (model == felt::kFelt && get(kBark) > 60.0f) put(kBark, 60.0f * dice_.random01());
    }

    peacock::Dice dice_;
    uint32_t frames_ = 0;
    felt::Engine engine_;
    peacock::Voices<felt::kVoices> alloc_;
    int steal_ = peacock::kStealReleased;
    Smoother gain_;
    float outDb_ = 0.0f;
    float norm_[kNumParams] = {}, plain_[kNumParams] = {};
    int voiceMode_ = kPoly;
    felt::Settings settings_;
    bool holdForFade_ = false;

    static constexpr int kMaxHeld = 16;
    int heldNote_[kMaxHeld] = {};
    float heldVel_[kMaxHeld] = {};
    int held_ = 0;
    bool monoSustained_ = false;

    peacock::VizValue vizBand_[felt::kBands], vizWow_, vizLevel_;
};

#include "felt_programs.h"

MPC_PLUGIN_ENTRY(Felt)
