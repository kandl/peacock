// Loom - a sampler for the MPC that weaves one sample into sound through three engines, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Signal flow per voice (one voice per held note, 8 voices):
//
//   the engine (Engines.h): Tape, Smear or Mosaic, reading the source at the voice's speed
//     (note - root + Transpose + Tune + Bend + Glide + Drift + LFO>Pitch)
//     -> on an engine change the old engine fades out while the new one fades in (40 ms)
//     -> SVF, LP/BP/HP crossfaded, cutoff + Env Amt x envelope + LFO>Cutoff x LFO
//     -> amp ADSR x velocity
//   voices summed -> Output gain -> safety soft clip above -2 dBFS -> out
//
// Data shapes (each piece of state has one owner):
//   SourceBank (SourceBank.h)  immutable after the constructor, shared by every instance: per
//                              factory source three int16 levels (1, 1/2, 1/4 rate) that loop
//                              seamlessly, its waveform peaks and Mosaic's analysis.
//   file_                      the File source: a WAV opened with the browser (Browser.h), built
//                              on the loader thread and taken at block start. The one it replaces
//                              drains: the voices finish on it, then it goes back to the loader to
//                              be freed (draining_). The audio thread never frees a source.
//   bank_, retired_            Smear's frozen spectral loops of the region (Smear.h), rendered by
//                              weaver_ on the loader thread. A new bank replaces the one playing
//                              at block start; the old one is retired until no grain reads it.
//                              While the bank for the source and region selected is missing,
//                              Status says "Weaving" and Smear plays the old bank (or, before
//                              the first, grains of the source itself).
//   Region                     Start, End, Loop Start and Loop End (each gliding 30 ms to its
//                              knob) turned into lo <= loopLo <= loopHi <= hi, fractions of the
//                              source, once per chunk (Engines.h; Plume's rules).
//   Voice                      one held or releasing note: the state of all three engines (two
//                              play at once only during an engine change), the ADSR, the stereo
//                              SVF, the glided pitch, its Drift wander and Phase factor, and the
//                              position the picture shows.
//   peacock::Voices<8>         which note owns which voice in Poly, sustain pedal, and which voice
//                              gives way (Steal, default Released: a held key is never cut). A
//                              stolen voice crossfades its engine to the new note and its
//                              envelope retriggers from where it is. Poly 2 does the same when a
//                              key already sounding is struck again, so a repeated note takes over
//                              its own voice instead of stacking (Glass, Mirage, Orbit, Strata).
//                              Mono and Legato play voice 0 from a stack of held keys (last note
//                              priority), as Strata.
//   dice_                      the Dice button's rules (setupDice). A roll moves the shared rules
//                              and the block of the engine playing; keepFilter pulls back a filter
//                              that would sweep into near silence.
//
// Programs are prefixes of the parameter list ending before the Viz parameters, so they set the
// engine, the source and the region, and never reach the browser, Steal, Dice or Dice Mode.
// Program 0, Init, is the defaults.
//
// Rendering runs in chunks of at most 32 samples (also split at MIDI events): per chunk the LFO
// steps once, each voice works out its speed and its engines render the chunk, then the filter
// (coefficients every 16 samples) and the envelope run per sample. No transcendental call runs
// per sample.

#include "mpc_plugin.h"
#include "dsp/adsr.h"
#include "dsp/math.h"
#include "dsp/midi_cc.h"
#include "dsp/smoother.h"
#include "dsp/tempo.h"

#include "Browser.h"
#include "Engines.h"
#include "LoomDsp.h"
#include "Smear.h"
#include "SourceBank.h"
#include "../../../shared/peacock/desktop.h"
#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/voices.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

using namespace mpc::dsp;

namespace {

enum Params
{
    kOutput = 0, kEngine, kSource,
    kPhase, kWear, kAge, kOverdub, kWow, kFlutter, kReverse,   // Tape
    kStretch, kScan, kBlur, kShimmer,                          // Smear
    kMatch, kFragment, kSlice, kShuffle, kWander,              // Mosaic
    kTranspose, kTune, kKeyTrack, kDrift, kWidth,
    kCutoff, kResonance, kFilterMode, kEnvAmt,
    kAttack, kDecay, kSustain, kRelease, kVelSens,
    kVoiceMode, kGlide, kBendRange,
    kLfoSync, kLfoRate, kLfoDiv, kLfoShape, kLfoPitch, kLfoCutoff, kLfoPos,
    kStart, kEnd, kLoopStart, kLoopEnd,
    kVizPos, kVizLevel, kVizEngine, kVizVoice1,
    // The sample browser (Browser.h), as Plume: Browse picks an entry, Open and Back act when set
    // to On (Loom puts them back to Off), the rest are read-only text and the waveform.
    kBrowse = kVizVoice1 + 8, kOpen, kBack, kRow1,
    kFile = kRow1 + 7, kStatus, kWave1,
    kFolder = kWave1 + loom::kWavePoints,
    kSteal, kDice, kDiceMode,
    kNumParams
};
static_assert(kVizPos == 47 && kBrowse == 58 && kFolder == 102 && kNumParams == 106, "DESIGN.md order");
constexpr int kNumRows = kFile - kRow1;   // Row 4 is the entry under the cursor
enum FilterMode { kLowPass = 0, kBandPass, kHighPass };
enum VoiceMode { kPoly = 0, kMono, kLegato, kPoly2 };

constexpr int kNumVoices = 8;
constexpr int kChunk = loom::kChunk;
constexpr int kFilterInterval = 16;     // samples between filter coefficient updates
constexpr int kStack = 16;               // held keys Mono and Legato remember
constexpr int kRetired = 4;              // smear banks waiting for their grains to end
constexpr float kVoiceGain = 0.5f;       // a 4-note chord of a typical source: about -18 dBFS RMS
constexpr float kKillMs = 8.0f;          // all-sound-off, reset and cut-voice fade
constexpr float kSustainGlideMs = 20.0f; // a held note follows a Sustain jump over this long, per 100 %
constexpr float kEngineFadeMs = 40.0f;   // an engine change crossfades over this long
constexpr float kDriftSemis = 0.35f;     // Drift 100 %: each voice wanders +-35 cents
constexpr float kPhaseSpread = 0.25f;    // Phase 100 %: loops up to 25 % longer or shorter
constexpr double kMinRegionSamples = 256.0;
constexpr double kMinLoopSamples = 512.0;
constexpr float kScreenHz = 30.0f;       // browser parameters are reported to the host at most this often
constexpr int kReportsPerTick = 16;      // and at most this many per report (a new waveform takes 2 ticks)
// Where a rolled filter may sweep (Hz), per FilterMode: Plume's bands, measured on the same
// eight sources (a low pass under 1.2 kHz dulls Breath, a band pass above 1.2 kHz or a high
// pass above 300 Hz guts Mallets and Glass).
constexpr float kDiceBand[3][2] = {{1200.0f, 1.0e6f}, {400.0f, 1200.0f}, {40.0f, 300.0f}};
constexpr float kDiceCutoff[2] = {400.0f, 18000.0f};

struct Voice
{
    loom::TapeVoice tape;
    loom::SmearVoice smear;
    loom::MosaicVoice mosaic;
    float eu[loom::kNumEngines] = {0.0f, 0.0f, 0.0f};      // each engine's fade, 0..1 (gain: quarter sine)
    float eStep[loom::kNumEngines] = {0.0f, 0.0f, 0.0f};   // per sample; 0 with eu at 0: not playing
    ADSR env;
    loom::StereoSvf filter;
    int note = 60;
    float pitch = 60.0f, target = 60.0f;   // glided note, semitones
    float vel = 1.0f;
    float velTarget = 1.0f, velGain = 1.0f, cutOct = 0.0f, sustain = 1.0f;
    bool killing = false;
    float fade = 1.0f, fadeStep = 0.0f;    // the kill fade: gain smoothstep(fade), fade moving by fadeStep a sample
    float phaseD = 0.0f;                   // -1..1: this note's loop is (1 + Phase x 25 % x phaseD) long
    float pan = 0.0f;                      // -1..1 before Width
    loom::Wander drift;
    uint32_t rng = 1;
    float shown = 0.0f;                    // play position, 0..1 of the source
    float baseShown = 1.0e9f, ratioShown = 0.0f, nominal = 1.0f;   // the speed without Drift and LFO, cached

    bool plays(int e) const { return eu[e] > 0.0f || eStep[e] > 0.0f; }
};

inline uint32_t mix32(uint32_t a, uint32_t b)
{
    uint32_t h = a * 0x9E3779B1u ^ (b * 0x85EBCA77u + 0x165667B1u);
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h ? h : 1u;
}

} // namespace

class Loom : public mpc::Plugin, public peacock::DesktopHooks
{
public:
    Loom() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        std::vector<std::string> sources;
        for (int i = 0; i < loom::kNumFactory; ++i) sources.push_back(loom::factoryNames()[i]);
        sources.push_back("File");

        // The defaults are Init: Tape, Aurora as recorded, the whole source as one plain loop.
        addParam(floatParam("out",    "Output",     -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(choiceParam("eng",   "Engine",     {"Tape", "Smear", "Mosaic"}, loom::kTape));
        addParam(choiceParam("src",   "Source",     sources, 0));
        addParam(floatParam("phase",  "Phase",      0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("wear",   "Wear",       0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("age",    "Age",        0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("odub",   "Overdub",    0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("wow",    "Wow",        0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("flut",   "Flutter",    0.0f, 100.0f, 0.0f, "%", 0));
        addParam(boolParam ("rev",    "Reverse",    false));
        addParam(logParam  ("strch",  "Stretch",    2.0f, 100.0f, 10.0f, "x", 1));
        addParam(floatParam("scan",   "Scan",       0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("blur",   "Blur",       0.0f, 100.0f, 20.0f, "%", 0));
        addParam(floatParam("shim",   "Shimmer",    0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("match",  "Match",      0.0f, 100.0f, 25.0f, "%", 0));
        addParam(logParam  ("frag",   "Fragment",   20.0f, 1000.0f, 120.0f, "ms", 0));
        addParam(choiceParam("slice", "Slice",      {"Grid", "Onset"}, loom::kSliceOnset));
        addParam(floatParam("shuf",   "Shuffle",    0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("wandr",  "Wander",     0.0f, 100.0f, 0.0f, "%", 0));
        addParam(intParam  ("trans",  "Transpose",  -24, 24, 0, "st"));
        addParam(floatParam("tune",   "Tune",       -100.0f, 100.0f, 0.0f, "ct", 0));
        addParam(boolParam ("ktrk",   "Key Track",  true));
        addParam(floatParam("drift",  "Drift",      0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("width",  "Width",      0.0f, 100.0f, 50.0f, "%", 0));
        addParam(logParam  ("cut",    "Cutoff",     40.0f, 18000.0f, 18000.0f, "Hz", 0));
        addParam(floatParam("res",    "Resonance",  0.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("fmode", "Filter",     {"LP", "BP", "HP"}, kLowPass));
        addParam(floatParam("fenv",   "Env Amt",    -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam  ("atk",    "Attack",     1.0f, 10000.0f, 5.0f, "ms", 0));
        addParam(logParam  ("dec",    "Decay",      5.0f, 10000.0f, 1000.0f, "ms", 0));
        addParam(floatParam("sus",    "Sustain",    0.0f, 100.0f, 100.0f, "%", 0));
        addParam(logParam  ("rel",    "Release",    5.0f, 20000.0f, 300.0f, "ms", 0));
        addParam(floatParam("vel",    "Vel Sens",   0.0f, 100.0f, 60.0f, "%", 0));
        addParam(choiceParam("vmode", "Mode",       {"Poly", "Mono", "Legato", "Poly 2"}, kPoly));
        addParam(floatParam("glide",  "Glide",      0.0f, 2000.0f, 0.0f, "ms", 0, 0.4f));
        addParam(intParam  ("bend",   "Bend",       0, 12, 2, "st"));
        addParam(boolParam ("lsync",  "LFO Sync",   false));
        addParam(logParam  ("lrate",  "LFO Rate",   0.02f, 20.0f, 1.0f, "Hz", 2));
        addParam(choiceParam("ldiv",  "LFO Div",    divisionNames(), kDivisionQuarter));
        addParam(choiceParam("lshape","LFO Shape",  {"Sine", "Triangle", "Saw", "Square", "S&H", "Drift"}, 0));
        addParam(floatParam("l2pit",  "LFO>Pitch",  -12.0f, 12.0f, 0.0f, "st", 2));
        addParam(floatParam("l2cut",  "LFO>Cutoff", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("l2pos",  "LFO>Pos",    -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("start",  "Start",      0.0f, 100.0f, 0.0f, "%", 1));
        addParam(floatParam("end",    "End",        0.0f, 100.0f, 100.0f, "%", 1));
        addParam(floatParam("lstart", "Loop Start", 0.0f, 100.0f, 0.0f, "%", 1));
        addParam(floatParam("lend",   "Loop End",   0.0f, 100.0f, 100.0f, "%", 1));
        addParam(peacock::vizParam("vpos", "Viz Pos"));
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(peacock::vizParam("veng", "Viz Engine"));
        for (int k = 1; k <= kNumVoices; ++k)
            addParam(peacock::vizParam(("vv" + std::to_string(k)).c_str(), ("Viz Voice " + std::to_string(k)).c_str()));
        addParam(floatParam("brws",   "Browse",     0.0f, 1.0f, 0.0f, "", 3));
        addParam(boolParam ("open",   "Open",       false));
        addParam(boolParam ("back",   "Back",       false));
        for (int r = 1; r <= kNumRows; ++r)
            addParam(peacock::vizParam(("row" + std::to_string(r)).c_str(), ("Row " + std::to_string(r)).c_str()));
        addParam(peacock::vizParam("file", "File"));
        addParam(peacock::vizParam("stat", "Status"));
        for (int k = 1; k <= loom::kWavePoints; ++k)
            addParam(peacock::vizParam(("wav" + std::to_string(k)).c_str(), ("Wave " + std::to_string(k)).c_str()));
        addParam(peacock::vizParam("fold", "Folder"));
        addParam(choiceParam("steal", "Steal",      peacock::stealLabels(), peacock::kStealReleased));
        addParam(boolParam  ("dice",  "Dice",       false));
        addParam(choiceParam("dmode", "Dice Mode",  peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Loom: parameter count mismatch (%d vs %d)", numParams(), (int)kNumParams);

        addPrograms();
        setupDice();
        qs_.build();
        bank_ = loom::acquireSourceBank();
        overdub_.assign((size_t)kNumVoices << loom::TapeVoice::kOverdubBits, 0);
        for (int i = 0; i < kNumVoices; ++i) voices_[i].tape.buf = overdub_.data() + ((size_t)i << loom::TapeVoice::kOverdubBits);
        browser_.setWorker(&weaver_);
    }

    ~Loom() override
    {
        browser_.stop();
        delete file_;
        delete draining_;
        delete smear_;
        for (loom::SmearBank* b : retired_) delete b;
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        browser_.start();
        sr_ = (float)sampleRate;
        for (Voice& v : voices_) v.env.setSampleRate(sampleRate);
        cutoffTable_.prepare(sr_);
        rates_.prepare(sr_);
        outGain_.setTime(20.0f, sampleRate);
        vizPos_.prepare(sampleRate, 0.0f);
        vizLevel_.prepare(sampleRate, 300.0f);
        vizEngine_.prepare(sampleRate, 0.0f);
        for (peacock::VizValue& z : vizVoice_) z.prepare(sampleRate, 0.0f);

        // A real restart (the MPC re-prepares on every load and block-size change): silence.
        for (Voice& v : voices_)
        {
            v.env.reset();
            v.filter.reset();
            v.killing = false;
            v.fade = 1.0f;
            v.fadeStep = 0.0f;
            for (int e = 0; e < loom::kNumEngines; ++e) v.eu[e] = v.eStep[e] = 0.0f;
        }
        alloc_.reset();
        stackSize_ = 0;
        monoSustained_ = false;
        lfo_.seed(0x2F6A1C3Bu);
        snapRegion();
        snapGlides();
        envKey_[0] = -1.0f;
        glideKey_ = -1.0f;
        holdLeft_ = 0;
        holdEnded_ = false;
        numHeldMidi_ = 0;
    }

    // Program change or state load (and after prepare). Held notes fade out over 8 ms instead of
    // being cut, so a program change never clicks and never leaves a voice stuck. The fade plays
    // on the old settings: they are held, and MIDI with them, until it ends (kKillMs and the rest
    // of that block), so no new knob reaches a fading voice. Then, with nothing sounding, the new
    // patch starts as it is, not gliding in from the old one, and its LFO from the top, so a
    // program plays the same each time it is loaded.
    void reset() override
    {
        alloc_.allNotesOff([](int) {});
        stackSize_ = 0;
        monoSustained_ = false;
        numHeldMidi_ = 0;   // notes held back by an earlier change were played before this one
        bool sounding = false;
        for (Voice& v : voices_)
            if (v.env.isActive())
            {
                fadeOut(v);
                sounding = true;
            }
        if (sounding) holdLeft_ = (int)std::ceil(kKillMs * 0.001f * sr_);
        else startQuiet();
        envKey_[0] = -1.0f;
        vizPos_.reset();
        vizLevel_.reset();
        vizEngine_.reset();
        for (peacock::VizValue& z : vizVoice_) z.reset();
        // A recalled or restored Open, Back or Dice is not a press.
        if (getNormalised(kOpen) >= 0.5f) setNormalised(kOpen, 0.0f);
        if (getNormalised(kBack) >= 0.5f) setNormalised(kBack, 0.0f);
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);
    }

    void startQuiet()
    {
        snapGlides();
        snapRegion();
        lfo_.seed(0x2F6A1C3Bu);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        takeDice();
        frames_ += (uint32_t)ctx.numFrames;
        takeBrowserUpdates();
        const bool holding = holdLeft_ > 0;
        if (!holding) readSettings(ctx);
        if (holdEnded_)
        {
            // A program change's fade has ended: the new program starts as it is, then the MIDI
            // that came during the fade plays at the top of this block.
            holdEnded_ = false;
            bool sounding = false;
            for (const Voice& v : voices_) sounding = sounding || v.env.isActive();
            if (!sounding) startQuiet();
            for (int i = 0; i < numHeldMidi_; ++i) handleMidi(heldMidi_[(size_t)i]);
            numHeldMidi_ = 0;
        }
        const loom::Source& src = sourceFor(s_.source);
        tendSmear(src);

        float* L = ctx.outputs[0];
        float* R = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;
        std::memset(L, 0, sizeof(float) * (size_t)ctx.numFrames);
        if (R) std::memset(R, 0, sizeof(float) * (size_t)ctx.numFrames);

        int pos = 0;
        for (int e = 0; e < ctx.numMidiEvents; ++e)
        {
            const mpc::MidiEvent& ev = ctx.midi[e];
            if (ev.sampleOffset > pos) { render(ctx, pos, ev.sampleOffset); pos = ev.sampleOffset; }
            if (holding && numHeldMidi_ < kHeldMidi) heldMidi_[(size_t)numHeldMidi_++] = ev;
            else handleMidi(ev);
        }
        render(ctx, pos, ctx.numFrames);
        if (holding && (holdLeft_ -= ctx.numFrames) <= 0) holdEnded_ = true;
        if (draining_ != nullptr && !voicesRead(*draining_) && weaver_.requested() != draining_ && browser_.sources.binHasRoom())
        {
            browser_.sources.discard(draining_);
            draining_ = nullptr;
        }

        // Output, then the safety clip; a block whose peak stays under the clip's knee (0.8)
        // skips it. With R absent the mono sum is in L.
        const int nf = ctx.numFrames;
        if (outGain_.isSmoothing())
            for (int i = 0; i < nf; ++i)
            {
                const float g = outGain_.process();
                L[i] *= g;
                if (R) R[i] *= g;
            }
        else if (outGain_.value() != 1.0f)
        {
            const float g = outGain_.value();
            for (int i = 0; i < nf; ++i) L[i] *= g;
            if (R) for (int i = 0; i < nf; ++i) R[i] *= g;
        }
        float pk[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        for (float* ch : {L, R})
        {
            if (ch == nullptr) continue;
            int i = 0;
            for (; i + 4 <= nf; i += 4)
                for (int j = 0; j < 4; ++j) pk[j] = std::fmax(pk[j], std::fabs(ch[i + j]));
            for (; i < nf; ++i) pk[0] = std::fmax(pk[0], std::fabs(ch[i]));
        }
        float peak = std::fmax(std::fmax(pk[0], pk[1]), std::fmax(pk[2], pk[3]));
        if (peak > 0.8f)
        {
            for (float* ch : {L, R})
                if (ch != nullptr)
                    for (int i = 0; i < nf; ++i) ch[i] = loom::safetyClip(ch[i]);
            peak = loom::safetyClip(peak);
        }

        int newest = -1;
        for (int i = 0; i < kNumVoices; ++i)
        {
            const Voice& v = voices_[i];
            const bool on = v.env.isActive() && !v.killing;
            vizVoice_[i].update(*this, kVizVoice1 + i, on ? (1.0f + 31.0f * v.shown) / 32.0f : 0.0f, ctx.numFrames);
            if (on && (newest < 0 || order_[i] > order_[newest])) newest = i;
        }
        vizPos_.update(*this, kVizPos, newest >= 0 ? voices_[newest].shown : (float)region_.lo, ctx.numFrames);
        vizLevel_.update(*this, kVizLevel, peacock::levelToUnit(peak), ctx.numFrames);
        vizEngine_.update(*this, kVizEngine, (float)s_.engine * 0.5f, ctx.numFrames);
        publishBrowser(ctx.numFrames);
        dice_.publish(ctx.numFrames, sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        if (index == kStretch)
        {
            char buf[16];
            std::snprintf(buf, sizeof(buf), plainValue < 9.95f ? "x%.1f" : "x%.0f", plainValue);
            out = buf;
            return true;
        }
        if (index == kFolder)
        {
            browser_.read([&](const loom::View* v) { out = v != nullptr ? browser_.where(*v->listing) : std::string(); });
            return true;
        }
        if (index == kStatus)
        {
            const int pct = weavingShown_.load(std::memory_order_relaxed);
            if (pct >= 0)
            {
                out = "Weaving " + std::to_string(pct) + " %";
                return true;
            }
        }
        if (index == kBrowse || (index >= kRow1 && index <= kStatus))
        {
            const float browse = index == kBrowse ? plainValue : getNormalised(kBrowse);
            browser_.read([&](const loom::View* v) {
                if (index == kFile) { out = v != nullptr && !v->file.empty() ? v->file : "none"; return; }
                if (index == kStatus) { out = v != nullptr ? v->status : std::string(); return; }
                out.clear();
                if (v == nullptr) return;
                const std::vector<loom::Entry>& e = v->listing->entries;
                const int row = index == kBrowse ? kNumRows / 2 : index - kRow1;
                const int i = loom::cursorIndex(browse, (int)e.size()) + row - kNumRows / 2;
                if (i >= 0 && i < (int)e.size()) out = loom::entryText(e[(size_t)i]);
            });
            return true;
        }
        if (index >= kWave1 && index < kWave1 + loom::kWavePoints)   // the skin reads the value
        {
            out.clear();
            return true;
        }
        return peacock::valueWithUnit(param(index), plainValue, out);
    }

    // The desktop editor (shared/peacock/desktop.h) loads a WAV from a file dialog or a drop. The
    // MPC never calls these; there the browser parameters do the same through the touch skin.
    bool acceptsFiles() const override { return true; }
    bool loadFile(const std::string& path) override { return browser_.open(path); }
    std::string currentFile() override { return browser_.chosenFile(); }
    std::string fileStatus() override { return browser_.status(); }

    void saveExtraState(std::vector<uint8_t>& out) override { browser_.save(out); }
    void loadExtraState(const uint8_t* data, size_t size) override { browser_.restore(data, size); }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Loom";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'l', 'O', 'm');
        info.version = 1000;
        info.isInstrument = true;
        info.numInputs = 0;
        info.numOutputs = 2;
        return info;
    }

    // ------------------------------------------------------------------------------ settings

    void readSettings(const mpc::ProcessContext& ctx)
    {
        loom::Settings& s = s_;
        s.engine = clamp(getInt(kEngine), 0, loom::kNumEngines - 1);
        s.source = getInt(kSource);
        s.phase = get(kPhase) * 0.01f;
        s.wear = get(kWear) * 0.01f;
        s.age = get(kAge) * 0.01f;
        s.overdub = get(kOverdub) * 0.01f;
        s.wow = get(kWow) * 0.01f;
        s.flutter = get(kFlutter) * 0.01f;
        s.reverse = getBool(kReverse);
        s.stretch = get(kStretch);
        const float scan = get(kScan) * 0.01f;
        s.blur = get(kBlur) * 0.01f;
        s.shimmer = get(kShimmer) * 0.01f;
        s.match = get(kMatch) * 0.01f;
        s.fragMs = get(kFragment);
        s.slice = clamp(getInt(kSlice), 0, 1);
        s.shuffle = get(kShuffle) * 0.01f;
        s.wander = get(kWander) * 0.01f;
        s.transpose = getInt(kTranspose);
        s.tune = get(kTune);
        s.keyTrack = getBool(kKeyTrack);
        s.drift = get(kDrift) * 0.01f;
        widthTarget_ = get(kWidth) * 0.01f;   // s.width follows it (render, 20 ms)
        readSettingsTargets();   // the filter's knobs and the LFO's depths glide (render, 20 ms)
        s.fmode = clamp(getInt(kFilterMode), 0, 2);
        s.velSens = get(kVelSens) * 0.01f;
        for (int k = 0; k < 4; ++k) s.region[k] = get(kStart + k) * 0.01f;
        s.steal = clamp(getInt(kSteal), 0, (int)peacock::kNumSteal - 1);
        outGain_.setTarget(dbToGain(get(kOutput)));

        // Turning Scan moves held Smear positions by as much as it moves the start point.
        const double moved = (double)(scan - s.scan) * (double)(regionKnobs_[1] - regionKnobs_[0]);
        s.scan = scan;
        if (moved != 0.0)
            for (Voice& v : voices_)
                if (v.env.isActive()) v.smear.x = region_.advance(v.smear.x, moved);

        const int mode = clamp(getInt(kVoiceMode), 0, (int)kPoly2);
        if (mode != s.mode)
        {
            releaseAll();   // a mode change releases every note (a held key is not carried across)
            s.mode = mode;
        }
        s.bend = getInt(kBendRange);
        const float glide = get(kGlide);
        if (glide != glideKey_)
        {
            glideKey_ = glide;
            for (int n = 0; n <= kChunk; ++n)
                glideCoef_[n] = glide <= 0.0f ? 1.0f : 1.0f - std::exp(-3.0f * (float)n / (glide * 0.001f * sr_));
        }

        // The LFO: free at Rate, or at Div of the host tempo, locked to the song position while
        // the transport plays.
        lfoShape_ = clamp(getInt(kLfoShape), 0, 5);
        if (getBool(kLfoSync))
        {
            const float beats = divisionBeats(getInt(kLfoDiv));
            s.lfoHz = beatsToHz(beats, ctx.transport.bpm);
            if (ctx.transport.playing && ctx.transport.ppqValid && beats > 0.0f)
            {
                const double cycles = ctx.transport.ppqPos / (double)beats;
                lfo_.syncTo((float)(cycles - std::floor(cycles)));
            }
        }
        else s.lfoHz = get(kLfoRate);

        // Envelope coefficients cost a few exp/log: recompute only when a stage changes.
        const float key[4] = {get(kAttack), get(kDecay), get(kSustain) * 0.01f, get(kRelease)};
        const bool changed = std::memcmp(key, envKey_, sizeof(key)) != 0;
        if (changed) std::memcpy(envKey_, key, sizeof(key));
        for (Voice& v : voices_)
            if (changed) setEnv(v.env, v);

        // An engine change: every held voice starts the new engine where it is and fades the old one out.
        if (s.engine != engine_)
        {
            engine_ = s.engine;
            const loom::Ctx c = context(sourceFor(s.source), 0);
            for (Voice& v : voices_)
                if (v.env.isActive() && !v.killing) switchEngine(v, c, v.shown);
        }
    }

    void setEnv(ADSR& env, const Voice& v) const
    {
        env.set(envKey_[0], envKey_[1], v.sustain, envKey_[3]);
    }

    void snapGlides()
    {
        outGain_.snap(dbToGain(get(kOutput)));
        for (int m = 0; m < 3; ++m) modeMix_[m] = m == getInt(kFilterMode) ? 1.0f : 0.0f;
        s_.scan = get(kScan) * 0.01f;
        s_.width = widthTarget_ = get(kWidth) * 0.01f;
        engine_ = clamp(getInt(kEngine), 0, loom::kNumEngines - 1);
        readSettingsTargets();
        for (Glide& g : glide_) g.value = g.target;
        publishGlides();
    }

    void readSettingsTargets()
    {
        glide_[kGlideCutoff].target = std::log2(get(kCutoff) / 10.0f);
        glide_[kGlideReso].target = get(kResonance) * 0.01f;
        glide_[kGlideEnvAmt].target = get(kEnvAmt) * 0.01f;
        glide_[kGlideLfoPitch].target = get(kLfoPitch);
        glide_[kGlideLfoCut].target = get(kLfoCutoff) * 0.01f;
        glide_[kGlideLfoPos].target = get(kLfoPos) * 0.01f;
    }

    // One chunk of the knob glides (20 ms one-pole), into the settings the voices read.
    void stepGlides(int n)
    {
        const float a = rates_.t20[n];
        for (Glide& g : glide_)
        {
            if (g.value == g.target) continue;
            g.value += a * (g.target - g.value);
            if (std::fabs(g.target - g.value) < 1.0e-5f) g.value = g.target;
        }
        publishGlides();
    }
    void publishGlides()
    {
        s_.log2Cutoff = glide_[kGlideCutoff].value;
        s_.reso = glide_[kGlideReso].value;
        s_.envAmt = glide_[kGlideEnvAmt].value;
        s_.lfoPitch = glide_[kGlideLfoPitch].value;
        s_.lfoCut = glide_[kGlideLfoCut].value;
        s_.lfoPos = glide_[kGlideLfoPos].value;
    }

    void snapRegion()
    {
        for (int k = 0; k < 4; ++k) regionKnobs_[k] = get(kStart + k) * 0.01f;
    }

    // A chunk's shared context (n samples).
    loom::Ctx context(const loom::Source& src, int n) const
    {
        loom::Ctx c;
        c.s = &s_;
        c.src = &src;
        c.bank = smear_;
        c.qs = &qs_;
        c.rates = &rates_;
        c.region = region_;
        c.sr = sr_;
        c.lfo = lfoOut_;
        c.n = n;
        return c;
    }

    // ---------------------------------------------------------------------------------- MIDI

    void handleMidi(const mpc::MidiEvent& ev)
    {
        if (ev.isNoteOn()) noteOn(ev.note(), (float)ev.velocity() / 127.0f);
        else if (ev.isNoteOff()) noteOff(ev.note());
        else if (ev.isController() && ev.controller() == cc::Sustain) sustainPedal(ev.controllerValue() >= 64);
        else if (ev.isAllNotesOff())
        {
            // CC 123 releases normally; CC 120 (all sound off) fades every voice out in 8 ms.
            releaseAll();
            if (ev.controller() == 120)
                for (Voice& v : voices_)
                    if (v.env.isActive()) fadeOut(v);
        }
        else if (ev.isPitchBend())
        {
            bendSemis_ = (float)s_.bend * (float)ev.pitchBend() / 8192.0f;
        }
    }

    bool isPoly() const { return s_.mode == kPoly || s_.mode == kPoly2; }

    void noteOn(int note, float vel)
    {
        if (isPoly())
        {
            const auto pick = alloc_.noteOn(note, s_.steal, s_.mode == kPoly2, kNumVoices,
                                            [this](int i) { return voices_[i].env.level() * voices_[i].velGain; });
            if (pick.cut >= 0) fadeOut(voices_[pick.cut]);
            if (pick.voice < 0) return;   // every voice is held and Steal spares them
            startVoice(pick.voice, note, vel, true);
            return;
        }
        // Mono and Legato: voice 0, last note priority.
        const bool keyHeld = stackSize_ > 0;
        removeFromStack(note);
        if (stackSize_ < kStack) stack_[stackSize_++] = note;
        monoSustained_ = false;
        const bool retrigger = s_.mode == kMono || !keyHeld || !voices_[0].env.isActive() || voices_[0].killing;
        startVoice(0, note, vel, retrigger);
    }

    void noteOff(int note)
    {
        if (isPoly())
        {
            const int vi = alloc_.noteOff(note);
            if (vi >= 0) voices_[vi].env.noteOff();
            return;
        }
        const bool wasTop = stackSize_ > 0 && stack_[stackSize_ - 1] == note;
        removeFromStack(note);
        Voice& v = voices_[0];
        if (stackSize_ == 0)
        {
            if (alloc_.sustain()) monoSustained_ = true;
            else if (v.env.isActive()) v.env.noteOff();
        }
        else if (wasTop && v.env.isActive())
        {
            // Back to the key still held: glide there without retriggering.
            startVoice(0, stack_[stackSize_ - 1], v.vel, false);
        }
    }

    void sustainPedal(bool down)
    {
        alloc_.setSustain(down, [this](int vi) { if (isPoly()) voices_[vi].env.noteOff(); });
        if (!down && monoSustained_)
        {
            monoSustained_ = false;
            if (stackSize_ == 0 && voices_[0].env.isActive()) voices_[0].env.noteOff();
        }
    }

    void releaseAll()
    {
        alloc_.allNotesOff([this](int vi) { voices_[vi].env.noteOff(); });
        if ((stackSize_ > 0 || monoSustained_) && voices_[0].env.isActive()) voices_[0].env.noteOff();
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

    // An 8 ms release; render() frees the voice when it is silent.
    // A cut voice fades over kKillMs on a smoothstep, not the envelope's exponential: its slope
    // starts and ends at 0, so even a loud pad leaves no click above the sound.
    void fadeOut(Voice& v)
    {
        v.killing = true;
        v.fadeStep = -1.0f / (kKillMs * 0.001f * sr_);
        v.env.noteOff();
    }

    // A note on voice vi. retrigger: the envelope starts again and the engine starts from Start
    // (crossfading when the voice still sounds); otherwise (Legato) only the pitch moves.
    void startVoice(int vi, int note, float vel, bool retrigger)
    {
        Voice& v = voices_[vi];
        const bool sounding = v.env.isActive();
        v.note = note;
        v.target = (float)note;
        if (!sounding || glideKey_ <= 0.0f) v.pitch = (float)note;
        order_[vi] = ++noteCount_;
        if (!retrigger && sounding && !v.killing) return;

        v.vel = vel;
        v.velTarget = 1.0f - s_.velSens * (1.0f - vel);
        if (!sounding)
        {
            v.velGain = v.velTarget;
            v.filter.reset();
            v.cutOct = targetOctaves(0.0f, 0.0f);
        }
        v.rng = mix32(noteCount_, (uint32_t)vi + 1u);
        v.drift.start(v.rng);
        // Each note's pan and loop length from two low-discrepancy sequences, so a chord spreads
        // evenly and no two loops in it are alike.
        const float a = (float)noteCount_ * 0.6180339887f, b = (float)noteCount_ * 0.7548776662f + 0.37f;
        v.pan = 2.0f * (a - std::floor(a)) - 1.0f;
        v.phaseD = 2.0f * (b - std::floor(b)) - 1.0f;

        const loom::Source& src = sourceFor(s_.source);
        const loom::Ctx c = context(src, 0);
        const int e = s_.engine;
        const double len = src.level[0].length;
        const loom::Region& r = region_;
        const bool engineOn = sounding && v.plays(e);
        switch (e)
        {
            case loom::kTape:
                v.tape.start(c, mix32(v.rng, 11u), v.pan, engineOn, (s_.reverse ? r.hi : r.lo) * len);
                break;
            case loom::kSmear:
                v.smear.start(c, mix32(v.rng, 12u), r.lo + (double)s_.scan * (r.hi - r.lo), engineOn);
                break;
            default:
                v.mosaic.start(c, mix32(v.rng, 13u), r.lo, engineOn);
                break;
        }
        fadeEngines(v, e, sounding);
        v.shown = (float)r.lo;
        v.killing = false;
        if (!sounding) v.fade = 1.0f;
        v.fadeStep = v.fade < 1.0f ? 1.0f / (kKillMs * 0.001f * sr_) : 0.0f;   // a cut voice played again comes back up
        v.sustain = envKey_[2];
        setEnv(v.env, v);
        v.env.noteOn();
    }

    // Engine e plays (fading in when the voice sounded), every other engine fades out.
    void fadeEngines(Voice& v, int e, bool sounding)
    {
        const float step = 1.0f / (kEngineFadeMs * 0.001f * sr_);
        for (int k = 0; k < loom::kNumEngines; ++k)
        {
            if (k == e)
            {
                if (!sounding) { v.eu[k] = 1.0f; v.eStep[k] = 0.0f; }
                else v.eStep[k] = step;
            }
            else if (v.plays(k)) v.eStep[k] = -step;
        }
    }

    // An engine change under a held note: the new engine starts where the voice is.
    void switchEngine(Voice& v, const loom::Ctx& c, double at)
    {
        const int e = s_.engine;
        if (v.plays(e) && v.eStep[e] >= 0.0f)
        {
            fadeEngines(v, e, true);
            return;
        }
        const double len = c.src->level[0].length;
        at = mpc::dsp::clamp(at, c.region.lo, c.region.hi);
        switch (e)
        {
            case loom::kTape: v.tape.start(c, mix32(v.rng, 21u), v.pan, v.plays(e), at * len); break;
            case loom::kSmear: v.smear.start(c, mix32(v.rng, 22u), at, v.plays(e)); break;
            default: v.mosaic.start(c, mix32(v.rng, 23u), at, v.plays(e)); break;
        }
        fadeEngines(v, e, true);
    }

    float targetOctaves(float envLevel, float lfo) const
    {
        return clamp(s_.envAmt * 4.0f * envLevel + s_.lfoCut * 3.0f * lfo, -10.0f, 10.0f);
    }

    // -------------------------------------------------------------------------------- render

    void render(mpc::ProcessContext& ctx, int from, int to)
    {
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        const loom::Source& src = sourceFor(s_.source);
        if (&src != lastSource_)
        {
            // A new source: Mosaic voices move on to it at once (Tape and Smear crossfade on their own).
            lastSource_ = &src;
            for (Voice& v : voices_)
                if (v.env.isActive() && v.plays(loom::kMosaic)) v.mosaic.cutNow();
        }
        const int len0 = src.level[0].length;
        const double minWidth = len0 > 0 ? std::fmin(1.0, kMinRegionSamples / (double)len0) : 1.0;
        const double minLoop = len0 > 0 ? std::fmin(1.0, kMinLoopSamples / (double)len0) : 1.0;

        while (from < to)
        {
            const int n = std::min(to - from, kChunk);

            // The LFO steps once per chunk through a 1.5 ms one-pole, so an edge never steps a
            // pitch or a filter.
            lfoOut_ = lfo_.step(lfoShape_, s_.lfoHz * (float)n / sr_, rates_.t1_5[n]);

            // The region's knobs glide (30 ms) so a boundary never jumps under a held note.
            const float glide = rates_.t30[n];   // kRegionGlideMs (30 ms)
            for (int k = 0; k < 4; ++k)
            {
                regionKnobs_[k] += glide * (s_.region[k] - regionKnobs_[k]);
                if (std::fabs(s_.region[k] - regionKnobs_[k]) < 1.0e-6f) regionKnobs_[k] = s_.region[k];
            }
            region_ = loom::Region::from(regionKnobs_, minWidth, minLoop);
            stepGlides(n);
            s_.width += rates_.t20[n] * (widthTarget_ - s_.width);
            if (std::fabs(widthTarget_ - s_.width) < 1.0e-5f) s_.width = widthTarget_;

            float modeStart[3], modeStep[3];
            for (int m = 0; m < 3; ++m)
            {
                const float target = m == s_.fmode ? 1.0f : 0.0f;
                modeStart[m] = modeMix_[m];
                modeMix_[m] += clamp(target - modeMix_[m], -0.08f, 0.08f);   // 13 chunks (about 9 ms) to switch mode
                modeStep[m] = (modeMix_[m] - modeStart[m]) / (float)n;
            }

            const loom::Ctx c = context(src, n);
            for (int vi = 0; vi < kNumVoices; ++vi)
            {
                Voice& v = voices_[vi];
                if (!v.env.isActive()) continue;
                renderVoice(v, c, outL + from, outR + from, modeStart, modeStep);
                if (!v.env.isActive())
                {
                    v.killing = false;
                    v.fade = 1.0f;
                    v.fadeStep = 0.0f;
                    for (int e = 0; e < loom::kNumEngines; ++e) v.eu[e] = v.eStep[e] = 0.0f;
                    alloc_.voiceFinished(vi);
                }
            }
            from += n;
        }
    }

    void renderVoice(Voice& v, const loom::Ctx& c, float* outL, float* outR, const float* modeStart, const float* modeStep)
    {
        const int n = c.n;
        const loom::Source& src = *c.src;
        const double len = src.level[0].length;
        const loom::Region& r = c.region;

        // Speed: source samples per output sample.
        if (v.pitch != v.target)
        {
            v.pitch += glideCoef_[n] * (v.target - v.pitch);
            if (std::fabs(v.target - v.pitch) < 1.0e-4f) v.pitch = v.target;
        }
        const float wob = s_.drift > 0.0f ? v.drift.step(v.rng, (float)n / sr_) : 0.0f;
        const float base = (s_.keyTrack ? v.pitch - (float)src.rootNote : 0.0f) + (float)s_.transpose + s_.tune * 0.01f + bendSemis_;
        const float ratio = (float)(src.rate / (double)sr_);
        if (base != v.baseShown || ratio != v.ratioShown)   // exp2 only when the pitch moves
        {
            v.baseShown = base;
            v.ratioShown = ratio;
            v.nominal = clamp(std::exp2(base * (1.0f / 12.0f)) * ratio, 1.0f / 64.0f, 8.0f);
        }
        const float nominal = v.nominal;
        const float mod = s_.drift * kDriftSemis * wob + s_.lfoPitch * c.lfo;
        const float speed = mod == 0.0f ? nominal : clamp(std::exp2((base + mod) * (1.0f / 12.0f)) * ratio, 1.0f / 64.0f, 8.0f);

        float bufL[kChunk], bufR[kChunk];
        std::memset(bufL, 0, sizeof(float) * (size_t)n);
        std::memset(bufR, 0, sizeof(float) * (size_t)n);
        int loudest = -1, playing = 0;
        for (int e = 0; e < loom::kNumEngines; ++e) playing += v.plays(e) ? 1 : 0;
        for (int e = 0; e < loom::kNumEngines; ++e)
        {
            if (!v.plays(e)) continue;
            // One engine at full level writes straight into the voice; a crossfade mixes.
            const bool direct = playing == 1 && v.eu[e] >= 1.0f && v.eStep[e] == 0.0f;
            float tL[kChunk], tR[kChunk];
            float* eL = direct ? bufL : tL;
            float* eR = direct ? bufR : tR;
            if (!direct)
            {
                std::memset(eL, 0, sizeof(float) * (size_t)n);
                std::memset(eR, 0, sizeof(float) * (size_t)n);
            }
            switch (e)
            {
                case loom::kTape:
                {
                    const double a0 = r.loopLo * len;
                    double b0 = a0 + (r.loopHi - r.loopLo) * len * (1.0 + (double)(s_.phase * kPhaseSpread * v.phaseD));
                    if (!r.ring) b0 = std::fmin(b0, r.hi * len);
                    const double slide = (double)(s_.lfoPos * c.lfo) * 0.5 * (r.hi - r.lo) * len;
                    v.tape.modulate(c);
                    v.tape.render(c, speed * v.tape.speedFactor, nominal, a0, b0, slide, eL, eR);
                    break;
                }
                case loom::kSmear:
                    v.smear.render(c, speed, (double)(s_.drift * wob) * 0.03 * (r.hi - r.lo), eL, eR);
                    break;
                default:
                    v.mosaic.render(c, speed, (double)(s_.lfoPos * c.lfo) * 0.5 * (r.hi - r.lo) * len, eL, eR);
                    break;
            }
            if (direct)
            {
                loudest = e;
                continue;
            }
            // The engine's fade, equal power.
            const float u0 = v.eu[e], u1 = clamp(u0 + v.eStep[e] * (float)n, 0.0f, 1.0f);
            const float g0 = qs_.at(u0), g1 = qs_.at(u1), gs = (g1 - g0) / (float)n;
            float g = g0;
            for (int k = 0; k < n; ++k)
            {
                bufL[k] += eL[k] * g;
                bufR[k] += eR[k] * g;
                g += gs;
            }
            v.eu[e] = u1;
            if (u1 >= 1.0f || u1 <= 0.0f) v.eStep[e] = 0.0f;
            if (loudest < 0 || v.eu[e] > v.eu[loudest]) loudest = e;
        }
        if (loudest == loom::kTape) v.shown = v.tape.position(c);
        else if (loudest == loom::kSmear) v.shown = (float)v.smear.x;
        else if (loudest == loom::kMosaic) v.shown = v.mosaic.shown;

        // Filter and envelope on locals (registers), coefficients every 16 samples. Output = HP
        // mix x input + BP mix x k x band + LP mix x low, with HP = x - k band - low folded in.
        const float velStep = (v.velTarget - v.velGain) / (float)n;
        float velGain = v.velGain;
        loom::StereoSvf& f = v.filter;
        ADSR env = v.env;
        typedef float Float2 __attribute__((vector_size(8)));
        Float2 z1 = {f.s1[0], f.s1[1]}, z2 = {f.s2[0], f.s2[1]};
        for (int i0 = 0; i0 < n; i0 += kFilterInterval)
        {
            const int m = std::min(n - i0, kFilterInterval);
            if (v.sustain != envKey_[2])
            {
                const float sustainStep = (float)m / (kSustainGlideMs * 0.001f * sr_);
                v.sustain += clamp(envKey_[2] - v.sustain, -sustainStep, sustainStep);
                setEnv(env, v);
            }
            v.cutOct += 0.5f * (targetOctaves(env.level(), c.lfo) - v.cutOct);
            f.set(cutoffTable_.lookup(s_.log2Cutoff + v.cutOct), s_.reso * 0.95f);
            const float a1 = f.a1, a2 = f.a2, a3 = f.a3, k = f.k;
            float amp[kFilterInterval];
            if (env.stage() == ADSR::Stage::Sustain)   // a held note: the level is the sustain (process() would only say so)
            {
                const float level = env.level() * kVoiceGain;
                for (int j = 0; j < m; ++j)
                {
                    velGain += velStep;
                    amp[j] = level * velGain;
                }
            }
            else
                for (int j = 0; j < m; ++j)
                {
                    velGain += velStep;
                    amp[j] = env.process() * velGain * kVoiceGain;
                }
            if (v.fadeStep != 0.0f)
            {
                float p = v.fade;
                for (int j = 0; j < m; ++j)
                {
                    p = clamp(p + v.fadeStep, 0.0f, 1.0f);
                    amp[j] *= p * p * (3.0f - 2.0f * p);
                }
                v.fade = p;
                if (p >= 1.0f) v.fadeStep = 0.0f;
                else if (p <= 0.0f) env.reset();   // faded out: the voice ends with this chunk
            }
            // The mode mix ramps sample by sample (a step every 16 samples would buzz).
            const float t = (float)i0;
            float mHp = modeStart[2] + modeStep[2] * t;
            float cBand = (modeStart[1] + modeStep[1] * t - mHp) * k, cLow = modeStart[0] + modeStep[0] * t - mHp;
            const float dHp = modeStep[2], dBand = (modeStep[1] - modeStep[2]) * k, dLow = modeStep[0] - modeStep[2];
            const float mLp = modeStart[0] + modeStep[0] * t;
            // The TPT update as a 2x2 state matrix, both channels in one 2-lane vector (Plume's).
            const float m11 = 2.0f * a1 - 1.0f, m12 = -2.0f * a2, m21 = 2.0f * a2, m22 = 1.0f - 2.0f * a3;
            const float bIn1 = 2.0f * a2, bIn2 = 2.0f * a3;
            const float* inL = bufL + i0;
            const float* inR = bufR + i0;
            float* oL = outL + i0;
            float* oR = outR + i0;
            if (mLp == 1.0f && modeStep[0] == 0.0f)   // low pass alone (the mode crossfade settled): no band output
                for (int j = 0; j < m; ++j)
                {
                    const Float2 x = {inL[j], inR[j]};
                    const Float2 v3 = x - z2;
                    const Float2 v2 = z2 + a2 * z1 + a3 * v3;
                    const Float2 n1 = m11 * z1 + (m12 * z2 + bIn1 * x);
                    const Float2 n2 = m22 * z2 + (m21 * z1 + bIn2 * x);
                    z1 = n1;
                    z2 = n2;
                    const Float2 y = v2 * amp[j];
                    oL[j] += y[0];
                    oR[j] += y[1];
                }
            else
                for (int j = 0; j < m; ++j)
                {
                    const Float2 x = {inL[j], inR[j]};
                    const Float2 v3 = x - z2;
                    const Float2 v1 = a1 * z1 + a2 * v3;
                    const Float2 v2 = z2 + a2 * z1 + a3 * v3;
                    const Float2 n1 = m11 * z1 + (m12 * z2 + bIn1 * x);
                    const Float2 n2 = m22 * z2 + (m21 * z1 + bIn2 * x);
                    z1 = n1;
                    z2 = n2;
                    const Float2 y = (mHp * x + cBand * v1 + cLow * v2) * amp[j];
                    oL[j] += y[0];
                    oR[j] += y[1];
                    mHp += dHp;
                    cBand += dBand;
                    cLow += dLow;
                }
        }
        f.s1[0] = z1[0]; f.s1[1] = z1[1]; f.s2[0] = z2[0]; f.s2[1] = z2[1];
        f.flushTiny();
        v.env = env;
        v.velGain = v.velTarget;
    }

    // ----------------------------------------------------------------------------- programs

    // Init, then the factory bank in category blocks. A row lists only what differs from Init.
    void addPrograms()
    {
        auto program = [this](const char* name, std::initializer_list<std::pair<int, float>> overrides) {
            // The SDK sets a program's values as a prefix of the parameter list, and the Viz
            // parameters end the sound, so programs leave the browser, Steal and the Dice alone.
            std::vector<float> values((size_t)kVizPos);
            for (int i = 0; i < kVizPos; ++i) values[(size_t)i] = param(i).def;
            for (const auto& o : overrides)
            {
                if (o.first < kVizPos) values[(size_t)o.first] = o.second;
                else mpc::log("Loom: program %s sets parameter %d past the sound parameters", name, o.first);
            }
            addProgram(name, std::move(values));
        };
        // Sources, engines and the rest by name. Levels: every program's Output puts its 4-note
        // chord's loudest 100 ms within a dB of Init's (tests/check.py programs_loudness), unless
        // 8 notes at velocity 127 would then come within 1 dB of full scale; the plucks give way
        // there and sit up to 3.5 dB under.
        constexpr float Aurora = 0, Glass = 1, Strings = 2, Mallets = 3, Breath = 4, Drone = 5, Pulse = 6, Metal = 7;
        constexpr float Smear = loom::kSmear, Mosaic = loom::kMosaic, Grid = loom::kSliceGrid;
        constexpr float d8 = kDivisionEighth, d4 = kDivisionQuarter, d1 = kDivisionBar;
        program("Init", {});

        // TAPE: one loop per note, each a little longer than the last, so a chord phases.
        program("TAPE Drifting Choir", {{kOutput, 2}, {kSource, Aurora}, {kPhase, 45}, {kStart, 18}, {kLoopStart, 18},
                 {kLoopEnd, 31}, {kWow, 15}, {kFlutter, 10}, {kAttack, 40}, {kRelease, 1200}, {kWidth, 70},
                 {kDrift, 15}});
        program("TAPE Glass Loops", {{kSource, Glass}, {kPhase, 60}, {kStart, 30}, {kLoopStart, 30}, {kLoopEnd, 38},
                 {kWear, 15}, {kAttack, 20}, {kRelease, 2000}, {kWidth, 80}});
        program("TAPE String Phasing", {{kOutput, -1}, {kSource, Strings}, {kPhase, 35}, {kStart, 55},
                 {kLoopStart, 55}, {kLoopEnd, 72}, {kWow, 10}, {kCutoff, 9000}, {kAttack, 300}, {kRelease, 1800}});
        program("TAPE Breath Cycle", {{kOutput, -1}, {kSource, Breath}, {kPhase, 50}, {kStart, 10}, {kLoopStart, 10},
                 {kLoopEnd, 26}, {kCutoff, 7000}, {kAttack, 200}, {kRelease, 1500}, {kWidth, 90}});
        program("TAPE Mallet Canon", {{kOutput, -1.5f}, {kSource, Mallets}, {kPhase, 70}, {kLoopEnd, 25},
                 {kRelease, 900}, {kWidth, 75}});
        program("TAPE Pulse Shift", {{kOutput, -2}, {kSource, Pulse}, {kPhase, 30}, {kLoopEnd, 25}, {kWidth, 60},
                 {kRelease, 600}});
        program("TAPE Drone Rings", {{kOutput, 1}, {kSource, Drone}, {kPhase, 55}, {kStart, 40}, {kLoopStart, 40},
                 {kLoopEnd, 52}, {kWow, 20}, {kAttack, 600}, {kRelease, 2500}});
        program("TAPE Half Speed", {{kOutput, -0.5f}, {kSource, Aurora}, {kTranspose, -12}, {kPhase, 25}, {kStart, 50},
                 {kLoopStart, 50}, {kLoopEnd, 70}, {kWow, 30}, {kFlutter, 15}, {kRelease, 2000}});
        program("TAPE Metal Spools", {{kOutput, 1.5f}, {kSource, Metal}, {kPhase, 40}, {kStart, 15}, {kLoopStart, 15},
                 {kLoopEnd, 30}, {kCutoff, 6000}, {kResonance, 15}, {kWidth, 80}});
        program("TAPE Short Loops", {{kOutput, -0.5f}, {kSource, Glass}, {kPhase, 80}, {kStart, 45}, {kLoopStart, 45},
                 {kLoopEnd, 48}, {kAttack, 10}, {kRelease, 600}, {kWidth, 85}});
        // HAZE: Tape with overdub, wear and age: a chord decays into its own echo.
        program("HAZE Disintegration", {{kOutput, 2}, {kSource, Aurora}, {kPhase, 30}, {kWear, 45}, {kAge, 50},
                 {kOverdub, 70}, {kStart, 20}, {kLoopStart, 20}, {kLoopEnd, 35}, {kWow, 25}, {kFlutter, 15},
                 {kCutoff, 8000}, {kAttack, 400}, {kRelease, 4000}});
        program("HAZE Faded Strings", {{kOutput, 1.5f}, {kSource, Strings}, {kPhase, 20}, {kWear, 55}, {kAge, 30},
                 {kOverdub, 55}, {kStart, 40}, {kLoopStart, 40}, {kLoopEnd, 58}, {kWow, 20}, {kAttack, 600},
                 {kRelease, 3500}});
        program("HAZE Worn Glass", {{kOutput, -4.5f}, {kSource, Glass}, {kPhase, 45}, {kWear, 65}, {kAge, 40},
                 {kOverdub, 40}, {kStart, 10}, {kLoopStart, 10}, {kLoopEnd, 22}, {kRelease, 3000}});
        program("HAZE Cassette Choir", {{kOutput, -1}, {kSource, Aurora}, {kPhase, 15}, {kWear, 35}, {kAge, 25},
                 {kOverdub, 30}, {kWow, 45}, {kFlutter, 35}, {kStart, 60}, {kLoopStart, 60}, {kLoopEnd, 80},
                 {kCutoff, 6500}});
        program("HAZE Sound on Sound", {{kOutput, -1.5f}, {kSource, Mallets}, {kPhase, 35}, {kWear, 25},
                 {kOverdub, 80}, {kLoopEnd, 30}, {kDecay, 3000}, {kSustain, 70}, {kRelease, 2500}});
        program("HAZE Dust Drone", {{kOutput, 1.5f}, {kSource, Drone}, {kPhase, 25}, {kWear, 50}, {kAge, 60},
                 {kOverdub, 60}, {kStart, 30}, {kLoopStart, 30}, {kLoopEnd, 50}, {kAttack, 800}, {kRelease, 4000}});
        program("HAZE Broken Breath", {{kOutput, 0.5f}, {kSource, Breath}, {kPhase, 40}, {kWear, 70}, {kAge, 70},
                 {kOverdub, 35}, {kStart, 25}, {kLoopStart, 25}, {kLoopEnd, 40}, {kAttack, 300}, {kRelease, 2500}});
        program("HAZE Lost Pulse", {{kOutput, 1.5f}, {kSource, Pulse}, {kPhase, 20}, {kWear, 40}, {kAge, 45},
                 {kOverdub, 65}, {kStart, 50}, {kLoopStart, 50}, {kLoopEnd, 75}, {kCutoff, 5000}, {kRelease, 2000}});
        program("HAZE Memory Loop", {{kOutput, -3}, {kSource, Strings}, {kPhase, 50}, {kWear, 30}, {kAge, 20},
                 {kOverdub, 85}, {kStart, 70}, {kLoopStart, 70}, {kLoopEnd, 82}, {kAttack, 900}, {kRelease, 5000},
                 {kWidth, 85}});
        program("HAZE Rust Tone", {{kOutput, 1}, {kSource, Metal}, {kPhase, 30}, {kWear, 60}, {kAge, 50},
                 {kOverdub, 50}, {kStart, 40}, {kLoopStart, 40}, {kLoopEnd, 55}, {kCutoff, 4000}, {kResonance, 20},
                 {kRelease, 3000}});
        // SMEAR: the region stretched into a still spectrum.
        program("SMEAR Frozen Choir", {{kOutput, -1.5f}, {kEngine, Smear}, {kSource, Aurora}, {kStretch, 50},
                 {kBlur, 40}, {kScan, 30}, {kAttack, 800}, {kRelease, 3000}, {kWidth, 90}});
        program("SMEAR Glass Cloud", {{kOutput, 0.5f}, {kEngine, Smear}, {kSource, Glass}, {kStretch, 30}, {kBlur, 25},
                 {kShimmer, 30}, {kAttack, 500}, {kRelease, 3500}});
        program("SMEAR Endless Strings", {{kOutput, 1.5f}, {kEngine, Smear}, {kSource, Strings}, {kStretch, 80},
                 {kBlur, 60}, {kScan, 50}, {kAttack, 1200}, {kRelease, 4000}});
        program("SMEAR Breath Field", {{kOutput, 3}, {kEngine, Smear}, {kSource, Breath}, {kStretch, 40}, {kBlur, 70},
                 {kCutoff, 9000}, {kAttack, 900}, {kRelease, 3000}});
        program("SMEAR Metal Bloom", {{kOutput, 2.5f}, {kEngine, Smear}, {kSource, Metal}, {kStretch, 25}, {kBlur, 30},
                 {kShimmer, 20}, {kCutoff, 6000}, {kAttack, 600}, {kRelease, 3500}});
        program("SMEAR Pulse Vapour", {{kOutput, -1}, {kEngine, Smear}, {kSource, Pulse}, {kStretch, 60}, {kBlur, 80},
                 {kAttack, 700}, {kRelease, 3000}});
        program("SMEAR Mallet Halo", {{kOutput, -1.5f}, {kEngine, Smear}, {kSource, Mallets}, {kStretch, 20},
                 {kBlur, 50}, {kShimmer, 45}, {kAttack, 400}, {kRelease, 4000}});
        program("SMEAR Drone Ocean", {{kOutput, -0.5f}, {kEngine, Smear}, {kSource, Drone}, {kStretch, 100},
                 {kBlur, 90}, {kWidth, 100}, {kAttack, 1500}, {kRelease, 5000}});
        program("SMEAR Slow Scan", {{kOutput, -1.5f}, {kEngine, Smear}, {kSource, Aurora}, {kStretch, 8}, {kBlur, 20},
                 {kLfoShape, 5}, {kLfoRate, 0.05f}, {kLfoPos, 30}, {kAttack, 600}, {kRelease, 2500}});
        program("SMEAR Shimmer Veil", {{kOutput, 8}, {kEngine, Smear}, {kSource, Strings}, {kStretch, 40}, {kBlur, 50},
                 {kShimmer, 70}, {kCutoff, 12000}, {kAttack, 1000}, {kRelease, 5000}});
        // PAD: held chords, slow in and slow out.
        program("PAD Aurora Bed", {{kOutput, -1}, {kEngine, Smear}, {kSource, Aurora}, {kStretch, 20}, {kBlur, 30},
                 {kDrift, 20}, {kLfoRate, 0.12f}, {kLfoCutoff, 15}, {kAttack, 400}, {kRelease, 2500}});
        program("PAD Warm Tape", {{kOutput, 1}, {kSource, Strings}, {kPhase, 15}, {kWear, 20}, {kStart, 30},
                 {kLoopStart, 30}, {kLoopEnd, 60}, {kCutoff, 5000}, {kAttack, 500}, {kRelease, 2000}});
        program("PAD Glass Organ", {{kEngine, Smear}, {kSource, Glass}, {kStretch, 15}, {kBlur, 10}, {kAttack, 150},
                 {kRelease, 1500}});
        program("PAD Breathing", {{kOutput, 3.5f}, {kEngine, Smear}, {kSource, Breath}, {kStretch, 12}, {kBlur, 35},
                 {kCutoff, 3000}, {kLfoRate, 0.15f}, {kLfoCutoff, 30}, {kAttack, 700}, {kRelease, 2500}});
        program("PAD Low Choir", {{kEngine, Smear}, {kSource, Aurora}, {kTranspose, -12}, {kStretch, 35}, {kBlur, 40},
                 {kCutoff, 4000}, {kAttack, 600}, {kRelease, 3000}});
        program("PAD Bowed Metal", {{kOutput, 2.5f}, {kEngine, Smear}, {kSource, Metal}, {kStretch, 30}, {kBlur, 55},
                 {kCutoff, 3500}, {kResonance, 20}, {kAttack, 900}, {kRelease, 3500}});
        program("PAD Drift Strings", {{kOutput, 3}, {kSource, Strings}, {kPhase, 25}, {kDrift, 40}, {kWow, 15},
                 {kStart, 20}, {kLoopStart, 20}, {kLoopEnd, 50}, {kAttack, 800}, {kRelease, 2500}});
        program("PAD Pulse Wash", {{kOutput, -1}, {kEngine, Smear}, {kSource, Pulse}, {kStretch, 30}, {kBlur, 70},
                 {kCutoff, 2500}, {kResonance, 25}, {kLfoSync, 1}, {kLfoDiv, d1}, {kLfoShape, 1}, {kLfoCutoff, 40},
                 {kAttack, 400}, {kRelease, 2500}});
        program("PAD Velvet Drone", {{kOutput, 3}, {kEngine, Smear}, {kSource, Drone}, {kStretch, 50}, {kBlur, 60},
                 {kCutoff, 1800}, {kAttack, 1000}, {kRelease, 4000}});
        program("PAD Mosaic Choir", {{kEngine, Mosaic}, {kSource, Aurora}, {kMatch, 15}, {kFragment, 300},
                 {kWander, 20}, {kAttack, 600}, {kRelease, 2500}});
        // MOSAIC: the region rebuilt from fragments chosen by likeness.
        program("MOSAIC Gentle Reweave", {{kEngine, Mosaic}, {kSource, Aurora}, {kMatch, 20}, {kFragment, 150},
                 {kRelease, 800}});
        program("MOSAIC Fractured Pulse", {{kOutput, 0.5f}, {kEngine, Mosaic}, {kSource, Pulse}, {kMatch, 85},
                 {kFragment, 125}, {kSlice, Grid}, {kShuffle, 20}});
        program("MOSAIC Mallet Puzzle", {{kEngine, Mosaic}, {kSource, Mallets}, {kMatch, 60}, {kFragment, 125},
                 {kSlice, Grid}, {kRelease, 600}});
        program("MOSAIC Glass Shards", {{kOutput, -0.5f}, {kEngine, Mosaic}, {kSource, Glass}, {kMatch, 70},
                 {kFragment, 60}, {kShuffle, 15}, {kWidth, 90}});
        program("MOSAIC String Collage", {{kOutput, 0.5f}, {kEngine, Mosaic}, {kSource, Strings}, {kMatch, 45},
                 {kFragment, 400}, {kWander, 40}, {kAttack, 200}, {kRelease, 1500}});
        program("MOSAIC Breath Cuts", {{kOutput, -2}, {kEngine, Mosaic}, {kSource, Breath}, {kMatch, 75},
                 {kFragment, 80}, {kShuffle, 30}});
        program("MOSAIC Metal Chop", {{kOutput, -0.5f}, {kEngine, Mosaic}, {kSource, Metal}, {kMatch, 90},
                 {kFragment, 50}, {kSlice, Grid}, {kCutoff, 8000}});
        program("MOSAIC Drone Weave", {{kEngine, Mosaic}, {kSource, Drone}, {kMatch, 35}, {kFragment, 600},
                 {kWander, 50}, {kAttack, 700}, {kRelease, 2500}});
        program("MOSAIC Stutter Arp", {{kOutput, -0.5f}, {kEngine, Mosaic}, {kSource, Pulse}, {kMatch, 30},
                 {kFragment, 62.5f}, {kSlice, Grid}, {kShuffle, 40}});
        program("MOSAIC Choir Shuffle", {{kOutput, 0.5f}, {kEngine, Mosaic}, {kSource, Aurora}, {kMatch, 50},
                 {kFragment, 220}, {kShuffle, 60}, {kWander, 30}, {kRelease, 1200}});
        // TEXTURE: beds and grains, more surface than note.
        program("TEXTURE Granite", {{kOutput, 1}, {kEngine, Mosaic}, {kSource, Metal}, {kMatch, 100}, {kFragment, 30},
                 {kShuffle, 50}, {kCutoff, 5000}, {kRelease, 1500}});
        program("TEXTURE Rain on Glass", {{kEngine, Mosaic}, {kSource, Glass}, {kMatch, 80}, {kFragment, 25},
                 {kShuffle, 70}, {kWidth, 100}, {kCutoff, 12000}, {kRelease, 1500}});
        program("TEXTURE Wind Tunnel", {{kOutput, 5}, {kEngine, Smear}, {kSource, Breath}, {kStretch, 70}, {kBlur, 30},
                 {kFilterMode, kBandPass}, {kCutoff, 1500}, {kResonance, 40}, {kLfoShape, 5}, {kLfoRate, 0.08f},
                 {kLfoPos, 40}, {kLfoCutoff, 25}, {kAttack, 800}, {kRelease, 3000}});
        program("TEXTURE Clockwork", {{kEngine, Mosaic}, {kSource, Mallets}, {kMatch, 65}, {kFragment, 40},
                 {kSlice, Grid}, {kShuffle, 25}, {kRelease, 800}});
        program("TEXTURE Static Choir", {{kOutput, 2}, {kSource, Aurora}, {kPhase, 60}, {kWear, 70}, {kAge, 90},
                 {kStart, 10}, {kLoopStart, 10}, {kLoopEnd, 13}, {kAttack, 300}, {kRelease, 2000}});
        program("TEXTURE Swarm", {{kOutput, -0.5f}, {kEngine, Mosaic}, {kSource, Strings}, {kMatch, 95},
                 {kFragment, 22}, {kShuffle, 80}, {kWander, 60}, {kAttack, 300}, {kRelease, 2000}});
        program("TEXTURE Deep Current", {{kOutput, 3.5f}, {kEngine, Smear}, {kSource, Drone}, {kTranspose, -12},
                 {kStretch, 100}, {kBlur, 20}, {kScan, 70}, {kCutoff, 1200}, {kAttack, 1200}, {kRelease, 4000}});
        program("TEXTURE Tape Dust", {{kOutput, 4}, {kSource, Metal}, {kWear, 80}, {kAge, 80}, {kOverdub, 60},
                 {kStart, 5}, {kLoopStart, 5}, {kLoopEnd, 9}, {kAttack, 200}, {kRelease, 2500}});
        program("TEXTURE Glitch Bed", {{kEngine, Mosaic}, {kSource, Pulse}, {kMatch, 75}, {kFragment, 35},
                 {kSlice, Grid}, {kShuffle, 60}, {kRelease, 1000}});
        program("TEXTURE Fog Bank", {{kOutput, 6.5f}, {kEngine, Smear}, {kSource, Strings}, {kStretch, 100},
                 {kBlur, 100}, {kCutoff, 2500}, {kWidth, 100}, {kAttack, 1500}, {kRelease, 5000}});
        // KEYS: played rather than held: shorter envelopes, velocity on.
        program("KEYS Glass Bells", {{kOutput, 1}, {kSource, Glass}, {kPhase, 10}, {kDecay, 1800}, {kSustain, 0},
                 {kRelease, 600}, {kVelSens, 80}});
        program("KEYS Mallet Tape", {{kOutput, -0.5f}, {kSource, Mallets}, {kWear, 20}, {kLoopEnd, 12}, {kDecay, 1200},
                 {kSustain, 20}, {kRelease, 500}, {kVelSens, 75}});
        program("KEYS Choir Stab", {{kOutput, 3.5f}, {kSource, Aurora}, {kCutoff, 6000}, {kEnvAmt, 30}, {kAttack, 5},
                 {kDecay, 700}, {kSustain, 30}, {kRelease, 400}, {kVelSens, 70}});
        program("KEYS String Swell", {{kSource, Strings}, {kStart, 40}, {kLoopStart, 40}, {kLoopEnd, 60},
                 {kAttack, 250}, {kRelease, 800}});
        program("KEYS Lo-Fi Keys", {{kOutput, 1.5f}, {kSource, Glass}, {kWear, 40}, {kAge, 20}, {kWow, 20},
                 {kFlutter, 25}, {kCutoff, 4500}, {kDecay, 1500}, {kSustain, 40}, {kRelease, 500}});
        program("KEYS Pulse Lead", {{kOutput, 9}, {kSource, Pulse}, {kVoiceMode, kMono}, {kGlide, 60}, {kLoopEnd, 6},
                 {kCutoff, 3000}, {kResonance, 30}, {kEnvAmt, 40}, {kDecay, 400}, {kSustain, 60}, {kRelease, 200}});
        program("KEYS Smear Organ", {{kOutput, 7}, {kEngine, Smear}, {kSource, Strings}, {kStretch, 4}, {kBlur, 0},
                 {kAttack, 10}, {kRelease, 300}});
        program("KEYS Mosaic Plucks", {{kOutput, 3.5f}, {kEngine, Mosaic}, {kSource, Mallets}, {kMatch, 40},
                 {kFragment, 90}, {kDecay, 900}, {kSustain, 0}, {kRelease, 300}, {kVelSens, 80}});
        program("KEYS Breath Flute", {{kOutput, 5}, {kSource, Breath}, {kVoiceMode, kLegato}, {kGlide, 80},
                 {kDrift, 25}, {kStart, 40}, {kLoopStart, 40}, {kLoopEnd, 55}, {kCutoff, 5000}, {kAttack, 60},
                 {kRelease, 400}});
        program("KEYS Metal Mallet", {{kOutput, 10}, {kSource, Metal}, {kStart, 20}, {kCutoff, 7000}, {kResonance, 15},
                 {kDecay, 900}, {kSustain, 0}, {kRelease, 400}, {kVelSens, 80}});
        // FX: the engines pushed: backwards, far off pitch, scanned and gated.
        program("FX Reverse Choir", {{kOutput, -1.5f}, {kSource, Aurora}, {kReverse, 1}, {kEnd, 60}, {kLoopStart, 30},
                 {kLoopEnd, 60}, {kAttack, 300}, {kRelease, 1500}});
        program("FX Varispeed Siren", {{kOutput, -2}, {kSource, Pulse}, {kLfoShape, 1}, {kLfoRate, 0.3f},
                 {kLfoPitch, 7}, {kRelease, 800}});
        program("FX Scanner", {{kOutput, -2.5f}, {kEngine, Smear}, {kSource, Metal}, {kStretch, 6}, {kLfoSync, 1},
                 {kLfoDiv, d1}, {kLfoShape, 2}, {kLfoPos, 80}, {kRelease, 1500}});
        program("FX Down Below", {{kOutput, 2.5f}, {kSource, Drone}, {kTranspose, -24}, {kWear, 30}, {kAttack, 300},
                 {kRelease, 3000}});
        program("FX Chipmunk Tape", {{kOutput, -0.5f}, {kSource, Aurora}, {kTranspose, 12}, {kPhase, 50}, {kWow, 50},
                 {kFlutter, 60}, {kStart, 10}, {kLoopStart, 10}, {kLoopEnd, 20}});
        program("FX Shatter", {{kOutput, 0.5f}, {kEngine, Mosaic}, {kSource, Glass}, {kMatch, 100}, {kFragment, 20},
                 {kShuffle, 100}, {kWander, 100}, {kRelease, 1200}});
        program("FX Square Gate", {{kOutput, -1}, {kEngine, Smear}, {kSource, Aurora}, {kCutoff, 800}, {kLfoSync, 1},
                 {kLfoDiv, d8}, {kLfoShape, 3}, {kLfoCutoff, 100}, {kAttack, 200}, {kRelease, 1200}});
        program("FX Backwards Bells", {{kSource, Glass}, {kReverse, 1}, {kPhase, 60}, {kEnd, 50}, {kLoopStart, 20},
                 {kLoopEnd, 50}, {kRelease, 2000}});
        program("FX Warble Chamber", {{kOutput, 2}, {kSource, Strings}, {kWear, 40}, {kWow, 100}, {kFlutter, 80},
                 {kDrift, 80}, {kAttack, 200}, {kRelease, 2000}});
        program("FX Random Scan", {{kOutput, -2}, {kEngine, Smear}, {kSource, Pulse}, {kStretch, 3}, {kLfoSync, 1},
                 {kLfoDiv, d4}, {kLfoShape, 4}, {kLfoPos, 100}, {kRelease, 1000}});
    }

    // ------------------------------------------------------------------------------- dice

    // What the Dice may roll and over what range (shared/peacock/dice.h). Sound is what the patch
    // is: the engine's character (Phase, Wear, Age, Overdub, Reverse; Stretch, Scan, Blur,
    // Shimmer; Match, Fragment, Slice), Width, the filter, the envelope and Glide. Motion is
    // what moves it: wow and flutter, Shuffle and Wander, Drift and the LFO. A roll moves the
    // shared rules and the block of the engine playing; the other engines' blocks keep what
    // they had. Never rolled: Output, Engine, Source, Transpose (a part keeps its octave, as in
    // every instrument of the set), Tune, Key Track, Mode, Bend, the region, the browser, Steal
    // and the dice's own two.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.lin(kPhase, kDiceSound, 0, 70).rest(0, 0.25f);
        d.lin(kWear, kDiceSound, 0, 70).rest(0, 0.35f);
        d.lin(kAge, kDiceSound, 0, 60).rest(0, 0.5f);
        d.lin(kOverdub, kDiceSound, 20, 85).rest(0, 0.5f);
        d.pick(kReverse, kDiceSound, {0, 0, 0, 0, 1});
        d.log(kStretch, kDiceSound, 3, 60);
        d.lin(kScan, kDiceSound, 0, 100);
        d.lin(kBlur, kDiceSound, 0, 80);
        d.lin(kShimmer, kDiceSound, 10, 45).rest(0, 0.6f);
        d.lin(kMatch, kDiceSound, 0, 90);
        d.log(kFragment, kDiceSound, 40, 400);
        d.pick(kSlice, kDiceSound, {loom::kSliceOnset, loom::kSliceOnset, loom::kSliceGrid});
        d.lin(kWidth, kDiceSound, 20, 100);
        d.log(kCutoff, kDiceSound, kDiceCutoff[0], kDiceCutoff[1]);
        d.lin(kResonance, kDiceSound, 0, 50);
        d.pick(kFilterMode, kDiceSound, {kLowPass, kLowPass, kLowPass, kLowPass, kBandPass, kHighPass});
        d.lin(kEnvAmt, kDiceSound, -20, 50).rest(0, 0.5f);
        d.log(kAttack, kDiceSound, 2, 1500);
        d.log(kDecay, kDiceSound, 200, 5000);
        d.lin(kSustain, kDiceSound, 50, 100);
        d.log(kRelease, kDiceSound, 150, 6000);
        d.lin(kVelSens, kDiceSound, 20, 80);
        d.lin(kGlide, kDiceSound, 10, 250).rest(0, 0.8f);

        d.lin(kWow, kDiceMotion, 5, 50).rest(0, 0.4f);
        d.lin(kFlutter, kDiceMotion, 5, 40).rest(0, 0.5f);
        d.lin(kShuffle, kDiceMotion, 5, 60).rest(0, 0.5f);
        d.lin(kWander, kDiceMotion, 10, 70).rest(0, 0.4f);
        d.lin(kDrift, kDiceMotion, 5, 50).rest(0, 0.4f);
        d.pick(kLfoSync, kDiceMotion, {0, 0, 1});
        d.log(kLfoRate, kDiceMotion, 0.05f, 6.0f);
        // 1/16, 1/8, 1/8D (9), 1/4, 1/2, 1/1, 2/1 (16)
        d.pick(kLfoDiv, kDiceMotion, {kDivisionSixteenth, kDivisionEighth, 9, kDivisionQuarter, kDivisionHalf, kDivisionBar, 16});
        d.pick(kLfoShape, kDiceMotion, {0, 0, 1, 1, 2, 3, 4, 5, 5});
        d.lin(kLfoPitch, kDiceMotion, -0.5f, 0.5f).rest(0, 0.7f);
        d.lin(kLfoCutoff, kDiceMotion, -40, 40).rest(0, 0.5f);
        d.lin(kLfoPos, kDiceMotion, -30, 30).rest(0, 0.6f);
    }

    // The engine block a parameter belongs to, or -1 when every engine uses it.
    static int engineOf(int i)
    {
        if (i >= kPhase && i <= kReverse) return loom::kTape;
        if (i >= kStretch && i <= kShimmer) return loom::kSmear;
        if (i >= kMatch && i <= kWander) return loom::kMosaic;
        return -1;
    }

    // A press of Dice (audio thread): roll what Dice Mode names, then keep the result playable.
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clamp(getInt(kDiceMode), 0, (int)peacock::kNumDiceModes - 1);
        const int engine = clamp(getInt(kEngine), 0, loom::kNumEngines - 1);
        const Sweep sweep0 = sweep();
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this, engine](int i, float v) {
            const int e = engineOf(i);
            if (e < 0 || e == engine) set(i, v);
        });
        if (mode == peacock::kDiceNudge) diced(kFilterMode, (float)sweep0.mode);   // LP to HP is no small step
        const bool sound = mode != peacock::kDiceMotionOnly, motion = mode != peacock::kDiceSoundOnly;
        keepFilter(sweep0, sound, motion, mode != peacock::kDiceNudge);
    }

    void diced(int i, float plain)
    {
        if (std::fabs(plain - get(i)) <= 1.0e-6f * std::fmax(1.0f, std::fabs(plain))) return;
        set(i, plain);
        dice_.mark(i);
    }

    // How far the filter sweeps: the cutoff the envelope (Env Amt, +-4 octaves) and the LFO
    // (LFO>Cutoff, +-3 octaves) reach at their lowest and highest (Plume's rule).
    struct Sweep
    {
        int mode;
        float cutoff, env, lfo;
        float down() const { return 4.0f * std::fmin(env, 0.0f) - 3.0f * std::fabs(lfo); }
        float up() const { return 4.0f * std::fmax(env, 0.0f) + 3.0f * std::fabs(lfo); }
        float lowest() const { return cutoff * std::exp2(down()); }
        float highest() const { return cutoff * std::exp2(up()); }
    };
    Sweep sweep() const
    {
        return {clamp(getInt(kFilterMode), 0, 2), get(kCutoff), get(kEnvAmt) * 0.01f, get(kLfoCutoff) * 0.01f};
    }

    // A roll leaves the filter sweeping inside its mode's band (kDiceBand), or no further outside
    // it than the patch was before the roll (Plume's keepFilter).
    void keepFilter(const Sweep& before, bool sound, bool motion, bool drawn)
    {
        Sweep s = sweep();
        auto band = [&](int mode, float* lo, float* hi) {
            *lo = kDiceBand[mode][0];
            *hi = kDiceBand[mode][1];
            if (mode == before.mode) { *lo = std::fmin(*lo, before.lowest()); *hi = std::fmax(*hi, before.highest()); }
        };
        float lo, hi;
        band(s.mode, &lo, &hi);
        if (sound)
        {
            const float room = std::log2(hi / lo);
            if (4.0f * std::fabs(s.env) + 6.0f * std::fabs(s.lfo) > room)
                s.env = std::copysign(std::fmax(0.0f, (room - 6.0f * std::fabs(s.lfo)) * 0.25f), s.env);
            if (motion && 6.0f * std::fabs(s.lfo) > room) s.lfo = std::copysign(room / 6.0f, s.lfo);
            if (4.0f * std::fabs(s.env) + 6.0f * std::fabs(s.lfo) > room * 1.0001f)
            {
                s.mode = kLowPass;
                band(s.mode, &lo, &hi);
            }
            const float floor = std::fmax(lo * std::exp2(-s.down()), 40.0f);
            const float ceiling = std::fmax(std::fmin(hi * std::exp2(-s.up()), 18000.0f), floor);
            const float u = std::log(s.cutoff / kDiceCutoff[0]) / std::log(kDiceCutoff[1] / kDiceCutoff[0]);
            s.cutoff = drawn ? floor * std::pow(ceiling / floor, clamp(u, 0.0f, 1.0f)) : clamp(s.cutoff, floor, ceiling);
            diced(kFilterMode, (float)s.mode);
            diced(kCutoff, s.cutoff);
            diced(kEnvAmt, s.env * 100.0f);
        }
        else
        {
            const float room = std::fmin(std::log2(s.cutoff / lo) + 4.0f * std::fmin(s.env, 0.0f),
                                         std::log2(hi / s.cutoff) - 4.0f * std::fmax(s.env, 0.0f));
            s.lfo = std::copysign(std::fmin(std::fabs(s.lfo), std::fmax(0.0f, room / 3.0f)), s.lfo);
        }
        if (motion) diced(kLfoCutoff, s.lfo * 100.0f);
    }

    // -------------------------------------------------------------------- sources and smear

    // File source: no file loaded plays Aurora, as Source = File does before anything is opened.
    const loom::Source& sourceFor(int index) const
    {
        if (index == loom::kFileSlot && file_ != nullptr && file_->loaded()) return *file_;
        return bank_->get(index);
    }

    // Names the source sourceFor(index) plays, for the smear bank and the waveform.
    uint32_t sourceKey(int index) const
    {
        if (index == loom::kFileSlot && file_ != nullptr && file_->loaded()) return 0x100u + fileGen_;
        return 1u + (uint32_t)bank_->plays[index >= 0 && index < loom::kNumFactory ? index : 0];
    }

    bool voicesRead(const loom::Source& s) const
    {
        for (const Voice& v : voices_)
            if (v.env.isActive() && (v.tape.reads(&s) || v.smear.reads(&s) || v.mosaic.reads(&s))) return true;
        return false;
    }

    bool grainsRead(const loom::SmearBank* b) const
    {
        for (const Voice& v : voices_)
            if (v.env.isActive() && v.smear.reads(b)) return true;
        return false;
    }

    // Block start: take a finished smear bank, free the ones no grain reads, ask for the bank the
    // selected source and region need while Smear plays, and keep Status's "Weaving" current.
    void tendSmear(const loom::Source& src)
    {
        int free = -1;
        for (int k = 0; k < kRetired; ++k)
            if (retired_[k] == nullptr) { free = k; break; }
        if (free >= 0)
            if (loom::SmearBank* b = weaver_.banks.take())
            {
                retired_[free] = smear_;
                smear_ = b;
            }
        for (loom::SmearBank*& b : retired_)
            if (b != nullptr && !grainsRead(b) && weaver_.banks.binHasRoom())
            {
                weaver_.banks.discard(b);
                b = nullptr;
            }

        bool want = s_.engine == loom::kSmear;
        for (const Voice& v : voices_)
            if (v.env.isActive() && v.plays(loom::kSmear)) want = true;
        const uint32_t key = sourceKey(s_.source);
        const int len0 = src.level[0].length;
        const loom::Region r = loom::Region::from(s_.region, len0 > 0 ? std::fmin(1.0, kMinRegionSamples / (double)len0) : 1.0, 0.0);
        const float lo = (float)r.lo, hi = (float)r.hi;
        const float blur = std::round(s_.blur * 20.0f) / 20.0f;   // 5 % steps: a turn of the knob is a few renders
        const bool have = smear_ != nullptr && smear_->key == key && smear_->lo == (double)lo && smear_->hi == (double)hi &&
                          smear_->blur == blur;
        const bool asked = weaver_.requested() == &src && reqKey_ == key && reqLo_ == lo && reqHi_ == hi && reqBlur_ == blur;
        if (want && !have && !asked)
        {
            weaver_.request(&src, key, lo, hi, blur);
            reqKey_ = key;
            reqLo_ = lo;
            reqHi_ = hi;
            reqBlur_ = blur;
        }
        else if (draining_ != nullptr && weaver_.requested() == draining_)
        {
            weaver_.request(nullptr, 0, 0.0f, 0.0f, 0.0f);   // the file it names is going: never read it again
            reqKey_ = 0;
        }
        const int pct = want && !have ? (int)(weaver_.progress() * 100.0f) / 10 * 10 : -1;
        if (pct != weavingShown_.load(std::memory_order_relaxed))
        {
            weavingShown_.store(pct, std::memory_order_relaxed);
            nudge(kStatus);
        }
    }

    // ------------------------------------------------------------------------------ browser

    // Block start: a newly loaded file, a press of Open or Back, a new View from the loader.
    void takeBrowserUpdates()
    {
        if (draining_ == nullptr && browser_.sources.binHasRoom())
            if (loom::Source* s = browser_.sources.take())
            {
                draining_ = file_;
                file_ = s;
                ++fileGen_;
            }

        // A press acts on the folder the screen showed until now, so before the View changes.
        if (getNormalised(kOpen) >= 0.5f)
        {
            setNormalised(kOpen, 0.0f);
            unreported_[kOpen] = true;
            if (const loom::View* v = browser_.view())
                browser_.pressOpen(v->listing->id, loom::cursorIndex(getNormalised(kBrowse), (int)v->listing->entries.size()));
        }
        if (getNormalised(kBack) >= 0.5f)
        {
            setNormalised(kBack, 0.0f);
            unreported_[kBack] = true;
            browser_.pressBack();
        }

        const loom::Browser::Taken taken = browser_.takeView();
        if (const loom::View* v = taken.view)
        {
            const int count = (int)v->listing->entries.size();
            if (v->cursor >= 0 || v->listing->id != listingShown_)
                moveBrowse(v->cursor >= 0 ? v->cursor : loom::cursorIndex(getNormalised(kBrowse), count), count);
            if (v->toFile)
            {
                set(kSource, (float)loom::kFileSlot);
                unreported_[kSource] = true;
            }
            if (taken.fileChanged) nudge(kFile);
            if (taken.statusChanged) nudge(kStatus);
        }
    }

    // Puts Browse on entry `index`. When the value would not change it moves by 1e-5 (well inside
    // the entry), because the MPC re-reads a text only when the value it is told about changes.
    void moveBrowse(int index, int count)
    {
        float v = count > 1 ? (float)index / (float)(count - 1) : 0.0f;
        if (std::fabs(getNormalised(kBrowse) - v) < 1.0e-7f) v += v < 0.5f ? 1.0e-5f : -1.0e-5f;
        setNormalised(kBrowse, v);
        unreported_[kBrowse] = true;
    }

    // A read-only text parameter whose text changed: move its value so the MPC re-reads the text.
    void nudge(int i)
    {
        if (unreported_[i]) return;   // a report is already due and will carry the newest text
        setNormalised(i, getNormalised(i) < 0.0005f ? 0.001f : 0.0f);
        unreported_[i] = true;
    }

    // Block end: rows after a cursor or folder change, the waveform after a source change, then
    // at most kReportsPerTick reports to the host per 1/30 s.
    void publishBrowser(int numFrames)
    {
        if (const loom::View* v = browser_.view())
        {
            const int cursor = loom::cursorIndex(getNormalised(kBrowse), (int)v->listing->entries.size());
            if (v->listing->id != listingShown_ || cursor != cursorShown_)
            {
                if (v->listing->id != listingShown_) nudge(kFolder);
                listingShown_ = v->listing->id;
                cursorShown_ = cursor;
                for (int r = 0; r < kNumRows; ++r) nudge(kRow1 + r);
            }
        }

        const uint32_t waveKey = sourceKey(s_.source);
        if (waveKey != waveShown_)
        {
            waveShown_ = waveKey;
            const loom::Source& src = sourceFor(s_.source);
            for (int k = 0; k < loom::kWavePoints; ++k)
            {
                setNormalised(kWave1 + k, src.peaks[k]);
                unreported_[kWave1 + k] = true;
            }
        }

        reportIn_ -= numFrames;
        if (reportIn_ > 0) return;
        reportIn_ = (int)(sr_ / kScreenHz);
        int budget = kReportsPerTick;
        auto report = [&](int i) {
            if (!unreported_[i] || budget == 0) return;
            unreported_[i] = false;
            notifyHostParameterChanged(i);
            --budget;
        };
        report(kSource);
        for (int i = kBrowse; i < kNumParams; ++i) report(i);
    }

    std::shared_ptr<const loom::SourceBank> bank_;
    loom::Weaver weaver_;                 // before browser_: the loader thread runs it until browser_.stop()
    loom::Browser browser_;
    loom::Source* file_ = nullptr;        // audio thread
    loom::Source* draining_ = nullptr;    // audio thread: the file file_ replaced, until no voice reads it
    uint32_t fileGen_ = 0;
    loom::SmearBank* smear_ = nullptr;    // audio thread: the newest smear bank
    loom::SmearBank* retired_[kRetired] = {};
    uint32_t reqKey_ = 0;
    float reqLo_ = -1.0f, reqHi_ = -1.0f, reqBlur_ = -1.0f;
    std::atomic<int> weavingShown_{-1};   // Status while a bank is missing: percent done (tens), or -1
    const loom::Source* lastSource_ = nullptr;
    bool unreported_[kNumParams] = {};
    uint32_t listingShown_ = ~0u, waveShown_ = ~0u;
    int cursorShown_ = -1, reportIn_ = 0;

    loom::Settings s_;
    float widthTarget_ = 0.5f;            // Width's knob; s_.width glides to it
    struct Glide { float target = 0.0f, value = 0.0f; };
    enum { kGlideCutoff = 0, kGlideReso, kGlideEnvAmt, kGlideLfoPitch, kGlideLfoCut, kGlideLfoPos, kNumGlides };
    Glide glide_[kNumGlides];
    int engine_ = loom::kTape;
    Voice voices_[kNumVoices];
    std::vector<int16_t> overdub_;        // every voice's overdub line (TapeVoice::buf)
    using Voices = peacock::Voices<kNumVoices>;
    Voices alloc_;
    uint32_t order_[kNumVoices] = {};
    uint32_t noteCount_ = 0;
    int stack_[kStack] = {};
    int stackSize_ = 0;
    bool monoSustained_ = false;
    static constexpr int kHeldMidi = 64;
    std::array<mpc::MidiEvent, kHeldMidi> heldMidi_{};   // MIDI that waits out a program change's fade
    int numHeldMidi_ = 0;
    int holdLeft_ = 0;                                   // samples left of that fade
    bool holdEnded_ = false;
    float bendSemis_ = 0.0f;
    float glideKey_ = -1.0f, glideCoef_[kChunk + 1] = {};
    loom::Lfo lfo_;
    int lfoShape_ = 0;
    float lfoOut_ = 0.0f;
    float regionKnobs_[4] = {0.0f, 1.0f, 0.0f, 1.0f};
    loom::Region region_;
    loom::CutoffTable cutoffTable_;
    loom::Rates rates_;
    loom::QuarterSine qs_;
    Smoother outGain_;
    float modeMix_[3] = {1.0f, 0.0f, 0.0f};
    float envKey_[4] = {-1.0f, 0.0f, 0.0f, 0.0f};
    float sr_ = 44100.0f;
    peacock::VizValue vizPos_, vizLevel_, vizEngine_, vizVoice_[kNumVoices];
    peacock::Dice dice_;
    uint32_t frames_ = 0;
};

MPC_PLUGIN_ENTRY(Loom)
