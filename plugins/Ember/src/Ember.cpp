// Ember - monophonic analog synth for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Signal flow (one voice, everything between the oscillators and the VCA at 88.2 kHz):
//
//   Osc 3 (Wave, Octave, Semi, Fine, PW; Lo: sub-audio; Key: follows the keys or not)
//     -> its output is also the modulation source: Osc3>Pitch (Osc 1 and 2, exponential),
//        FM 3>1 (Osc 1, linear), Osc3>Wave (Osc 1 and 2), Osc3>Cutoff, all at audio rate
//   Osc 1, Osc 2 (Osc 2 hard-synced to Osc 1 with Sync 2>1)
//   Noise (white or pink)
//     -> mixer (Level 1-3, Noise, + Feedback) -> filter: Ladder / SVF / Scream, crossfaded
//        when switched (Cutoff, Resonance, Drive, Env Amt, Key Track, Vel>Filter, Accent)
//     -> VCA (the amp envelope, 1.5 ms slew) -> Feedback tap (20 Hz high pass, soft clip,
//        back into the mixer one sample later) -> x velocity x accent x feedback
//        make-up (and the 8 ms kill fade) -> 2x down -> DC blocker -> Output -> limiter ->
//        safety clip -> out (mono to both channels)
//
// Rates:
//   per sample at 2x   oscillators, FM 3>1, feedback, filter, VCA
//   per sample at 1x   noise, Osc 3's routings to pitch, wave and cutoff, the downsampler
//   per tick (16 samples at 1x, interpolated linearly across them)
//                      envelopes, LFO, vibrato, wobble, drift, glide, accent sweep, pitch and
//                      cutoff sums, parameter smoothing, model and switch crossfades
//   per block          parameter reads, envelope shapes, transport
//
// Data shapes (each piece of state has one owner):
//   smT_ / smV_       the panel: targets, and the smoothed values the ticks step
//   rv_ / rd_ / rt_   the per-sample ramps: value now, step per sample, value at the tick end
//   held_             the keys down, in the order pressed; Priority picks the one that sounds
//   the voice         osc1_..osc3_, the three filters, oversampler, feedback state, envelopes

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/midi_cc.h"
#include "dsp/tempo.h"

#include "ember_dsp.h"
#include "../../../shared/peacock/analog.h"
#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace ember;

namespace {

enum Params
{
    kOutput = 0,
    kWave1, kOct1, kSemi1, kFine1, kPw1, kLevel1,
    kWave2, kOct2, kSemi2, kFine2, kPw2, kLevel2,
    kWave3, kOct3, kSemi3, kFine3, kPw3, kLevel3,
    kSync, kEnvPitch2, kFm31, kO3Lo, kO3Key, kO3Pitch, kO3Cut, kO3Wave,
    kNoise, kNoiseColor, kFeedback,
    kDrift, kDetune, kWobble, kWobRate,
    kFilter, kCutoff, kResonance, kDrive, kEnvAmt, kKeyTrack, kVelFilter,
    kFAttack, kFDecay, kFSustain, kFRelease,
    kAttack, kDecay, kSustain, kRelease, kVelSens, kAccent, kAccentVel,
    kLegato, kPriority, kGlide, kGlideAuto, kBendRange, kWheelDest, kWheelAmt,
    kLfoSync, kLfoRate, kLfoDiv, kLfoShape, kLfoPitch, kLfoCut, kLfoPw,
    kVizLevel, kVizHeat, kVizCutoff, kVizOsc1, kVizOsc2, kVizOsc3,
    kDice, kDiceMode,
    kNumParams
};
constexpr int kOscBlock = kWave2 - kWave1;
enum OscParam { kWave = 0, kOct, kSemi, kFine, kPw, kLevel };
static_assert(kOscBlock == 6 && kSync == 19 && kNoise == 27 && kDrift == 30 && kFilter == 34, "DESIGN.md order");
static_assert(kAttack == 45 && kLegato == 52 && kLfoSync == 59 && kVizLevel == 66 && kDice == 72 && kNumParams == 74,
              "DESIGN.md order");

enum Octave { k32 = 0, k16, k8, k4, k2 };
enum Model { kLadder = 0, kSvf, kScream, kNumModels };
enum Priority { kLast = 0, kLow, kHigh };
enum WheelDest { kWheelVibrato = 0, kWheelCutoff };
enum NoiseColor { kWhite = 0, kPink };

// The Wave knob's anchors, for the programs.
constexpr float kSine = 0.0f, kTri = 100.0f / 3.0f, kSaw = 200.0f / 3.0f, kPulse = 100.0f;

// Smoothed panel values (one-pole, 10 ms, stepped per tick).
enum Sm
{
    sWave1, sWave2, sWave3, sSemis1, sSemis2, sSemis3, sPw1, sPw2, sPw3, sLevel1, sLevel2, sLevel3,
    sEnvPitch2, sFm, sO3Pitch, sO3Cut, sO3Wave, sNoise, sPink, sFeedback, sDrift, sDetune, sWobble,
    sCut, sRes, sDrive, sEnvAmt, sKeyTrack, sVelFilter, sVelSens, sAccent,
    sWheelVib, sWheelCut, sLfoPitch, sLfoCut, sLfoPw, kNumSm
};

// Per-sample ramps (value at the tick start, a step per sample, the value at the tick end).
enum Ramp
{
    rInc1, rInc2, rInc3, rWave1, rWave2, rWave3, rLevel1, rLevel2, rLevel3, rPw1, rPw2, rPw3,
    rCut, rRes, rDrive, rAmp, rGain, rFb, rNoise, rPink, rO3Pitch, rO3Cut, rO3Wave, rFm,
    rModel0, rModel1, rModel2, kNumRamps
};

constexpr float kVoiceGain = 0.5f;        // Init's saw peaks near -9 dBFS (README)
constexpr float kSmoothMs = 10.0f;
constexpr float kVelMs = 5.0f;            // velocity and accent level glides
constexpr float kVcaMs = 1.5f;            // the VCA's slew: rounds an envelope's corners (a fast
                                          // attack's start and top) so a retrigger does not tick
constexpr float kKillMs = 8.0f;           // all sound off and program change fade
constexpr float kModelMs = 20.0f;         // filter model crossfade
constexpr float kSwitchMs = 4.0f;         // Sync 2>1 and Osc 3's Lo / Key: fade out, switch, fade in
constexpr float kLfoMs = 1.5f;            // the LFO's output smoothing
constexpr float kDriftCents = 25.0f;      // Drift 100 %: each oscillator wanders up to +-25 ct
constexpr float kDriftOct = 0.2f;         // and the cutoff +-0.2 octave
constexpr float kDriftPw = 0.05f;         // and the pulse width +-5 %
constexpr float kWobbleCents = 50.0f;     // Wobble 100 %
constexpr float kLoOct = 7.0f;            // Osc3 Lo: seven octaves down (8' C4 is 2.04 Hz)
constexpr float kEnvOct = 5.0f, kModOct = 4.0f, kAccentOct = 3.0f;
constexpr float kAccentLevel = 0.6f;      // Accent 100 %: an accented note is 1.6x (+4 dB)
constexpr float kAccentDecayMs = 180.0f;  // the accent sweep: a pulse that decays in 180 ms,
constexpr float kAccentRiseMs = 25.0f;    // charged through 25 ms, so quick accents build up
constexpr float kVibratoHz = 5.5f, kVibratoSemis = 1.0f;
constexpr float kFmIndex = 1.0f;          // FM 3>1 100 %: inc x (1 + Osc 3), never below 0 (the core's Osc runs forward only)
constexpr float kO3WaveSpan = 1.5f;       // Osc3>Wave 100 %: +-1.5 of the three wave steps
constexpr float kPwSpan = 0.45f;          // LFO>PW 100 %: +-45 % width
constexpr float kFbMax = 0.95f;           // Feedback 100 %: small-signal loop gain 0.95
constexpr float kFbMakeup = 1.5f;         // and the output x 1 / (1 + 1.5 Feedback): +3 dB at 100 %, not +11
constexpr float kFbHpHz = 20.0f;
constexpr float kDcHz = 5.0f;
constexpr float kLimit = 0.75f;
// Set level. Ember's one voice is hot for a monosynth: measured on the set's shared phrase it
// played 7.5 LU over the other instruments' bank median, so Output is offset by this much and
// the bank sits where the rest of the set does. It is not a parameter: Output still reads what
// the panel shows, and -6.5 dB is the same for every program.
constexpr float kOutputTrimDb = -6.5f;
constexpr float kLog20 = 4.321928f, kLogSpan = 9.965784f;   // log2 20 Hz and log2 (20 kHz / 20 Hz)
const float kDriftHz[3] = {0.31f, 0.23f, 0.41f};          // each oscillator wanders its own way

// The filters' passband gain at Drive d (input gain x makeup, shared/peacock/analog.h), so the
// feedback loop's gain does not grow with Drive.
inline float passband(float d) { return an::driveGain(d) * an::driveMakeup(d); }

// A switch that must not click: fade out, change, fade in (Sync 2>1, Osc 3's Lo and Key).
struct SwitchGate
{
    float g = 1.0f, step = 0.1f;
    int pending = -1, applied = 0;
    // Steps once per tick; returns true when the pending state was just applied (at silence).
    bool tick()
    {
        if (pending >= 0 && pending != applied)
        {
            g -= step;
            if (g <= 0.0f) { g = 0.0f; applied = pending; pending = -1; return true; }
        }
        else
        {
            pending = -1;
            g = std::min(1.0f, g + step);
        }
        return false;
    }
};

} // namespace

class Ember : public mpc::Plugin
{
public:
    Ember() : mpc::Plugin(makeInfo())
    {
        using mpc::boolParam;
        using mpc::choiceParam;
        using mpc::floatParam;
        using mpc::intParam;
        using mpc::logParam;

        // The defaults are Init (program 0): Osc 1 a saw at Level 80 into the Ladder, half
        // open (1.6 kHz, Key Track 50 %), nothing modulated, Osc 2 and Osc 3 silent.
        const float waveDef[3] = {kSaw, kSaw, kTri}, lvlDef[3] = {80, 0, 0};
        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        for (int o = 0; o < 3; ++o)
        {
            const std::string n = std::to_string(o + 1);
            auto id = [&n](const char* s) { return "o" + n + s; };
            auto nm = [&n](const char* s) { return std::string(s) + " " + n; };
            addParam(floatParam(id("wave").c_str(), nm("Wave").c_str(), 0.0f, 100.0f, waveDef[o], "", 0));
            addParam(choiceParam(id("oct").c_str(), nm("Octave").c_str(), {"32'", "16'", "8'", "4'", "2'"}, k8));
            addParam(intParam(id("semi").c_str(), nm("Semi").c_str(), -12, 12, 0, "st"));
            addParam(floatParam(id("fine").c_str(), nm("Fine").c_str(), -50.0f, 50.0f, 0.0f, "ct", 0));
            addParam(floatParam(id("pw").c_str(), nm("PW").c_str(), 5.0f, 95.0f, 50.0f, "%", 0));
            addParam(floatParam(id("lvl").c_str(), nm("Level").c_str(), 0.0f, 100.0f, lvlDef[o], "%", 0));
        }
        addParam(boolParam("sync", "Sync 2>1", false));
        addParam(floatParam("envp2", "Env>Pitch 2", -48.0f, 48.0f, 0.0f, "st", 1));
        addParam(floatParam("fm31", "FM 3>1", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(boolParam("o3lo", "Osc3 Lo", false));
        addParam(boolParam("o3key", "Osc3 Key", true));
        addParam(floatParam("o3pit", "Osc3>Pitch", 0.0f, 24.0f, 0.0f, "st", 2, 0.35f));
        addParam(floatParam("o3cut", "Osc3>Cutoff", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("o3wav", "Osc3>Wave", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("noise", "Noise", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("ncol", "Noise Color", {"White", "Pink"}, kWhite));
        addParam(floatParam("fb", "Feedback", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("drift", "Drift", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("detune", "Detune", 0.0f, 50.0f, 0.0f, "ct", 1));
        addParam(floatParam("wobble", "Wobble", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("wobrate", "Wobble Rate", 0.05f, 8.0f, 0.5f, "Hz", 2));
        addParam(choiceParam("filter", "Filter", {"Ladder", "SVF", "Scream"}, kLadder));
        addParam(logParam("cut", "Cutoff", 20.0f, 20000.0f, 1600.0f, "Hz", 0));
        addParam(floatParam("res", "Resonance", 0.0f, 100.0f, 15.0f, "%", 0));
        addParam(floatParam("drive", "Drive", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("fenv", "Env Amt", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("ktrk", "Key Track", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("fvel", "Vel>Filter", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("fatk", "F Attack", 0.5f, 10000.0f, 1.0f, "ms", 1));
        addParam(logParam("fdec", "F Decay", 5.0f, 10000.0f, 600.0f, "ms", 0));
        addParam(floatParam("fsus", "F Sustain", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("frel", "F Release", 5.0f, 20000.0f, 250.0f, "ms", 0));
        addParam(logParam("aatk", "Attack", 0.5f, 10000.0f, 2.0f, "ms", 1));
        addParam(logParam("adec", "Decay", 5.0f, 10000.0f, 1000.0f, "ms", 0));
        addParam(floatParam("asus", "Sustain", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(logParam("arel", "Release", 5.0f, 20000.0f, 150.0f, "ms", 0));
        addParam(floatParam("vel", "Vel Sens", 0.0f, 100.0f, 30.0f, "%", 0));
        addParam(floatParam("accent", "Accent", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(intParam("accvel", "Accent Vel", 1, 127, 100));
        addParam(boolParam("legato", "Legato", false));
        addParam(choiceParam("prio", "Priority", {"Last", "Low", "High"}, kLast));
        addParam(floatParam("glide", "Glide", 0.0f, 2000.0f, 0.0f, "ms", 0, 0.4f));
        addParam(boolParam("gauto", "Glide Auto", false));
        addParam(intParam("bend", "Bend", 0, 12, 2, "st"));
        addParam(choiceParam("wdest", "Wheel Dest", {"Vibrato", "Cutoff"}, kWheelVibrato));
        addParam(floatParam("wamt", "Wheel Amt", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(boolParam("lsync", "LFO Sync", false));
        addParam(logParam("lrate", "LFO Rate", 0.02f, 40.0f, 5.0f, "Hz", 2));
        addParam(choiceParam("ldiv", "LFO Div", mpc::dsp::divisionNames(), mpc::dsp::kDivisionEighth));
        addParam(choiceParam("lshape", "LFO Shape", {"Sine", "Triangle", "Saw", "Square", "S&H", "Drift"}, Lfo::Sine));
        addParam(floatParam("lpitch", "LFO>Pitch", -12.0f, 12.0f, 0.0f, "st", 2));
        addParam(floatParam("lcut", "LFO>Cutoff", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("lpw", "LFO>PW", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(peacock::vizParam("vheat", "Viz Heat"));
        addParam(peacock::vizParam("vcut", "Viz Cutoff"));
        addParam(peacock::vizParam("vosc1", "Viz Osc 1"));
        addParam(peacock::vizParam("vosc2", "Viz Osc 2"));
        addParam(peacock::vizParam("vosc3", "Viz Osc 3"));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Ember: parameter count mismatch (%d vs %d)", numParams(), (int)kNumParams);

        addPrograms();
        setupDice();
        lfo_.seed(0x51ED270Bu);
        vibLfo_.seed(0x2545F491u);
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = (float)sampleRate;
        const float sr2 = 2.0f * sr_, tickHz = sr_ / (float)kTick;
        invSr2_ = 1.0f / sr2;
        tickHz_ = tickHz;
        invTickHz_ = 1.0f / tickHz;
        auto coef = [this](float ms) { return 1.0f - std::exp(-(float)kTick / (ms * 0.001f * sr_)); };
        smoothA_ = coef(kSmoothMs);
        velA_ = coef(kVelMs);
        lfoA_ = coef(kLfoMs);
        modelStep_ = (float)kTick / (kModelMs * 0.001f * sr_);
        killStep_ = (float)kTick / (kKillMs * 0.001f * sr_);
        for (SwitchGate* g : {&syncGate_, &o3Gate_}) g->step = (float)kTick / (kSwitchMs * 0.001f * sr_);
        accDecay_ = std::exp(-(float)kTick / (kAccentDecayMs * 0.001f * sr_));
        accRise_ = coef(kAccentRiseMs);
        vcaA_ = coef(kVcaMs);
        ladder_.prepare(sr2);
        ladder_.setCompensation(0.5f);
        svf_.prepare(sr2);
        scream_.prepare(sr2);
        fbHp_.prepare(sr2);
        fbHp_.setCutoff(kFbHpHz);
        for (int o = 0; o < 3; ++o)
        {
            drift_[o].seed(0, 0xD21F7u * (uint32_t)(o + 1));
            drift_[o].setRate(kDriftHz[o], tickHz);
        }
        driftCut_.seed(0, 0xC0FFEEu);
        driftCut_.setRate(0.17f, tickHz);
        wobble_.prepare(tickHz);
        dcR_ = 1.0f - 6.2831853f * kDcHz / sr_;
        limAtk_ = 1.0f - std::exp(-1.0f / (0.0002f * sr_));
        limRel_ = 1.0f - std::exp(-1.0f / (0.15f * sr_));
        vizLevel_.prepare(sampleRate, 300.0f);
        vizHeat_.prepare(sampleRate, 120.0f);
        vizCut_.prepare(sampleRate, 0.0f);
        for (peacock::VizValue& v : vizOsc_) v.prepare(sampleRate, 120.0f);
        envKey_[0] = -1.0f;
        glideKey_ = -1.0f;

        // A real restart (the MPC re-prepares on every load and block-size change): silence.
        ampEnv_.reset();
        vca_ = 0.0f;
        fEnv_.reset();
        clearVoice();
        numHeld_ = 0;
        pedal_ = pedalHold_ = killing_ = false;
        hasPitch_ = false;
        killGain_ = 1.0f;
        accPulse_ = accSweep_ = 0.0f;
        wheel_ = wheelTarget_ = bend_ = bendTarget_ = 0.0f;
        lfo_.phase = lfo_.out = 0.0f;
        vibLfo_.phase = vibLfo_.out = 0.0f;
        tickLeft_ = 0;
        dcIn_ = dcOut_ = 0.0f;
        limGain_ = 1.0f;
        readSettings(nullptr);
        snapAll();
        snapPending_ = false;
    }

    // Program change or state load (and after prepare): the note fades over 8 ms instead of
    // being cut, then the smoothing snaps to the new values.
    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
        numHeld_ = 0;
        pedalHold_ = false;
        if (voiceOn()) killing_ = true;
        snapPending_ = true;
        vizLevel_.reset();
        vizHeat_.reset();
    }

    void process(mpc::ProcessContext& ctx) override
    {
        takeDice();
        frames_ += (uint32_t)ctx.numFrames;
        readSettings(&ctx);
        if (snapPending_ && !voiceOn())
        {
            snapAll();
            snapPending_ = false;
        }
        float* L = ctx.outputs[0];
        float* R = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        const int nf = ctx.numFrames;
        int pos = 0;
        for (int e = 0; e < ctx.numMidiEvents; ++e)
        {
            const mpc::MidiEvent& ev = ctx.midi[e];
            const int at = std::min(std::max(ev.sampleOffset, 0), nf);
            if (at > pos) { render(L, pos, at); pos = at; }
            handleMidi(ev);
        }
        render(L, pos, nf);

        // DC blocker, Output (smoothed, 20 ms), the limiter, then the safety clip, which only
        // acts above 0.8. One pass with the state in locals.
        const float r = dcR_, target = outTarget_;
        const bool gliding = std::fabs(target - outGain_) > 1.0e-6f * target;
        const float a = gliding ? 1.0f - std::exp(-1.0f / (0.02f * sr_)) : 0.0f;
        float g = gliding ? outGain_ : target, in = dcIn_, out = dcOut_, peak = 0.0f;
        for (int i = 0; i < nf; ++i)
        {
            const float x = L[i];
            out = x - in + r * out;
            in = x;
            g += a * (target - g);
            L[i] = out * g;
            peak = std::max(peak, std::fabs(L[i]));
        }
        dcIn_ = in;
        dcOut_ = std::fabs(out) < 1.0e-15f ? 0.0f : out;
        outGain_ = g;
        // A hot patch (Drive, Feedback and Resonance at once) is held at kLimit by a gain that
        // falls in 0.2 ms and recovers over 150 ms, instead of crackling in the safety clip.
        if (peak > kLimit || limGain_ < 1.0f)
        {
            float lg = limGain_;
            peak = 0.0f;
            for (int i = 0; i < nf; ++i)
            {
                const float pk = std::fabs(L[i]);
                const float t = pk > kLimit ? kLimit / pk : 1.0f;
                lg += (t < lg ? limAtk_ : limRel_) * (t - lg);
                L[i] *= lg;
                peak = std::max(peak, pk * lg);
            }
            limGain_ = lg > 0.99999f ? 1.0f : lg;
        }
        if (peak > 0.8f)
        {
            for (int i = 0; i < nf; ++i) L[i] = safetyClip(L[i]);
            peak = safetyClip(peak);
        }
        if (R != L) std::memcpy(R, L, sizeof(float) * (size_t)nf);

        const float env = ampEnv_.level();
        const float cutN = clampf((vizLogCut_ - kLog20) / kLogSpan, 0.0f, 1.0f);
        vizLevel_.update(*this, kVizLevel, peacock::levelToUnit(peak), nf);
        const float heat = 0.18f + 0.5f * cutN + 0.3f * smV_[sDrive] + 0.25f * smV_[sFeedback] + 0.1f * smV_[sRes];
        vizHeat_.update(*this, kVizHeat, env * clampf(heat, 0.0f, 1.0f), nf);
        vizCut_.update(*this, kVizCutoff, cutN, nf);
        const float o3use = std::max(smV_[sLevel3], std::max(std::min(smV_[sO3Pitch] * 0.5f, 1.0f),
                                     std::max(std::fabs(smV_[sO3Cut]), std::max(smV_[sO3Wave], smV_[sFm]))));
        const float act[3] = {smV_[sLevel1], smV_[sLevel2], o3use};
        for (int o = 0; o < 3; ++o) vizOsc_[o].update(*this, kVizOsc1 + o, env * clampf(act[o], 0.0f, 1.0f), nf);
        dice_.publish(nf, sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        if (index == kWave1 || index == kWave2 || index == kWave3)
        {
            // The four anchors by name (each holds 1.5 % either side), the morph between them
            // as a number: 0 Sine, 33 Tri, 67 Saw, 100 Pulse.
            static const char* names[4] = {"Sine", "Tri", "Saw", "Pulse"};
            const int k = (int)std::lround(plainValue / kWaveStep);
            if (std::fabs(plainValue - (float)k * kWaveStep) <= 1.5f) { out = names[std::min(std::max(k, 0), 3)]; return true; }
            char buf[16];
            std::snprintf(buf, sizeof buf, "%.0f", (double)plainValue);
            out = buf;
            return true;
        }
        return peacock::valueWithUnit(param(index), plainValue, out);
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Ember";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'e', 'M', 'b');
        info.version = 1000;
        info.isInstrument = true;
        info.numInputs = 0;
        info.numOutputs = 2;
        return info;
    }

    // ------------------------------------------------------------------------------- settings

    // Any parameter write (host, screen, program, state) marks the settings stale; the audio
    // thread rereads them at its next block. The viz parameters are written by the plugin.
    void parameterChanged(int index, float /*plainValue*/) override
    {
        if (index < kVizLevel || index >= kDice) dirty_.store(true, std::memory_order_release);
    }

    void readSettings(const mpc::ProcessContext* ctx)
    {
        if (ctx == nullptr || dirty_.exchange(false, std::memory_order_acq_rel)) readParams();
        const double bpm = ctx != nullptr ? ctx->transport.bpm : 120.0;
        lfoHz_ = lfoSync_ ? mpc::dsp::beatsToHz(lfoBeats_, bpm) : lfoRate_;
        // Synced, with the transport playing, the LFO locks to the song position.
        if (lfoSync_ && ctx != nullptr && ctx->transport.playing && ctx->transport.ppqValid && lfoBeats_ > 0.0f)
        {
            const double cycles = ctx->transport.ppqPos / (double)lfoBeats_;
            lfo_.syncTo((float)(cycles - std::floor(cycles)));
        }
    }

    void readParams()
    {
        for (int o = 0; o < 3; ++o)
        {
            const int b = kWave1 + o * kOscBlock;
            smT_[sWave1 + o] = wavePos(get(b + kWave));
            const int oct = std::min(std::max(getInt(b + kOct), 0), 4);
            smT_[sSemis1 + o] = 12.0f * (float)(oct - k8) + (float)getInt(b + kSemi) + get(b + kFine) * 0.01f;
            smT_[sPw1 + o] = get(b + kPw) * 0.01f;
            smT_[sLevel1 + o] = get(b + kLevel) * 0.01f;
        }
        syncGate_.pending = getBool(kSync) ? 1 : 0;
        o3Gate_.pending = (getBool(kO3Lo) ? 1 : 0) | (getBool(kO3Key) ? 2 : 0);
        smT_[sEnvPitch2] = get(kEnvPitch2);
        smT_[sFm] = get(kFm31) * 0.01f * kFmIndex;
        smT_[sO3Pitch] = get(kO3Pitch) * (1.0f / 12.0f);
        smT_[sO3Cut] = get(kO3Cut) * 0.01f * kModOct;
        smT_[sO3Wave] = get(kO3Wave) * 0.01f * kO3WaveSpan;
        smT_[sNoise] = get(kNoise) * 0.01f;
        smT_[sPink] = getInt(kNoiseColor) == kPink ? 1.0f : 0.0f;
        smT_[sFeedback] = get(kFeedback) * 0.01f;
        smT_[sDrift] = get(kDrift) * 0.01f;
        smT_[sDetune] = get(kDetune) * 0.01f;
        smT_[sWobble] = get(kWobble) * 0.01f * kWobbleCents * 0.01f;
        wobHz_ = get(kWobRate);
        model_ = std::min(std::max(getInt(kFilter), 0), kNumModels - 1);
        smT_[sCut] = std::log2(get(kCutoff));
        smT_[sRes] = get(kResonance) * 0.01f;
        smT_[sDrive] = get(kDrive) * 0.01f;
        smT_[sEnvAmt] = get(kEnvAmt) * 0.01f * kEnvOct;
        smT_[sKeyTrack] = get(kKeyTrack) * 0.01f;
        smT_[sVelFilter] = get(kVelFilter) * 0.01f;
        smT_[sVelSens] = get(kVelSens) * 0.01f;
        smT_[sAccent] = get(kAccent) * 0.01f;
        accentVel_ = getInt(kAccentVel);
        legato_ = getBool(kLegato);
        priority_ = std::min(std::max(getInt(kPriority), 0), 2);
        glideAuto_ = getBool(kGlideAuto);
        bendRange_ = (float)getInt(kBendRange);
        const bool cutWheel = getInt(kWheelDest) == kWheelCutoff;
        smT_[sWheelVib] = cutWheel ? 0.0f : get(kWheelAmt) * 0.01f * kVibratoSemis;
        smT_[sWheelCut] = cutWheel ? get(kWheelAmt) * 0.01f * kModOct : 0.0f;
        lfoSync_ = getBool(kLfoSync);
        lfoRate_ = get(kLfoRate);
        lfoBeats_ = mpc::dsp::divisionBeats(getInt(kLfoDiv));
        lfoShape_ = getInt(kLfoShape);
        smT_[sLfoPitch] = get(kLfoPitch);
        smT_[sLfoCut] = get(kLfoCut) * 0.01f * kModOct;
        smT_[sLfoPw] = get(kLfoPw) * 0.01f * kPwSpan;
        outTarget_ = mpc::dsp::dbToGain(get(kOutput) + kOutputTrimDb);

        const float glide = get(kGlide);
        if (glide != glideKey_)
        {
            glideKey_ = glide;
            glideA_ = glide <= 0.0f ? 1.0f : 1.0f - std::exp(-3.0f * (float)kTick / (glide * 0.001f * sr_));
        }
        // Envelope coefficients cost pow: recompute only when a stage changes.
        const float key[8] = {get(kAttack), get(kDecay), get(kSustain) * 0.01f, get(kRelease),
                              get(kFAttack), get(kFDecay), get(kFSustain) * 0.01f, get(kFRelease)};
        if (std::memcmp(key, envKey_, sizeof(key)) != 0)
        {
            std::memcpy(envKey_, key, sizeof(key));
            ampEnv_.set(key[0], key[1], key[2], key[3], tickHz_);
            fEnv_.set(key[4], key[5], key[6], key[7], tickHz_);
        }
    }

    // Everything the smoothing and the switches would glide through lands at once (load,
    // program change once the note has faded). Output snaps only at a block start: the output
    // stage applies it to the whole block, and at the end of a fade, mid-block, the block's
    // first samples still carry the old note, so there Output glides its 20 ms instead.
    void snapAll(bool output = true)
    {
        for (int k = 0; k < kNumSm; ++k) smV_[k] = smT_[k];
        for (SwitchGate* g : {&syncGate_, &o3Gate_})
        {
            if (g->pending >= 0) g->applied = g->pending;
            g->pending = -1;
            g->g = 1.0f;
        }
        for (int m = 0; m < kNumModels; ++m) modelW_[m] = m == model_ ? 1.0f : 0.0f;
        wheel_ = wheelTarget_;
        bend_ = bendTarget_;
        if (output) outGain_ = outTarget_;
        tickLeft_ = 0;
    }

    // ------------------------------------------------------------------------------- MIDI

    void handleMidi(const mpc::MidiEvent& ev)
    {
        if (ev.isNoteOn()) noteOn(ev.note(), ev.velocity());
        else if (ev.isNoteOff()) noteOff(ev.note());
        else if (ev.isController())
        {
            const int c = ev.controller();
            if (c == mpc::dsp::cc::Sustain) sustain(ev.controllerValue() >= 64);
            else if (c == 1) wheelTarget_ = (float)ev.controllerValue() / 127.0f;
            else if (c == 123) releaseAll();
            else if (c == 120)
            {
                releaseAll();
                if (voiceOn()) killing_ = true;
            }
        }
        else if (ev.isPitchBend())
        {
            bendTarget_ = clampf((float)ev.pitchBend() / 8192.0f, -1.0f, 1.0f);
        }
    }

    // The key that sounds among those held, by Priority.
    int sounding() const
    {
        if (numHeld_ == 0) return -1;
        int best = numHeld_ - 1;
        for (int i = 0; i < numHeld_; ++i)
        {
            if (priority_ == kLow && held_[i].note < held_[best].note) best = i;
            if (priority_ == kHigh && held_[i].note > held_[best].note) best = i;
        }
        return best;
    }

    void removeHeld(int note)
    {
        int w = 0;
        for (int i = 0; i < numHeld_; ++i)
            if (held_[i].note != note) held_[w++] = held_[i];
        numHeld_ = w;
    }

    void noteOn(int note, int vel)
    {
        const bool overlap = numHeld_ > 0 && gate_;   // a key still down: legato, auto glide
        const int before = sounding();
        const int oldNote = before >= 0 ? held_[before].note : -1;
        removeHeld(note);
        if (numHeld_ == kMaxHeld) removeHeld(held_[0].note);
        held_[numHeld_++] = {note, vel};
        if (killing_) return;                          // starts when the fade ends (tick)
        const int now = sounding();
        if (held_[now].note != note || (note == oldNote && overlap && legato_)) return;   // another key keeps sounding
        pedalHold_ = false;
        play(note, vel, !(legato_ && overlap), overlap);
    }

    void noteOff(int note)
    {
        const int before = sounding();
        const bool wasSounding = before >= 0 && held_[before].note == note;
        removeHeld(note);
        if (numHeld_ == 0)
        {
            if (pedal_ && gate_) pedalHold_ = true;
            else gateOff();
            return;
        }
        if (wasSounding && gate_ && !killing_)
        {
            // Back to the key that now has priority: its pitch, without retriggering.
            const Held& h = held_[sounding()];
            play(h.note, h.vel, false, true);
        }
    }

    void sustain(bool down)
    {
        pedal_ = down;
        if (!down && pedalHold_)
        {
            pedalHold_ = false;
            if (numHeld_ == 0) gateOff();
        }
    }

    void releaseAll()
    {
        numHeld_ = 0;
        pedalHold_ = false;
        gateOff();
    }

    void gateOff()
    {
        if (!gate_) return;
        gate_ = false;
        ampEnv_.gate(0, false);
        fEnv_.gate(0, false);
    }

    // Sound `note`. retrigger: restart the envelopes from where they are (an accent fires);
    // otherwise only the pitch moves. legatoStep: a key was still down, for Glide Auto.
    void play(int note, int vel, bool retrigger, bool legatoStep)
    {
        target_ = (float)note;
        const bool glide = glideKey_ > 0.0f && hasPitch_ && (!glideAuto_ || legatoStep);
        if (!glide) pitch_ = target_;
        hasPitch_ = true;
        const float v = (float)vel / 127.0f;
        velTarget_ = 1.0f - smV_[sVelSens] * (1.0f - v);
        accented_ = vel >= accentVel_;
        if (retrigger || !gate_)
        {
            vel_ = v;
            if (!voiceOn())
            {
                // From silence: the voice starts clean, nothing ramps from an old note.
                clearVoice();
                velGain_ = velTarget_;
                accLevel_ = accented_ ? 1.0f + kAccentLevel * smV_[sAccent] : 1.0f;
            }
            gate_ = true;
            ampEnv_.gate(0, true);
            fEnv_.gate(0, true);
            if (accented_) accPulse_ = 1.0f;
        }
    }

    bool voiceOn() const { return gate_ || !ampEnv_.idle(0); }

    void clearVoice()
    {
        for (an::Osc<float>* o : {&osc1_, &osc2_, &osc3_})
        {
            const float ph = o->phase(0);
            o->reset();
            o->setPhase(0, ph);
        }
        ladder_.reset();
        svf_.reset();
        scream_.reset();
        os_.reset();
        fbHp_.reset();
        fbIn_ = 0.0f;
        gate_ = false;
    }

    // ------------------------------------------------------------------------------- control tick

    // Steps everything that moves slower than audio, and sets the per-sample ramps for the next
    // kTick samples.
    void tick()
    {
        const float a = smoothA_;
        for (int k = 0; k < kNumSm; ++k) smV_[k] += a * (smT_[k] - smV_[k]);
        bend_ += a * (bendTarget_ - bend_);
        wheel_ += a * (wheelTarget_ - wheel_);
        velGain_ += velA_ * (velTarget_ - velGain_);
        accLevel_ += velA_ * ((accented_ ? 1.0f + kAccentLevel * smV_[sAccent] : 1.0f) - accLevel_);
        syncGate_.tick();
        o3Gate_.tick();
        for (int m = 0; m < kNumModels; ++m)
        {
            const float t = m == model_ ? 1.0f : 0.0f;
            if (modelW_[m] == 0.0f && t > 0.0f)
            {
                // A model coming back starts from rest, not from what it held last time.
                if (m == kLadder) ladder_.reset();
                else if (m == kSvf) svf_.reset();
                else scream_.reset();
            }
            modelW_[m] = t > modelW_[m] ? std::min(t, modelW_[m] + modelStep_) : std::max(t, modelW_[m] - modelStep_);
        }

        // The fade of a program change or All Sound Off; at its end the voice stops, and a key
        // pressed during it starts now. The tick the fade ends in still ramps the gain to 0:
        // the cleared envelope ramps down across that same tick, and a gain ramping back up
        // against it would let a 16-sample bump through.
        float kill = 1.0f;
        if (killing_)
        {
            killGain_ -= killStep_;
            const float k = std::max(killGain_, 0.0f);
            kill = k * k * (3.0f - 2.0f * k);          // smoothstep: no corner where the fade starts
            if (killGain_ <= 0.0f)
            {
                killGain_ = 1.0f;
                killing_ = false;
                gate_ = false;
                ampEnv_.clear(0);
                vca_ = 0.0f;
                fEnv_.clear(0);
                if (snapPending_) { snapAll(false); snapPending_ = false; }
                const int s = sounding();
                if (s >= 0) play(held_[s].note, held_[s].vel, true, false);
            }
        }

        pitch_ += glideA_ * (target_ - pitch_);
        const float fe = fEnv_.next();
        const float env = ampEnv_.next();
        vca_ = ampEnv_.idle(0) ? 0.0f : vca_ + vcaA_ * (env - vca_);
        const float ae = vca_;
        accPulse_ *= accDecay_;
        accSweep_ += accRise_ * (accPulse_ - accSweep_);

        const float lfo = lfo_.step(lfoShape_, lfoHz_ * invTickHz_, lfoA_);
        const float vib = vibLfo_.step(Lfo::Sine, kVibratoHz * invTickHz_, 1.0f);
        const float wob = smV_[sWobble] > 0.0f ? wobble_.step(wobHz_, invTickHz_) * smV_[sWobble] : 0.0f;
        const float dr = smV_[sDrift];
        float drift[3];
        for (int o = 0; o < 3; ++o) drift[o] = drift_[o].next() * dr;
        const float dCut = driftCut_.next() * dr;

        // Pitch, in semitones from MIDI 69. Osc 3 with Key off stays on C4 and its own tuning.
        const float common = smV_[sLfoPitch] * lfo + smV_[sWheelVib] * wheel_ * vib + bend_ * bendRange_;
        const float det = smV_[sDetune];
        const int o3mode = o3Gate_.applied;
        const bool lo = (o3mode & 1) != 0, key3 = (o3mode & 2) != 0;
        float semis[3];
        semis[0] = pitch_ + smV_[sSemis1] + common + wob + drift[0] * kDriftCents * 0.01f;
        // Env>Pitch 2: the filter envelope sweeps Osc 2 alone, so a synced Osc 2 sweeps its
        // timbre against Osc 1 (the sync sweep), and Osc 2 on its own makes a zap or a drum.
        semis[1] = pitch_ + smV_[sSemis2] + det + common + wob + drift[1] * kDriftCents * 0.01f + smV_[sEnvPitch2] * fe;
        semis[2] = (key3 ? pitch_ + common : 60.0f) + smV_[sSemis3] - det + wob + drift[2] * kDriftCents * 0.01f -
                   (lo ? 12.0f * kLoOct : 0.0f);
        const float incScale = 440.0f * invSr2_;
        for (int o = 0; o < 3; ++o) rt_[rInc1 + o] = incScale * an::fastExp2((semis[o] - 69.0f) * (1.0f / 12.0f));

        const float pwMod = smV_[sLfoPw] * lfo;
        for (int o = 0; o < 3; ++o)
        {
            rt_[rWave1 + o] = smV_[sWave1 + o];
            rt_[rPw1 + o] = clampf(smV_[sPw1 + o] + pwMod + drift[o] * kDriftPw, 0.03f, 0.97f);
        }
        rt_[rLevel1] = smV_[sLevel1];
        rt_[rLevel2] = smV_[sLevel2] * syncGate_.g;
        rt_[rLevel3] = smV_[sLevel3] * o3Gate_.g;

        // Cutoff, in octaves (log2 Hz).
        const float velScale = 1.0f - smV_[sVelFilter] * (1.0f - vel_);
        const float logCut = smV_[sCut] + smV_[sKeyTrack] * (pitch_ - 60.0f) * (1.0f / 12.0f) +
                             smV_[sEnvAmt] * velScale * fe + kAccentOct * smV_[sAccent] * accSweep_ +
                             smV_[sLfoCut] * lfo + smV_[sWheelCut] * wheel_ + kDriftOct * dCut;
        rt_[rCut] = clampf(logCut, 3.0f, 15.5f);
        vizLogCut_ = rt_[rCut];
        rt_[rRes] = smV_[sRes];
        rt_[rDrive] = smV_[sDrive];
        // The VCA in two parts: the envelope inside the feedback loop, so the loop dies with the
        // note and its gain is Feedback x 0.95 x the envelope whatever the velocity; velocity,
        // accent, the feedback make-up and the kill fade after it, on the way out.
        rt_[rAmp] = ae;
        rt_[rGain] = velGain_ * accLevel_ * kill / (1.0f + kFbMakeup * smV_[sFeedback]);
        rt_[rFb] = kFbMax * smV_[sFeedback] / passband(smV_[sDrive]);
        rt_[rNoise] = smV_[sNoise];
        rt_[rPink] = smV_[sPink];
        rt_[rO3Pitch] = smV_[sO3Pitch] * o3Gate_.g;
        rt_[rO3Cut] = smV_[sO3Cut] * o3Gate_.g;
        rt_[rO3Wave] = smV_[sO3Wave] * o3Gate_.g;
        rt_[rFm] = smV_[sFm] * o3Gate_.g;
        for (int m = 0; m < kNumModels; ++m) rt_[rModel0 + m] = modelW_[m];

        // Sounding: the VCA is open at either end of this tick. From silence the voice
        // starts clean (clearVoice ran at the note on).
        const bool was = audible_;
        audible_ = rv_[rAmp] > 0.0f || rt_[rAmp] > 0.0f;
        if (!was && !audible_) { std::memcpy(rv_, rt_, sizeof rv_); for (float& d : rd_) d = 0.0f; return; }
        constexpr float inv = 1.0f / (float)kTick;
        for (int k = 0; k < kNumRamps; ++k) rd_[k] = (rt_[k] - rv_[k]) * inv;
    }

    // ------------------------------------------------------------------------------- audio

    void render(float* out, int from, int to)
    {
        while (from < to)
        {
            if (tickLeft_ == 0)
            {
                tick();
                tickLeft_ = kTick;
            }
            const int n = std::min(tickLeft_, to - from);
            if (audible_) renderVoice(out + from, n);
            else for (int k = 0; k < kNumRamps; ++k) rv_[k] += rd_[k] * (float)n;
            tickLeft_ -= n;
            from += n;
            // A ramp ends exactly on its target (sixteen float steps rarely land on it), so a
            // value that holds still gives the next tick a step of exactly 0.
            if (tickLeft_ == 0) std::memcpy(rv_, rt_, sizeof rv_);
        }
    }

    // A tick in which nothing ramps (a held note on a still patch) runs the loop with every
    // value constant, so the compiler takes the filter's coefficients out of it.
    void renderVoice(float* out, int n)
    {
        bool moving = false;
        for (int k = 0; k < kNumRamps; ++k) moving |= rd_[k] != 0.0f;
        if (moving) renderVoiceT<true>(out, n);
        else renderVoiceT<false>(out, n);
    }

    template <bool kMoving>
    void renderVoiceT(float* out, int n)
    {
        float v[kNumRamps], d[kNumRamps];
        std::memcpy(v, rv_, sizeof v);
        std::memcpy(d, rd_, sizeof d);
        const bool sync = syncGate_.applied == 1;
        const bool run1 = sync || v[rLevel1] > 0.0f || d[rLevel1] != 0.0f;
        const bool run2 = v[rLevel2] > 0.0f || d[rLevel2] != 0.0f;
        const bool pitchMod = v[rO3Pitch] > 0.0f || d[rO3Pitch] != 0.0f;
        const bool cutMod = v[rO3Cut] != 0.0f || d[rO3Cut] != 0.0f;
        const bool waveMod = v[rO3Wave] > 0.0f || d[rO3Wave] != 0.0f;
        const bool fmMod = v[rFm] > 0.0f || d[rFm] != 0.0f;
        const bool run3 = v[rLevel3] > 0.0f || d[rLevel3] != 0.0f || pitchMod || cutMod || waveMod || fmMod;
        const bool noise = v[rNoise] > 0.0f || d[rNoise] != 0.0f;
        const bool fb = v[rFb] > 0.0f || d[rFb] != 0.0f;
        const bool useL = v[rModel0] > 0.0f || d[rModel0] != 0.0f;
        const bool useS = v[rModel1] > 0.0f || d[rModel1] != 0.0f;
        const bool useC = v[rModel2] > 0.0f || d[rModel2] != 0.0f;
        float fbIn = fbIn_;
        an::Mix<float> m1, m2, m3;
        for (int i = 0; i < n; ++i)
        {
            if (kMoving)
                for (int k = 0; k < kNumRamps; ++k) v[k] += d[k];
            float nz = 0.0f;
            if (noise)
            {
                const float w = noise_.white(), p = noise_.pink(w);
                nz = v[rNoise] * (w + v[rPink] * (p - w));
            }
            const float g3 = run3 ? waveUnit(v[rWave3], m3) * v[rLevel3] : 0.0f;
            if (!waveMod)
            {
                if (run1) waveMix(v[rWave1], v[rLevel1], m1);
                if (run2) waveMix(v[rWave2], v[rLevel2], m2);
            }
            const float cutHz = cutMod ? 0.0f : an::fastExp2(v[rCut]);
            float modHz = cutHz;
            float y2[2], pitchE = 1.0f;
            for (int k = 0; k < 2; ++k)
            {
                // Osc 3 runs at 2x, and FM 3>1 with it; its pitch, wave and cutoff routings
                // follow it once per output sample (44.1 kHz, the first of the two): the
                // filter's coefficients then serve both samples, which keeps the worst case in
                // budget.
                const float o3 = run3 ? osc3_.next(v[rInc3], v[rPw3], m3) : 0.0f;
                if (k == 0)
                {
                    if (pitchMod) pitchE = an::fastExp2(v[rO3Pitch] * o3);
                    if (waveMod)
                    {
                        const float wm = v[rO3Wave] * o3;
                        if (run1) waveMix(clampf(v[rWave1] + wm, 0.0f, 3.0f), v[rLevel1], m1);
                        if (run2) waveMix(clampf(v[rWave2] + wm, 0.0f, 3.0f), v[rLevel2], m2);
                    }
                    if (cutMod) modHz = an::fastExp2(v[rCut] + v[rO3Cut] * o3);
                }
                float i1 = v[rInc1] * pitchE, i2 = v[rInc2] * pitchE;
                if (fmMod) i1 *= 1.0f + v[rFm] * o3;
                float x = nz + fbIn + g3 * o3;
                if (run1) x += osc1_.next(i1, v[rPw1], m1);
                if (run2) x += sync ? osc2_.next(i2, v[rPw2], m2, osc1_) : osc2_.next(i2, v[rPw2], m2);
                const float hz = cutMod ? modHz : cutHz;
                float y = 0.0f;
                if (useL) y += v[rModel0] * ladder_.process(x, hz, v[rRes], v[rDrive]).lp24;
                if (useS) y += v[rModel1] * svf_.process(x, hz, v[rRes], v[rDrive]).lp;
                if (useC) y += v[rModel2] * scream_.process(x, hz, v[rRes], v[rDrive]).lp;
                y *= v[rAmp];
                // The feedback loop: the output back into the mixer one sample later, through
                // a 20 Hz high pass (no DC can latch) and a soft clip to +-2 (no setting runs
                // away). The clip is the core's cubic knee, not tanh: it sits on the filter's
                // sample-to-sample path, where tanh's divide cost a sixth of the worst case.
                if (fb) fbIn = v[rFb] * an::knee(fbHp_.process(y), 2.0f);
                y2[k] = y;
            }
            // The gain goes in before the downsampler, as the VCA does: applied after it, a
            // gain coming back up after a fade would let the downsampler's last 15 samples of
            // the old note through.
            const float g = kVoiceGain * v[rGain];
            out[i] = os_.down(g * y2[0], g * y2[1]);
        }
        fbIn_ = fb ? fbIn : 0.0f;
        std::memcpy(rv_, v, sizeof v);
    }

    // ------------------------------------------------------------------------------- programs

    void addPrograms();

    // A program is Init (the defaults) with the named values changed: a row lists only what
    // differs, so it cannot be the wrong length. It ends before the Viz values (the plugin
    // writes them) and the Dice and Dice Mode (the player's): setProgram leaves those alone.
    void program(const char* name, std::initializer_list<std::pair<int, float>> values)
    {
        std::vector<float> row((size_t)kVizLevel);
        for (int i = 0; i < kVizLevel; ++i) row[(size_t)i] = param(i).def;
        for (const auto& v : values)
            if (v.first >= 0 && v.first < kVizLevel) row[(size_t)v.first] = v.second;
            else mpc::log("Ember: program %s sets parameter %d, which is not a panel value", name, v.first);
        addProgram(name, std::move(row));
    }

    // ------------------------------------------------------------------------------- dice

    void setupDice();

    // A press of Dice (audio thread): roll, then keep the pitch modulation musical.
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = std::min(std::max(getInt(kDiceMode), 0), (int)peacock::kNumDiceModes - 1);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        clampRoll();
    }
    void clampRoll();

    // ------------------------------------------------------------------------------- state

    struct Held { int note, vel; };
    static constexpr int kMaxHeld = 16;

    float sr_ = 44100.0f, invSr2_ = 1.0f / 88200.0f, tickHz_ = 2756.25f, invTickHz_ = 1.0f / 2756.25f;
    float smoothA_ = 0.1f, velA_ = 0.2f, lfoA_ = 0.2f, modelStep_ = 0.02f, killStep_ = 0.05f;
    float accDecay_ = 0.99f, accRise_ = 0.01f, vcaA_ = 0.3f, vca_ = 0.0f;
    std::atomic<bool> dirty_{true};
    float smT_[kNumSm] = {}, smV_[kNumSm] = {};
    float rv_[kNumRamps] = {}, rd_[kNumRamps] = {}, rt_[kNumRamps] = {};
    int tickLeft_ = 0;
    bool audible_ = false, snapPending_ = false;
    float envKey_[8] = {-1.0f};
    float glideKey_ = -1.0f, glideA_ = 1.0f;

    int model_ = kLadder;
    float modelW_[kNumModels] = {1.0f, 0.0f, 0.0f};
    SwitchGate syncGate_, o3Gate_;
    float wobHz_ = 0.5f;
    int accentVel_ = 100, priority_ = kLast, lfoShape_ = 0;
    bool legato_ = false, glideAuto_ = false, lfoSync_ = false;
    float lfoRate_ = 5.0f, lfoBeats_ = 0.5f, lfoHz_ = 5.0f;
    float bendRange_ = 2.0f, bend_ = 0.0f, bendTarget_ = 0.0f, wheel_ = 0.0f, wheelTarget_ = 0.0f;
    float outGain_ = 1.0f, outTarget_ = 1.0f;

    // The voice.
    Held held_[kMaxHeld] = {};
    int numHeld_ = 0;
    bool gate_ = false, pedal_ = false, pedalHold_ = false, killing_ = false, hasPitch_ = false, accented_ = false;
    float pitch_ = 60.0f, target_ = 60.0f, vel_ = 1.0f, velGain_ = 1.0f, velTarget_ = 1.0f, accLevel_ = 1.0f;
    float killGain_ = 1.0f, accPulse_ = 0.0f, accSweep_ = 0.0f;
    an::Env<float> ampEnv_, fEnv_;
    an::Osc<float> osc1_, osc2_, osc3_;
    an::Ladder<float> ladder_;
    an::Svf<float> svf_;
    an::Scream<float> scream_;
    an::HighPass<float> fbHp_;
    an::Oversampler2x<float> os_;
    an::Drift<float> drift_[3], driftCut_;
    Wobble wobble_;
    Lfo lfo_, vibLfo_;
    Noise noise_;
    float fbIn_ = 0.0f, vizLogCut_ = 10.6f;

    float dcR_ = 0.9993f, dcIn_ = 0.0f, dcOut_ = 0.0f;
    float limGain_ = 1.0f, limAtk_ = 0.1f, limRel_ = 1.0e-4f;
    peacock::Dice dice_;
    uint32_t frames_ = 0;
    peacock::VizValue vizLevel_, vizHeat_, vizCut_, vizOsc_[3];
};

// ----------------------------------------------------------------------------------- dice

// What the Dice may roll and over what range (shared/peacock/dice.h). Sound: the oscillators,
// the mixer, the filter and both envelopes. Motion: the LFO and its depths, Osc 3's routings,
// Drift, Detune, Wobble and Glide. Never: Output, Priority, Legato, Glide Auto, Bend, the wheel,
// Accent Vel, the viz values and the dice's own two controls.
void Ember::setupDice()
{
    using namespace peacock;
    Dice& d = dice_;
    d.reserve(kNumParams);
    const float oct[3][6] = {{k16, k16, k8, k8, k8, k32}, {k16, k8, k8, k4, k32, k16}, {k16, k8, k4, k32, k8, k2}};
    for (int o = 0; o < 3; ++o)
    {
        const int b = kWave1 + o * kOscBlock;
        d.lin(b + kWave, kDiceSound, 0, 100).rest(o == 2 ? kTri : kSaw, 0.35f);   // a knob: Nudge turns it
        d.pick(b + kOct, kDiceSound, {oct[o][0], oct[o][1], oct[o][2], oct[o][3], oct[o][4], oct[o][5]});
        if (o == 1) d.pick(b + kSemi, kDiceSound, {0, 0, 0, 0, 7, 12, -12, 5, -5});
        if (o == 2) d.pick(b + kSemi, kDiceSound, {0, 0, 0, 7, 12, -12, -5});
        d.lin(b + kFine, kDiceSound, o == 0 ? -5 : -15, o == 0 ? 5 : 15).rest(0, 0.5f);
        d.lin(b + kPw, kDiceSound, 15, 85).rest(50, 0.4f);
        if (o == 0) d.lin(b + kLevel, kDiceSound, 55, 90);
        else d.lin(b + kLevel, kDiceSound, 20, 80).rest(0, o == 1 ? 0.3f : 0.55f);
    }
    d.pick(kSync, kDiceSound, {0, 0, 0, 1});
    d.lin(kEnvPitch2, kDiceSound, -12, 36).rest(0, 0.7f);
    d.lin(kFm31, kDiceSound, 5, 60).rest(0, 0.75f);
    d.pick(kO3Lo, kDiceSound, {0, 0, 0, 0, 1});
    d.pick(kO3Key, kDiceSound, {1, 1, 1, 0});
    d.lin(kNoise, kDiceSound, 2, 30).rest(0, 0.65f);
    d.pick(kNoiseColor, kDiceSound, {kWhite, kPink});
    d.lin(kFeedback, kDiceSound, 5, 70).rest(0, 0.5f);
    d.pick(kFilter, kDiceSound, {kLadder, kLadder, kSvf, kScream});
    d.log(kCutoff, kDiceSound, 150, 8000);
    d.lin(kResonance, kDiceSound, 0, 75);
    d.lin(kDrive, kDiceSound, 0, 60);
    d.lin(kEnvAmt, kDiceSound, -30, 80);
    d.lin(kKeyTrack, kDiceSound, 0, 100);
    d.lin(kVelFilter, kDiceSound, 0, 60);
    d.log(kFAttack, kDiceSound, 0.5f, 300);
    d.log(kFDecay, kDiceSound, 60, 2500);
    d.lin(kFSustain, kDiceSound, 0, 70);
    d.log(kFRelease, kDiceSound, 50, 2000);
    d.log(kAttack, kDiceSound, 0.5f, 400);
    d.log(kDecay, kDiceSound, 80, 4000);
    d.lin(kSustain, kDiceSound, 0, 100);
    d.log(kRelease, kDiceSound, 30, 2500);
    d.lin(kVelSens, kDiceSound, 10, 70);
    d.lin(kAccent, kDiceSound, 20, 80).rest(0, 0.5f);

    d.lin(kO3Pitch, kDiceMotion, 0.1f, 5).rest(0, 0.7f);
    d.lin(kO3Cut, kDiceMotion, -60, 60).rest(0, 0.6f);
    d.lin(kO3Wave, kDiceMotion, 10, 60).rest(0, 0.7f);
    d.lin(kDrift, kDiceMotion, 0, 60);
    d.lin(kDetune, kDiceMotion, 1, 20).rest(0, 0.3f);
    d.lin(kWobble, kDiceMotion, 5, 40).rest(0, 0.6f);
    d.log(kWobRate, kDiceMotion, 0.1f, 3);
    d.lin(kGlide, kDiceMotion, 10, 300).rest(0, 0.6f);
    d.pick(kLfoSync, kDiceMotion, {0, 0, 1});
    d.log(kLfoRate, kDiceMotion, 0.1f, 10);
    d.pick(kLfoDiv, kDiceMotion, {mpc::dsp::kDivisionSixteenth, mpc::dsp::kDivisionEighth, 9, mpc::dsp::kDivisionQuarter,
                                  mpc::dsp::kDivisionHalf, mpc::dsp::kDivisionBar, 16});
    d.pick(kLfoShape, kDiceMotion, {Lfo::Sine, Lfo::Sine, Lfo::Triangle, Lfo::Saw, Lfo::Square, Lfo::SampleHold, Lfo::Drift, Lfo::Drift});
    d.lin(kLfoPitch, kDiceMotion, 0.05f, 1).rest(0, 0.75f);
    d.lin(kLfoCut, kDiceMotion, -60, 60).rest(0, 0.4f);
    d.lin(kLfoPw, kDiceMotion, 10, 60).rest(0, 0.5f);
}

// After a roll: keep the pitch modulation musical. Osc 3 at audio rate moves the pitch by a
// semitone at most (more is a clang, the FM knob's job), at LFO range by five; a sub-audio
// Osc 3 is a modulator, so a roll that drops it to Lo also takes it out of the mixer.
void Ember::clampRoll()
{
    // Each fix-up touches only what the mode rolled: Osc3>Pitch is Motion, Level 3 is Sound.
    const bool lo = getBool(kO3Lo);
    const float lim = lo ? 5.0f : 1.0f;
    const int mode = getInt(kDiceMode);
    if (mode != peacock::kDiceSoundOnly && get(kO3Pitch) > lim) { set(kO3Pitch, lim); dice_.mark(kO3Pitch); }
    if (lo && get(kLevel3) > 0.0f && (mode == peacock::kDiceAll || mode == peacock::kDiceSoundOnly))
    {
        set(kLevel3, 0.0f);
        dice_.mark(kLevel3);
    }
}

#include "ember_programs.h"

MPC_PLUGIN_ENTRY(Ember)
