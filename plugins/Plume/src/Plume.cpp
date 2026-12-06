// Plume - polyphonic granular synth for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Signal flow per voice (one voice per held note, 8 voices):
//
//   scheduler (Density, +-30 % random spacing)
//     -> grain at playhead + LFO>Pos + Spray (+ the voice's drift) inside the region, pitch =
//        note + Transpose + Pitch Rnd (+ the voice's drift) (+ Shift Int with probability
//        Shift Amt), reversed with probability Reverse, panned by Spread, shaped by Window,
//        normalised by the expected overlap
//     -> sum of the voice's grains (stereo)
//     -> SVF, LP/BP/HP crossfaded, cutoff + Env Amt x envelope + LFO>Cutoff x LFO
//     -> amp ADSR x velocity
//   voices summed -> Output gain -> safety soft clip above -2 dBFS -> out
//
// Data shapes (each piece of state has one owner):
//   SourceBank (SourceBank.h)  immutable after the constructor, shared by every instance:
//                              per slot three int16 levels (1, 1/2, 1/4 rate) that loop seamlessly.
//   file_                      the File source: a WAV opened with the browser (Browser.h), built
//                              on the loader thread and taken at block start. The one it replaces
//                              drains: its grains finish on it, then it goes back to the loader to
//                              be freed (draining_). The audio thread never frees a source.
//   Region                     Start, End, Loop Start and Loop End (each gliding 30 ms to its
//                              knob) turned into lo <= loopLo <= loopHi <= hi, fractions of the
//                              source, once per chunk:
//                                - lo..hi is the lower to the higher of Start and End (End below
//                                  Start swaps them), at least 256 samples wide (or the whole
//                                  source when it is shorter). Grains never read outside it.
//                                - the loop is Loop Start..Loop End the same way, clamped into
//                                  lo..hi: a loop outside the region shrinks to its nearer end,
//                                  and a loop of zero length holds the playhead on that point.
//                                - ring: lo..hi is the whole source, which loops seamlessly, so
//                                  grains and scatter wrap round it (as before the region).
//                                  Otherwise each grain is placed so everything it reads lies
//                                  inside: the playhead swung by LFO>Pos is clamped into the room
//                                  the grain needs, Spray's scatter is mirrored back from that
//                                  room's ends, and a grain longer than the region is shortened
//                                  to fit. No grain crosses an edge, so there is no jump to click.
//   Voice                      one held or releasing note. Owns its grain pool (at most 16
//                              PlumeGrains, packed), its Scheduler (countdown to the next grain,
//                              random generator), its playhead (head, a fraction of the source),
//                              ADSR and stereo SVF. On note on the playhead starts at Position
//                              between Start (0 %) and End (100 %). Scan moves it; forward it runs
//                              into the loop at Loop End (at End when it starts past the loop) and
//                              goes on from Loop Start, backward the mirror image, so once it is
//                              in the loop it stays there. Turning Position moves held playheads
//                              along the same path. LFO>Pos swings grains +-half the region round it.
//   PlumeGrain                 peacock::Grain plus the level it reads (data pointer, length).
//                              Everything is fixed at spawn, so moving the region never moves a
//                              sounding grain.
//   totalGrains_               grains alive across all voices; spawning stops at 64. Voices
//                              spawn newest first each chunk, so the oldest notes are the ones
//                              refused when the pool is full.
//   peacock::Voices<8>         which note owns which voice, sustain pedal, and which voice gives
//                              way (Steal). With Steal on Released (the default) a held key is
//                              never cut: a note that finds every voice held does not sound.
//                              A stolen voice keeps its grains, filter and envelope level (the
//                              new note's envelope retriggers from there); a cut voice fades out
//                              in 8 ms. Pitch bend is +-2 semitones (bendSemis_).
//   pitchDrift_, placeDrift_   Drift: the core's Drift<T> (shared/peacock/analog.h), one lane per
//                              voice, each on its own seed, stepped every 64 samples whatever the
//                              chunks. Each voice's pitch wanders up to 25 ct and its grains'
//                              place up to 150 ms of source (at most a quarter of the region)
//                              round the playhead, at Drift 100 %. Grains take both at spawn, like
//                              everything else, so Drift never moves a sounding grain. At Drift 0
//                              (driftAmt_ exactly 0) the spawn runs the 1.0.0 arithmetic.
//   dice_                      the Dice button's rules (setupDice) and the values it still has to
//                              report. A press rolls at the start of a block (takeDice), then
//                              keepFilter and keepCloud pull back what would be near silence or
//                              too many grains. Source, the browser, the region, Steal, Key Track
//                              and Output are never rolled, so a loaded sample keeps playing.
//
// Programs are prefixes of the parameter list ending before Browse (addPrograms), so they never
// reach the browser, the region, Steal, Dice, Dice Mode or Drift. Program 0, Init, is the defaults.
//
// Rendering runs in chunks of at most 64 samples (also split at MIDI events): per chunk the
// LFO steps once, each voice schedules its grain starts, renders every grain over the chunk
// (grain-outer loop, 4-point interpolation), then filters and applies its envelope per sample.
// Filter coefficients update every 16 samples (1.5 ms at 44.1 kHz; the LFO steps every 64). No transcendental call runs per sample.

#include "mpc_plugin.h"
#include "dsp/adsr.h"
#include "dsp/lfo.h"
#include "dsp/math.h"
#include "dsp/midi_cc.h"
#include "dsp/smoother.h"
#include "dsp/tempo.h"

#include "Browser.h"
#include "SourceBank.h"
#include "../../../shared/peacock/analog.h"
#include "../../../shared/peacock/desktop.h"
#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/grain.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/voices.h"

#include <cmath>
#include <cstring>
#include <memory>

using namespace mpc::dsp;

namespace {

enum Params
{
    kOutput = 0, kSource, kPosition, kScan, kSize, kDensity, kSpray, kPitchRnd, kShiftInt, kShiftAmt,
    kReverse, kWindow, kSpread, kAttack, kDecay, kSustain, kRelease, kCutoff, kResonance, kFilterMode,
    kEnvAmt, kVelSens, kTranspose, kKeyTrack, kLfoSync, kLfoRate, kLfoDiv, kLfoShape, kLfoPos, kLfoCutoff,
    kLfoSize, kVizGrains, kVizPos, kVizLevel,
    // The sample browser (Browser.h). Browse picks an entry, Open and Back act when set to On
    // (Plume puts them back to Off), the rest are read-only text and the waveform for the skin.
    kBrowse, kOpen, kBack, kRow1,
    kFile = kRow1 + 7, kStatus, kWave1,
    kFolder = kWave1 + plume::kWavePoints,
    // Appended after the browser: ids and order never change once shipped.
    kStart, kEnd, kLoopStart, kLoopEnd, kSteal,
    kDice, kDiceMode,             // the Dice button (momentary) and what it rolls
    kDrift,                       // appended after 1.0.0
    kNumParams
};
constexpr int kNumRows = kFile - kRow1;   // Row 4 is the entry under the cursor
enum FilterMode { kLowPass = 0, kBandPass, kHighPass };

constexpr int kNumVoices = 8;
constexpr int kGrainsPerVoice = 16;
constexpr int kMaxGrains = 64;
constexpr int kChunk = 64;
constexpr int kFilterInterval = 16;
constexpr float kVoiceGain = 0.42f;      // a 4-note chord of a typical source: about -19 dBFS RMS, peaks near -5
constexpr float kJitter = 0.3f;          // +-30 % random grain spacing
constexpr float kKillMs = 8.0f;          // all-sound-off, reset and cut-voice fade
constexpr float kRegionGlideMs = 30.0f;  // Start, End, Loop Start and Loop End follow their knobs
constexpr float kSustainGlideMs = 20.0f; // a held note follows a Sustain jump (a roll) over this long, per 100 %
constexpr double kMinRegionSamples = 256.0;
constexpr float kBendRange = 2.0f;       // semitones
// Drift at 100 %: the core's Drift<T> (about -1..1, RMS 0.4) scaled to 25 ct of pitch, so 10 ct
// RMS like the rest of the set, and to 150 ms of source (60 ms RMS) of grain place, at most a
// quarter of the region. The place wanders slower than the pitch.
constexpr float kDriftCents = 25.0f;
constexpr float kDriftHz = 0.35f;
constexpr float kDriftPlaceMs = 150.0f;
constexpr double kDriftPlaceMaxRegion = 0.25;
constexpr float kDriftPlaceHz = 0.2f;
constexpr float kDriftGlideMs = 20.0f;
constexpr float kScreenHz = 30.0f;       // browser parameters are reported to the host at most this often
constexpr int kReportsPerTick = 16;      // and at most this many per report (a new waveform takes 2 ticks)
const float kShiftSemis[6] = {12.0f, 7.0f, -12.0f, 24.0f, 19.0f, 5.0f};
// Where a rolled filter may sweep (Hz), per FilterMode. Measured on the eight sources with a
// 4-note chord, each band's edges cost at most about 6 dB: a low pass under 1.2 kHz dulls
// Breath, a band pass above 1.2 kHz or a high pass above 300 Hz guts Mallets and Glass.
constexpr float kDiceBand[3][2] = {{1200.0f, 1.0e6f}, {400.0f, 1200.0f}, {40.0f, 300.0f}};
constexpr float kDiceCutoff[2] = {400.0f, 18000.0f};   // the Cutoff rule, before the band
constexpr float kDiceMinOverlap = 1.5f;       // grains per voice on average: sparser plays mostly gaps
constexpr float kDiceMinOverlapPerc = 3.0f;   // the same for the Perc window, whose grains are mostly decay
constexpr float kDiceMaxOverlap = 10.0f;      // at the longest LFO>Size: a 4-note chord stays under 40 grains

struct PlumeGrain : peacock::Grain
{
    const int16_t* data = nullptr;
    int length = 0;
};

// v folded into [a, b] by mirroring at both ends however far it went; a when the range is empty.
inline double mirror(double v, double a, double b)
{
    const double w = b - a;
    if (!(w > 0.0)) return a;
    const double m = (v - a) - std::floor((v - a) / (2.0 * w)) * (2.0 * w);   // 0..2w
    return clamp(a + w - std::fabs(m - w), a, b);
}

// Where grains may read and where the playhead loops, fractions of the source:
// lo <= loopLo <= loopHi <= hi. Built once per chunk from the gliding knobs (see the top).
struct Region
{
    double lo = 0.0, hi = 1.0, loopLo = 0.0, loopHi = 1.0;
    bool ring = true;   // lo..hi is the whole (seamlessly looping) source

    // knobs: Start, End, Loop Start, Loop End (0..1). minWidth: 256 samples as a fraction, at most 1.
    static Region from(const float* knobs, double minWidth)
    {
        Region r;
        r.lo = std::fmin(knobs[0], knobs[1]);
        r.hi = std::fmax(knobs[0], knobs[1]);
        if (r.hi - r.lo < minWidth)
        {
            r.hi = std::fmin(1.0, r.lo + minWidth);
            r.lo = r.hi - minWidth;
        }
        r.loopLo = clamp((double)std::fmin(knobs[2], knobs[3]), r.lo, r.hi);
        r.loopHi = clamp((double)std::fmax(knobs[2], knobs[3]), r.lo, r.hi);
        r.ring = r.lo <= 0.0 && r.hi >= 1.0;
        return r;
    }

    // The playhead after moving dx. Forward it is caught at Loop End (at End when it is past the
    // loop) and goes on from Loop Start; backward the mirror image. Inside the loop it stays there.
    double advance(double x, double dx) const
    {
        x = clamp(x, lo, hi);
        const double w = loopHi - loopLo;
        if (dx > 0.0)
        {
            const double edge = x <= loopHi ? loopHi : hi;
            x += dx;
            if (x > edge) x = w > 0.0 ? loopLo + std::fmod(x - edge, w) : loopLo;
        }
        else if (dx < 0.0)
        {
            const double edge = x >= loopLo ? loopLo : lo;
            x += dx;
            if (x < edge) x = w > 0.0 ? loopHi - std::fmod(edge - x, w) : loopHi;
        }
        return x;
    }
};

// tan(pi fc / sr) against log2(fc / 10 Hz), 64 points per octave, so a modulated cutoff costs
// a table lookup instead of exp2 + tan (linear interpolation error < 0.01 %).
struct CutoffTable
{
    static constexpr int kPerOctave = 64;
    static constexpr int kSize = kPerOctave * 13 + 2;   // 10 Hz .. 81 kHz, enough for any sr
    float g[kSize];
    float maxIndex = 0.0f;

    void prepare(float sampleRate)
    {
        const float top = 0.45f * sampleRate;
        maxIndex = std::fmin((float)(kSize - 2), std::log2(top / 10.0f) * kPerOctave);
        for (int i = 0; i < kSize; ++i)
        {
            const float fc = std::fmin(10.0f * std::exp2((float)i / kPerOctave), top);
            g[i] = std::tan(kPi * fc / sampleRate);
        }
    }
    // log2Hz10 = log2(cutoff / 10 Hz); clamped to 10 Hz .. 0.45 sr.
    float lookup(float log2Hz10) const
    {
        const float x = clamp(log2Hz10 * kPerOctave, 0.0f, maxIndex);
        const int i = (int)x;
        return g[i] + (x - (float)i) * (g[i + 1] - g[i]);
    }
};

// Stereo TPT state variable filter state with one set of coefficients for both channels.
// The per-sample update lives in Plume::renderVoice (both channels in one 2-lane vector).
struct StereoSvf
{
    float g = 0.1f, k = 2.0f, a1 = 1.0f, a2 = 0.0f, a3 = 0.0f;
    float s1[2] = {0, 0}, s2[2] = {0, 0};

    void set(float gain, float reso01)
    {
        g = gain;
        k = 2.0f - 1.9f * reso01;
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    void reset() { s1[0] = s1[1] = s2[0] = s2[1] = 0.0f; }
    // A silent voice's filter decays toward zero forever; cut it off below -400 dB.
    void flushTiny()
    {
        for (int c = 0; c < 2; ++c)
        {
            if (std::fabs(s1[c]) < 1.0e-20f) s1[c] = 0.0f;
            if (std::fabs(s2[c]) < 1.0e-20f) s2[c] = 0.0f;
        }
    }
};

struct Voice
{
    peacock::GrainPool<PlumeGrain, kGrainsPerVoice> grains;
    peacock::Scheduler sched;
    ADSR env;
    StereoSvf filter;
    double head = 0.3;          // playhead, fraction of the source, inside the region
    int note = 60;
    float velTarget = 1.0f;     // velocity gain for this note
    float velGain = 1.0f;       // ramps to velTarget (a stolen voice changes level without a click)
    float cutOct = 0.0f;        // smoothed cutoff offset in octaves
    float sustain = 1.0f;       // the sustain env holds: glides to Sustain, as the env would step a held note
    bool killing = false;       // fast fade (all sound off / reset)
    float driftSemis = 0.0f;    // Drift, every 64 samples: this voice's pitch offset (semitones)
    float driftPlace = 0.0f;    // and grain place (-1..1 x Drift; spawnGrains scales it to the source)
};

inline float safetyClip(float x)
{
    const float a = std::fabs(x);
    if (a <= 0.8f) return x;
    const float y = 0.8f + 0.2f * fastTanh((a - 0.8f) * 5.0f);
    return x < 0.0f ? -y : y;
}

} // namespace

class Plume : public mpc::Plugin, public peacock::DesktopHooks
{
public:
    Plume() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        std::vector<std::string> sources;
        for (int i = 0; i < plume::kNumFactory; ++i) sources.push_back(plume::factoryNames()[i]);
        sources.push_back("File");

        addParam(floatParam("out",    "Output",    -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(choiceParam("src",   "Source",    sources, 0));
        // The defaults are Init: the source as recorded, followed in real time, one clean grain stream.
        addParam(floatParam("pos",    "Position",  0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("scan",   "Scan",      -200.0f, 200.0f, 100.0f, "%", 0));
        addParam(logParam  ("size",   "Size",      10.0f, 1000.0f, 100.0f, "ms", 0));
        addParam(logParam  ("dens",   "Density",   1.0f, 120.0f, 30.0f, "Hz", 1));
        addParam(floatParam("spray",  "Spray",     0.0f, 2000.0f, 10.0f, "ms", 0, 0.4f));
        addParam(floatParam("jit",    "Pitch Rnd", 0.0f, 1200.0f, 0.0f, "ct", 0, 0.35f));
        addParam(choiceParam("shint", "Shift Int", {"+12", "+7", "-12", "+24", "+19", "+5"}, 0));
        addParam(floatParam("shamt",  "Shift Amt", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("rev",    "Reverse",   0.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("win",   "Window",    peacock::windowNames(), 0));
        addParam(floatParam("spread", "Spread",    0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam  ("atk",    "Attack",    1.0f, 10000.0f, 5.0f, "ms", 0));
        addParam(logParam  ("dec",    "Decay",     5.0f, 10000.0f, 1000.0f, "ms", 0));
        addParam(floatParam("sus",    "Sustain",   0.0f, 100.0f, 100.0f, "%", 0));
        addParam(logParam  ("rel",    "Release",   5.0f, 20000.0f, 200.0f, "ms", 0));
        addParam(logParam  ("cut",    "Cutoff",    40.0f, 18000.0f, 18000.0f, "Hz", 0));
        addParam(floatParam("res",    "Resonance", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(choiceParam("fmode", "Filter",    {"LP", "BP", "HP"}, 0));
        addParam(floatParam("fenv",   "Env Amt",   -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("vel",    "Vel Sens",  0.0f, 100.0f, 60.0f, "%", 0));
        addParam(intParam  ("trans",  "Transpose", -24, 24, 0, "st"));
        addParam(boolParam ("ktrk",   "Key Track", true));
        addParam(boolParam ("lsync",  "LFO Sync",  false));
        addParam(logParam  ("lrate",  "LFO Rate",  0.02f, 20.0f, 1.0f, "Hz", 2));
        addParam(choiceParam("ldiv",  "LFO Div",   divisionNames(), kDivisionQuarter));
        addParam(choiceParam("lshape","LFO Shape", LFO::shapeNames(), 0));
        addParam(floatParam("l2pos",  "LFO>Pos",   -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("l2cut",  "LFO>Cutoff",-100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("l2size", "LFO>Size",  -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(peacock::vizParam("vgrain", "Viz Grains"));
        addParam(peacock::vizParam("vpos",   "Viz Pos"));
        addParam(peacock::vizParam("vlvl",   "Viz Level"));
        addParam(floatParam("brws",   "Browse",    0.0f, 1.0f, 0.0f, "", 3));
        addParam(boolParam ("open",   "Open",      false));
        addParam(boolParam ("back",   "Back",      false));
        for (int r = 1; r <= kNumRows; ++r)
            addParam(peacock::vizParam(("row" + std::to_string(r)).c_str(), ("Row " + std::to_string(r)).c_str()));
        addParam(peacock::vizParam("file", "File"));
        addParam(peacock::vizParam("stat", "Status"));
        for (int k = 1; k <= plume::kWavePoints; ++k)
            addParam(peacock::vizParam(("wav" + std::to_string(k)).c_str(), ("Wave " + std::to_string(k)).c_str()));
        addParam(peacock::vizParam("fold", "Folder"));
        addParam(floatParam("start",  "Start",      0.0f, 100.0f, 0.0f, "%", 1));
        addParam(floatParam("end",    "End",        0.0f, 100.0f, 100.0f, "%", 1));
        addParam(floatParam("lstart", "Loop Start", 0.0f, 100.0f, 0.0f, "%", 1));
        addParam(floatParam("lend",   "Loop End",   0.0f, 100.0f, 100.0f, "%", 1));
        addParam(choiceParam("steal", "Steal",      peacock::stealLabels(), peacock::kStealReleased));
        addParam(boolParam  ("dice",  "Dice",       false));
        addParam(choiceParam("dmode", "Dice Mode",  peacock::diceModeLabels(), peacock::kDiceAll));
        addParam(floatParam("drift",  "Drift",      0.0f, 100.0f, 0.0f, "%", 0));
        if (numParams() != kNumParams) mpc::log("Plume: parameter count mismatch (%d vs %d)", numParams(), (int)kNumParams);

        addPrograms();
        setupDice();
        windows_.build();
        bank_ = plume::acquireSourceBank();
    }

    ~Plume() override
    {
        browser_.stop();
        delete file_;
        delete draining_;
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        browser_.start();
        sr_ = (float)sampleRate;
        for (Voice& v : voices_) v.env.setSampleRate(sampleRate);
        lfo_.setSampleRate(sampleRate);
        cutoffTable_.prepare(sr_);
        outGain_.setTime(20.0f, sampleRate);
        vizGrains_.prepare(sampleRate, 200.0f);
        vizPos_.prepare(sampleRate, 0.0f);
        vizLevel_.prepare(sampleRate, 300.0f);

        // A real restart (the MPC re-prepares on every load and block-size change): silence.
        for (int i = 0; i < kNumVoices; ++i)
        {
            Voice& v = voices_[i];
            v.grains.clear();
            v.sched.reset(0x9E3779B9u * (uint32_t)(i + 1));
            v.env.reset();
            v.filter.reset();
            v.killing = false;
            pitchDrift_.seed(i, 0x504C5000u + (uint32_t)i);
            placeDrift_.seed(i, 0x504C5100u + (uint32_t)i);
        }
        pitchDrift_.setRate(kDriftHz, sr_ / (float)kChunk);
        placeDrift_.setRate(kDriftPlaceHz, sr_ / (float)kChunk);
        driftGlide_ = 1.0f - std::exp(-(float)kChunk / (kDriftGlideMs * 0.001f * sr_));
        driftClock_ = 0;
        s_.drift = driftAmt_ = get(kDrift) * 0.01f;
        stepDrift();
        totalGrains_ = 0;
        alloc_.reset();
        snapRegion();
        lfo_.reset();
        lfoSmooth_ = 0.0f;
        snapGlides();
        envKey_[0] = -1.0f;
    }

    // Program change or state load (and after prepare). Held notes fade out over 8 ms instead
    // of being cut, so a program change never clicks and never leaves a voice stuck. With
    // nothing sounding, the new patch starts as it is, not gliding in from the old one.
    void reset() override
    {
        alloc_.allNotesOff([](int) {});
        bool sounding = false;
        for (Voice& v : voices_)
            if (v.env.isActive())
            {
                fadeOut(v);
                sounding = true;
            }
        if (!sounding) snapGlides();
        envKey_[0] = -1.0f;
        snapRegion();
        vizGrains_.reset();
        vizPos_.reset();
        vizLevel_.reset();
        // A recalled or restored Open, Back or Dice is not a press.
        if (getNormalised(kOpen) >= 0.5f) setNormalised(kOpen, 0.0f);
        if (getNormalised(kBack) >= 0.5f) setNormalised(kBack, 0.0f);
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);
    }

    // The output gain and the filter mode at their values at once, where they otherwise glide
    // (a tail that fades out keeps gliding, so it cannot click).
    void snapGlides()
    {
        outGain_.snap(dbToGain(get(kOutput)));
        for (int m = 0; m < 3; ++m) modeMix_[m] = m == getInt(kFilterMode) ? 1.0f : 0.0f;
    }

    void process(mpc::ProcessContext& ctx) override
    {
        takeDice();
        frames_ += (uint32_t)ctx.numFrames;
        takeBrowserUpdates();
        readSettings(ctx);
        orderVoices();

        int pos = 0;
        for (int e = 0; e < ctx.numMidiEvents; ++e)
        {
            const mpc::MidiEvent& ev = ctx.midi[e];
            if (ev.sampleOffset > pos) { render(ctx, pos, ev.sampleOffset); pos = ev.sampleOffset; }
            handleMidi(ev);
        }
        render(ctx, pos, ctx.numFrames);
        if (draining_ != nullptr && !grainsRead(*draining_) && browser_.sources.binHasRoom())
        {
            browser_.sources.discard(draining_);
            draining_ = nullptr;
        }

        float* L = ctx.outputs[0];
        float* R = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;
        float peak = 0.0f;
        for (int i = 0; i < ctx.numFrames; ++i)
        {
            const float g = outGain_.process();
            const float l = safetyClip(L[i] * g);
            const float r = safetyClip((R ? R[i] : L[i]) * g);
            L[i] = l;
            if (R) R[i] = r;
            peak = std::fmax(peak, std::fmax(std::fabs(l), std::fabs(r)));
        }

        int newest = -1;
        for (int i = 0; i < kNumVoices; ++i)
            if (voices_[i].env.isActive() && (newest < 0 || alloc_.slot(i).order > alloc_.slot(newest).order)) newest = i;
        const float playhead = (float)(newest >= 0 ? voices_[newest].head : startPoint());
        vizGrains_.update(*this, kVizGrains, (float)totalGrains_ / 32.0f, ctx.numFrames);
        vizPos_.update(*this, kVizPos, playhead, ctx.numFrames);
        vizLevel_.update(*this, kVizLevel, peacock::levelToUnit(peak), ctx.numFrames);
        publishBrowser(ctx.numFrames);
        dice_.publish(ctx.numFrames, sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        if (index == kShiftInt)
        {
            out = param(index).display(plainValue) + " st";
            return true;
        }
        if (index == kFolder)
        {
            browser_.read([&](const plume::View* v) { out = v != nullptr ? browser_.where(*v->listing) : std::string(); });
            return true;
        }
        if (index == kBrowse || (index >= kRow1 && index <= kStatus))
        {
            const float browse = index == kBrowse ? plainValue : getNormalised(kBrowse);
            browser_.read([&](const plume::View* v) {
                if (index == kFile) { out = v != nullptr && !v->file.empty() ? v->file : "none"; return; }
                if (index == kStatus) { out = v != nullptr ? v->status : std::string(); return; }
                out.clear();
                if (v == nullptr) return;
                const std::vector<plume::Entry>& e = v->listing->entries;
                const int row = index == kBrowse ? kNumRows / 2 : index - kRow1;
                const int i = plume::cursorIndex(browse, (int)e.size()) + row - kNumRows / 2;
                if (i >= 0 && i < (int)e.size()) out = plume::entryText(e[(size_t)i]);
            });
            return true;
        }
        if (index >= kWave1 && index < kWave1 + plume::kWavePoints)   // the skin reads the value; the plugin rewrites it whenever the source changes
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
        info.name = "Plume";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'G', 'F', 'Z');
        info.version = 1000;
        info.isInstrument = true;
        info.numInputs = 0;
        info.numOutputs = 2;
        return info;
    }

    // Per-block parameter snapshot.
    struct Settings
    {
        int source = 0, window = 0, shiftInt = 0, mode = 0, transpose = 0, steal = 0;
        float position = 0.3f, scan = 0.1f, sizeMs = 120.0f, density = 24.0f, sprayMs = 80.0f, pitchRndCt = 8.0f;
        float shiftAmt = 0.0f, reverse = 0.0f, spread = 0.6f, log2Cutoff = 9.8f, reso = 0.15f, envAmt = 0.0f, velSens = 0.6f;
        float lfoPos = 0.0f, lfoCut = 0.0f, lfoSize = 0.0f, lfoHz = 0.25f, drift = 0.0f;
        float region[4] = {0.0f, 1.0f, 0.0f, 1.0f};   // Start, End, Loop Start, Loop End knobs, 0..1
        bool keyTrack = true;
    } s_;

    void readSettings(const mpc::ProcessContext& ctx)
    {
        s_.source = getInt(kSource);
        s_.position = get(kPosition) * 0.01f;
        s_.scan = get(kScan) * 0.01f;
        s_.sizeMs = get(kSize);
        s_.density = get(kDensity);
        s_.sprayMs = get(kSpray);
        s_.pitchRndCt = get(kPitchRnd);
        s_.shiftInt = clamp(getInt(kShiftInt), 0, 5);
        s_.shiftAmt = get(kShiftAmt) * 0.01f;
        s_.reverse = get(kReverse) * 0.01f;
        s_.window = getInt(kWindow);
        s_.spread = get(kSpread) * 0.01f;
        s_.log2Cutoff = std::log2(get(kCutoff) / 10.0f);
        s_.reso = get(kResonance) * 0.01f;
        s_.mode = clamp(getInt(kFilterMode), 0, 2);
        s_.envAmt = get(kEnvAmt) * 0.01f;
        s_.velSens = get(kVelSens) * 0.01f;
        s_.transpose = getInt(kTranspose);
        s_.keyTrack = getBool(kKeyTrack);
        s_.lfoPos = get(kLfoPos) * 0.01f;
        s_.lfoCut = get(kLfoCutoff) * 0.01f;
        s_.lfoSize = get(kLfoSize) * 0.01f;
        for (int k = 0; k < 4; ++k) s_.region[k] = get(kStart + k) * 0.01f;
        s_.steal = getInt(kSteal);
        s_.drift = get(kDrift) * 0.01f;
        outGain_.setTarget(dbToGain(get(kOutput)));

        // Turning Position moves held playheads by as much as it moves the start point.
        const double moved = (double)(s_.position - lastPosition_) * (double)(regionKnobs_[1] - regionKnobs_[0]);
        lastPosition_ = s_.position;
        if (moved != 0.0)
            for (Voice& v : voices_)
                if (v.env.isActive()) v.head = region_.advance(v.head, moved);

        lfo_.setShape(getInt(kLfoShape));
        if (getBool(kLfoSync))
        {
            const float beats = divisionBeats(getInt(kLfoDiv));
            lfo_.setTempoSync(ctx.transport.bpm, beats);
            s_.lfoHz = beatsToHz(beats, ctx.transport.bpm);
            if (ctx.transport.playing && ctx.transport.ppqValid) lfo_.syncToPpq(ctx.transport.ppqPos);
        }
        else s_.lfoHz = get(kLfoRate);

        // Envelope coefficients cost a few exp/log: recompute only when a stage changes.
        const float key[4] = {get(kAttack), get(kDecay), get(kSustain) * 0.01f, get(kRelease)};
        const bool changed = std::memcmp(key, envKey_, sizeof(key)) != 0;
        if (changed) std::memcpy(envKey_, key, sizeof(key));
        for (Voice& v : voices_)
            if (changed || v.killing) setEnv(v.env, v);
    }

    // A voice's envelope with the current stages, its own (gliding) sustain, and the 8 ms release
    // while it is cut.
    void setEnv(ADSR& env, const Voice& v) const
    {
        env.set(envKey_[0], envKey_[1], v.sustain, v.killing ? kKillMs : envKey_[3]);
    }

    // Newest voice first: when the grain pool is full the oldest notes are refused.
    void orderVoices()
    {
        for (int i = 0; i < kNumVoices; ++i) order_[i] = i;
        for (int i = 1; i < kNumVoices; ++i)
        {
            const int v = order_[i];
            int j = i - 1;
            while (j >= 0 && alloc_.slot(order_[j]).order < alloc_.slot(v).order) { order_[j + 1] = order_[j]; --j; }
            order_[j + 1] = v;
        }
    }

    void handleMidi(const mpc::MidiEvent& ev)
    {
        if (ev.isNoteOn())
        {
            const Voices::Pick pick = alloc_.noteOn(ev.note(), s_.steal, false, kNumVoices,
                                                    [this](int i) { return voices_[i].env.level() * voices_[i].velGain; });
            if (pick.cut >= 0) fadeOut(voices_[pick.cut]);   // voiceFinished() once it is silent (render)
            if (pick.voice < 0) return;                       // every voice is held and Steal spares them
            Voice& v = voices_[pick.voice];
            v.note = ev.note();
            v.velTarget = 1.0f - s_.velSens * (1.0f - (float)ev.velocity() / 127.0f);
            if (!pick.stolen)
            {
                v.velGain = v.velTarget;
                v.filter.reset();
                v.cutOct = targetOctaves(0.0f, 0.0f);
            }
            // A stolen voice keeps its grains: they finish under the new note's envelope,
            // which retriggers from the level it had: the crossfade between the two notes.
            v.head = startPoint();
            v.sched.countdown = 0.0f;
            v.killing = false;
            v.sustain = envKey_[2];
            setEnv(v.env, v);
            v.env.noteOn();
            orderVoices();
        }
        else if (ev.isNoteOff())
        {
            const int vi = alloc_.noteOff(ev.note());
            if (vi >= 0) voices_[vi].env.noteOff();
        }
        else if (ev.isController() && ev.controller() == cc::Sustain)
        {
            alloc_.setSustain(ev.controllerValue() >= 64, [this](int vi) { voices_[vi].env.noteOff(); });
        }
        else if (ev.isAllNotesOff())
        {
            // CC 123 releases normally; CC 120 (all sound off) fades every voice out in 8 ms.
            alloc_.allNotesOff([this](int vi) { voices_[vi].env.noteOff(); });
            if (ev.controller() == 120)
                for (Voice& v : voices_)
                    if (v.env.isActive()) fadeOut(v);
        }
        else if (ev.isPitchBend())
        {
            bendSemis_ = kBendRange * (float)ev.pitchBend() / 8192.0f;
        }
    }

    // An 8 ms release; render() calls voiceFinished() when the voice is silent.
    void fadeOut(Voice& v)
    {
        v.killing = true;
        setEnv(v.env, v);
        v.env.noteOff();
    }

    // Where a note's playhead starts: Position of the way from Start to End, inside the region.
    double startPoint() const
    {
        const double p = regionKnobs_[0] + (double)s_.position * (double)(regionKnobs_[1] - regionKnobs_[0]);
        return clamp(p, region_.lo, region_.hi);
    }

    // After a restart, program change or state load the region is where the knobs are, at once.
    void snapRegion()
    {
        for (int k = 0; k < 4; ++k) regionKnobs_[k] = get(kStart + k) * 0.01f;
        lastPosition_ = get(kPosition) * 0.01f;
    }

    float targetOctaves(float envLevel, float lfo) const
    {
        return clamp(s_.envAmt * 4.0f * envLevel + s_.lfoCut * 3.0f * lfo, -10.0f, 10.0f);
    }

    void render(mpc::ProcessContext& ctx, int from, int to)
    {
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        const plume::Source& src = sourceFor(s_.source);
        const float* window = windows_.shape(s_.window);
        const float meanSq = windows_.meanSquare[clamp(s_.window, 0, peacock::kNumWindowShapes - 1)];

        while (from < to)
        {
            const int n = (to - from) < kChunk ? (to - from) : kChunk;

            // Drift steps every 64 samples, however the chunks fall.
            driftClock_ += n;
            if (driftClock_ >= kChunk)
            {
                driftClock_ -= kChunk;
                stepDrift();
            }

            // Global modulation for this chunk.
            // The LFO steps once per chunk; a ~4 ms one-pole rounds the edges of Square and S&H
            // so a jumping cutoff never pings the filter (at most 15 degrees of lag at 20 Hz).
            lfo_.setFrequency(s_.lfoHz * (float)n);
            lfoSmooth_ += (1.0f - std::exp(-(float)n / (0.004f * sr_))) * (lfo_.process() - lfoSmooth_);
            const float lfo = lfoSmooth_;
            const float sizeMs = clamp(s_.sizeMs * std::exp2(2.0f * s_.lfoSize * lfo), 2.5f, 4000.0f);
            const float sizeSamples = sizeMs * 0.001f * sr_;
            const float level = peacock::overlapGain(s_.density * sizeMs * 0.001f, (float)kGrainsPerVoice, meanSq) * src.scale;

            // The region's knobs glide (30 ms) so a boundary never jumps under a held note.
            const float glide = 1.0f - std::exp(-(float)n / (kRegionGlideMs * 0.001f * sr_));
            for (int k = 0; k < 4; ++k)
            {
                regionKnobs_[k] += glide * (s_.region[k] - regionKnobs_[k]);
                if (std::fabs(s_.region[k] - regionKnobs_[k]) < 1.0e-6f) regionKnobs_[k] = s_.region[k];
            }
            const int len0 = src.level[0].length;
            region_ = Region::from(regionKnobs_, len0 > 0 ? std::fmin(1.0, kMinRegionSamples / (double)len0) : 1.0);

            float modeStart[3], modeStep[3];
            for (int m = 0; m < 3; ++m)
            {
                const float target = m == s_.mode ? 1.0f : 0.0f;
                modeStart[m] = modeMix_[m];
                modeMix_[m] += clamp(target - modeMix_[m], -0.15f, 0.15f);   // 7 chunks (about 10 ms) to switch mode
                modeStep[m] = (modeMix_[m] - modeStart[m]) / (float)n;
            }

            for (int oi = 0; oi < kNumVoices; ++oi)
            {
                const int vi = order_[oi];
                Voice& v = voices_[vi];
                if (!v.env.isActive()) continue;

                spawnGrains(v, src, window, sizeSamples, level, lfo, n);
                renderVoice(v, outL + from, outR + from, n, lfo, modeStart, modeStep);
                if (!v.env.isActive())
                {
                    totalGrains_ -= v.grains.count;
                    v.grains.clear();
                    v.killing = false;
                    alloc_.voiceFinished(vi);
                }
            }
            from += n;
        }
    }

    // Drift's amount glides 20 ms (landing exactly on its knob) and each voice takes its lane of
    // the two wanders. Every 64 samples.
    void stepDrift()
    {
        driftAmt_ += driftGlide_ * (s_.drift - driftAmt_);
        if (std::fabs(s_.drift - driftAmt_) < 1.0e-5f) driftAmt_ = s_.drift;
        const peacock::analog::f8 pitch = pitchDrift_.next(), place = placeDrift_.next();
        for (int i = 0; i < kNumVoices; ++i)
        {
            voices_[i].driftSemis = driftAmt_ * (kDriftCents * 0.01f) * pitch[i];
            voices_[i].driftPlace = driftAmt_ * place[i];
        }
    }

    void spawnGrains(Voice& v, const plume::Source& src, const float* window, float sizeSamples, float level, float lfo, int n)
    {
        const int len0 = src.level[0].length;
        if (len0 <= 0) return;
        const Region& r = region_;
        const double rateRatio = src.rate / (double)sr_;
        const double scanStep = (double)s_.scan * rateRatio / (double)len0;   // fraction per output sample
        const double swing = 0.5 * (double)(s_.lfoPos * lfo) * (r.hi - r.lo);
        const double spray = (double)s_.sprayMs * 0.001 * src.rate / (double)len0;
        float semisBase = (s_.keyTrack ? (float)(v.note - src.rootNote) : 0.0f) + (float)s_.transpose + bendSemis_;
        const float meanSq = windows_.meanSquare[clamp(s_.window, 0, peacock::kNumWindowShapes - 1)];
        // Drift adds to the pitch and the place only when it is on: at 0 this is 1.0.0's arithmetic.
        const bool drifting = driftAmt_ > 0.0f;
        double driftPlace = 0.0;
        if (drifting)
        {
            semisBase += v.driftSemis;
            const double reach = std::fmin((double)kDriftPlaceMs * 0.001 * src.rate / (double)len0,
                                           kDriftPlaceMaxRegion * (r.hi - r.lo));
            driftPlace = (double)v.driftPlace * reach;
        }

        v.sched.run(n, sr_ / s_.density, kJitter, [&](int offset) {
            if (totalGrains_ >= kMaxGrains || v.grains.count >= kGrainsPerVoice) return;
            mpc::dsp::Xorshift32& rng = v.sched.rng;

            double head = r.advance(v.head, (double)offset * scanStep) + swing;
            if (drifting) head += driftPlace;
            const double scatter = spray * (double)rng.nextBipolar();

            float semis = semisBase + s_.pitchRndCt * 0.01f * rng.nextBipolar();
            if (rng.nextFloat() < s_.shiftAmt) semis += kShiftSemis[s_.shiftInt];
            float step = clamp(std::exp2(semis * (1.0f / 12.0f)) * (float)rateRatio, 1.0f / 16.0f, 8.0f);
            int lvl = 0;
            while (step > plume::kLevelStepMax && lvl < plume::kNumLevels - 1) { step *= 0.5f; ++lvl; }
            if (rng.nextFloat() < s_.reverse) step = -step;
            const float pan = s_.spread * rng.nextBipolar();

            // The whole source is a ring grains wrap round. In a region a grain is placed so all
            // it reads (its length x its step, plus the interpolation's neighbours) lies inside:
            // the swung playhead is clamped into the room left for it and Spray's scatter is
            // mirrored back from that room's ends. A grain longer than the region is shortened
            // to fit (its level follows the shorter overlap).
            float length = sizeSamples, gain = level;
            double start = head + scatter;
            start -= std::floor(start);
            if (!r.ring)
            {
                const double scale = std::ldexp(1.0, lvl) / (double)len0;       // one sample of the level, as a fraction
                const double perSample = std::fabs((double)step) * scale;         // read per output sample
                const double lo = r.lo + 3.0 * scale, hi = r.hi - 3.0 * scale;
                if ((double)(length + 1.0f) * perSample > hi - lo)
                {
                    length = std::fmax(4.0f, (float)((hi - lo) / perSample) - 1.0f);
                    gain = peacock::overlapGain(s_.density * length / sr_, (float)kGrainsPerVoice, meanSq) * src.scale;
                }
                const double span = (double)(length + 1.0f) * perSample;
                const double from = step > 0.0f ? lo : lo + span, to = step > 0.0f ? hi - span : hi;
                start = mirror(clamp(head, from, to) + scatter, from, to);
            }

            PlumeGrain* g = v.grains.spawn();
            g->start(std::ldexp(start * (double)len0, -lvl), step, length, window, pan, gain, offset);
            g->data = src.level[lvl].data();
            g->length = src.level[lvl].length;
            g->wrap((int64_t)g->length << 32);
            ++totalGrains_;
        });
        v.head = r.advance(v.head, (double)n * scanStep);
    }

    void renderVoice(Voice& v, float* outL, float* outR, int n, float lfo, const float* modeStart, const float* modeStep)
    {
        float bufL[kChunk], bufR[kChunk];
        std::memset(bufL, 0, sizeof(float) * (size_t)n);
        std::memset(bufR, 0, sizeof(float) * (size_t)n);

        for (int gi = v.grains.count - 1; gi >= 0; --gi)
        {
            // Work on a local copy: the stores into bufL/bufR then cannot alias the grain's
            // fields, so they stay in registers for the whole loop.
            PlumeGrain g = v.grains.items[gi];
            const int64_t lenFix = (int64_t)g.length << 32;
            const int16_t* d = g.data;
            const float* w = g.window;
            int i = g.delay;
            int todo = std::min(n - i, g.left);
            g.delay = 0;
            g.left -= todo;
            while (todo > 0)
            {
                g.wrap(lenFix);
                const int seg = std::min(todo, g.stepsInRange(lenFix));
                int64_t p = g.pos;
                uint32_t ph = g.phase;
                for (const int end = i + seg; i < end; ++i)
                {
                    const int i0 = (int)(p >> 32);
                    const float t = (float)(uint32_t)p * 2.3283064e-10f;
                    const float s = peacock::hermiteInt16(d + i0 - 1, t);
                    const float y = s * peacock::Grain::windowAt(w, ph);
                    bufL[i] += y * g.gainL;
                    bufR[i] += y * g.gainR;
                    p += g.inc;
                    ph += g.phaseInc;
                }
                g.pos = p;
                g.phase = ph;
                todo -= seg;
            }
            if (g.left <= 0) { v.grains.remove(gi); --totalGrains_; }
            else v.grains.items[gi] = g;
        }

        // Filter and envelope on locals (registers), filter coefficients every 16 samples.
        // Output = HP mix x input + BP mix x k x band + LP mix x low, with HP = x - k band - low
        // folded in, so the LP/BP/HP crossfade costs three multiply-adds per channel.
        const float velStep = (v.velTarget - v.velGain) / (float)n;
        float velGain = v.velGain;
        StereoSvf& f = v.filter;
        float s1L = f.s1[0], s2L = f.s2[0], s1R = f.s1[1], s2R = f.s2[1];
        ADSR env = v.env;
        float amp[kFilterInterval];
        const float sustainStep = (float)kFilterInterval / (kSustainGlideMs * 0.001f * sr_);
        for (int i0 = 0; i0 < n; i0 += kFilterInterval)
        {
            if (v.sustain != envKey_[2])
            {
                v.sustain += clamp(envKey_[2] - v.sustain, -sustainStep, sustainStep);
                setEnv(env, v);
            }
            v.cutOct += 0.5f * (targetOctaves(env.level(), lfo) - v.cutOct);
            f.set(cutoffTable_.lookup(s_.log2Cutoff + v.cutOct), s_.reso * 0.95f);
            const float a1 = f.a1, a2 = f.a2, a3 = f.a3, k = f.k;
            const int m = std::min(n - i0, kFilterInterval);

            // Envelope x velocity first (branchy), then the filter (straight-line).
            for (int j = 0; j < m; ++j)
            {
                velGain += velStep;
                amp[j] = env.process() * velGain * kVoiceGain;
            }
            // Mode mix at the middle of this sub-block (the LP/BP/HP crossfade moves in steps
            // of 16 samples, about 2 % of the difference per step).
            const float t = (float)i0 + 0.5f * (float)m;
            const float mLp = modeStart[0] + modeStep[0] * t;
            const float mBp = modeStart[1] + modeStep[1] * t;
            const float mHp = modeStart[2] + modeStep[2] * t;
            const float cBand = (mBp - mHp) * k, cLow = mLp - mHp;
            // The TPT update as a 2x2 state matrix, both channels in one 2-lane vector: each
            // new state is two multiply-adds deep, the shortest loop-carried chain this filter
            // allows, and L and R share it.
            typedef float Float2 __attribute__((vector_size(8)));
            const float m11 = 2.0f * a1 - 1.0f, m12 = -2.0f * a2, m21 = 2.0f * a2, m22 = 1.0f - 2.0f * a3;
            const float bIn1 = 2.0f * a2, bIn2 = 2.0f * a3;
            Float2 z1 = {s1L, s1R}, z2 = {s2L, s2R};
            for (int j = 0; j < m; ++j)
            {
                const int i = i0 + j;
                const Float2 x = {bufL[i], bufR[i]};
                const Float2 v3 = x - z2;
                const Float2 v1 = a1 * z1 + a2 * v3;
                const Float2 v2 = z2 + a2 * z1 + a3 * v3;
                const Float2 n1 = m11 * z1 + (m12 * z2 + bIn1 * x);
                const Float2 n2 = m22 * z2 + (m21 * z1 + bIn2 * x);
                z1 = n1;
                z2 = n2;
                const Float2 y = (mHp * x + cBand * v1 + cLow * v2) * amp[j];
                outL[i] += y[0];
                outR[i] += y[1];
            }
            s1L = z1[0]; s1R = z1[1]; s2L = z2[0]; s2R = z2[1];
        }
        f.s1[0] = s1L; f.s2[0] = s2L; f.s1[1] = s1R; f.s2[1] = s2R;
        f.flushTiny();
        v.env = env;
        v.velGain = v.velTarget;
    }

    // Init, then the factory bank in category blocks. A row lists only what differs from Init.
    void addPrograms()
    {
        auto program = [this](const char* name, std::initializer_list<std::pair<int, float>> overrides) {
            // The SDK sets a program's values as a prefix of the parameter list, and Browse ends the
            // sound parameters, so programs leave the browser, the region, Steal and the Dice alone.
            std::vector<float> values((size_t)kBrowse);
            for (int i = 0; i < kBrowse; ++i) values[(size_t)i] = param(i).def;
            for (const auto& o : overrides)
            {
                if (o.first < kBrowse) values[(size_t)o.first] = o.second;
                else mpc::log("Plume: program %s sets parameter %d past the sound parameters", name, o.first);
            }
            addProgram(name, std::move(values));
        };
        enum { kAurora = 0, kGlass, kStrings, kMallets, kBreath, kDrone, kPulse, kMetal };   // Source
        enum { kSh12 = 0, kSh7, kShDown12, kSh24, kSh19, kSh5 };                             // Shift Int
        enum { kSmooth = 0, kSoft, kPerc, kGate };                                           // Window
        enum { kSine = 0, kTri, kSaw, kSquare, kSH };                                        // LFO Shape
        enum { k16 = kDivisionSixteenth, k8 = kDivisionEighth, k8D = 9, k4 = kDivisionQuarter,
               k2 = kDivisionHalf, kBar = kDivisionBar };                                   // LFO Div

        program("Init", {});

        program("PAD Aurora Pad", {{kPosition, 30}, {kScan, 10}, {kSize, 120}, {kDensity, 24}, {kSpray, 80}, {kPitchRnd, 8},
                                   {kSpread, 60}, {kAttack, 400}, {kDecay, 1500}, {kSustain, 80}, {kRelease, 2500},
                                   {kCutoff, 9000}, {kResonance, 15}, {kLfoRate, 0.25f}, {kLfoDiv, kBar}});
        program("PAD Frozen Strings", {{kSource, kStrings}, {kPosition, 45}, {kScan, 0}, {kSize, 260}, {kDensity, 28},
                                       {kSpray, 40}, {kPitchRnd, 6}, {kSpread, 80}, {kAttack, 900}, {kDecay, 3000},
                                       {kSustain, 90}, {kRelease, 5000}, {kCutoff, 7000}, {kResonance, 10}, {kLfoRate, 0.25f},
                                       {kLfoDiv, kBar}});
        program("PAD Octave Bloom", {{kPosition, 40}, {kScan, 6}, {kSize, 200}, {kSpray, 150}, {kPitchRnd, 10}, {kShiftAmt, 40},
                                     {kSpread, 80}, {kAttack, 1200}, {kDecay, 3000}, {kSustain, 85}, {kRelease, 5000},
                                     {kCutoff, 11000}, {kResonance, 15}, {kLfoRate, 0.25f}, {kLfoDiv, kBar}, {kLfoSize, 20}});
        program("PAD Vowel Drift", {{kPosition, 17}, {kScan, 4}, {kSize, 220}, {kDensity, 22}, {kSpray, 120}, {kPitchRnd, 6},
                                    {kSpread, 70}, {kAttack, 900}, {kDecay, 2000}, {kSustain, 90}, {kRelease, 3500},
                                    {kCutoff, 7000}, {kResonance, 10}, {kLfoRate, 0.07f}, {kLfoPos, 25}});
        program("PAD Dark Choir", {{kPosition, 67}, {kScan, 3}, {kSize, 300}, {kDensity, 18}, {kSpray, 200}, {kPitchRnd, 10},
                                   {kSpread, 80}, {kAttack, 1200}, {kDecay, 3000}, {kRelease, 4500}, {kCutoff, 2200},
                                   {kResonance, 20}, {kTranspose, -12}, {kLfoRate, 0.1f}, {kLfoCutoff, 15}});
        program("PAD Glass Halo", {{kSource, kGlass}, {kPosition, 66}, {kScan, 5}, {kSize, 250}, {kDensity, 20}, {kSpray, 150},
                                   {kPitchRnd, 5}, {kShiftAmt, 20}, {kSpread, 90}, {kAttack, 800}, {kDecay, 2500},
                                   {kSustain, 85}, {kRelease, 4000}, {kCutoff, 12000}, {kResonance, 5}, {kLfoRate, 0.12f},
                                   {kLfoSize, 15}});
        program("PAD Warm Strings", {{kSource, kStrings}, {kPosition, 45}, {kScan, 6}, {kSize, 180}, {kDensity, 26},
                                     {kSpray, 60}, {kPitchRnd, 4}, {kSpread, 70}, {kAttack, 600}, {kDecay, 2000},
                                     {kSustain, 90}, {kRelease, 2500}, {kCutoff, 5000}, {kResonance, 10}});
        program("PAD Bright Horizon", {{kOutput, -5}, {kSource, kStrings}, {kPosition, 78}, {kScan, -4}, {kSize, 240},
                                       {kDensity, 22}, {kSpray, 180}, {kPitchRnd, 8}, {kSpread, 85}, {kAttack, 1000},
                                       {kDecay, 3000}, {kSustain, 90}, {kRelease, 4000}, {kCutoff, 9000}, {kResonance, 12},
                                       {kLfoRate, 0.08f}, {kLfoShape, kTri}, {kLfoCutoff, 20}});
        program("PAD Wind Organ", {{kSource, kBreath}, {kPosition, 70}, {kScan, 0}, {kSize, 400}, {kDensity, 14}, {kSpray, 300},
                                   {kPitchRnd, 3}, {kWindow, kSoft}, {kSpread, 60}, {kAttack, 700}, {kDecay, 2500},
                                   {kSustain, 90}, {kRelease, 3000}, {kCutoff, 5000}, {kResonance, 10}, {kLfoRate, 0.15f},
                                   {kLfoPos, 6}});
        program("PAD Pulse Wash", {{kSource, kPulse}, {kPosition, 60}, {kScan, 5}, {kSize, 500}, {kDensity, 14}, {kSpray, 600},
                                   {kPitchRnd, 6}, {kWindow, kSoft}, {kSpread, 90}, {kAttack, 1000}, {kDecay, 3000},
                                   {kSustain, 90}, {kRelease, 3500}, {kCutoff, 6000}, {kResonance, 10}});
        program("PAD Mallet Haze", {{kSource, kMallets}, {kPosition, 50}, {kScan, 2}, {kSize, 400}, {kDensity, 16},
                                    {kSpray, 900}, {kPitchRnd, 4}, {kWindow, kSoft}, {kSpread, 80}, {kAttack, 900},
                                    {kDecay, 3000}, {kSustain, 90}, {kRelease, 3000}, {kCutoff, 4000}, {kResonance, 10}});
        program("PAD Metal Twilight", {{kSource, kMetal}, {kPosition, 58}, {kScan, 3}, {kSize, 350}, {kDensity, 16},
                                       {kSpray, 250}, {kWindow, kSoft}, {kSpread, 75}, {kAttack, 1500}, {kDecay, 3000},
                                       {kRelease, 4000}, {kCutoff, 3000}, {kResonance, 25}, {kLfoRate, 0.06f},
                                       {kLfoCutoff, 20}});
        program("PAD Shimmer Fifths", {{kPosition, 33}, {kScan, 8}, {kSize, 200}, {kDensity, 24}, {kSpray, 150}, {kPitchRnd, 4},
                                       {kShiftInt, kSh7}, {kShiftAmt, 30}, {kSpread, 90}, {kAttack, 700}, {kDecay, 2500},
                                       {kSustain, 90}, {kRelease, 3500}, {kCutoff, 10000}});
        program("PAD Slow Tide", {{kSource, kStrings}, {kPosition, 56}, {kScan, 0}, {kSize, 300}, {kDensity, 16}, {kSpray, 100},
                                  {kSpread, 80}, {kAttack, 1500}, {kDecay, 3000}, {kSustain, 95}, {kRelease, 5000},
                                  {kCutoff, 6000}, {kResonance, 10}, {kLfoRate, 0.04f}, {kLfoShape, kTri}, {kLfoPos, 30}});
        program("PAD Soft Focus", {{kOutput, -4}, {kSource, kGlass}, {kPosition, 10}, {kScan, 2}, {kSize, 500}, {kDensity, 12},
                                   {kSpray, 60}, {kPitchRnd, 3}, {kWindow, kSoft}, {kSpread, 50}, {kAttack, 400},
                                   {kDecay, 2000}, {kSustain, 95}, {kRelease, 2500}, {kCutoff, 4500}});
        program("PAD Velvet Vowels", {{kPosition, 50}, {kScan, 2}, {kSize, 400}, {kDensity, 14}, {kSpray, 80}, {kPitchRnd, 5},
                                      {kWindow, kSoft}, {kSpread, 60}, {kAttack, 500}, {kDecay, 2500}, {kSustain, 90},
                                      {kRelease, 3000}, {kCutoff, 3500}, {kResonance, 10}, {kLfoRate, 0.15f}, {kLfoSize, 20}});
        program("PAD Deep Strings", {{kSource, kStrings}, {kPosition, 46}, {kScan, 4}, {kSize, 220}, {kDensity, 20},
                                     {kSpray, 100}, {kPitchRnd, 4}, {kShiftInt, kShDown12}, {kShiftAmt, 35}, {kSpread, 70},
                                     {kAttack, 800}, {kDecay, 2500}, {kSustain, 90}, {kRelease, 3000}, {kCutoff, 5000}});
        program("PAD Backward Choir", {{kPosition, 60}, {kScan, -6}, {kSize, 280}, {kDensity, 18}, {kSpray, 200},
                                       {kReverse, 50}, {kSpread, 90}, {kAttack, 1200}, {kDecay, 3000}, {kSustain, 90},
                                       {kRelease, 4000}, {kCutoff, 8000}});
        program("PAD Analog Dream", {{kSource, kPulse}, {kPosition, 88}, {kScan, 0}, {kSize, 600}, {kDensity, 10},
                                     {kSpray, 300}, {kPitchRnd, 10}, {kWindow, kSoft}, {kSpread, 80}, {kAttack, 800},
                                     {kDecay, 2500}, {kSustain, 90}, {kRelease, 3000}, {kCutoff, 4000}, {kResonance, 20},
                                     {kLfoRate, 0.2f}, {kLfoCutoff, 25}});
        program("PAD Wide Ensemble", {{kSource, kStrings}, {kPosition, 44}, {kScan, 10}, {kSize, 150}, {kSpray, 300},
                                      {kPitchRnd, 15}, {kSpread, 100}, {kAttack, 500}, {kDecay, 2000}, {kSustain, 90},
                                      {kRelease, 2500}, {kCutoff, 8000}, {kLfoRate, 0.3f}, {kLfoSize, 10}});

        program("CLOUD Glass Cloud", {{kSource, kGlass}, {kPosition, 20}, {kScan, 5}, {kSize, 70}, {kDensity, 55},
                                      {kSpray, 350}, {kPitchRnd, 14}, {kShiftAmt, 20}, {kWindow, kSoft}, {kSpread, 100},
                                      {kAttack, 700}, {kDecay, 2500}, {kSustain, 70}, {kRelease, 4500}, {kCutoff, 14000},
                                      {kResonance, 10}, {kLfoRate, 0.15f}, {kLfoDiv, kBar}, {kLfoPos, 12}});
        // Mallets are warm and the Perc window carries little energy: +2 dB keeps it level with the rest.
        program("CLOUD Mallet Rain", {{kOutput, 2}, {kSource, kMallets}, {kPosition, 10}, {kScan, 25}, {kSize, 50},
                                      {kDensity, 90}, {kSpray, 600}, {kShiftAmt, 30}, {kWindow, kPerc}, {kSpread, 100},
                                      {kAttack, 3}, {kDecay, 900}, {kSustain, 80}, {kRelease, 1500}, {kCutoff, 12000},
                                      {kResonance, 15}, {kLfoRate, 0.25f}, {kLfoDiv, kBar}});
        program("CLOUD Breath Texture", {{kSource, kBreath}, {kPosition, 30}, {kScan, 15}, {kSize, 180}, {kDensity, 40},
                                         {kSpray, 250}, {kPitchRnd, 30}, {kWindow, kSoft}, {kSpread, 90}, {kAttack, 300},
                                         {kDecay, 1200}, {kSustain, 75}, {kRelease, 2000}, {kCutoff, 4500}, {kResonance, 25},
                                         {kLfoRate, 0.2f}, {kLfoDiv, kBar}, {kLfoCutoff, 30}});
        program("CLOUD Starfield", {{kSource, kGlass}, {kPosition, 34}, {kScan, 20}, {kSize, 40}, {kDensity, 70},
                                    {kSpray, 1200}, {kPitchRnd, 10}, {kShiftAmt, 40}, {kWindow, kPerc}, {kSpread, 100},
                                    {kAttack, 600}, {kDecay, 3000}, {kSustain, 90}, {kRelease, 3500}, {kCutoff, 16000}});
        program("CLOUD Dust Choir", {{kPosition, 20}, {kScan, 10}, {kSize, 25}, {kDensity, 80}, {kSpray, 1500}, {kPitchRnd, 20},
                                     {kWindow, kPerc}, {kSpread, 100}, {kAttack, 400}, {kDecay, 2500}, {kSustain, 90},
                                     {kRelease, 3000}, {kCutoff, 9000}});
        program("CLOUD Fog Bank", {{kSource, kBreath}, {kPosition, 5}, {kScan, 5}, {kSize, 400}, {kDensity, 20}, {kSpray, 1500},
                                   {kPitchRnd, 30}, {kWindow, kSoft}, {kSpread, 100}, {kAttack, 1500}, {kDecay, 4000},
                                   {kRelease, 5000}, {kCutoff, 2500}, {kResonance, 20}, {kLfoRate, 0.07f}, {kLfoCutoff, 30}});
        program("CLOUD Swarm", {{kSource, kMetal}, {kPosition, 40}, {kScan, 15}, {kSize, 30}, {kDensity, 110}, {kSpray, 800},
                                {kPitchRnd, 60}, {kSpread, 100}, {kAttack, 800}, {kDecay, 2000}, {kSustain, 90},
                                {kRelease, 2500}, {kCutoff, 6000}, {kResonance, 15}, {kLfoRate, 0.5f}, {kLfoShape, kSH},
                                {kLfoSize, 30}});
        program("CLOUD Glass Rain", {{kSource, kGlass}, {kPosition, 50}, {kScan, 10}, {kSize, 35}, {kDensity, 45},
                                     {kSpray, 2000}, {kShiftInt, kSh24}, {kShiftAmt, 25}, {kWindow, kPerc}, {kSpread, 100},
                                     {kRelease, 2500}, {kCutoff, 14000}});
        program("CLOUD String Mist", {{kOutput, -3}, {kSource, kStrings}, {kPosition, 80}, {kScan, 8}, {kSize, 60},
                                      {kDensity, 60}, {kSpray, 900}, {kPitchRnd, 25}, {kWindow, kSoft}, {kSpread, 100},
                                      {kAttack, 900}, {kDecay, 3000}, {kSustain, 90}, {kRelease, 4000}, {kCutoff, 7000}});
        program("CLOUD Pitch Smear", {{kPosition, 40}, {kScan, 6}, {kSize, 150}, {kSpray, 300}, {kPitchRnd, 150},
                                      {kSpread, 100}, {kAttack, 700}, {kDecay, 2500}, {kSustain, 90}, {kRelease, 3000},
                                      {kCutoff, 6000}, {kResonance, 10}});
        program("CLOUD Crystal Spray", {{kSource, kGlass}, {kPosition, 12}, {kScan, 5}, {kSize, 20}, {kDensity, 100},
                                        {kSpray, 600}, {kPitchRnd, 5}, {kShiftInt, kSh19}, {kShiftAmt, 30}, {kWindow, kPerc},
                                        {kSpread, 100}, {kAttack, 300}, {kDecay, 2500}, {kSustain, 90}, {kRelease, 3000}});
        program("CLOUD Arp Particles", {{kSource, kPulse}, {kPosition, 50}, {kScan, 20}, {kSize, 30}, {kDensity, 90},
                                        {kSpray, 2000}, {kWindow, kPerc}, {kSpread, 100}, {kAttack, 200}, {kDecay, 2000},
                                        {kSustain, 90}, {kRelease, 2000}, {kCutoff, 10000}});
        program("CLOUD Murmur", {{kPosition, 66}, {kScan, 5}, {kSize, 80}, {kDensity, 40}, {kSpray, 400}, {kPitchRnd, 15},
                                 {kReverse, 50}, {kSpread, 70}, {kAttack, 800}, {kDecay, 2500}, {kSustain, 90},
                                 {kRelease, 3000}, {kCutoff, 2500}, {kResonance, 10}});
        program("CLOUD Sea Spray", {{kSource, kBreath}, {kPosition, 82}, {kScan, 10}, {kSize, 70}, {kDensity, 70},
                                    {kSpray, 1000}, {kPitchRnd, 40}, {kSpread, 100}, {kAttack, 900}, {kDecay, 3000},
                                    {kSustain, 90}, {kRelease, 3000}, {kCutoff, 1200}, {kResonance, 10},
                                    {kFilterMode, kHighPass}, {kLfoRate, 0.1f}, {kLfoSize, 30}});
        program("CLOUD Woodgrain", {{kSource, kMallets}, {kPosition, 30}, {kScan, 15}, {kSize, 45}, {kDensity, 50},
                                    {kSpray, 1500}, {kPitchRnd, 10}, {kReverse, 30}, {kWindow, kSoft}, {kSpread, 90},
                                    {kAttack, 400}, {kDecay, 2500}, {kSustain, 90}, {kRelease, 2500}, {kCutoff, 6000}});
        program("CLOUD Tin Shimmer", {{kSource, kMetal}, {kPosition, 76}, {kScan, 5}, {kSize, 60}, {kDensity, 60},
                                      {kSpray, 500}, {kPitchRnd, 20}, {kShiftAmt, 30}, {kWindow, kPerc}, {kSpread, 100},
                                      {kAttack, 700}, {kDecay, 3000}, {kSustain, 90}, {kRelease, 3500}, {kCutoff, 12000}});
        program("CLOUD Frost", {{kOutput, 6}, {kSource, kGlass}, {kPosition, 80}, {kScan, 0}, {kSize, 15}, {kDensity, 100},
                                {kSpray, 200}, {kPitchRnd, 30}, {kWindow, kGate}, {kSpread, 100}, {kAttack, 500},
                                {kDecay, 2000}, {kSustain, 90}, {kRelease, 3000}, {kCutoff, 800}, {kFilterMode, kHighPass}});
        program("CLOUD Bloom Halo", {{kPosition, 17}, {kScan, 4}, {kSize, 120}, {kDensity, 35}, {kSpray, 600}, {kPitchRnd, 6},
                                     {kShiftInt, kSh24}, {kShiftAmt, 20}, {kSpread, 100}, {kAttack, 1500}, {kDecay, 4000},
                                     {kRelease, 5000}, {kCutoff, 14000}, {kLfoRate, 0.05f}, {kLfoPos, 20}});
        program("CLOUD Silk Static", {{kSource, kStrings}, {kPosition, 46}, {kScan, 30}, {kSize, 25}, {kDensity, 100},
                                      {kSpray, 150}, {kWindow, kGate}, {kSpread, 80}, {kAttack, 500}, {kDecay, 2000},
                                      {kSustain, 90}, {kRelease, 2000}, {kCutoff, 5000}, {kLfoRate, 0.3f}, {kLfoSize, 40}});

        program("VOX Choir Aah", {{kPosition, 33}, {kScan, 0}, {kSize, 250}, {kDensity, 20}, {kSpray, 60}, {kPitchRnd, 5},
                                  {kSpread, 70}, {kAttack, 300}, {kDecay, 1500}, {kRelease, 1500}, {kCutoff, 9000}});
        program("VOX Choir Ooh", {{kPosition, 54}, {kScan, 0}, {kSize, 300}, {kDensity, 18}, {kSpray, 60}, {kPitchRnd, 5},
                                  {kSpread, 70}, {kAttack, 350}, {kDecay, 1500}, {kRelease, 1800}, {kCutoff, 4000},
                                  {kResonance, 10}});
        program("VOX Choir Eeh", {{kPosition, 17}, {kScan, 0}, {kSize, 200}, {kDensity, 24}, {kSpray, 40}, {kPitchRnd, 4},
                                  {kWindow, kSoft}, {kSpread, 60}, {kAttack, 250}, {kDecay, 1500}, {kRelease, 1500},
                                  {kCutoff, 12000}});
        program("VOX Vowel Morph", {{kPosition, 40}, {kScan, 0}, {kSize, 200}, {kDensity, 24}, {kSpray, 30}, {kSpread, 50},
                                    {kAttack, 150}, {kRelease, 1200}, {kCutoff, 9000}, {kLfoRate, 0.2f}, {kLfoShape, kTri},
                                    {kLfoPos, 60}});
        program("VOX Breath Flute", {{kSource, kBreath}, {kPosition, 70}, {kScan, 0}, {kSize, 180}, {kDensity, 26},
                                     {kSpray, 30}, {kPitchRnd, 3}, {kSpread, 30}, {kAttack, 80}, {kDecay, 1500}, {kSustain, 90},
                                     {kRelease, 600}, {kCutoff, 7000}});
        program("VOX Pan Pipe", {{kSource, kBreath}, {kPosition, 30}, {kScan, 0}, {kSize, 120}, {kSpray, 20}, {kWindow, kSoft},
                                 {kSpread, 20}, {kAttack, 40}, {kDecay, 800}, {kSustain, 70}, {kRelease, 500}, {kCutoff, 5000},
                                 {kResonance, 20}, {kEnvAmt, 20}, {kVelSens, 70}});
        program("VOX Whistle", {{kOutput, 3}, {kSource, kBreath}, {kPosition, 72}, {kScan, 0}, {kSize, 220}, {kDensity, 22},
                                {kSpray, 15}, {kPitchRnd, 2}, {kSpread, 10}, {kAttack, 60}, {kRelease, 400}, {kCutoff, 600},
                                {kResonance, 50}, {kFilterMode, kBandPass}});
        program("VOX Low Monks", {{kPosition, 86}, {kScan, 2}, {kSize, 350}, {kDensity, 16}, {kSpray, 80}, {kPitchRnd, 4},
                                  {kSpread, 60}, {kAttack, 600}, {kDecay, 2500}, {kRelease, 2500}, {kCutoff, 2500},
                                  {kResonance, 15}, {kTranspose, -12}});
        program("VOX Angel Octave", {{kPosition, 8}, {kScan, 3}, {kSize, 200}, {kDensity, 24}, {kSpray, 100}, {kPitchRnd, 3},
                                     {kShiftAmt, 50}, {kSpread, 90}, {kAttack, 900}, {kDecay, 3000}, {kRelease, 3500},
                                     {kCutoff, 14000}});
        program("VOX Whisper", {{kSource, kBreath}, {kPosition, 6}, {kScan, 20}, {kSize, 90}, {kDensity, 40}, {kSpray, 200},
                                {kPitchRnd, 30}, {kSpread, 80}, {kAttack, 200}, {kDecay, 1500}, {kSustain, 90},
                                {kRelease, 1500}, {kCutoff, 2500}, {kResonance, 40}, {kFilterMode, kBandPass}, {kLfoRate, 0.3f},
                                {kLfoCutoff, 30}});
        program("VOX Gospel Swell", {{kPosition, 30}, {kScan, 15}, {kSize, 160}, {kDensity, 28}, {kSpray, 120}, {kPitchRnd, 6},
                                     {kSpread, 80}, {kAttack, 1500}, {kDecay, 3000}, {kRelease, 2000}, {kCutoff, 3000},
                                     {kResonance, 15}, {kEnvAmt, 50}});
        program("VOX Distant Choir", {{kPosition, 36}, {kScan, 5}, {kSize, 400}, {kDensity, 15}, {kSpray, 400}, {kPitchRnd, 8},
                                      {kReverse, 30}, {kSpread, 100}, {kAttack, 1200}, {kDecay, 3000}, {kRelease, 4000},
                                      {kCutoff, 2000}, {kResonance, 5}});

        program("KEYS Glass Piano", {{kSource, kGlass}, {kPosition, 10}, {kScan, 0}, {kSize, 120}, {kSpray, 20}, {kSpread, 30},
                                     {kAttack, 2}, {kDecay, 1200}, {kSustain, 0}, {kRelease, 600}, {kCutoff, 3000},
                                     {kResonance, 10}, {kEnvAmt, 50}, {kVelSens, 80}});
        program("KEYS Choir Pluck", {{kOutput, 9}, {kPosition, 33}, {kScan, 0}, {kDensity, 35}, {kSpray, 20}, {kSpread, 30},
                                     {kAttack, 1}, {kDecay, 700}, {kSustain, 0}, {kRelease, 400}, {kCutoff, 2500},
                                     {kResonance, 20}, {kEnvAmt, 60}, {kVelSens, 80}});
        program("KEYS String Pizz", {{kOutput, 10}, {kSource, kStrings}, {kPosition, 56}, {kScan, 0}, {kSize, 80},
                                     {kDensity, 40}, {kSpread, 40}, {kAttack, 1}, {kDecay, 350}, {kSustain, 0}, {kRelease, 250},
                                     {kCutoff, 2000}, {kResonance, 15}, {kEnvAmt, 55}, {kVelSens, 90}});
        program("KEYS Bell Tines", {{kOutput, 4}, {kSource, kGlass}, {kPosition, 50}, {kSize, 150}, {kDensity, 26}, {kSpray, 5},
                                    {kSpread, 40}, {kAttack, 1}, {kDecay, 2500}, {kSustain, 0}, {kRelease, 1500},
                                    {kCutoff, 14000}});
        program("KEYS Tine Piano", {{kOutput, 3}, {kSource, kGlass}, {kPosition, 66}, {kScan, 0}, {kSize, 200}, {kDensity, 20},
                                    {kSpray, 20}, {kWindow, kSoft}, {kSpread, 50}, {kAttack, 3}, {kDecay, 1800}, {kSustain, 20},
                                    {kRelease, 500}, {kCutoff, 2500}, {kResonance, 5}, {kEnvAmt, 35}, {kLfoRate, 4},
                                    {kLfoCutoff, 8}});
        program("KEYS Harp Glass", {{kOutput, 4}, {kSource, kGlass}, {kPosition, 84}, {kScan, 0}, {kSize, 300}, {kDensity, 14},
                                    {kWindow, kPerc}, {kSpread, 70}, {kAttack, 1}, {kDecay, 1500}, {kSustain, 0},
                                    {kRelease, 1200}, {kCutoff, 9000}, {kEnvAmt, 30}});
        program("KEYS Steel Tongue", {{kOutput, 3}, {kSource, kMetal}, {kPosition, 52}, {kSpray, 5}, {kSpread, 30},
                                      {kAttack, 1}, {kDecay, 1500}, {kSustain, 0}, {kRelease, 800}, {kCutoff, 8000}});
        program("KEYS Jawari Pluck", {{kSource, kDrone}, {kPosition, 11.5f}, {kSize, 120}, {kSpray, 5}, {kSpread, 30},
                                      {kAttack, 1}, {kDecay, 2500}, {kSustain, 20}, {kRelease, 1500}, {kCutoff, 10000}});
        program("KEYS Synth Stab", {{kOutput, 6}, {kSource, kPulse}, {kPosition, 60}, {kScan, 0}, {kSize, 120}, {kDensity, 40},
                                    {kSpray, 10}, {kSpread, 60}, {kAttack, 1}, {kDecay, 400}, {kSustain, 30}, {kRelease, 350},
                                    {kCutoff, 6000}, {kResonance, 15}, {kEnvAmt, 30}});
        program("KEYS Glass Vibes", {{kSource, kGlass}, {kPosition, 20}, {kScan, 0}, {kSize, 150}, {kDensity, 24},
                                     {kSpread, 50}, {kAttack, 1}, {kDecay, 2200}, {kSustain, 0}, {kRelease, 1500},
                                     {kCutoff, 6000}, {kLfoRate, 5}, {kLfoCutoff, 12}});
        program("KEYS Music Box", {{kOutput, 3}, {kSource, kGlass}, {kPosition, 30}, {kSize, 60}, {kDensity, 40},
                                   {kWindow, kPerc}, {kSpread, 60}, {kAttack, 1}, {kDecay, 1500}, {kSustain, 0},
                                   {kRelease, 1000}, {kCutoff, 16000}, {kTranspose, 12}});
        program("KEYS Felt Keys", {{kOutput, 5}, {kSource, kStrings}, {kPosition, 46}, {kScan, 0}, {kSize, 250}, {kDensity, 16},
                                   {kWindow, kSoft}, {kAttack, 3}, {kDecay, 1600}, {kSustain, 25}, {kRelease, 700},
                                   {kCutoff, 1500}, {kEnvAmt, 40}, {kVelSens, 90}});
        program("KEYS Marimba Tone", {{kOutput, 6}, {kSource, kMallets}, {kPosition, 48}, {kScan, 0}, {kSize, 200},
                                      {kDensity, 20}, {kSpray, 5}, {kSpread, 30}, {kAttack, 1}, {kDecay, 900}, {kSustain, 0},
                                      {kRelease, 500}, {kCutoff, 5000}, {kEnvAmt, 20}});
        program("KEYS Breath Organ", {{kOutput, 2}, {kSource, kBreath}, {kPosition, 70}, {kScan, 0}, {kSize, 160},
                                      {kDensity, 28}, {kSpread, 20}, {kAttack, 10}, {kDecay, 800}, {kSustain, 70},
                                      {kRelease, 300}, {kCutoff, 4000}, {kEnvAmt, 15}});
        program("KEYS Drone Harp", {{kSource, kDrone}, {kPosition, 40}, {kScan, 0}, {kSize, 250}, {kDensity, 16},
                                    {kShiftAmt, 20}, {kWindow, kPerc}, {kSpread, 80}, {kAttack, 1}, {kDecay, 2000},
                                    {kSustain, 0}, {kRelease, 1500}, {kCutoff, 7000}});

        program("BASS Pipe Sub", {{kOutput, 5}, {kSource, kBreath}, {kPosition, 45}, {kScan, 0}, {kSize, 200}, {kDensity, 20},
                                  {kAttack, 3}, {kDecay, 800}, {kSustain, 80}, {kCutoff, 400}, {kResonance, 10}, {kVelSens, 50},
                                  {kTranspose, -12}});
        program("BASS FM Growl", {{kOutput, 4}, {kSource, kMetal}, {kPosition, 58}, {kScan, 0}, {kSize, 150}, {kDensity, 25},
                                  {kSpray, 5}, {kAttack, 2}, {kDecay, 600}, {kSustain, 60}, {kCutoff, 900}, {kResonance, 30},
                                  {kEnvAmt, 30}});
        program("BASS Tanpura Low", {{kSource, kDrone}, {kPosition, 40}, {kScan, 0}, {kSize, 300}, {kDensity, 14},
                                     {kDecay, 1500}, {kSustain, 70}, {kRelease, 300}, {kCutoff, 1200}, {kResonance, 15}});
        program("BASS Pluck Bass", {{kOutput, 7}, {kSource, kDrone}, {kPosition, 34.5f}, {kSpray, 3}, {kAttack, 1},
                                    {kDecay, 500}, {kSustain, 30}, {kRelease, 150}, {kCutoff, 600}, {kEnvAmt, 50}});
        program("BASS Wobble", {{kSource, kMetal}, {kPosition, 58}, {kScan, 0}, {kSize, 120}, {kAttack, 3}, {kRelease, 150},
                                {kCutoff, 500}, {kResonance, 45}, {kLfoSync, 1}, {kLfoDiv, k8}, {kLfoCutoff, 50}});
        program("BASS Rubber", {{kOutput, 5}, {kSource, kBreath}, {kPosition, 50}, {kScan, 0}, {kSize, 80}, {kDensity, 40},
                                {kAttack, 1}, {kDecay, 300}, {kSustain, 40}, {kRelease, 120}, {kCutoff, 300}, {kResonance, 50},
                                {kEnvAmt, 60}, {kTranspose, -12}});
        program("BASS Analog Sub", {{kSource, kPulse}, {kPosition, 60}, {kScan, 0}, {kSize, 60}, {kDensity, 50}, {kSpray, 0},
                                    {kAttack, 1}, {kDecay, 700}, {kSustain, 60}, {kRelease, 150}, {kCutoff, 1200},
                                    {kResonance, 20}, {kEnvAmt, 40}, {kTranspose, -12}});
        program("BASS Sub Drone", {{kSource, kDrone}, {kPosition, 82}, {kScan, 0}, {kSize, 500}, {kDensity, 10}, {kAttack, 20},
                                   {kRelease, 400}, {kCutoff, 700}, {kResonance, 20}, {kLfoRate, 0.2f}, {kLfoCutoff, 15}});
        program("BASS Metal Tread", {{kSource, kMetal}, {kPosition, 58}, {kScan, 0}, {kSize, 200}, {kDensity, 20},
                                     {kPitchRnd, 15}, {kShiftInt, kShDown12}, {kShiftAmt, 40}, {kSpread, 30}, {kRelease, 250},
                                     {kCutoff, 1500}, {kResonance, 20}});
        program("BASS Gated Sub", {{kSource, kBreath}, {kPosition, 45}, {kScan, 0}, {kSize, 150}, {kDensity, 26}, {kAttack, 3},
                                   {kRelease, 150}, {kCutoff, 250}, {kResonance, 30}, {kTranspose, -12}, {kLfoSync, 1},
                                   {kLfoDiv, k16}, {kLfoShape, kSquare}, {kLfoCutoff, 60}});
        program("BASS Glass Sub", {{kOutput, -5}, {kSource, kGlass}, {kPosition, 10}, {kScan, 0}, {kSize, 250}, {kDensity, 16},
                                   {kCutoff, 500}, {kResonance, 10}, {kTranspose, -24}});
        program("BASS Marimba Bass", {{kOutput, 5}, {kSource, kMallets}, {kPosition, 48}, {kScan, 0}, {kSize, 250},
                                      {kDensity, 16}, {kAttack, 1}, {kDecay, 600}, {kSustain, 20}, {kCutoff, 1500},
                                      {kResonance, 10}, {kEnvAmt, 30}, {kTranspose, -12}});

        program("DRONE Drone Engine", {{kSource, kDrone}, {kPosition, 50}, {kScan, -5}, {kSize, 600}, {kDensity, 12},
                                       {kSpray, 400}, {kPitchRnd, 12}, {kShiftInt, kShDown12}, {kShiftAmt, 25}, {kSpread, 70},
                                       {kAttack, 2000}, {kDecay, 4000}, {kRelease, 6000}, {kCutoff, 2500}, {kResonance, 35},
                                       {kLfoRate, 0.05f}, {kLfoDiv, kBar}, {kLfoShape, kTri}, {kLfoCutoff, 40}});
        program("DRONE Tanpura Bed", {{kSource, kDrone}, {kPosition, 50}, {kScan, 10}, {kSize, 400}, {kDensity, 12},
                                      {kSpray, 200}, {kPitchRnd, 3}, {kSpread, 70}, {kAttack, 1500}, {kDecay, 3000},
                                      {kRelease, 4000}, {kCutoff, 6000}, {kResonance, 10}});
        program("DRONE Buzzing Strings", {{kSource, kDrone}, {kPosition, 75}, {kScan, 20}, {kSize, 150}, {kSpray, 50},
                                          {kSpread, 60}, {kAttack, 800}, {kDecay, 3000}, {kRelease, 3000}, {kCutoff, 10000},
                                          {kResonance, 15}});
        program("DRONE Dark Matter", {{kSource, kMetal}, {kPosition, 20}, {kScan, 2}, {kSize, 800}, {kDensity, 8},
                                      {kSpray, 500}, {kPitchRnd, 20}, {kSpread, 90}, {kAttack, 3000}, {kDecay, 4000},
                                      {kRelease, 6000}, {kCutoff, 900}, {kResonance, 30}, {kTranspose, -12}, {kLfoRate, 0.03f},
                                      {kLfoCutoff, 25}});
        program("DRONE Choir Drone", {{kPosition, 54}, {kScan, 1}, {kSize, 900}, {kDensity, 8}, {kSpray, 800}, {kWindow, kSoft},
                                      {kSpread, 100}, {kAttack, 2500}, {kDecay, 4000}, {kRelease, 6000}, {kCutoff, 4000},
                                      {kLfoRate, 0.1f}, {kLfoSize, 20}});
        program("DRONE Wind Howl", {{kSource, kBreath}, {kScan, 2}, {kSize, 700}, {kDensity, 10}, {kSpray, 1500},
                                    {kPitchRnd, 20}, {kSpread, 100}, {kAttack, 2500}, {kDecay, 4000}, {kRelease, 6000},
                                    {kCutoff, 900}, {kResonance, 45}, {kFilterMode, kBandPass}, {kLfoRate, 0.05f},
                                    {kLfoCutoff, 40}});
        program("DRONE Glass Fifths", {{kOutput, -6}, {kSource, kGlass}, {kPosition, 8}, {kScan, 0}, {kSize, 500},
                                       {kDensity, 12}, {kSpray, 40}, {kShiftInt, kSh7}, {kShiftAmt, 40}, {kWindow, kSoft},
                                       {kSpread, 60}, {kAttack, 1000}, {kDecay, 3000}, {kRelease, 3000}, {kCutoff, 5000}});
        program("DRONE Iron Hum", {{kSource, kMetal}, {kPosition, 46}, {kScan, 0}, {kSize, 600}, {kDensity, 10}, {kSpray, 100},
                                   {kSpread, 50}, {kAttack, 2000}, {kDecay, 3000}, {kRelease, 5000}, {kCutoff, 1200},
                                   {kResonance, 40}, {kLfoRate, 0.07f}, {kLfoPos, 10}});
        program("DRONE Low Strings", {{kSource, kStrings}, {kPosition, 46}, {kScan, 3}, {kSize, 700}, {kDensity, 10},
                                      {kSpray, 400}, {kWindow, kSoft}, {kSpread, 80}, {kAttack, 3000}, {kDecay, 4000},
                                      {kRelease, 6000}, {kCutoff, 2500}, {kTranspose, -12}});
        program("DRONE Shruti Box", {{kSource, kBreath}, {kPosition, 36}, {kScan, 0}, {kSize, 500}, {kDensity, 12},
                                     {kSpray, 80}, {kShiftInt, kSh7}, {kShiftAmt, 30}, {kSpread, 40}, {kAttack, 1500},
                                     {kDecay, 3000}, {kRelease, 3000}, {kCutoff, 3500}, {kResonance, 10}});
        program("DRONE Abyss", {{kSource, kDrone}, {kPosition, 84}, {kScan, -3}, {kSize, 900}, {kDensity, 7}, {kSpray, 1000},
                                {kPitchRnd, 10}, {kReverse, 40}, {kSpread, 100}, {kAttack, 4000}, {kDecay, 4000},
                                {kRelease, 8000}, {kCutoff, 1500}, {kResonance, 20}, {kTranspose, -12}});
        program("DRONE Pulsar", {{kSource, kPulse}, {kPosition, 50}, {kScan, 0}, {kSize, 1000}, {kDensity, 7}, {kSpray, 2000},
                                 {kWindow, kSoft}, {kSpread, 100}, {kAttack, 3000}, {kDecay, 4000}, {kRelease, 6000},
                                 {kCutoff, 3000}, {kLfoRate, 0.02f}, {kLfoPos, 30}});
        program("DRONE Overtone Chant", {{kPosition, 66}, {kScan, 0}, {kSize, 400}, {kDensity, 14}, {kSpray, 50}, {kSpread, 40},
                                         {kAttack, 1500}, {kDecay, 3000}, {kRelease, 4000}, {kCutoff, 1200}, {kResonance, 60},
                                         {kFilterMode, kBandPass}, {kLfoRate, 0.08f}, {kLfoShape, kTri}, {kLfoCutoff, 40}});
        program("DRONE Distant Bells", {{kSource, kGlass}, {kPosition, 86}, {kScan, 3}, {kSize, 600}, {kDensity, 10},
                                        {kSpray, 1200}, {kReverse, 40}, {kSpread, 100}, {kAttack, 2000}, {kDecay, 4000},
                                        {kRelease, 6000}, {kCutoff, 6000}});

        program("PULSE Pulse Scatter", {{kSource, kPulse}, {kScan, 50}, {kSize, 45}, {kDensity, 16}, {kSpray, 200},
                                        {kShiftInt, kSh7}, {kShiftAmt, 30}, {kReverse, 25}, {kWindow, kGate}, {kSpread, 100},
                                        {kDecay, 600}, {kSustain, 70}, {kRelease, 800}, {kCutoff, 9000}, {kResonance, 30},
                                        {kLfoSync, 1}, {kLfoRate, 0.25f}, {kLfoShape, kSH}, {kLfoPos, 20}, {kLfoCutoff, 50}});
        program("PULSE Source Arp", {{kOutput, -2}, {kSource, kPulse}, {kSpray, 0}, {kSpread, 40}, {kAttack, 2},
                                     {kRelease, 150}, {kCutoff, 12000}, {kResonance, 10}});
        program("PULSE Half-Time Arp", {{kSource, kPulse}, {kScan, 50}, {kSize, 150}, {kDensity, 26}, {kSpray, 5},
                                        {kSpread, 40}, {kRelease, 300}, {kCutoff, 9000}, {kResonance, 15}, {kLfoRate, 0.25f},
                                        {kLfoCutoff, 15}});
        program("PULSE Marimba Loop", {{kOutput, -3}, {kSource, kMallets}, {kSize, 80}, {kDensity, 35}, {kSpray, 2},
                                       {kSpread, 30}, {kRelease, 300}, {kCutoff, 10000}});
        program("PULSE Trance Gate", {{kPosition, 33}, {kScan, 0}, {kSize, 200}, {kDensity, 24}, {kSpray, 30}, {kSpread, 40},
                                      {kRelease, 300}, {kCutoff, 900}, {kResonance, 10}, {kLfoSync, 1}, {kLfoDiv, k16},
                                      {kLfoShape, kSquare}, {kLfoCutoff, 100}});
        program("PULSE Step Filter", {{kOutput, -4}, {kSource, kStrings}, {kPosition, 78}, {kScan, 5}, {kSize, 150},
                                      {kDensity, 26}, {kSpray, 40}, {kSpread, 60}, {kAttack, 10}, {kRelease, 500},
                                      {kCutoff, 2000}, {kResonance, 40}, {kLfoSync, 1}, {kLfoDiv, k8}, {kLfoShape, kSH},
                                      {kLfoCutoff, 60}});
        program("PULSE Glitch Arp", {{kSource, kPulse}, {kPosition, 50}, {kScan, 0}, {kSize, 90}, {kDensity, 40}, {kSpray, 0},
                                     {kWindow, kGate}, {kSpread, 70}, {kAttack, 2}, {kCutoff, 12000}, {kLfoSync, 1},
                                     {kLfoDiv, k16}, {kLfoShape, kSH}, {kLfoPos, 80}});
        program("PULSE Choir Chop", {{kPosition, 40}, {kScan, 0}, {kSize, 140}, {kDensity, 26}, {kWindow, kGate}, {kSpread, 50},
                                     {kAttack, 2}, {kRelease, 250}, {kCutoff, 10000}, {kLfoSync, 1}, {kLfoDiv, k8},
                                     {kLfoShape, kSH}, {kLfoPos, 70}});
        program("PULSE Wah Arp", {{kSource, kPulse}, {kAttack, 2}, {kCutoff, 1200}, {kResonance, 55}, {kFilterMode, kBandPass},
                                  {kLfoSync, 1}, {kLfoDiv, k2}, {kLfoShape, kTri}, {kLfoCutoff, 50}});
        program("PULSE Mallet Shuffle", {{kSource, kMallets}, {kSize, 90}, {kSpray, 125}, {kReverse, 30}, {kWindow, kPerc},
                                         {kSpread, 50}, {kRelease, 300}, {kCutoff, 9000}});
        program("PULSE Metal Machine", {{kSource, kMetal}, {kPosition, 40}, {kScan, 25}, {kSize, 70}, {kDensity, 40},
                                        {kSpray, 50}, {kWindow, kGate}, {kAttack, 2}, {kCutoff, 1500}, {kResonance, 35},
                                        {kLfoSync, 1}, {kLfoDiv, k16}, {kLfoShape, kSquare}, {kLfoCutoff, 80}});
        program("PULSE Breath Rhythm", {{kSource, kBreath}, {kPosition, 30}, {kScan, 0}, {kSize, 120}, {kSpread, 40},
                                        {kRelease, 300}, {kCutoff, 1200}, {kResonance, 30}, {kLfoSync, 1}, {kLfoDiv, k8D},
                                        {kLfoShape, kSaw}, {kLfoCutoff, 70}});
        program("PULSE Pumping Pad", {{kSource, kStrings}, {kPosition, 46}, {kScan, 2}, {kSize, 220}, {kDensity, 20},
                                      {kSpray, 80}, {kSpread, 80}, {kAttack, 300}, {kDecay, 2000}, {kSustain, 90},
                                      {kRelease, 1500}, {kCutoff, 2500}, {kResonance, 15}, {kLfoSync, 1}, {kLfoCutoff, 45}});
        program("PULSE Bouncing Glass", {{kSource, kGlass}, {kPosition, 66}, {kScan, 0}, {kSize, 80}, {kSpray, 30},
                                         {kWindow, kPerc}, {kSpread, 60}, {kRelease, 800}, {kCutoff, 12000}, {kLfoSync, 1},
                                         {kLfoShape, kSaw}, {kLfoSize, 80}});
        program("PULSE Random Mallets", {{kSource, kMallets}, {kScan, 0}, {kSize, 110}, {kDensity, 20}, {kWindow, kPerc},
                                         {kSpread, 80}, {kRelease, 500}, {kCutoff, 9000}, {kLfoSync, 1}, {kLfoDiv, k16},
                                         {kLfoShape, kSH}, {kLfoPos, 100}});
        program("PULSE Double Arp", {{kOutput, -2}, {kSource, kPulse}, {kScan, 200}, {kSize, 60}, {kDensity, 45}, {kSpray, 0},
                                     {kSpread, 30}, {kAttack, 2}, {kCutoff, 10000}});

        program("FX Reverse Tide", {{kSource, kMetal}, {kPosition, 60}, {kScan, -30}, {kSize, 300}, {kDensity, 20},
                                    {kSpray, 200}, {kPitchRnd, 5}, {kReverse, 70}, {kWindow, kSoft}, {kSpread, 80},
                                    {kAttack, 1500}, {kDecay, 2500}, {kSustain, 80}, {kRelease, 4000}, {kCutoff, 7000},
                                    {kResonance, 20}, {kLfoRate, 0.1f}, {kLfoDiv, kBar}, {kLfoShape, kTri}, {kLfoPos, 15}});
        program("FX Noise Riser", {{kSource, kBreath}, {kPosition, 5}, {kScan, 50}, {kDensity, 40}, {kSpray, 400},
                                   {kPitchRnd, 200}, {kSpread, 100}, {kAttack, 6000}, {kRelease, 1500}, {kCutoff, 400},
                                   {kResonance, 30}, {kEnvAmt, 100}});
        program("FX Falling Star", {{kOutput, 5}, {kSource, kGlass}, {kPosition, 34}, {kScan, -50}, {kSize, 40}, {kDensity, 50},
                                    {kSpray, 800}, {kShiftInt, kSh24}, {kShiftAmt, 40}, {kReverse, 50}, {kWindow, kPerc},
                                    {kSpread, 100}, {kAttack, 1}, {kDecay, 3000}, {kSustain, 0}, {kRelease, 3000},
                                    {kCutoff, 16000}, {kEnvAmt, -50}});
        program("FX Reverse Gong", {{kSource, kMetal}, {kPosition, 24}, {kScan, 0}, {kSize, 600}, {kDensity, 10}, {kSpray, 100},
                                    {kReverse, 100}, {kSpread, 80}, {kAttack, 2000}, {kDecay, 3000}, {kRelease, 4000},
                                    {kCutoff, 9000}});
        program("FX Scrape Storm", {{kSource, kMetal}, {kPosition, 40}, {kScan, 80}, {kSize, 50}, {kDensity, 70},
                                    {kSpray, 1000}, {kPitchRnd, 300}, {kSpread, 100}, {kAttack, 500}, {kDecay, 2000},
                                    {kSustain, 90}, {kRelease, 2500}, {kCutoff, 300}, {kResonance, 20},
                                    {kFilterMode, kHighPass}});
        program("FX Alien Radio", {{kSource, kMetal}, {kPosition, 80}, {kScan, 0}, {kSize, 40}, {kDensity, 60}, {kSpray, 100},
                                   {kPitchRnd, 100}, {kSpread, 70}, {kCutoff, 2000}, {kResonance, 60}, {kFilterMode, kBandPass},
                                   {kLfoRate, 6}, {kLfoShape, kSH}, {kLfoCutoff, 60}});
        program("FX Frozen Clang", {{kSource, kMetal}, {kPosition, 63}, {kScan, 0}, {kSize, 1000}, {kDensity, 8}, {kSpray, 0},
                                    {kSpread, 40}, {kAttack, 50}, {kRelease, 3000}, {kCutoff, 10000}});
        program("FX Glass Shatter", {{kOutput, 8}, {kSource, kGlass}, {kPosition, 30}, {kScan, 0}, {kSize, 25}, {kDensity, 110},
                                     {kSpray, 2000}, {kPitchRnd, 400}, {kReverse, 50}, {kWindow, kGate}, {kSpread, 100},
                                     {kAttack, 1}, {kDecay, 900}, {kSustain, 20}, {kRelease, 1500}, {kCutoff, 900},
                                     {kFilterMode, kHighPass}});
        program("FX Haunted", {{kPosition, 66}, {kScan, -20}, {kSize, 400}, {kDensity, 12}, {kSpray, 600}, {kPitchRnd, 80},
                               {kShiftInt, kShDown12}, {kShiftAmt, 30}, {kReverse, 60}, {kSpread, 100}, {kAttack, 2000},
                               {kDecay, 3000}, {kRelease, 5000}, {kCutoff, 2500}, {kResonance, 25}, {kLfoRate, 0.13f},
                               {kLfoPos, 20}});
        program("FX Underwater", {{kPosition, 33}, {kSize, 200}, {kDensity, 25}, {kSpray, 300}, {kPitchRnd, 30}, {kSpread, 80},
                                  {kAttack, 400}, {kDecay, 2000}, {kRelease, 2000}, {kCutoff, 600}, {kResonance, 50},
                                  {kLfoRate, 0.4f}, {kLfoCutoff, 40}});
        program("FX Rewind", {{kSource, kPulse}, {kScan, -200}, {kSize, 50}, {kDensity, 60}, {kSpray, 0}, {kReverse, 100},
                              {kSpread, 40}, {kAttack, 10}, {kRelease, 500}, {kCutoff, 8000}});
        program("FX Bell Cascade", {{kSource, kGlass}, {kPosition, 86}, {kScan, 10}, {kSize, 200}, {kDensity, 20},
                                    {kSpray, 2000}, {kShiftAmt, 50}, {kWindow, kPerc}, {kSpread, 100}, {kAttack, 1},
                                    {kDecay, 4000}, {kSustain, 30}, {kRelease, 4000}, {kCutoff, 14000}});
        program("FX Foundry", {{kSource, kMetal}, {kPosition, 6}, {kSize, 80}, {kDensity, 40}, {kSpray, 20}, {kSpread, 60},
                               {kAttack, 1}, {kRelease, 800}, {kCutoff, 4000}, {kResonance, 30}});
        program("FX Ice Cave", {{kSource, kGlass}, {kPosition, 70}, {kScan, 0}, {kSize, 500}, {kDensity, 14}, {kSpray, 2000},
                                {kShiftInt, kSh24}, {kShiftAmt, 25}, {kReverse, 50}, {kSpread, 100}, {kAttack, 2000},
                                {kDecay, 4000}, {kRelease, 6000}, {kCutoff, 600}, {kResonance, 20}, {kFilterMode, kHighPass},
                                {kLfoRate, 0.05f}, {kLfoSize, 30}});
        program("FX Whale Song", {{kOutput, 6}, {kPosition, 66}, {kScan, 5}, {kSize, 600}, {kDensity, 10}, {kSpray, 200},
                                  {kSpread, 80}, {kAttack, 2000}, {kDecay, 3000}, {kRelease, 4000}, {kCutoff, 600},
                                  {kResonance, 30}, {kFilterMode, kBandPass}, {kTranspose, -12}, {kLfoRate, 0.07f},
                                  {kLfoCutoff, 50}});
        program("FX Insect Night", {{kSource, kBreath}, {kPosition, 72}, {kSize, 20}, {kDensity, 60}, {kSpray, 1500},
                                    {kPitchRnd, 50}, {kShiftInt, kSh24}, {kShiftAmt, 60}, {kWindow, kGate}, {kSpread, 100},
                                    {kAttack, 100}, {kRelease, 1500}, {kCutoff, 2000}, {kResonance, 30},
                                    {kFilterMode, kHighPass}, {kLfoRate, 8}, {kLfoShape, kSH}, {kLfoSize, 50}});
        program("FX Sci-Fi Sweep", {{kSource, kPulse}, {kPosition, 90}, {kScan, 0}, {kSize, 150}, {kSpray, 300}, {kSpread, 80},
                                    {kAttack, 100}, {kRelease, 2000}, {kCutoff, 800}, {kResonance, 70},
                                    {kFilterMode, kBandPass}, {kLfoRate, 0.5f}, {kLfoShape, kSaw}, {kLfoCutoff, 90}});
        program("FX Static Choir", {{kSize, 10}, {kDensity, 120}, {kSpray, 2000}, {kPitchRnd, 600}, {kWindow, kGate},
                                    {kSpread, 100}, {kAttack, 300}, {kRelease, 2000}, {kCutoff, 400},
                                    {kFilterMode, kHighPass}});
        program("FX Glacial Stretch", {{kOutput, 3}, {kSource, kStrings}, {kScan, 5}, {kSize, 200}, {kDensity, 20},
                                       {kSpray, 20}, {kSpread, 50}, {kAttack, 1000}, {kRelease, 3000}});
    }

    // ------------------------------------------------------------------------------- dice

    // What the Dice may roll and over what range (shared/peacock/dice.h). Sound is what the patch
    // is at a moment: where in the source, the grain, its pitch, the filter and the envelope.
    // Motion is what moves it: Scan, Spray, Pitch Rnd, the LFO and Drift. Never rolled: Output, Source,
    // Key Track, the browser, the region, Steal and the dice's own two.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.lin(kPosition, kDiceSound, 0, 100);
        d.log(kSize, kDiceSound, 30, 600);
        d.log(kDensity, kDiceSound, 6, 60);
        d.pick(kShiftInt, kDiceSound, {0, 0, 1, 2, 5, 4, 3});   // +12 twice, +7, -12, +5, +19, +24
        d.lin(kShiftAmt, kDiceSound, 10, 50).rest(0, 0.6f);
        d.lin(kReverse, kDiceSound, 10, 60).rest(0, 0.65f);
        d.pick(kWindow, kDiceSound, {kWindowSmooth, kWindowSmooth, kWindowSoft, kWindowSoft, kWindowPerc, kWindowGate});
        d.lin(kSpread, kDiceSound, 0, 100);
        d.log(kAttack, kDiceSound, 2, 1200);
        d.log(kDecay, kDiceSound, 200, 4000);
        d.lin(kSustain, kDiceSound, 60, 100);
        d.log(kRelease, kDiceSound, 150, 5000);
        d.log(kCutoff, kDiceSound, kDiceCutoff[0], kDiceCutoff[1]);
        d.lin(kResonance, kDiceSound, 0, 50);
        d.pick(kFilterMode, kDiceSound, {kLowPass, kLowPass, kLowPass, kLowPass, kBandPass, kHighPass});
        d.lin(kEnvAmt, kDiceSound, -20, 50).rest(0, 0.5f);
        d.lin(kVelSens, kDiceSound, 20, 80);
        d.pick(kTranspose, kDiceSound, {0, 0, 0, 0, 0, 0, -12, 12});

        d.lin(kScan, kDiceMotion, -40, 120).rest(0, 0.2f);
        d.log(kSpray, kDiceMotion, 5, 600);
        d.lin(kPitchRnd, kDiceMotion, 3, 40).rest(0, 0.4f);
        d.pick(kLfoSync, kDiceMotion, {0, 0, 1});
        d.log(kLfoRate, kDiceMotion, 0.05f, 6.0f);
        // 1/16, 1/8, 1/8D (9), 1/4, 1/2, 1/1, 2/1 (16)
        d.pick(kLfoDiv, kDiceMotion, {kDivisionSixteenth, kDivisionEighth, 9, kDivisionQuarter, kDivisionHalf, kDivisionBar, 16});
        d.pick(kLfoShape, kDiceMotion, {0, 0, 1, 1, 2, 3, 4});   // Sine, Triangle, Saw, Square, S&H
        d.lin(kLfoPos, kDiceMotion, -40, 40).rest(0, 0.5f);
        d.lin(kLfoCutoff, kDiceMotion, -40, 40).rest(0, 0.5f);
        d.lin(kLfoSize, kDiceMotion, -40, 40).rest(0, 0.6f);
        d.lin(kDrift, kDiceMotion, 0, 60).rest(0, 0.4f);   // last, after 1.0.0's rules
    }

    // A press of Dice (audio thread): roll what Dice Mode names, then keep the result playable.
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clamp(getInt(kDiceMode), 0, (int)peacock::kNumDiceModes - 1);
        const Sweep sweep0 = sweep();
        const Cloud cloud0 = cloud();
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        if (mode == peacock::kDiceNudge) diced(kFilterMode, (float)sweep0.mode);   // LP to HP is no small step
        const bool sound = mode != peacock::kDiceMotionOnly, motion = mode != peacock::kDiceSoundOnly;
        keepFilter(sweep0, sound, motion, mode != peacock::kDiceNudge);
        keepCloud(cloud0, sound, motion);
    }

    // Sets a value the Dice decided (after the roll) and marks it for the host.
    void diced(int i, float plain)
    {
        if (std::fabs(plain - get(i)) <= 1.0e-6f * std::fmax(1.0f, std::fabs(plain))) return;
        set(i, plain);
        dice_.mark(i);
    }

    // How far the filter sweeps: the cutoff the envelope (Env Amt, +-4 octaves) and the LFO
    // (LFO>Cutoff, +-3 octaves) reach at their lowest and highest.
    struct Sweep
    {
        int mode;
        float cutoff, env, lfo;   // Hz; the two depths -1..1
        float down() const { return 4.0f * std::fmin(env, 0.0f) - 3.0f * std::fabs(lfo); }   // octaves
        float up() const { return 4.0f * std::fmax(env, 0.0f) + 3.0f * std::fabs(lfo); }
        float lowest() const { return cutoff * std::exp2(down()); }
        float highest() const { return cutoff * std::exp2(up()); }
    };
    Sweep sweep() const
    {
        return {clamp(getInt(kFilterMode), 0, 2), get(kCutoff), get(kEnvAmt) * 0.01f, get(kLfoCutoff) * 0.01f};
    }

    // A roll leaves the filter sweeping inside its mode's band (kDiceBand), or no further outside
    // it than the patch was before the roll. A Sound roll shortens the envelope depth, places the
    // cutoff and, if the LFO alone sweeps wider than the band, falls back to low pass; a Motion
    // roll shortens the LFO depth only. A drawn cutoff (not a nudged one) is spread over where its
    // mode lets it go, as it was drawn over kDiceCutoff, so no band piles its rolls at one edge.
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

    // The grain cloud: grains per voice on average (Density x Size), and at the longest LFO>Size
    // stretch (x4 at 100 %).
    struct Cloud
    {
        float size, density, lfoSize;   // ms, Hz, -1..1
        float stretch() const { return std::exp2(2.0f * std::fabs(lfoSize)); }
        float mean() const { return density * size * 0.001f; }
        float most() const { return mean() * stretch(); }
    };
    Cloud cloud() const { return {get(kSize), get(kDensity), get(kLfoSize) * 0.01f}; }

    // A roll keeps the cloud between kDiceMinOverlap grains on average (kDiceMinOverlapPerc with
    // the Perc window; sparser plays mostly gaps) and kDiceMaxOverlap at the longest LFO>Size, or
    // no further outside than it was. A Sound roll moves Density, a Motion roll shortens LFO>Size.
    void keepCloud(const Cloud& before, bool sound, bool motion)
    {
        Cloud c = cloud();
        const float floor = getInt(kWindow) == peacock::kWindowPerc ? kDiceMinOverlapPerc : kDiceMinOverlap;
        const float most = std::fmax(kDiceMaxOverlap, before.most()), least = std::fmin(floor, before.mean());
        if (sound)
        {
            c.density = clamp(c.density, least * 1000.0f / c.size, most * 1000.0f / (c.size * c.stretch()));
            diced(kDensity, clamp(c.density, 1.0f, 120.0f));
            c = cloud();
        }
        if (motion && c.most() > most * 1.0001f)
            diced(kLfoSize, std::copysign(50.0f * std::fmax(0.0f, std::log2(most / c.mean())), c.lfoSize));
    }

    // File source: no file loaded plays Aurora, as Source = File does before anything is opened.
    const plume::Source& sourceFor(int index) const
    {
        if (index == plume::kFileSlot && file_ != nullptr && file_->loaded()) return *file_;
        return bank_->get(index);
    }

    bool grainsRead(const plume::Source& s) const
    {
        if (!s.loaded()) return false;
        for (const Voice& v : voices_)
            for (int g = 0; g < v.grains.count; ++g)
                for (const plume::Source::Level& l : s.level)
                    if (v.grains.items[g].data == l.data()) return true;
        return false;
    }

    // Block start: a newly loaded file, a press of Open or Back, a new View from the loader.
    void takeBrowserUpdates()
    {
        if (draining_ == nullptr && browser_.sources.binHasRoom())
            if (plume::Source* s = browser_.sources.take())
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
            if (const plume::View* v = browser_.view())
                browser_.pressOpen(v->listing->id, plume::cursorIndex(getNormalised(kBrowse), (int)v->listing->entries.size()));
        }
        if (getNormalised(kBack) >= 0.5f)
        {
            setNormalised(kBack, 0.0f);
            unreported_[kBack] = true;
            browser_.pressBack();
        }

        const plume::Browser::Taken taken = browser_.takeView();
        if (const plume::View* v = taken.view)
        {
            const int count = (int)v->listing->entries.size();
            if (v->cursor >= 0 || v->listing->id != listingShown_)
                moveBrowse(v->cursor >= 0 ? v->cursor : plume::cursorIndex(getNormalised(kBrowse), count), count);
            if (v->toFile)
            {
                set(kSource, (float)plume::kFileSlot);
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
        if (const plume::View* v = browser_.view())
        {
            const int cursor = plume::cursorIndex(getNormalised(kBrowse), (int)v->listing->entries.size());
            if (v->listing->id != listingShown_ || cursor != cursorShown_)
            {
                if (v->listing->id != listingShown_) nudge(kFolder);
                listingShown_ = v->listing->id;
                cursorShown_ = cursor;
                for (int r = 0; r < kNumRows; ++r) nudge(kRow1 + r);
            }
        }

        const bool fileShown = s_.source == plume::kFileSlot && file_ != nullptr && file_->loaded();
        const uint32_t waveKey = fileShown ? 0x100u + fileGen_ : (uint32_t)(s_.source < plume::kNumFactory ? s_.source : 0);
        if (waveKey != waveShown_)
        {
            waveShown_ = waveKey;
            const plume::Source& src = sourceFor(s_.source);
            for (int k = 0; k < plume::kWavePoints; ++k)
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

    std::shared_ptr<const plume::SourceBank> bank_;
    plume::Browser browser_;
    plume::Source* file_ = nullptr;       // audio thread
    plume::Source* draining_ = nullptr;   // audio thread: the file file_ replaced, until no grain reads it
    uint32_t fileGen_ = 0;
    // Browser parameters the audio thread changed and has yet to report (audio thread only).
    bool unreported_[kNumParams] = {};
    uint32_t listingShown_ = ~0u, waveShown_ = ~0u;
    int cursorShown_ = -1, reportIn_ = 0;
    peacock::WindowTables windows_;
    Voice voices_[kNumVoices];
    using Voices = peacock::Voices<kNumVoices>;
    Voices alloc_;
    float bendSemis_ = 0.0f;
    int order_[kNumVoices] = {0, 1, 2, 3, 4, 5, 6, 7};
    int totalGrains_ = 0;
    LFO lfo_;
    float lfoSmooth_ = 0.0f;   // the LFO after its 4 ms smoothing, one value per chunk
    float regionKnobs_[4] = {0.0f, 1.0f, 0.0f, 1.0f};   // Start, End, Loop Start, Loop End gliding to s_.region
    Region region_;            // from regionKnobs_, once per chunk
    float lastPosition_ = 0.3f;   // the Position held playheads have followed
    CutoffTable cutoffTable_;
    Smoother outGain_;
    float modeMix_[3] = {1.0f, 0.0f, 0.0f};
    float envKey_[4] = {-1.0f, 0.0f, 0.0f, 0.0f};
    float sr_ = 44100.0f;
    peacock::VizValue vizGrains_, vizPos_, vizLevel_;
    peacock::Dice dice_;
    uint32_t frames_ = 0;   // samples processed: the Dice's seed, different at every press
    peacock::analog::Drift<peacock::analog::f8> pitchDrift_, placeDrift_;   // a lane per voice
    float driftAmt_ = 0.0f;     // Drift 0..1, gliding to s_.drift; exactly 0 when off
    float driftGlide_ = 0.05f;  // its one-pole per 64 samples (20 ms)
    int driftClock_ = 0;        // samples since Drift last stepped
};

MPC_PLUGIN_ENTRY(Plume)
