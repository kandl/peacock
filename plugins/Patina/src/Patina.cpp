// Patina - input-reactive texture layer for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// The input's dynamics play a layer of texture (rain, crackle, foley, machines, a drone, or the
// user's own WAV) under or over it. The texture never loops audibly, can take on the input's
// tone, and drifts.
//
// Signal flow:
//
//   texture (factory or File, mono, three band-limited levels)
//     -> grain cloud: four overlapping 20..1000 ms Hann grains (+-30 % random spacing), each read
//        from the playhead (real time through the texture) + Scatter x a random fraction of the
//        texture, pitched by Pitch + Fine (+ Drift), panned alternately left and right by Width
//     -> Match: crossfade to the 16-band transfer of the input's spectral shape (Match.h)
//     -> Low Cut then High Cut, 4-pole Butterworth each (two TPT SVF stages), wandering with Drift
//     -> texture gain = Amount x follower x duck - 2 dB, ramped per sample
//     -> soft clip, ceiling -1 dBFS (the texture alone)
//   out = (input x (Input Mute ? 0 : 1) + texture) x Output
//
// The follower, by Mode (the three are crossfaded over 30 ms when Mode changes):
//   Follow  RMS detector (5 ms) -> Rise / Fall envelope -> tanh(env x Sensitivity), opened by a
//           6 dB soft gate above Threshold: the texture breathes with the input.
//   Hit     a transient (the fast peak, 15 ms release, jumps past twice the slow one, 60 ms,
//           above Threshold, at most one per 40 ms) starts a burst: up to tanh(peak x
//           Sensitivity) with Rise, then down with Fall. Every drum hit gets its own splash.
//   Free    1: a steady bed.
//   Duck    an instant-attack peak follower (150 ms fall) pulls the texture down by up to
//           Duck x 30 dB, from none at -40 dBFS to all of it at -6 dBFS.
//
// Data shapes (each piece of state has one owner):
//   TextureBank (TextureBank.h)  immutable after the constructor, shared by every instance.
//   file_ / draining_             the File texture, built on the loader thread (Browser.h) and
//                                 taken at block start; the one it replaces drains until no
//                                 grain reads it, then goes back to the loader to be freed.
//   grains_                       GrainPool<TexGrain, 16>: peacock::Grain plus the level it reads
//                                 and the visualiser slot (0..3) it shows in. Everything fixed at
//                                 spawn, so no setting ever moves a sounding grain.
//   head_                         the playhead, a fraction of the texture, moving at real time.
//   Follower                      detector and envelope state, written once per chunk.
//   match_                        the band filters, envelopes and ramped gains (Match.h).
//   Glides                        every audible setting's smoothed value, stepped per chunk and
//                                 ramped per sample, so no control or program change clicks.
//
// Rendering runs in chunks of at most 32 samples: the follower and the glides step once, grains
// spawn and render over the chunk (grain-outer loop, 4-point interpolation), then Match, the
// filters and the gains run per sample. No transcendental call runs per sample.
//
// Programs end before the browser (addPrograms), so they never reach it, Dice or Dice Mode.
// Dice: Sound rolls the texture, its pitch, tone and Match; Motion its drift, scatter, grain
// size, Rise and Fall (setupDice). Never Output, Amount, Input Mute, Mode, the follower's
// Sensitivity, Threshold and Duck, a loaded File or the browser.

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/noise.h"

#include "Browser.h"
#include "Match.h"
#include "TextureBank.h"
#include "../../../shared/peacock/desktop.h"
#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/grain.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"

#include <cmath>
#include <cstring>
#include <memory>

using namespace mpc::dsp;

namespace {

enum Params
{
    kOutput = 0, kTexture, kMode, kAmount, kRise, kFall, kSens, kThreshold, kPitch, kFine,
    kScatter, kGrain, kWidth, kHighPass, kLowPass, kMatch, kDrift, kDuck, kInputMute,
    kVizInput, kVizTexture, kVizPatina, kVizGrain1,
    // The sample browser, as Plume's (Browser.h): Browse picks an entry, Open and Back act when
    // set to On (Patina puts them back to Off), the rest are read-only text and the waveform.
    kBrowse = kVizGrain1 + 4, kOpen, kBack, kRow1,
    kFile = kRow1 + 7, kStatus, kWave1,
    kFolder = kWave1 + patina::kWavePoints,
    kDice, kDiceMode,             // the Dice button (momentary) and what it rolls
    kNumParams
};
static_assert(kVizGrain1 == 22 && kBrowse == 26 && kFolder == 70 && kNumParams == 73, "DESIGN.md order");
constexpr int kNumRows = kFile - kRow1;   // Row 4 is the entry under the cursor
constexpr int kNumVizGrains = kBrowse - kVizGrain1;
enum Mode { kFollow = 0, kHit, kFree, kNumModes };

constexpr int kChunk = 32;
constexpr int kMaxGrains = 16;
constexpr float kOverlap = 4.0f;          // grains sounding at once
constexpr float kJitter = 0.3f;           // +-30 % random grain spacing
constexpr float kGlideMs = 20.0f;         // Amount, Sensitivity, Threshold, Duck, Match, Input Mute, Output
constexpr float kFilterGlideMs = 30.0f;   // Low Cut and High Cut, in octaves

// Set level. Patina adds level: measured on the set's shared drum loop its Init sat 2.9 LU over
// the other effects' and 23 of its 65 programs peaked over -1 dBFS (worst -0.18), so the texture
// plays this much under what Amount says, and the hottest programs carry an Output cut. It is the
// texture's alone, never the dry's (at Amount 0 the output is the input x Output, sample for
// sample), and the same for every program.
constexpr float kTextureTrimDb = -2.0f;
constexpr float kModeMs = 30.0f;          // the Mode crossfade
constexpr float kPowerMs = 5.0f;          // the follower's RMS detector
constexpr float kGateKneeDb = 6.0f;       // Follow opens over this much above Threshold
constexpr float kHitFastMs = 15.0f, kHitSlowMs = 60.0f, kHitHoldoffMs = 40.0f, kHitPeakMs = 2.0f, kHitRatio = 2.0f;
constexpr float kDuckFallMs = 150.0f, kDuckDepthDb = 30.0f, kDuckFloorDb = -40.0f, kDuckFullDb = -6.0f;
constexpr float kDriftPitchSemis = 0.4f;  // Drift 100 %: the pitch wanders +-0.4 st ...
constexpr float kDriftJitterCents = 12.0f;//   ... each grain +-12 ct more,
constexpr float kDriftFilterOct = 1.0f;   //   Low Cut and High Cut +-1 octave,
constexpr float kDriftPosition = 0.25f;   //   the playhead +-1/4 of the texture
constexpr float kPatinaRiseS = 1.5f, kPatinaFallS = 5.0f;   // Viz Patina: grows and fades slowly
constexpr float kScreenHz = 30.0f;        // browser parameters are reported to the host at most this often
constexpr int kReportsPerTick = 16;       // and at most this many per report (a new waveform takes 2 ticks)
const float kButterK[2] = {1.847759f, 0.765367f};   // 1/Q of a 4-pole Butterworth's two stages

// Unity up to the knee, then a tanh bend that cannot reach the ceiling, -1.0 dBFS: on the texture
// alone, before it meets the dry, so a full Amount on a hot input cannot pass full scale on its
// own (fastTanh is bounded by 1, so this is). The dry never goes through it.
constexpr float kCeiling = 0.891f;   // -1.0 dBFS
constexpr float kKnee = 0.8f;        // unity below -1.94 dBFS
inline float safetyClip(float x, float knee)
{
    const float a = std::fabs(x);
    if (a <= knee) return x;
    const float room = kCeiling - knee;
    const float y = knee + room * fastTanh((a - knee) / room);
    return x < 0.0f ? -y : y;
}

inline float decayOver(int n, float seconds, float sr) { return std::exp(-(float)n / (seconds * sr)); }

struct TexGrain : peacock::Grain
{
    const int16_t* data = nullptr;   // texture level, sample 0
    int length = 0;                  // samples in that level
    int vizSlot = 0;                 // Viz Grain 1..4
};

// A slow random walk in -1..1: smoothstep between random points `1 / hz` seconds apart.
struct Wander
{
    float from = 0.0f, to = 0.0f, phase = 0.0f, hz = 0.1f, value = 0.0f;

    void reset(float rate, Xorshift32& rng)
    {
        hz = rate;
        from = rng.nextBipolar();
        to = rng.nextBipolar();
        phase = 0.0f;
        value = from;
    }
    float step(float seconds, Xorshift32& rng)
    {
        phase += seconds * hz;
        if (phase >= 1.0f)
        {
            phase -= std::floor(phase);
            from = to;
            to = rng.nextBipolar();
        }
        const float u = phase * phase * (3.0f - 2.0f * phase);
        value = from + (to - from) * u;
        return value;
    }
};

// One TPT state variable filter stage (Zavalishin / Cytomic). Coefficients are shared.
struct SvfCoefs
{
    float k = 1.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
    void set(float g, float kk)
    {
        k = kk;
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
};

struct SvfState
{
    float s1 = 0.0f, s2 = 0.0f;
    inline float low(float v0, const SvfCoefs& c)
    {
        const float v3 = v0 - s2, v1 = c.a1 * s1 + c.a2 * v3, v2 = s2 + c.a2 * s1 + c.a3 * v3;
        s1 = 2.0f * v1 - s1;
        s2 = 2.0f * v2 - s2;
        return v2;
    }
    inline float high(float v0, const SvfCoefs& c)
    {
        const float v3 = v0 - s2, v1 = c.a1 * s1 + c.a2 * v3, v2 = s2 + c.a2 * s1 + c.a3 * v3;
        s1 = 2.0f * v1 - s1;
        s2 = 2.0f * v2 - s2;
        return v0 - c.k * v1 - v2;
    }
};

// Low Cut then High Cut, 4-pole Butterworth each, one channel.
struct ToneFilter
{
    SvfState hp[2], lp[2];
    inline float process(float x, const SvfCoefs* hc, const SvfCoefs* lc)
    {
        x = hp[1].high(hp[0].high(x, hc[0]), hc[1]);
        return lp[1].low(lp[0].low(x, lc[0]), lc[1]);
    }
    void clear() { *this = ToneFilter(); }
};

} // namespace

class Patina : public mpc::Plugin, public peacock::DesktopHooks
{
public:
    Patina() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        std::vector<std::string> textures;
        for (int i = 0; i < patina::kNumFactory; ++i) textures.push_back(patina::factoryNames()[i]);
        textures.push_back("File");

        addParam(floatParam("out",    "Output",      -24.0f, 12.0f, 0.0f, "dB", 1));
        // The defaults are Init: soft rain breathing with the input, at a moderate level.
        addParam(choiceParam("tex",   "Texture",     textures, 0));
        addParam(choiceParam("mode",  "Mode",        {"Follow", "Hit", "Free"}, kFollow));
        addParam(floatParam("amt",    "Amount",      0.0f, 100.0f, 50.0f, "%", 0));
        addParam(logParam  ("rise",   "Rise",        1.0f, 2000.0f, 15.0f, "ms", 0));
        addParam(logParam  ("fall",   "Fall",        10.0f, 8000.0f, 350.0f, "ms", 0));
        addParam(floatParam("sens",   "Sensitivity", -12.0f, 36.0f, 12.0f, "dB", 1));
        addParam(floatParam("thr",    "Threshold",   -80.0f, 0.0f, -50.0f, "dB", 1));
        addParam(intParam  ("pitch",  "Pitch",       -24, 24, 0, "st"));
        addParam(floatParam("fine",   "Fine",        -100.0f, 100.0f, 0.0f, "ct", 0));
        addParam(floatParam("scat",   "Scatter",     0.0f, 100.0f, 50.0f, "%", 0));
        addParam(logParam  ("grain",  "Grain",       20.0f, 1000.0f, 250.0f, "ms", 0));
        addParam(floatParam("width",  "Width",       0.0f, 100.0f, 70.0f, "%", 0));
        addParam(logParam  ("hp",     "Low Cut",     20.0f, 5000.0f, 20.0f, "Hz", 0));
        addParam(logParam  ("lp",     "High Cut",    200.0f, 20000.0f, 20000.0f, "Hz", 0));
        addParam(floatParam("match",  "Match",       0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("drift",  "Drift",       0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("duck",   "Duck",        0.0f, 100.0f, 0.0f, "%", 0));
        addParam(boolParam ("imute",  "Input Mute",  false));
        addParam(peacock::vizParam("vin",  "Viz Input"));
        addParam(peacock::vizParam("vtex", "Viz Texture"));
        addParam(peacock::vizParam("vpat", "Viz Patina"));
        for (int k = 1; k <= kNumVizGrains; ++k)
            addParam(peacock::vizParam(("vg" + std::to_string(k)).c_str(), ("Viz Grain " + std::to_string(k)).c_str()));
        addParam(floatParam("brws",   "Browse",      0.0f, 1.0f, 0.0f, "", 3));
        addParam(boolParam ("open",   "Open",        false));
        addParam(boolParam ("back",   "Back",        false));
        for (int r = 1; r <= kNumRows; ++r)
            addParam(peacock::vizParam(("row" + std::to_string(r)).c_str(), ("Row " + std::to_string(r)).c_str()));
        addParam(peacock::vizParam("file", "File"));
        addParam(peacock::vizParam("stat", "Status"));
        for (int k = 1; k <= patina::kWavePoints; ++k)
            addParam(peacock::vizParam(("wav" + std::to_string(k)).c_str(), ("Wave " + std::to_string(k)).c_str()));
        addParam(peacock::vizParam("fold", "Folder"));
        addParam(boolParam ("dice",   "Dice",        false));
        addParam(choiceParam("dmode", "Dice Mode",   peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Patina: parameter count mismatch (%d vs %d)", numParams(), (int)kNumParams);

        addPrograms();
        setupDice();
        windows_.build();
        bank_ = patina::acquireTextureBank();
    }

    ~Patina() override
    {
        browser_.stop();
        delete file_;
        delete draining_;
    }

    // A real restart (load, sample-rate or block-size change): the cloud and the followers start
    // from silence, every glide at its setting.
    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        browser_.start();
        sr_ = (float)sampleRate;
        match_.prepare(sr_);
        matchOn_ = false;
        grains_.clear();
        sched_.reset(0x2545F491u);
        driftRng_.reseed(0x6A09E667u);
        pitchWander_.reset(0.31f, driftRng_);
        filterWander_.reset(0.17f, driftRng_);
        posWander_.reset(0.11f, driftRng_);
        head_ = 0.0;
        side_ = 1.0f;
        vizNext_ = 0;
        fol_ = Follower();
        for (ToneFilter& f : tone_) f.clear();
        powerA_ = onePoleCoeff(kPowerMs, sampleRate);
        readSettings();
        snapGlides();
        vizInput_.prepare(sampleRate, 250.0f);
        vizTexture_.prepare(sampleRate, 300.0f);
        vizPatina_.prepare(sampleRate, 0.0f);
        for (peacock::VizValue& v : vizGrain_) v.prepare(sampleRate, 0.0f, 15.0f);
    }

    // Program change or state load (and after prepare): the cloud and the followers carry on and
    // every setting glides to its new value, so a program change never cuts the texture.
    void reset() override
    {
        vizInput_.reset();
        vizTexture_.reset();
        vizPatina_.reset();
        for (peacock::VizValue& v : vizGrain_) v.reset();
        // A recalled or restored Open, Back or Dice is not a press.
        if (getNormalised(kOpen) >= 0.5f) setNormalised(kOpen, 0.0f);
        if (getNormalised(kBack) >= 0.5f) setNormalised(kBack, 0.0f);
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        takeDice();
        frames_ += (uint32_t)ctx.numFrames;
        takeBrowserUpdates();
        readSettings();
        const patina::Texture& tex = textureFor(s_.texture);
        const float* inL = ctx.numInputs > 0 ? ctx.inputs[0] : nullptr;
        const float* inR = ctx.numInputs > 1 ? ctx.inputs[1] : inL;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;
        float texPeak = 0.0f;

        for (int s0 = 0; s0 < ctx.numFrames; s0 += kChunk)
        {
            const int n = std::min(kChunk, ctx.numFrames - s0);
            // Read the chunk's input before any output of it is written (in-place buffers).
            float xL[kChunk], xR[kChunk], tL[kChunk], tR[kChunk];
            float peak = 0.0f, power = fol_.power;
            for (int i = 0; i < n; ++i)
            {
                const float l = inL ? inL[s0 + i] : 0.0f, r = inR ? inR[s0 + i] : 0.0f;
                xL[i] = l;
                xR[i] = r;
                power += powerA_ * ((l * l + r * r) * 0.5f - power);
                peak = std::fmax(peak, std::fmax(std::fabs(l), std::fabs(r)));
            }
            fol_.power = power;
            const Ramps g = stepChunk(n, peak, tex);

            std::memset(tL, 0, sizeof(float) * (size_t)n);
            std::memset(tR, 0, sizeof(float) * (size_t)n);
            sched_.run(n, s_.grainSamples / kOverlap, kJitter, [&](int offset) { spawnOne(tex, offset); });
            renderGrains(tL, tR, n);

            float gain = g.gain, dry = g.dry, out = g.out, mix = g.match;
            for (int i = 0; i < n; ++i)
            {
                float l = tL[i], r = tR[i];
                if (matchOn_)
                {
                    float ml = l, mr = r;
                    match_.tick((xL[i] + xR[i]) * 0.5f, ml, mr);
                    l += mix * (ml - l);
                    r += mix * (mr - r);
                    mix += g.matchStep;
                }
                l = tone_[0].process(l, hpCoefs_, lpCoefs_) * gain;
                r = tone_[1].process(r, hpCoefs_, lpCoefs_) * gain;
                gain += g.gainStep;
                texPeak = std::fmax(texPeak, std::fmax(std::fabs(l), std::fabs(r)));
                const float yl = (dry * xL[i] + safetyClip(l, kKnee)) * out;
                const float yr = (dry * xR[i] + safetyClip(r, kKnee)) * out;
                dry += g.dryStep;
                out += g.outStep;
                outL[s0 + i] = yl;
                if (outR) outR[s0 + i] = yr;
            }
        }
        // Filter states decaying in silence: cut them off below -400 dB.
        for (ToneFilter& f : tone_)
            for (SvfState* st : {&f.hp[0], &f.hp[1], &f.lp[0], &f.lp[1]})
            {
                if (std::fabs(st->s1) < 1.0e-20f) st->s1 = 0.0f;
                if (std::fabs(st->s2) < 1.0e-20f) st->s2 = 0.0f;
            }
        if (draining_ != nullptr && !grainsRead(*draining_) && browser_.textures.binHasRoom())
        {
            browser_.textures.discard(draining_);
            draining_ = nullptr;
        }

        publishViz(ctx.numFrames, texPeak);
        publishBrowser(ctx.numFrames);
        dice_.publish(ctx.numFrames, sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        if (index == kFolder)
        {
            browser_.read([&](const patina::View* v) { out = v != nullptr ? browser_.where(*v->listing) : std::string(); });
            return true;
        }
        if (index == kBrowse || (index >= kRow1 && index <= kStatus))
        {
            const float browse = index == kBrowse ? plainValue : getNormalised(kBrowse);
            browser_.read([&](const patina::View* v) {
                if (index == kFile) { out = v != nullptr && !v->file.empty() ? v->file : "none"; return; }
                if (index == kStatus) { out = v != nullptr ? v->status : std::string(); return; }
                out.clear();
                if (v == nullptr) return;
                const std::vector<patina::Entry>& e = v->listing->entries;
                const int row = index == kBrowse ? kNumRows / 2 : index - kRow1;
                const int i = patina::cursorIndex(browse, (int)e.size()) + row - kNumRows / 2;
                if (i >= 0 && i < (int)e.size()) out = patina::entryText(e[(size_t)i]);
            });
            return true;
        }
        if (index >= kWave1 && index < kWave1 + patina::kWavePoints)   // the skin reads the value; the plugin rewrites it whenever the texture changes
        {
            out.clear();
            return true;
        }
        return peacock::valueWithUnit(param(index), plainValue, out);
    }

    // The desktop editor (shared/peacock/desktop.h) loads a WAV from a file dialog or a drop. The
    // MPC never calls these; there the browser parameters do the same through the touch skin.
    bool acceptsFiles() const override { return true; }
    const char* fileNoun() const override { return "texture"; }
    bool loadFile(const std::string& path) override { return browser_.open(path); }
    std::string currentFile() override { return browser_.chosenFile(); }
    std::string fileStatus() override { return browser_.status(); }

    void saveExtraState(std::vector<uint8_t>& out) override { browser_.save(out); }
    void loadExtraState(const uint8_t* data, size_t size) override { browser_.restore(data, size); }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Patina";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'p', 'T', 'n');
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.tailSamples = 0;   // unknown: Fall reaches 8 s and Free never stops
        return info;
    }

    // ------------------------------------------------------------------------- settings

    // Per-block parameter snapshot. Grain settings are read at spawn, the rest glides.
    struct Settings
    {
        int texture = 0, mode = kFollow;
        float amountGain = 1.0f, riseS = 0.015f, fallS = 0.35f, sensDb = 12.0f, thrDb = -50.0f;
        float semis = 0.0f, scatter = 0.5f, grainSamples = 11025.0f, width = 0.7f;
        float hpOct = 0.0f, lpOct = 0.0f;   // log2 Hz
        float match = 0.0f, drift = 0.0f, duck = 0.0f, dry = 1.0f, outGain = 1.0f;
    } s_;

    void readSettings()
    {
        s_.texture = clamp(getInt(kTexture), 0, patina::kFileSlot);
        s_.mode = clamp(getInt(kMode), 0, kNumModes - 1);
        const float a = get(kAmount) * 0.01f;
        s_.amountGain = 4.0f * a * a;            // 100 % = +12 dB, 50 % = 0 dB, 25 % = -12 dB
        s_.riseS = get(kRise) * 0.001f;
        s_.fallS = get(kFall) * 0.001f;
        s_.sensDb = get(kSens);
        s_.thrDb = get(kThreshold);
        s_.semis = (float)getInt(kPitch) + get(kFine) * 0.01f;
        s_.scatter = get(kScatter) * 0.01f;
        s_.grainSamples = get(kGrain) * 0.001f * sr_;
        s_.width = get(kWidth) * 0.01f;
        s_.hpOct = std::log2(get(kHighPass));
        s_.lpOct = std::log2(get(kLowPass));
        s_.match = get(kMatch) * 0.01f;
        s_.drift = get(kDrift) * 0.01f;
        s_.duck = get(kDuck) * 0.01f;
        s_.dry = getBool(kInputMute) ? 0.0f : 1.0f;
        s_.outGain = dbToGain(get(kOutput));
        grainGain_ = grainGain();
    }

    // The glides, stepped once per chunk.
    struct Glides
    {
        float amount = 1.0f, sensDb = 12.0f, thrDb = -50.0f, duck = 0.0f, match = 0.0f, dry = 1.0f, out = 1.0f;
        float hpOct = 0.0f, lpOct = 0.0f;
        float mode[kNumModes] = {1.0f, 0.0f, 0.0f};
        float gain = 0.0f;   // the texture gain the last chunk ended on
    } gl_;

    void snapGlides()
    {
        gl_.amount = s_.amountGain;
        gl_.sensDb = s_.sensDb;
        gl_.thrDb = s_.thrDb;
        gl_.duck = s_.duck;
        gl_.match = s_.match;
        gl_.dry = s_.dry;
        gl_.out = s_.outGain;
        gl_.hpOct = s_.hpOct;
        gl_.lpOct = s_.lpOct;
        for (int m = 0; m < kNumModes; ++m) gl_.mode[m] = m == s_.mode ? 1.0f : 0.0f;
        gl_.gain = 0.0f;
        updateFilters();
    }

    // ------------------------------------------------------------------------- follower

    struct Follower
    {
        float power = 0.0f;      // RMS detector (mean square), per sample
        float env = 0.0f;        // Follow: the Rise / Fall envelope of the RMS
        float fast = 0.0f, slow = 0.0f;   // Hit: transient detector
        float burst = 0.0f, target = 0.0f;
        bool attacking = false;
        int peakLeft = 0, holdoff = 0;    // samples
        float duck = 0.0f;       // Duck: instant-attack peak follower
        float patina = 0.0f;     // Viz Patina
    } fol_;

    struct Ramps
    {
        float gain, gainStep, dry, dryStep, out, outStep, match, matchStep;
    };

    // Once per chunk: the follower, the drift, the glides and the filters. Returns the per-sample
    // ramps that take every gain from where the last chunk ended to where this one ends.
    Ramps stepChunk(int n, float peak, const patina::Texture& tex)
    {
        const float dt = (float)n / sr_;
        // A glide lands exactly on its target once within 1e-7 of it, so nothing decays into
        // denormals (Input Mute's dry gain, an Amount of 0, Match turned off).
        auto glide = [&](float& v, float target, float ms) {
            v += (1.0f - decayOver(n, ms * 0.001f, sr_)) * (target - v);
            if (std::fabs(target - v) < 1.0e-7f) v = target;
        };
        Ramps r;
        r.dry = gl_.dry;
        r.out = gl_.out;
        r.match = gl_.match;
        r.gain = gl_.gain;
        glide(gl_.amount, s_.amountGain, kGlideMs);
        glide(gl_.sensDb, s_.sensDb, kGlideMs);
        glide(gl_.thrDb, s_.thrDb, kGlideMs);
        glide(gl_.duck, s_.duck, kGlideMs);
        glide(gl_.match, s_.match, kGlideMs);
        glide(gl_.dry, s_.dry, kGlideMs);
        glide(gl_.out, s_.outGain, kGlideMs);
        glide(gl_.hpOct, s_.hpOct, kFilterGlideMs);
        glide(gl_.lpOct, s_.lpOct, kFilterGlideMs);
        const float modeStep = dt / (kModeMs * 0.001f);
        for (int m = 0; m < kNumModes; ++m)
            gl_.mode[m] = m == s_.mode ? std::fmin(1.0f, gl_.mode[m] + modeStep) : std::fmax(0.0f, gl_.mode[m] - modeStep);

        // Follow.
        Follower& f = fol_;
        const float rise = 1.0f - decayOver(n, s_.riseS, sr_), fall = 1.0f - decayOver(n, s_.fallS, sr_);
        const float rms = std::sqrt(f.power);
        f.env += (rms > f.env ? rise : fall) * (rms - f.env);
        const float sens = dbToGain(gl_.sensDb);
        const float envDb = 20.0f * std::log10(f.env + 1.0e-9f);
        float gate = clamp((envDb - gl_.thrDb) / kGateKneeDb, 0.0f, 1.0f);
        gate = gate * gate * (3.0f - 2.0f * gate);
        const float follow = fastTanh(f.env * sens) * gate;

        // Hit.
        f.fast = std::fmax(peak, f.fast * decayOver(n, kHitFastMs * 0.001f, sr_));
        f.holdoff -= n;
        const float strength = fastTanh(f.fast * sens);
        if (f.fast > kHitRatio * f.slow + 1.0e-4f && f.fast > dbToGain(gl_.thrDb) && f.holdoff <= 0)
        {
            f.attacking = true;
            f.target = strength;
            f.peakLeft = (int)(kHitPeakMs * 0.001f * sr_);
            f.holdoff = (int)(kHitHoldoffMs * 0.001f * sr_);
        }
        else if (f.peakLeft > 0)
        {
            f.target = std::fmax(f.target, strength);
            f.peakLeft -= n;
        }
        f.slow += (1.0f - decayOver(n, kHitSlowMs * 0.001f, sr_)) * (f.fast - f.slow);
        if (f.attacking)
        {
            f.burst += rise * (f.target - f.burst);
            if (f.peakLeft <= 0 && f.burst >= 0.95f * f.target) f.attacking = false;
        }
        else
        {
            f.burst -= fall * f.burst;
        }

        const float drive = gl_.mode[kFollow] * follow + gl_.mode[kHit] * f.burst + gl_.mode[kFree];

        // Duck.
        f.duck = std::fmax(peak, f.duck * decayOver(n, kDuckFallMs * 0.001f, sr_));
        const float duckDepth = clamp((20.0f * std::log10(f.duck + 1.0e-9f) - kDuckFloorDb) / (kDuckFullDb - kDuckFloorDb), 0.0f, 1.0f);
        const float duck = dbToGain(-kDuckDepthDb * gl_.duck * duckDepth);

        gl_.gain = gl_.amount * drive * duck * textureTrim_;
        const float patinaTarget = drive * duck * std::fmin(1.0f, gl_.amount * 2.0f);
        f.patina += (1.0f - decayOver(n, patinaTarget > f.patina ? kPatinaRiseS : kPatinaFallS, sr_)) * (patinaTarget - f.patina);
        // Followers decaying in silence stop at 1e-12 (-240 dB) instead of sinking into denormals.
        for (float* v : {&f.power, &f.env, &f.fast, &f.slow, &f.burst, &f.duck, &f.patina})
            if (*v < 1.0e-12f) *v = 0.0f;

        // Drift: the pitch and the filters wander, the playhead with them.
        pitchWander_.step(dt, driftRng_);
        filterWander_.step(dt, driftRng_);
        posWander_.step(dt, driftRng_);
        updateFilters();
        head_ += (double)n * tex.rate / (double)sr_ / (double)std::max(1, tex.level[0].length);
        head_ -= std::floor(head_);

        // Match: wakes from rest (its filters and envelopes cleared) when turned up.
        const bool on = s_.match > 0.0f || gl_.match > 1.0e-4f;
        if (on && !matchOn_) match_.clear();
        matchOn_ = on;
        if (on) match_.update(n);

        const float inv = 1.0f / (float)n;
        r.gainStep = (gl_.gain - r.gain) * inv;
        r.dryStep = (gl_.dry - r.dry) * inv;
        r.outStep = (gl_.out - r.out) * inv;
        r.matchStep = (gl_.match - r.match) * inv;
        return r;
    }

    void updateFilters()
    {
        const float wander = s_.drift * kDriftFilterOct * filterWander_.value;
        const float nyquistOct = std::log2(0.45f * sr_);
        const float hpHz = std::exp2(clamp(gl_.hpOct + wander, 4.32f, nyquistOct));
        const float lpHz = std::exp2(clamp(gl_.lpOct + wander, 6.0f, nyquistOct));
        const float gh = std::tan(kPi * hpHz / sr_), gL = std::tan(kPi * lpHz / sr_);
        for (int k = 0; k < 2; ++k)
        {
            hpCoefs_[k].set(gh, kButterK[k]);
            lpCoefs_[k].set(gL, kButterK[k]);
        }
    }

    // ------------------------------------------------------------------------- grains

    // Level of each grain: four Hann grains reading different audio add in power; with no
    // Scatter and no pitch change they all read the same audio (the playhead) and add in
    // amplitude. In between, blend by how far apart in time successive grains read.
    float grainGain() const
    {
        const float incoherent = peacock::overlapGain(kOverlap, (float)kMaxGrains, windows_.meanSquare[peacock::kWindowSmooth]);
        const float coherent = peacock::coherentGain(kOverlap, (float)kMaxGrains, windows_.mean[peacock::kWindowSmooth]);
        const patina::Texture& t = textureFor(s_.texture);
        const float seconds = (float)t.level[0].length / (float)t.rate;
        const float intervalMs = 1000.0f * s_.grainSamples / kOverlap / sr_;
        const float scatterMs = 1000.0f * s_.scatter * seconds;
        const float apartMs = scatterMs + std::fabs(1.0f - std::exp2(s_.semis / 12.0f)) * intervalMs;
        const float coh = (1.0f - std::fmin(1.0f, apartMs / 20.0f)) * (1.0f - std::fmin(1.0f, s_.drift * kDriftJitterCents / 25.0f));
        return incoherent + coh * (coherent - incoherent);
    }

    void spawnOne(const patina::Texture& tex, int offset)
    {
        if (grains_.count >= kMaxGrains || !tex.loaded()) return;
        Xorshift32& rng = sched_.rng;
        double frac = head_ + (double)(s_.drift * kDriftPosition * posWander_.value) +
                      (double)s_.scatter * ((double)rng.nextFloat() - 0.5);
        frac -= std::floor(frac);
        const float semis = s_.semis + s_.drift * (kDriftPitchSemis * pitchWander_.value + 0.01f * kDriftJitterCents * rng.nextBipolar());
        float step = clamp(std::exp2(semis * (1.0f / 12.0f)) * (float)tex.rate / sr_, 1.0f / 16.0f, 8.0f);
        int level = 0;
        while (step > patina::kLevelStepMax && level < patina::kNumLevels - 1) { step *= 0.5f; ++level; }
        const patina::Texture::Level& l = tex.level[level];
        side_ = -side_;
        const float pan = side_ * s_.width * (0.35f + 0.65f * rng.nextFloat());

        TexGrain* g = grains_.spawn();
        g->start(frac * (double)l.length, step, s_.grainSamples, windows_.shape(peacock::kWindowSmooth), pan,
                 tex.scale * grainGain_, offset);
        g->data = l.data();
        g->length = l.length;
        g->vizSlot = vizNext_;
        vizNext_ = (vizNext_ + 1) % kNumVizGrains;
    }

    void renderGrains(float* outL, float* outR, int n)
    {
        for (int gi = grains_.count - 1; gi >= 0; --gi)
        {
            // Work on a local copy: the stores into outL/outR cannot alias the grain's fields.
            TexGrain g = grains_.items[gi];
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
                    const float y = peacock::hermiteInt16(d + i0 - 1, t) * peacock::Grain::windowAt(w, ph);
                    outL[i] += y * g.gainL;
                    outR[i] += y * g.gainR;
                    p += g.inc;
                    ph += g.phaseInc;
                }
                g.pos = p;
                g.phase = ph;
                todo -= seg;
            }
            if (g.left <= 0) grains_.remove(gi);
            else grains_.items[gi] = g;
        }
    }

    // File with nothing loaded plays Rain, as Texture = File does before anything is opened.
    const patina::Texture& textureFor(int index) const
    {
        if (index == patina::kFileSlot && file_ != nullptr && file_->loaded()) return *file_;
        return bank_->get(index);
    }

    bool grainsRead(const patina::Texture& t) const
    {
        if (!t.loaded()) return false;
        for (int g = 0; g < grains_.count; ++g)
            for (const patina::Texture::Level& l : t.level)
                if (grains_.items[g].data == l.data()) return true;
        return false;
    }

    // ------------------------------------------------------------------------- visualiser

    void publishViz(int numFrames, float texPeak)
    {
        vizInput_.update(*this, kVizInput, peacock::levelToUnit(fol_.env * 1.41421356f), numFrames);
        vizTexture_.update(*this, kVizTexture, peacock::levelToUnit(texPeak), numFrames);
        vizPatina_.update(*this, kVizPatina, fol_.patina, numFrames);
        // Each slot shows where its newest live grain reads, as a fraction of the texture.
        float pos[kNumVizGrains];
        bool live[kNumVizGrains] = {};
        for (int gi = 0; gi < grains_.count; ++gi)
        {
            const TexGrain& g = grains_.items[gi];
            const float p = (float)(g.pos >> 32) / (float)std::max(1, g.length);
            if (!live[g.vizSlot] || g.left > 0) pos[g.vizSlot] = p - std::floor(p);
            live[g.vizSlot] = true;
        }
        for (int k = 0; k < kNumVizGrains; ++k)
            vizGrain_[k].update(*this, kVizGrain1 + k, live[k] ? pos[k] : vizGrain_[k].value(), numFrames);
    }

    // ------------------------------------------------------------------------- browser

    // Block start: a newly loaded file, a press of Open or Back, a new View from the loader.
    void takeBrowserUpdates()
    {
        if (draining_ == nullptr && browser_.textures.binHasRoom())
            if (patina::Texture* t = browser_.textures.take())
            {
                draining_ = file_;
                file_ = t;
                ++fileGen_;
            }

        // A press acts on the folder the screen showed until now, so before the View changes.
        if (getNormalised(kOpen) >= 0.5f)
        {
            setNormalised(kOpen, 0.0f);
            unreported_[kOpen] = true;
            if (const patina::View* v = browser_.view())
                browser_.pressOpen(v->listing->id, patina::cursorIndex(getNormalised(kBrowse), (int)v->listing->entries.size()));
        }
        if (getNormalised(kBack) >= 0.5f)
        {
            setNormalised(kBack, 0.0f);
            unreported_[kBack] = true;
            browser_.pressBack();
        }

        const patina::Browser::Taken taken = browser_.takeView();
        if (const patina::View* v = taken.view)
        {
            const int count = (int)v->listing->entries.size();
            if (v->cursor >= 0 || v->listing->id != listingShown_)
                moveBrowse(v->cursor >= 0 ? v->cursor : patina::cursorIndex(getNormalised(kBrowse), count), count);
            if (v->toFile)
            {
                set(kTexture, (float)patina::kFileSlot);
                unreported_[kTexture] = true;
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

    // Block end: rows after a cursor or folder change, the waveform after a texture change, then
    // at most kReportsPerTick reports to the host per 1/30 s.
    void publishBrowser(int numFrames)
    {
        if (const patina::View* v = browser_.view())
        {
            const int cursor = patina::cursorIndex(getNormalised(kBrowse), (int)v->listing->entries.size());
            if (v->listing->id != listingShown_ || cursor != cursorShown_)
            {
                if (v->listing->id != listingShown_) nudge(kFolder);
                listingShown_ = v->listing->id;
                cursorShown_ = cursor;
                for (int r = 0; r < kNumRows; ++r) nudge(kRow1 + r);
            }
        }

        const bool fileShown = s_.texture == patina::kFileSlot && file_ != nullptr && file_->loaded();
        const uint32_t waveKey = fileShown ? 0x100u + fileGen_ : (uint32_t)(s_.texture < patina::kNumFactory ? s_.texture : 0);
        if (waveKey != waveShown_)
        {
            waveShown_ = waveKey;
            const patina::Texture& t = textureFor(s_.texture);
            for (int k = 0; k < patina::kWavePoints; ++k)
            {
                setNormalised(kWave1 + k, t.peaks[k]);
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
        report(kTexture);
        for (int i = kBrowse; i < kNumParams; ++i) report(i);
    }

    // ------------------------------------------------------------------------- programs

    // Keyed overrides of the defaults, so a row lists only what differs from Init and cannot be
    // the wrong length. A program covers every parameter before the browser: browsing programs
    // keeps the browser, the loaded file, Dice and Dice Mode.
    void addPrograms()
    {
        auto program = [this](const char* name, std::initializer_list<std::pair<int, float>> overrides) {
            std::vector<float> values((size_t)kBrowse);
            for (int i = 0; i < kBrowse; ++i) values[(size_t)i] = param(i).def;
            for (const auto& o : overrides)
                if (o.first < kBrowse) values[(size_t)o.first] = o.second;
                else mpc::log("Patina: program %s sets parameter %d past the browser", name, o.first);
            addProgram(name, std::move(values));
        };
        program("Init", {});

        // The texture choices by name, for the rows below (TextureBank.h factoryNames order).
        enum { Rain, Drips, Stream, Wind, Fire, Paper, Sand, Gravel, Glass, Vinyl, Tape, Radio, Crackle, Hum, Motor,
               Clock, Data, Drone, Shimmer, Bowl };
        const float On = 1.0f;

        // An Output cut (0.5 to 2 dB) on a program whose texture lands on the hits keeps it at or
        // under -1 dBFS on the set's drum loop and pad: the set's peak rule, held by level.

        // DRUM: Hit mode mostly. Every transient throws its own splash of texture, sized by
        // Fall; Threshold keeps the ghost notes and the hats from setting it off.
        program("DRUM Rain Splash",     {{kTexture, Rain}, {kMode, kHit}, {kAmount, 42}, {kRise, 3}, {kFall, 260},
                                         {kSens, 18}, {kThreshold, -36}, {kScatter, 70}, {kGrain, 120}, {kWidth, 90},
                                         {kHighPass, 350}});
        program("DRUM Gravel Steps",    {{kOutput, -2.0f}, {kTexture, Gravel}, {kMode, kHit}, {kAmount, 56}, {kRise, 1}, {kFall, 180},
                                         {kSens, 16}, {kThreshold, -32}, {kScatter, 100}, {kGrain, 90}, {kWidth, 60},
                                         {kHighPass, 180}});
        program("DRUM Glass Hits",      {{kTexture, Glass}, {kMode, kHit}, {kAmount, 44}, {kRise, 1}, {kFall, 650},
                                         {kSens, 18}, {kThreshold, -30}, {kScatter, 100}, {kGrain, 220}, {kWidth, 100},
                                         {kHighPass, 900}, {kDrift, 20}});
        program("DRUM Paper Snare",     {{kOutput, -2.0f}, {kTexture, Paper}, {kMode, kHit}, {kAmount, 45}, {kRise, 4}, {kFall, 150},
                                         {kSens, 16}, {kThreshold, -28}, {kScatter, 90}, {kGrain, 70}, {kWidth, 75},
                                         {kHighPass, 600}});
        program("DRUM Ember Tails",     {{kTexture, Fire}, {kMode, kFollow}, {kAmount, 44}, {kRise, 4}, {kFall, 1100},
                                         {kSens, 14}, {kThreshold, -40}, {kScatter, 80}, {kGrain, 160}, {kWidth, 85},
                                         {kHighPass, 120}});
        program("DRUM Sand Shaker",     {{kOutput, -1.5f}, {kTexture, Sand}, {kMode, kHit}, {kAmount, 51}, {kRise, 3}, {kFall, 95},
                                         {kSens, 20}, {kThreshold, -40}, {kScatter, 100}, {kGrain, 45}, {kWidth, 100},
                                         {kHighPass, 1500}});
        program("DRUM Glitch Spray",    {{kOutput, -0.5f}, {kTexture, Data}, {kMode, kHit}, {kAmount, 52}, {kRise, 1}, {kFall, 130},
                                         {kSens, 16}, {kThreshold, -34}, {kPitch, 7}, {kScatter, 100}, {kGrain, 30},
                                         {kWidth, 100}, {kDrift, 35}});
        program("DRUM Drip Kit",        {{kTexture, Drips}, {kMode, kHit}, {kAmount, 41}, {kRise, 1}, {kFall, 450},
                                         {kSens, 18}, {kThreshold, -34}, {kPitch, -5}, {kScatter, 100}, {kGrain, 180},
                                         {kWidth, 80}});

        // KEYS: Follow beds that breathe with a played part: slow Rise and Fall, so the texture
        // swells under a chord and lingers after it, never pumping.
        program("KEYS Cassette Bed",    {{kTexture, Tape}, {kAmount, 50}, {kRise, 40}, {kFall, 1400}, {kSens, 14},
                                         {kHighPass, 300}, {kLowPass, 9000}, {kWidth, 60}, {kDrift, 20}});
        program("KEYS Vinyl Dust",      {{kOutput, -1.0f}, {kTexture, Vinyl}, {kAmount, 47}, {kRise, 20}, {kFall, 900}, {kSens, 14},
                                         {kHighPass, 120}, {kLowPass, 12000}, {kWidth, 50}});
        program("KEYS Soft Rain",       {{kTexture, Rain}, {kAmount, 55}, {kRise, 60}, {kFall, 1800}, {kSens, 12},
                                         {kHighPass, 300}, {kLowPass, 6000}, {kDrift, 25}, {kWidth, 85}});
        program("KEYS Bowl Halo",       {{kTexture, Bowl}, {kAmount, 46}, {kRise, 120}, {kFall, 2600}, {kSens, 10},
                                         {kMatch, 35}, {kScatter, 30}, {kGrain, 420}, {kDrift, 30}, {kWidth, 90}});
        program("KEYS Shimmer Dust",    {{kTexture, Shimmer}, {kAmount, 48}, {kRise, 90}, {kFall, 2200}, {kSens, 12},
                                         {kPitch, 12}, {kHighPass, 1200}, {kScatter, 60}, {kGrain, 300}, {kDrift, 35},
                                         {kWidth, 100}});
        program("KEYS Brook Under",     {{kTexture, Stream}, {kAmount, 46}, {kRise, 50}, {kFall, 1200}, {kSens, 12},
                                         {kHighPass, 200}, {kLowPass, 5000}, {kWidth, 80}});
        program("KEYS Radio Ghost",     {{kOutput, -0.5f}, {kTexture, Radio}, {kAmount, 48}, {kRise, 25}, {kFall, 700}, {kSens, 14},
                                         {kMatch, 55}, {kHighPass, 400}, {kLowPass, 4200}, {kWidth, 40}, {kDrift, 25}});
        program("KEYS Wind Through",    {{kTexture, Wind}, {kAmount, 43}, {kRise, 120}, {kFall, 1600}, {kSens, 14},
                                         {kMatch, 65}, {kScatter, 70}, {kGrain, 350}, {kDrift, 40}, {kWidth, 90}});

        // VOX: Match does the work: the texture takes the voice's formants, so rain or wind
        // seems to sing the line under it. Fast Rise and Fall keep the words.
        program("VOX Rain Choir",        {{kTexture, Rain}, {kAmount, 44}, {kRise, 8}, {kFall, 320}, {kSens, 16},
                                         {kMatch, 100}, {kHighPass, 150}, {kWidth, 90}});
        program("VOX Breath Wind",       {{kOutput, -1.0f}, {kTexture, Wind}, {kAmount, 47}, {kRise, 15}, {kFall, 500}, {kSens, 16},
                                         {kMatch, 85}, {kHighPass, 200}, {kScatter, 60}, {kWidth, 80}, {kDrift, 20}});
        program("VOX Paper Whisper",     {{kOutput, -1.0f}, {kTexture, Paper}, {kAmount, 48}, {kRise, 6}, {kFall, 260}, {kSens, 16},
                                         {kMatch, 70}, {kHighPass, 900}, {kWidth, 70}});
        program("VOX Crackle Throat",    {{kTexture, Crackle}, {kAmount, 59}, {kRise, 5}, {kFall, 220}, {kSens, 16},
                                         {kMatch, 90}, {kHighPass, 250}, {kLowPass, 9000}, {kWidth, 50}});
        program("VOX Glass Formants",    {{kTexture, Glass}, {kAmount, 36}, {kRise, 10}, {kFall, 450}, {kSens, 16},
                                         {kMatch, 100}, {kScatter, 100}, {kGrain, 150}, {kWidth, 100}, {kDrift, 25}});
        program("VOX Radio Double",      {{kTexture, Radio}, {kAmount, 48}, {kRise, 8}, {kFall, 300}, {kSens, 16},
                                         {kMatch, 80}, {kHighPass, 300}, {kLowPass, 3500}, {kWidth, 30}});
        program("VOX Sibilant Brook",    {{kTexture, Stream}, {kAmount, 79}, {kRise, 5}, {kFall, 200}, {kSens, 16},
                                         {kMatch, 60}, {kHighPass, 2200}, {kWidth, 100}});
        program("VOX Sand Vocoder",      {{kOutput, -0.5f}, {kTexture, Sand}, {kAmount, 36}, {kRise, 4}, {kFall, 180}, {kSens, 18},
                                         {kMatch, 100}, {kHighPass, 200}, {kScatter, 100}, {kGrain, 80}, {kWidth, 80}});

        // PAD: long Rise and Fall or Free, the tonal textures, Drift up: the bed under a pad,
        // or the pad itself.
        program("PAD Drone Bed",        {{kTexture, Drone}, {kMode, kFree}, {kAmount, 28}, {kScatter, 40},
                                         {kGrain, 600}, {kLowPass, 3000}, {kDrift, 45}, {kWidth, 90}});
        program("PAD Singing Bowl",     {{kTexture, Bowl}, {kAmount, 43}, {kRise, 450}, {kFall, 6000}, {kSens, 14},
                                         {kScatter, 25}, {kGrain, 700}, {kDrift, 30}, {kWidth, 100}});
        program("PAD Shimmer Veil",     {{kTexture, Shimmer}, {kAmount, 49}, {kRise, 350}, {kFall, 5000}, {kSens, 14},
                                         {kPitch, 12}, {kScatter, 80}, {kGrain, 500}, {kDrift, 55}, {kWidth, 100},
                                         {kHighPass, 600}});
        program("PAD Wind Swell",       {{kTexture, Wind}, {kAmount, 44}, {kRise, 900}, {kFall, 4500}, {kSens, 16},
                                         {kScatter, 60}, {kGrain, 600}, {kDrift, 60}, {kWidth, 100}, {kLowPass, 6000}});
        program("PAD Tonal Rain",       {{kOutput, -0.5f}, {kTexture, Rain}, {kAmount, 47}, {kRise, 250}, {kFall, 3200}, {kSens, 14},
                                         {kMatch, 100}, {kDrift, 30}, {kWidth, 100}, {kHighPass, 200}});
        program("PAD Hum Undertone",    {{kTexture, Hum}, {kAmount, 40}, {kRise, 300}, {kFall, 3500}, {kSens, 14},
                                         {kPitch, 12}, {kHighPass, 90}, {kLowPass, 2200}, {kDrift, 35}, {kWidth, 70}});
        program("PAD Turbine Drift",    {{kTexture, Motor}, {kMode, kFree}, {kAmount, 32}, {kPitch, -5},
                                         {kScatter, 70}, {kGrain, 700}, {kDrift, 80}, {kLowPass, 2500}, {kWidth, 100}});
        program("PAD Frozen Stream",    {{kTexture, Stream}, {kMode, kFree}, {kAmount, 35}, {kPitch, -12},
                                         {kScatter, 10}, {kGrain, 900}, {kDrift, 40}, {kLowPass, 3000}, {kWidth, 90}});

        // LOFI: the record, the tape, the radio, steady under the whole mix (Free) or riding it.
        program("LOFI Dusty Record",    {{kTexture, Vinyl}, {kMode, kFree}, {kAmount, 37}, {kHighPass, 150},
                                         {kLowPass, 9000}, {kWidth, 40}});
        program("LOFI Worn Cassette",   {{kTexture, Tape}, {kMode, kFree}, {kAmount, 40}, {kHighPass, 200},
                                         {kLowPass, 7000}, {kDrift, 35}, {kWidth, 50}});
        program("LOFI Late Night Radio",{{kTexture, Radio}, {kMode, kFree}, {kAmount, 33}, {kHighPass, 400},
                                         {kLowPass, 3500}, {kDrift, 30}, {kWidth, 30}});
        program("LOFI Crackle Breaks",  {{kOutput, -0.5f}, {kTexture, Vinyl}, {kMode, kHit}, {kAmount, 44}, {kRise, 1}, {kFall, 320},
                                         {kSens, 16}, {kThreshold, -34}, {kScatter, 100}, {kGrain, 90}, {kWidth, 70}});
        program("LOFI Mains Hum",       {{kTexture, Hum}, {kMode, kFree}, {kAmount, 44}, {kHighPass, 45},
                                         {kLowPass, 5000}, {kWidth, 20}, {kDuck, 40}});
        program("LOFI Rainy Window",    {{kTexture, Rain}, {kMode, kFree}, {kAmount, 60}, {kLowPass, 4000},
                                         {kHighPass, 250}, {kDuck, 30}, {kWidth, 100}, {kDrift, 20}});
        program("LOFI Sampler Hiss",    {{kTexture, Tape}, {kAmount, 46}, {kRise, 1}, {kFall, 70}, {kSens, 18},
                                         {kThreshold, -44}, {kHighPass, 500}, {kLowPass, 11000}, {kWidth, 30}});
        program("LOFI Paper Room",      {{kTexture, Paper}, {kMode, kFree}, {kAmount, 57}, {kLowPass, 6000},
                                         {kHighPass, 300}, {kScatter, 100}, {kWidth, 90}, {kDuck, 30}});

        // FOLEY: places. Steady beds (Free, with Duck so the mix stays on top) or ones that
        // come and go with the part.
        program("FOLEY Campfire",       {{kOutput, -0.5f}, {kTexture, Fire}, {kMode, kFree}, {kAmount, 57}, {kDuck, 40},
                                         {kScatter, 80}, {kWidth, 90}});
        program("FOLEY Gravel Path",    {{kTexture, Gravel}, {kMode, kFree}, {kAmount, 34}, {kScatter, 20},
                                         {kGrain, 600}, {kWidth, 60}});
        program("FOLEY Creek",          {{kTexture, Stream}, {kMode, kFree}, {kAmount, 51}, {kDuck, 35},
                                         {kWidth, 100}, {kDrift, 20}});
        program("FOLEY Cave Drips",     {{kOutput, -0.5f}, {kTexture, Drips}, {kMode, kFree}, {kAmount, 34}, {kScatter, 100},
                                         {kGrain, 400}, {kWidth, 100}, {kDrift, 25}});
        program("FOLEY Sand Pour",      {{kTexture, Sand}, {kAmount, 55}, {kRise, 220}, {kFall, 700}, {kSens, 14},
                                         {kHighPass, 600}, {kLowPass, 10000}, {kWidth, 80}});
        program("FOLEY Gusts",          {{kTexture, Wind}, {kMode, kFree}, {kAmount, 49}, {kDrift, 65},
                                         {kScatter, 90}, {kGrain, 500}, {kWidth, 100}, {kDuck, 30}});
        program("FOLEY Glass Chimes",   {{kTexture, Glass}, {kMode, kFree}, {kAmount, 35}, {kPitch, -5},
                                         {kScatter, 100}, {kGrain, 600}, {kDrift, 30}, {kWidth, 100}});
        program("FOLEY Rain on Roof",   {{kTexture, Rain}, {kMode, kFree}, {kAmount, 57}, {kPitch, -5},
                                         {kGrain, 400}, {kLowPass, 3500}, {kWidth, 100}, {kDuck, 25}});

        // MACHINE: mechanisms that run with the music.
        program("MACHINE Clockwork",    {{kTexture, Clock}, {kAmount, 51}, {kRise, 30}, {kFall, 1600}, {kSens, 14},
                                         {kScatter, 0}, {kGrain, 500}, {kWidth, 40}});
        program("MACHINE Server Room",  {{kTexture, Motor}, {kMode, kFree}, {kAmount, 49}, {kHighPass, 100},
                                         {kLowPass, 6000}, {kWidth, 80}, {kDuck, 30}});
        program("MACHINE Data Stream",  {{kTexture, Data}, {kAmount, 46}, {kRise, 10}, {kFall, 450}, {kSens, 14},
                                         {kScatter, 100}, {kGrain, 110}, {kWidth, 100}, {kHighPass, 300}});
        program("MACHINE Transformer",  {{kTexture, Hum}, {kAmount, 39}, {kRise, 20}, {kFall, 350}, {kSens, 16},
                                         {kMatch, 50}, {kHighPass, 80}, {kWidth, 40}});
        program("MACHINE Motor Hits",   {{kTexture, Motor}, {kMode, kHit}, {kAmount, 41}, {kRise, 3}, {kFall, 260},
                                         {kSens, 16}, {kThreshold, -32}, {kPitch, 7}, {kScatter, 100}, {kGrain, 140},
                                         {kWidth, 70}});
        program("MACHINE Escapement",   {{kTexture, Clock}, {kMode, kHit}, {kAmount, 44}, {kRise, 3}, {kFall, 220},
                                         {kSens, 16}, {kThreshold, -30}, {kPitch, 12}, {kScatter, 100}, {kGrain, 60},
                                         {kWidth, 90}});
        program("MACHINE Modem Choir",  {{kOutput, -0.5f}, {kTexture, Data}, {kAmount, 37}, {kRise, 6}, {kFall, 260}, {kSens, 16},
                                         {kMatch, 100}, {kScatter, 100}, {kGrain, 60}, {kWidth, 90}});
        program("MACHINE Factory Floor",{{kTexture, Motor}, {kAmount, 43}, {kRise, 80}, {kFall, 1200}, {kSens, 14},
                                         {kPitch, -12}, {kScatter, 80}, {kDrift, 40}, {kWidth, 100}, {kHighPass, 60}});

        // FX: the texture instead of the input (Input Mute), pitched far, or chopped hard.
        program("FX Rain Vocoder",      {{kTexture, Rain}, {kAmount, 58}, {kRise, 4}, {kFall, 200}, {kSens, 18},
                                         {kMatch, 100}, {kInputMute, On}, {kWidth, 90}});
        program("FX Glass Rain Pitch",  {{kTexture, Glass}, {kAmount, 52}, {kRise, 10}, {kFall, 900}, {kSens, 16},
                                         {kPitch, 24}, {kScatter, 100}, {kGrain, 40}, {kDrift, 70}, {kWidth, 100}});
        program("FX Underwater",        {{kTexture, Stream}, {kAmount, 49}, {kRise, 30}, {kFall, 800}, {kSens, 16},
                                         {kPitch, -12}, {kLowPass, 900}, {kDrift, 50}, {kWidth, 100}, {kMatch, 40}});
        program("FX Gated Static",      {{kTexture, Radio}, {kAmount, 44}, {kRise, 1}, {kFall, 40}, {kSens, 24},
                                         {kThreshold, -30}, {kHighPass, 300}, {kLowPass, 5000}, {kWidth, 20}});
        program("FX Ghost Drone",       {{kTexture, Drone}, {kAmount, 46}, {kRise, 100}, {kFall, 2400}, {kSens, 18},
                                         {kMatch, 100}, {kInputMute, On}, {kDrift, 50}, {kWidth, 100}});
        program("FX Crackle Swarm",     {{kOutput, -1.0f}, {kTexture, Crackle}, {kMode, kHit}, {kAmount, 43}, {kRise, 5}, {kFall, 400},
                                         {kSens, 16}, {kThreshold, -34}, {kPitch, -7}, {kScatter, 100}, {kGrain, 25},
                                         {kWidth, 100}, {kDrift, 40}});
        program("FX Wind Tunnel",       {{kTexture, Wind}, {kAmount, 39}, {kRise, 30}, {kFall, 900}, {kSens, 22},
                                         {kPitch, 12}, {kMatch, 60}, {kDrift, 50}, {kWidth, 100}});
        program("FX Bowl Strikes",      {{kTexture, Bowl}, {kMode, kHit}, {kAmount, 34}, {kRise, 1}, {kFall, 2400},
                                         {kSens, 16}, {kThreshold, -30}, {kScatter, 100}, {kGrain, 500}, {kWidth, 100},
                                         {kDrift, 20}});
    }

    // ------------------------------------------------------------------------- dice

    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.pick(kTexture, kDiceSound, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19});
        d.pick(kPitch, kDiceSound, {0, 0, 0, 0, 0, 0, 12, -12, -12, 7, -5, 5, -7, -24});
        d.lin(kFine, kDiceSound, -30, 30).rest(0, 0.5f);
        d.log(kHighPass, kDiceSound, 40, 800).rest(20, 0.4f);
        d.log(kLowPass, kDiceSound, 1500, 16000).rest(20000, 0.3f);
        d.lin(kMatch, kDiceSound, 10, 100).rest(0, 0.45f);
        d.lin(kWidth, kDiceSound, 35, 100);

        d.lin(kDrift, kDiceMotion, 10, 70).rest(0, 0.3f);
        d.lin(kScatter, kDiceMotion, 15, 100);
        d.log(kGrain, kDiceMotion, 60, 700);
        d.log(kRise, kDiceMotion, 2, 150);
        d.log(kFall, kDiceMotion, 80, 2500);
    }

    // A press of Dice (audio thread): roll, then keep the patch playable. A loaded File stays.
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clamp(getInt(kDiceMode), 0, (int)peacock::kNumDiceModes - 1);
        const float keepTexture = getNormalised(kTexture);
        const bool onFile = getInt(kTexture) == patina::kFileSlot;
        // A Sound (or All) roll is a new texture with a new tone: one that kept the texture (a
        // File stays by design) or left Pitch, Fine, Low Cut, High Cut and Match where they were is
        // drawn again, at most 3 times.
        const int tone[] = {kPitch, kFine, kHighPass, kLowPass, kMatch};
        float before[5];
        for (int k = 0; k < 5; ++k) before[k] = getNormalised(tone[k]);
        for (uint32_t attempt = 0; attempt < 4; ++attempt)
        {
            dice_.roll(mode, frames_ + 7919u * attempt, [this](int i) { return get(i); },
                       [this](int i, float v) { set(i, v); });
            if (mode == peacock::kDiceMotionOnly || mode == peacock::kDiceNudge) break;
            bool moved = false;
            for (int k = 0; k < 5; ++k) moved = moved || getNormalised(tone[k]) != before[k];
            if (moved && (onFile || getNormalised(kTexture) != keepTexture)) break;
        }
        if (onFile) setNormalised(kTexture, keepTexture);
        // The tone band never closes: the low pass at least two octaves over the high pass.
        if (get(kLowPass) < 4.0f * get(kHighPass))
        {
            set(kHighPass, std::fmax(20.0f, get(kLowPass) * 0.25f));
            dice_.mark(kHighPass);
        }
    }

    std::shared_ptr<const patina::TextureBank> bank_;
    patina::Browser browser_;
    patina::Texture* file_ = nullptr;       // audio thread
    patina::Texture* draining_ = nullptr;   // audio thread: the file file_ replaced, until no grain reads it
    uint32_t fileGen_ = 0;
    bool unreported_[kNumParams] = {};      // browser parameters the audio thread changed (audio thread only)
    uint32_t listingShown_ = ~0u, waveShown_ = ~0u;
    int cursorShown_ = -1, reportIn_ = 0;

    peacock::WindowTables windows_;
    peacock::GrainPool<TexGrain, kMaxGrains> grains_;
    peacock::Scheduler sched_;
    float grainGain_ = 1.0f;
    const float textureTrim_ = dbToGain(kTextureTrimDb);
    double head_ = 0.0;
    float side_ = 1.0f;
    int vizNext_ = 0;
    Xorshift32 driftRng_;
    Wander pitchWander_, filterWander_, posWander_;
    patina::MatchBank match_;
    bool matchOn_ = false;
    ToneFilter tone_[2];
    SvfCoefs hpCoefs_[2], lpCoefs_[2];
    float powerA_ = 0.005f;
    float sr_ = 44100.0f;
    peacock::VizValue vizInput_, vizTexture_, vizPatina_, vizGrain_[kNumVizGrains];
    peacock::Dice dice_;
    uint32_t frames_ = 0;   // samples processed: each Dice press draws from a different seed
};

MPC_PLUGIN_ENTRY(Patina)
