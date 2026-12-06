// Aura - additive synth for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// A tone built partial by partial, where every partial is a small living thing: it drifts in
// pitch on its own, it twinkles in level, it enters late or fades early. Twenty-four sine
// partials per voice (aura_engine.h), eight voices, two spectra to morph between, a soft low
// pass across the partials with a peak that can move, and the Life controls that make a held
// chord breathe: Drift, Shimmer, Bloom, Damping, Detune and Width. No sequencer, no arpeggiator,
// no reverb (Halo is the set's space).
//
// Signal flow per voice:
//
//   24 sine partials (Spec A / Spec B / Morph, Odd/Even, Tilt, Stretch, Cutoff, Emphasis,
//                     Low Cut; Drift, Shimmer, Bloom, Damping, Detune, Width)
//     x amp envelope x velocity  (+ a filtered noise layer: Noise)
//   all voices: sum -> DC blocker (5 Hz) -> Output -> safety soft clip
//
// Parameters (order and ids are permanent; docs/DESIGN.md "Aura" has the table):
//    0 out       Output      -24..12 dB
//    1 spa       Spec A      Saw, Square, Organ, Bell, Glass, Odd, Even, Sub, Comb, Hollow, Random
//    2 spb       Spec B      the same eleven
//    3 morph     Morph       0..100 %      A .. B, partial by partial
//    4 seed      Seed        1..32         which Random spectrum
//    5 tilt      Tilt        -100..100 %   the spectrum's slope: dark .. bright
//    6 oddeven   Odd/Even    -100..100 %   even .. odd harmonics (the pitch itself is untouched)
//    7 stretch   Stretch     -100..100 %   partial ratios h^(1 + 0.25 Stretch): compressed .. bell
//    8 parts     Partials    4..24         how many partials sound
//    9 cut       Cutoff      20..20000 Hz  a soft low pass across the partials
//   10 emph      Emphasis    0..100 %      a peak at the Cutoff
//   11 lowcut    Low Cut     20..800 Hz    the same hinge, mirrored
//   12 noise     Noise       0..100 %      an air layer through a one-pole at the Cutoff
//   13 drift     Drift       0..100 %      each partial wanders on its own (100 = +-50 ct)
//   14 drate     Drift Rate  0.02..8 Hz
//   15 shimmer   Shimmer     0..100 %      each partial's level twinkles, the upper ones more
//   16 srate     Shim Rate   0.05..20 Hz
//   17 bloom     Bloom       -100..100 %   partials enter one after another: + low to high, - high to low
//   18 damp      Damping     0..100 %      higher partials fade faster, like a real object
//   19 detune    Detune      0..100 ct     two partial sets this far apart
//   20 width     Width       0..100 %      partials and voices across the stereo field
//   21..24       Amp env     Attack, Decay, Sustain, Release
//   25..28       Mod env     Mod Attack, Mod Decay, Mod Sustain, Mod Release
//   29..31       Depths      Env>Cutoff, Env>Emph, Env>Morph
//   32..38       LFO         Sync, Rate, Div, Shape, LFO>Morph, LFO>Cutoff, LFO>Pitch
//   39 vmode     Mode        Poly, Mono, Legato, Poly 2
//   40 glide     Glide       0..2000 ms
//   41 trans     Transpose   -24..24 st
//   42 bend      Bend        0..12 st
//   43 vel       Vel Sens    0..100 %
//   44 steal     Steal       which voice gives way when all eight are busy
//   45..62       Viz         B1..B16 (partial bands), Cut, Level: written by the plugin
//   63 dice      Dice        momentary
//   64 dmode     Dice Mode   All, Sound, Motion, Nudge
//
// The defaults are Init, program 0: a plain saw-like spectrum, nothing drifting, the filter
// open, Damping moderate. A program holds parameters 0..43 (the sound): a change keeps Steal, the
// Viz values and the dice's two.

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/midi_cc.h"
#include "dsp/smoother.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/voices.h"

#include "aura_engine.h"

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using namespace mpc::dsp;

namespace {

enum ParamIndex
{
    kOut = 0, kSpA, kSpB, kMorph, kSeed, kTilt, kOddEven, kStretch, kParts,
    kCut, kEmph, kLowCut, kNoise,
    kDrift, kDRate, kShimmer, kSRate, kBloom, kDamp, kDetune, kWidth,
    kAtk, kDec, kSus, kRel,
    kMAtk, kMDec, kMSus, kMRel,
    kEnvCut, kEnvEmph, kEnvMorph,
    kLsync, kLrate, kLdiv, kLshape, kLMorph, kLCut, kLPitch,
    kVmode, kGlide, kTrans, kBend, kVel,
    kSteal,
    kVizB1, kVizCut = kVizB1 + aura::kBands, kVizLvl,
    kDice, kDiceMode,
    kNumParams
};
static_assert(kCut == 9 && kDrift == 13 && kAtk == 21 && kLsync == 32 && kVmode == 39 && kSteal == 44 &&
              kVizB1 == 45 && kVizLvl == 62 && kDice == 63 && kNumParams == 65,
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

class Aura : public mpc::Plugin
{
public:
    Aura() : mpc::Plugin(makeInfo())
    {
        using mpc::boolParam;
        using mpc::choiceParam;
        using mpc::floatParam;
        using mpc::intParam;
        using mpc::logParam;
        aura::shapes();   // the spectra are built here, never on the audio thread

        const std::vector<std::string> spectra = {"Saw", "Square", "Organ", "Bell", "Glass", "Odd",
                                                  "Even", "Sub", "Comb", "Hollow", "Random"};
        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(choiceParam("spa", "Spec A", spectra, aura::kSaw));
        addParam(choiceParam("spb", "Spec B", spectra, aura::kOrgan));
        addParam(floatParam("morph", "Morph", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(intParam("seed", "Seed", 1, aura::kSeeds, 1, ""));
        addParam(floatParam("tilt", "Tilt", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("oddeven", "Odd/Even", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("stretch", "Stretch", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(intParam("parts", "Partials", 4, aura::kParts, aura::kParts, ""));
        addParam(logParam("cut", "Cutoff", 20.0f, 20000.0f, 20000.0f, "Hz", 0));
        addParam(floatParam("emph", "Emphasis", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("lowcut", "Low Cut", 20.0f, 800.0f, 20.0f, "Hz", 0));
        addParam(floatParam("noise", "Noise", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("drift", "Drift", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("drate", "Drift Rate", 0.02f, 8.0f, 0.3f, "Hz", 2));
        addParam(floatParam("shimmer", "Shimmer", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("srate", "Shim Rate", 0.05f, 20.0f, 4.0f, "Hz", 2));
        addParam(floatParam("bloom", "Bloom", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("damp", "Damping", 0.0f, 100.0f, 40.0f, "%", 0));
        addParam(floatParam("detune", "Detune", 0.0f, 100.0f, 0.0f, "ct", 0));
        addParam(floatParam("width", "Width", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(logParam("atk", "Attack", 0.5f, 10000.0f, 20.0f, "ms", 1));
        addParam(logParam("dec", "Decay", 1.0f, 20000.0f, 800.0f, "ms", 0));
        addParam(floatParam("sus", "Sustain", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(logParam("rel", "Release", 1.0f, 20000.0f, 600.0f, "ms", 0));
        addParam(logParam("matk", "Mod Attack", 0.5f, 10000.0f, 200.0f, "ms", 1));
        addParam(logParam("mdec", "Mod Decay", 1.0f, 20000.0f, 1500.0f, "ms", 0));
        addParam(floatParam("msus", "Mod Sustain", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("mrel", "Mod Release", 1.0f, 20000.0f, 800.0f, "ms", 0));
        addParam(floatParam("ecut", "Env>Cutoff", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("eemph", "Env>Emph", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("emorph", "Env>Morph", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(boolParam("lsync", "LFO Sync", false));
        addParam(logParam("lrate", "LFO Rate", 0.02f, 40.0f, 3.0f, "Hz", 2));
        addParam(choiceParam("ldiv", "LFO Div", divisionNames(), kDivisionQuarter));
        addParam(choiceParam("lshape", "LFO Shape", {"Sine", "Triangle", "Saw", "Square", "S&H", "Drift"},
                             aura::kLfoSine));
        addParam(floatParam("lmorph", "LFO>Morph", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("lcut", "LFO>Cutoff", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("lpitch", "LFO>Pitch", -12.0f, 12.0f, 0.0f, "st", 2));
        addParam(choiceParam("vmode", "Mode", {"Poly", "Mono", "Legato", "Poly 2"}, kPoly));
        addParam(floatParam("glide", "Glide", 0.0f, 2000.0f, 0.0f, "ms", 0, 0.4f));
        addParam(intParam("trans", "Transpose", -24, 24, 0, "st"));
        addParam(intParam("bend", "Bend", 0, 12, 2, "st"));
        addParam(floatParam("vel", "Vel Sens", 0.0f, 100.0f, 60.0f, "%", 0));
        // Which voice gives way when all eight are busy (shared/peacock/voices.h); Released never
        // cuts a held key.
        addParam(choiceParam("steal", "Steal", peacock::stealLabels(), peacock::kStealReleased));
        for (int b = 0; b < aura::kBands; ++b)
        {
            const std::string n = std::to_string(b + 1);
            addParam(peacock::vizParam(("vb" + n).c_str(), ("Viz B" + n).c_str()));
        }
        addParam(peacock::vizParam("vcut", "Viz Cut"));
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Aura: parameter count mismatch");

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
        engine_.setSettings(settings_, aura::Transport());
        vizLevel_.prepare(sampleRate, 300.0f);
        vizCut_.prepare(sampleRate, 0.0f);
        for (peacock::VizValue& v : vizBand_) v.prepare(sampleRate, 250.0f);
        resetMidi();
    }

    // Resume, program change, state load: every sounding voice fades out over 25 ms on the old
    // settings (a long pad cut faster clicks), and the next note plays the new ones.
    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);
        engine_.killAll(25.0f);
        holdForFade_ = engine_.numActive() > 0;
        resetMidi();
        vizLevel_.reset();
        vizCut_.reset();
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
        std::memset(L, 0, sizeof(float) * (size_t)n);
        if (R != L) std::memset(R, 0, sizeof(float) * (size_t)n);

        takeDice();
        frames_ += (uint32_t)n;
        refreshParams();

        steal_ = std::min(std::max(pInt(kSteal), 0), (int)peacock::kNumSteal - 1);
        const int mode = std::min(std::max(pInt(kVmode), 0), 3);
        if (mode != voiceMode_)
        {
            for (int v = 0; v < aura::kVoices; ++v) engine_.release(v);
            resetMidi();
            voiceMode_ = mode;
        }

        aura::Transport t;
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

        if (!holdForFade_ && plain_[kOut] != outDb_) { outDb_ = plain_[kOut]; gain_.setTarget(dbToGain(outDb_)); }
        // Output and the peak in one pass: twenty-four partials of eight voices leave little room
        // for another walk over the block.
        float peak = 0.0f;
        if (gain_.isSmoothing())
            for (int i = 0; i < n; ++i)
            {
                const float g = gain_.process();
                const float l = L[i] * g;
                L[i] = l;
                peak = std::fmax(peak, std::fabs(l));
                if (R != L)
                {
                    const float r = R[i] * g;
                    R[i] = r;
                    peak = std::fmax(peak, std::fabs(r));
                }
            }
        else
        {
            const float g = gain_.value();
            for (int i = 0; i < n; ++i)
            {
                const float l = L[i] * g;
                L[i] = l;
                peak = std::fmax(peak, std::fabs(l));
            }
            if (R != L)
                for (int i = 0; i < n; ++i)
                {
                    const float r = R[i] * g;
                    R[i] = r;
                    peak = std::fmax(peak, std::fabs(r));
                }
        }
        if (peak > kClipFrom)
        {
            for (int i = 0; i < n; ++i) L[i] = safetyClip(L[i]);
            if (R != L) for (int i = 0; i < n; ++i) R[i] = safetyClip(R[i]);
            peak = safetyClip(peak);
        }

        for (int b = 0; b < aura::kBands; ++b)
            vizBand_[b].update(*this, kVizB1 + b, peacock::levelToUnit(engine_.vizBand(b) * gain_.value() * 3.0f), n);
        vizCut_.update(*this, kVizCut, engine_.vizCut(), n);
        vizLevel_.update(*this, kVizLvl, peacock::levelToUnit(peak), n);
        dice_.publish(n, (float)ctx.sampleRate, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Aura";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'a', 'U', 'r');   // == "uid" in plugin.json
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

    // Safety soft clip: transparent up to -4.4 dBFS (kClipFrom), then a tanh shoulder that never
    // passes -1 dBFS (kCeiling).
    // Twenty-four partials of eight voices can land in phase on one sample: a chord whose
    // programme level is right still passes full scale for a millisecond at velocity 127. A
    // limiter would need lookahead to catch that, so the shoulder does it, tape-style and the
    // set's way (Glass's law, written out here because shared/ is not Aura's to add to): unity
    // slope up to kClipFrom, then a tanh that cannot pass kCeiling, the set's -1 dBFS.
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

    static bool hasNoteOn(const mpc::ProcessContext& ctx)
    {
        for (int e = 0; e < ctx.numMidiEvents; ++e)
            if (ctx.midi[e].isNoteOn()) return true;
        return false;
    }

    aura::Settings readSettings()
    {
        aura::Settings s;
        s.shapeA = std::min(std::max(pInt(kSpA), 0), aura::kShapes - 1);
        s.shapeB = std::min(std::max(pInt(kSpB), 0), aura::kShapes - 1);
        s.seed = std::min(std::max(pInt(kSeed), 1), aura::kSeeds);
        s.morph = p(kMorph) * 0.01f;
        s.tilt = p(kTilt) * 0.01f;
        s.oddEven = p(kOddEven) * 0.01f;
        s.stretch = p(kStretch) * 0.01f;
        s.parts = std::min(std::max(pInt(kParts), 1), aura::kParts);
        s.cutHz = p(kCut);
        s.emph = p(kEmph) * 0.01f;
        s.lowCutHz = p(kLowCut);
        s.noise = p(kNoise) * 0.01f;
        s.drift = p(kDrift) * 0.01f;
        s.driftHz = p(kDRate);
        s.shimmer = p(kShimmer) * 0.01f;
        s.shimHz = p(kSRate);
        s.bloom = p(kBloom) * 0.01f;
        s.damp = p(kDamp) * 0.01f;
        s.detuneCt = p(kDetune);
        s.width = p(kWidth) * 0.01f;
        s.atkMs = p(kAtk);
        s.decMs = p(kDec);
        s.sus = p(kSus) * 0.01f;
        s.relMs = p(kRel);
        s.mAtkMs = p(kMAtk);
        s.mDecMs = p(kMDec);
        s.mSus = p(kMSus) * 0.01f;
        s.mRelMs = p(kMRel);
        s.envCut = p(kEnvCut) * 0.01f;
        s.envEmph = p(kEnvEmph) * 0.01f;
        s.envMorph = p(kEnvMorph) * 0.01f;
        s.lsync = pBool(kLsync);
        s.lrateHz = p(kLrate);
        s.lbeats = divisionBeats(std::min(std::max(pInt(kLdiv), 0), kNumDivisions - 1));
        s.lshape = std::min(std::max(pInt(kLshape), 0), 5);
        s.lmorph = p(kLMorph) * 0.01f;
        s.lcut = p(kLCut) * 0.01f;
        s.lpitch = p(kLPitch);
        s.velSens = p(kVel) * 0.01f;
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
        for (int v = 0; v < aura::kVoices; ++v)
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
                // CC 123 releases (the voices fade under Release); CC 120 (all sound off) fades
                // every voice out in 8 ms.
                if (ev.controller() == 120) engine_.killAll();
                else for (int v = 0; v < aura::kVoices; ++v) engine_.release(v);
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
            const auto pick = alloc_.noteOn(note, steal_, voiceMode_ == kPoly2, aura::kPolyphony, level);
            float from = -1.0f;
            if (pick.cut >= 0)
            {
                if (glideOn()) from = engine_.pitchOf(pick.cut);
                engine_.kill(pick.cut, kStealMs);
            }
            if (pick.voice < 0) return;
            engine_.start(pick.voice, note, vel, false, glideOn() && pick.stolen, from);
            for (int vi; (vi = alloc_.over(aura::kPolyphony, steal_, pick.voice, level)) >= 0;)
                engine_.kill(vi, kStealMs);
            return;
        }
        // Mono and Legato: voice 0, last-note priority over the keys still held. Mono restarts
        // the envelopes; Legato only moves the pitch.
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

    // Every program but Init plays this far under its row's Output. The rows level each program
    // to Init on the set's phrase (-18.05 LUFS, the set's Init median); this puts the bank's
    // median on the set's instrument bank median, -20.9 LUFS, as tools/verify_all.py measures.
    static constexpr float kBankDb = -2.8f;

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
                mpc::log("Aura: program \"%s\" sets parameter %d, past the sound", name, o.index);
                continue;
            }
            values[(size_t)o.index] = valueOf(o.index, o.value);
        }
        if (std::strcmp(name, "Init") != 0) values[(size_t)kOut] += kBankDb;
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
        mpc::log("Aura: program value \"%s\" is not a choice of %s", v.label, pr.name.c_str());
        return pr.def;
    }

    void addPrograms();

    // ------------------------------------------------------------------ dice

    // Sound: the two spectra and everything that shapes them, the envelopes, the air layer and
    // Vel Sens (30..90 %, as Glass and Felt roll it). Motion: Drift, Shimmer, Bloom, Detune, the
    // mod envelope's depths and the LFO. Never rolled: Output, Mode, Glide, Transpose, Bend,
    // Steal, the Viz values, the dice's two.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        // Saw, Organ, Bell, Glass and Sub carry the bank; Random twice (it is the surprise).
        const std::initializer_list<float> spectra = {aura::kSaw, aura::kSaw, aura::kSquare, aura::kOrgan,
                                                      aura::kOrgan, aura::kBellSh, aura::kGlassSh, aura::kGlassSh,
                                                      aura::kOddSh, aura::kEvenSh, aura::kSubSh, aura::kComb,
                                                      aura::kHollow, aura::kRandomSh, aura::kRandomSh};
        d.pick(kSpA, kDiceSound, spectra);
        d.pick(kSpB, kDiceSound, spectra);
        d.lin(kMorph, kDiceSound, 0, 100);
        d.pick(kSeed, kDiceSound, {1, 4, 7, 9, 12, 15, 18, 21, 24, 27, 30, 32});
        d.lin(kTilt, kDiceSound, -70, 50).rest(0, 0.25f);
        d.lin(kOddEven, kDiceSound, -60, 70).rest(0, 0.3f);
        d.lin(kStretch, kDiceSound, -40, 60).rest(0, 0.35f);
        d.pick(kParts, kDiceSound, {8, 10, 12, 14, 16, 20, 24, 24, 24});
        d.log(kCut, kDiceSound, 400, 20000);
        d.lin(kEmph, kDiceSound, 0, 70).rest(0, 0.3f);
        d.log(kLowCut, kDiceSound, 20, 300).rest(20, 0.5f);
        d.lin(kNoise, kDiceSound, 0, 35).rest(0, 0.5f);
        d.lin(kDamp, kDiceSound, 0, 85);
        d.lin(kWidth, kDiceSound, 25, 95);
        d.log(kAtk, kDiceSound, 2, 4000);
        d.log(kDec, kDiceSound, 200, 12000);
        d.lin(kSus, kDiceSound, 25, 100).rest(100, 0.3f);
        d.log(kRel, kDiceSound, 150, 8000);
        d.lin(kVel, kDiceSound, 30, 90);

        d.lin(kDrift, kDiceMotion, 0, 70).rest(0, 0.2f);
        d.log(kDRate, kDiceMotion, 0.05f, 2.0f);
        d.lin(kShimmer, kDiceMotion, 0, 80).rest(0, 0.2f);
        d.log(kSRate, kDiceMotion, 0.2f, 12.0f);
        // Bloom's entry spread grows with the square of the control, so a roll near either end is
        // seconds long. Forward that is musical: the body is there from the first moment and only
        // the brightness arrives late. Reversed it is the body that arrives, and a roll of -80
        // leaves a chord inaudible for three seconds, so the dice keeps that side short.
        d.lin(kBloom, kDiceMotion, -35, 80).rest(0, 0.35f);
        d.lin(kDetune, kDiceMotion, 0, 45).rest(0, 0.3f);
        d.log(kMAtk, kDiceMotion, 2, 6000);
        d.log(kMDec, kDiceMotion, 100, 10000);
        d.lin(kMSus, kDiceMotion, 0, 90).rest(0, 0.3f);
        d.log(kMRel, kDiceMotion, 150, 8000);
        d.lin(kEnvCut, kDiceMotion, -60, 80).rest(0, 0.3f);
        d.lin(kEnvEmph, kDiceMotion, -50, 70).rest(0, 0.5f);
        d.lin(kEnvMorph, kDiceMotion, -70, 70).rest(0, 0.4f);
        d.pick(kLsync, kDiceMotion, {0, 0, 1});
        d.log(kLrate, kDiceMotion, 0.03f, 6.0f);
        d.pick(kLdiv, kDiceMotion, {kDivisionEighth, kDivisionQuarter, kDivisionHalf, kDivisionBar,
                                     kDivisionBar + 1});
        d.pick(kLshape, kDiceMotion, {aura::kLfoSine, aura::kLfoSine, aura::kLfoTriangle, aura::kLfoSaw,
                                       aura::kLfoSquare, aura::kLfoSH, aura::kLfoDrift, aura::kLfoDrift});
        d.lin(kLMorph, kDiceMotion, -60, 60).rest(0, 0.4f);
        d.lin(kLCut, kDiceMotion, -60, 60).rest(0, 0.4f);
        d.lin(kLPitch, kDiceMotion, -0.4f, 0.4f).rest(0, 0.6f);
    }

    // A press of Dice (audio thread): roll, then keep the roll playable. Spec A and Spec B equal
    // makes Morph do nothing, so the roll gives B a different spectrum; a rolled Emphasis gets a
    // Cutoff it can be heard in the middle of.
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
        if (getInt(kSpA) == getInt(kSpB))
            put(kSpB, (float)((getInt(kSpA) + 1 + (int)(dice_.random01() * (aura::kShapes - 1))) % aura::kShapes));
        if (get(kEmph) > 25.0f && get(kCut) > 9000.0f)
            put(kCut, 600.0f * std::pow(9000.0f / 600.0f, dice_.random01()));
    }

    peacock::Dice dice_;
    uint32_t frames_ = 0;
    aura::Engine engine_;
    peacock::Voices<aura::kVoices> alloc_;
    int steal_ = peacock::kStealReleased;
    Smoother gain_;
    float outDb_ = 0.0f;
    float norm_[kNumParams] = {}, plain_[kNumParams] = {};
    int voiceMode_ = kPoly;
    aura::Settings settings_;
    bool holdForFade_ = false;

    static constexpr int kMaxHeld = 16;
    int heldNote_[kMaxHeld] = {};
    float heldVel_[kMaxHeld] = {};
    int held_ = 0;
    bool monoSustained_ = false;

    peacock::VizValue vizBand_[aura::kBands], vizCut_, vizLevel_;
};

#include "aura_programs.h"

MPC_PLUGIN_ENTRY(Aura)
