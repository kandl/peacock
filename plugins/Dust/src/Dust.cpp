// Dust.cpp - Peacock Dust: a lo-fi sampler effect for the MPC.
//
// SPDX-License-Identifier: MIT
//
// Signal flow, per channel (docs/DESIGN.md, Dust):
//
//   in -> Drive (pre-gain into the converter)
//      -> anti-alias low pass at 0.45 x Rate (8th-order Butterworth). Alias crossfades it
//         out: 0 % feeds the converter the filtered signal, 100 % the raw one, so every
//         partial above Rate / 2 folds back as an image.
//      -> sample and hold at Rate (fractional phase accumulator; Jitter gives each hold its
//         own period, up to +-50 %, which smears the images into a grainy wobble)
//      -> converter clip (linear to 0.9, then a smooth knee that never passes full scale)
//      -> quantiser, step 2 / 2^Bits (fractional bits allowed). Curve Mu-Law compands with
//         mu = 255 around it: fine steps near silence, coarse ones near full scale.
//      -> reconstruction low pass (Lowpass, 4-pole Butterworth): the converter's output filter
//      -> Wobble: a modulated delay, 0.55 Hz sine plus a slow random drift, a warped record
//      -> Crackle (sparse clicks and pops, decorrelated L/R) and Noise (pink surface hiss)
//      -> Width (mid/side; 0 % is mono) -> mix with the aligned dry -> Output
//
// Control rate: every 32 samples (kSub) the plugin advances its smoothers, the wobble glide
// and the noise gate, and sets every per-sample ramp so it lands on the new value at the end
// of the sub-block. The sound does not depend on the host's block size and nothing zippers.
//
// The only stage that is not per-sample is the hold rate itself: Rate and Jitter are applied
// once per sub-block. The sample and hold is a stepping process to begin with, so a 0.7 ms
// granularity on the rate of the steps is inaudible, and it keeps the inner loop short.

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dust_dsp.h"
#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/units.h"

#include <cmath>
#include <cstring>
#include <utility>

namespace {

using namespace mpc::dsp;

enum ParamIndex
{
    kOut = 0,     // Output, dB
    kMix,         // dry/wet, %
    kBits,        // converter resolution, bits (fractional)
    kRate,        // converter rate, Hz
    kCurve,       // Linear | Mu-Law
    kDrive,       // pre-gain into the converter, dB
    kAlias,       // how much of the anti-alias filter is removed, %
    kJitter,      // clock jitter, %
    kLp,          // reconstruction low pass, Hz
    kCrackle,     // vinyl clicks and pops, %
    kNoise,       // vinyl surface noise, %
    kWobble,      // warped-record pitch wobble, %
    kWidth,       // stereo width of the wet signal, %
    kVizLevel,    // viz: output peak
    kVizCrush,    // viz: how much the converter changed the signal
    kVizSpin,     // viz: record rotation
    kDice,        // the Dice button (momentary): a random patch
    kDiceMode,    // what Dice rolls: All, Sound, Motion, Nudge
    kNumParams
};

constexpr int kSub = 32;              // control-rate period, samples
constexpr int kChannels = 2;

// Wobble. At 100 % the delay swings +-2 ms at 0.55 Hz with up to +-0.6 ms of slow drift on
// top; the base delay is one sample plus the whole swing, so the read never runs past the
// write. 2 ms at 0.55 Hz is a peak pitch deviation of about 12 cents, a slightly warped
// record rather than a broken one.
constexpr float kWobbleHz = 0.55f;
constexpr float kWobbleSwingMs = 2.0f;
constexpr float kWobbleDriftMs = 0.6f;
constexpr float kDelayBufferMs = 12.0f;

// Vinyl wear. Crackle fires 1500 events per second per channel at 100 %, and both knobs are
// shaped so the level follows a clean power law: Crackle is -40 dBFS RMS at 100 % and falls
// 35 dB per decade of the knob, Noise is -42 dBFS RMS at 100 % and falls 30 dB per decade.
// The two scale constants are the measured ones (tests/check.py wear).
constexpr float kCrackleEvents = 1500.0f;
constexpr float kCrackleGain = 0.31f;
constexpr float kNoiseRef = 0.00794f / 0.1267f;   // pink noise through the band limiter, RMS 0.1267

// Drive compensation. The converter clip compresses as Drive rises, so the wet level grows by
// much less than Drive: measured on the harness's drums, Drive 0 -> 24 dB raises the wet RMS
// by 14.5 dB, not 24. A makeup of -0.60 dB per dB of Drive is the single ratio that keeps that
// sweep in the narrowest window, 3.0 dB wide (tests/check.py drive). See README.
constexpr float kDriveComp = 0.60f;

// The record turns at 33 1/3 rpm; Wobble bends the speed the way it bends the pitch.
constexpr float kSpinHz = 33.3333f / 60.0f;

// Dice: under 7 bits and under 11.025 kHz at once, a roll crushes too much (takeDice).
constexpr float kHardBits = 7.0f;
constexpr float kHardRate = 11025.0f;

// A one-pole smoother advanced once per sub-block; snaps when close so it settles exactly.
struct ControlSmoother
{
    float value = 0.0f;
    float coeff = 1.0f;   // for one full sub-block
    void setTime(float ms, double sr) { coeff = 1.0f - std::exp(-(float)kSub / (ms * 0.001f * (float)sr)); }
    float follow(float target, int n)
    {
        value += coeff * (float)n * (1.0f / (float)kSub) * (target - value);
        if (std::fabs(target - value) < 1.0e-6f * (1.0f + std::fabs(target))) value = target;
        return value;
    }
};

// Two one-pole smoothers in series: a glide whose slope starts at zero. The wobble depth uses
// it, because the base delay follows the depth: a one-pole would move the base delay at full
// speed the moment the knob moves, which is a step in pitch.
struct GlideSmoother
{
    ControlSmoother a, b;
    void setTime(float ms, double sr) { a.setTime(ms, sr); b.setTime(ms, sr); }
    void snap(float v) { a.value = b.value = v; }
    float follow(float target, int n) { return b.follow(a.follow(target, n), n); }
};

// A value that ramps linearly across one sub-block.
struct Ramp
{
    float value = 0.0f, step = 0.0f;
    void to(float target, int n) { step = (target - value) / (float)n; }
    void snap(float v) { value = v; step = 0.0f; }
    DUST_INLINE float next() { value += step; return value; }
    void land(int n) { value += step * (float)n; step = 0.0f; }
};

struct Channel
{
    dust::Cascade<dust::kAaSections> aa;
    dust::Cascade<dust::kLpSections> lp;
    dust::Sampler sampler;
    dust::HermiteDelay wet, dry;
    dust::Crackle crackle;
    dust::VinylNoise noise;

    void clear()
    {
        aa.reset(); lp.reset();
        sampler.phase = 0.0f;
        sampler.held = 0.0f;
        wet.reset(); dry.reset();
        crackle.reset(); noise.reset();
    }
};

} // namespace

class Dust : public mpc::Plugin
{
public:
    Dust() : mpc::Plugin(makeInfo())
    {
        // The defaults are Init: a 10-bit converter at 22.05 kHz with a little aliasing left in
        // and its output filter at 10 kHz, no drive, jitter, wear or wobble.
        addParam(mpc::floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(mpc::floatParam("mix", "Mix", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(mpc::floatParam("bits", "Bits", 1.0f, 16.0f, 10.0f, "bit", 1));
        addParam(mpc::logParam("rate", "Rate", 500.0f, 44100.0f, 22050.0f, "Hz", 0));
        addParam(mpc::choiceParam("curve", "Curve", {"Linear", "Mu-Law"}, 0));
        addParam(mpc::floatParam("drive", "Drive", 0.0f, 24.0f, 0.0f, "dB", 1));
        addParam(mpc::floatParam("alias", "Alias", 0.0f, 100.0f, 30.0f, "%", 0));
        addParam(mpc::floatParam("jitter", "Jitter", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::logParam("lp", "Lowpass", 500.0f, 20000.0f, 10000.0f, "Hz", 0));
        addParam(mpc::floatParam("crackle", "Crackle", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("noise", "Noise", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("wobble", "Wobble", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("width", "Width", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(peacock::vizParam("vcrush", "Viz Crush"));
        addParam(peacock::vizParam("vspin", "Viz Spin"));
        addParam(mpc::boolParam("dice", "Dice", false));
        addParam(mpc::choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Dust: parameter count mismatch");

        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = (float)sampleRate;
        controlRate_ = sr_ / (float)kSub;
        const int maxDelay = (int)(kDelayBufferMs * 0.001f * sr_);
        for (int ch = 0; ch < kChannels; ++ch)
        {
            Channel& c = ch_[ch];
            c.wet.prepare(maxDelay);
            c.dry.prepare(maxDelay);
            // The two sides crackle and hiss independently, so vinyl wear widens the image.
            c.crackle.prepare(sampleRate, 0xC7A0u + 2719u * (uint32_t)ch, ch == 0 ? 3000.0f : 3400.0f,
                              ch == 0 ? 700.0f : 780.0f);
            c.noise.prepare(sampleRate, 0x4E015Eu + 0x9E37u * (uint32_t)ch, 140.0f, 6000.0f);
            c.sampler.reset(0x5EEDu + 1013u * (uint32_t)ch);
        }
        out_.setTime(20.0f, sampleRate);
        mix_.setTime(20.0f, sampleRate);
        bits_.setTime(30.0f, sampleRate);
        rate_.setTime(30.0f, sampleRate);
        drive_.setTime(30.0f, sampleRate);
        alias_.setTime(20.0f, sampleRate);
        jitter_.setTime(30.0f, sampleRate);
        lp_.setTime(30.0f, sampleRate);
        crackle_.setTime(50.0f, sampleRate);
        noise_.setTime(50.0f, sampleRate);
        width_.setTime(20.0f, sampleRate);
        wobbleS_.setTime(300.0f, sampleRate);
        level_.prepare(sampleRate, 300.0f);
        crush_.prepare(sampleRate, 250.0f);
        spin_.prepare(sampleRate, 0.0f);
        fresh_ = true;
    }

    // The framework calls reset() on resume and after every program change or state load.
    // Only the first call after prepare() clears the audio state; later ones let the smoothers
    // glide to the new settings, so a program change never clicks.
    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
        level_.reset();
        crush_.reset();
        spin_.reset();
        if (!fresh_) return;
        fresh_ = false;
        for (Channel& c : ch_) c.clear();
        out_.value = get(kOut);
        mix_.value = get(kMix) * 0.01f;
        bits_.value = get(kBits);
        rate_.value = get(kRate);
        drive_.value = get(kDrive);
        alias_.value = get(kAlias) * 0.01f;
        jitter_.value = get(kJitter) * 0.01f;
        lp_.value = get(kLp);
        crackle_.value = get(kCrackle) * 0.01f;
        noise_.value = get(kNoise) * 0.01f;
        width_.value = get(kWidth) * 0.01f;
        wobbleS_.snap(get(kWobble) * 0.01f);
        wobbleOsc_.setPhase(0.0f);
        wobbleOsc_.setFrequency(kWobbleHz, sr_);
        drift_.configure(0xD71Fu, 0.4f, controlRate_, 1500);
        spinPhase_ = 0.0f;
        crushErrMs_ = crushRefMs_ = 0.0f;
        dryActive_ = mix_.value < 1.0f;
        wearActive_ = false;
        filtValid_ = false;
        updateControls(kSub, true);
    }

    // The MPC shows value text without the unit label, so the unit goes into the text.
    bool formatValue(int index, float plainValue, std::string& out) override
    {
        return peacock::valueWithUnit(param(index), plainValue, out);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        takeDice();
        if (fresh_) reset();
        const int numFrames = ctx.numFrames;
        const float* inL = ctx.inputs != nullptr && ctx.numInputs > 0 ? ctx.inputs[0] : nullptr;
        const float* inR = ctx.inputs != nullptr && ctx.numInputs > 1 && ctx.inputs[1] != nullptr ? ctx.inputs[1] : inL;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 && ctx.outputs[1] != nullptr ? ctx.outputs[1] : nullptr;

        peak_ = 0.0f;
        crushErr_ = 0.0f;
        crushRef_ = 0.0f;
        for (int pos = 0; pos < numFrames; pos += kSub)
        {
            const int n = numFrames - pos < kSub ? numFrames - pos : kSub;
            updateControls(n, false);
            float buf[kChannels][kSub];
            for (int i = 0; i < n; ++i)   // read the inputs first: processing is in place
            {
                buf[0][i] = inL != nullptr ? inL[pos + i] : 0.0f;
                buf[1][i] = inR != nullptr ? inR[pos + i] : 0.0f;
            }
            renderModulation(n);
            processStereo(buf, n);
            for (int i = 0; i < n; ++i)
            {
                outL[pos + i] = buf[0][i];
                if (outR != nullptr) outR[pos + i] = buf[1][i];
            }
        }

        // Viz. Level is the output peak on a 60 dB scale. Crush is how much of the converter's
        // input the converter changed (sample and hold, clip and quantiser together), -60..0 dB:
        // it rises as Bits falls, as Rate falls and as Drive pushes into the clip.
        //
        // Both sides of that ratio are averaged over 150 ms rather than over one block. The
        // error of a quantiser is a fixed size, so dividing one block's error by one block's
        // input pins the meter during every quiet gap between drum hits, even at 16 bits; the
        // window remembers the hit the gap belongs to. Below -70 dBFS of input it reads zero.
        level_.update(*this, kVizLevel, peacock::levelToUnit(peak_), numFrames);
        const float invN = 1.0f / (float)(kChannels * numFrames);
        const float k = 1.0f - std::exp(-(float)numFrames / (0.15f * sr_));
        crushErrMs_ += k * (crushErr_ * invN - crushErrMs_);
        crushRefMs_ += k * (crushRef_ * invN - crushRefMs_);
        const float crushDb = 10.0f * std::log10((crushErrMs_ + 1.0e-24f) / (crushRefMs_ + 1.0e-24f));
        crush_.update(*this, kVizCrush, crushRefMs_ > 1.0e-7f ? (crushDb + 60.0f) / 60.0f : 0.0f, numFrames);
        spinPhase_ += kSpinHz * (1.0f + 0.35f * wobbleDepth_ * wobbleOsc_.s) * (float)numFrames / sr_;
        spinPhase_ -= std::floor(spinPhase_);
        spin_.update(*this, kVizSpin, spinPhase_, numFrames);
        dice_.publish(numFrames, sr_, [this](int i) { notifyHostParameterChanged(i); });
        frames_ += (uint32_t)numFrames;
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Dust";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'd', 'S', 't');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.tailSamples = 0;   // unknown: crackle and noise run while their knobs are up
        return info;
    }

    // ---- programs and the Dice ---------------------------------------------------------

    // Every program is Init (the parameter defaults) plus what it changes, keyed by parameter,
    // so a row lists only its own sound and cannot be the wrong length. Programs stop before
    // Dice: loading one leaves the Dice Mode the user picked. Names are a category tag and a
    // name, 24 characters at most (tests/check.py names).
    void addPrograms()
    {
        auto program = [this](const char* name, std::initializer_list<std::pair<int, float>> changes) {
            std::vector<float> values((size_t)kDice);
            for (int i = 0; i < kDice; ++i) values[(size_t)i] = param(i).def;
            for (const auto& c : changes)
            {
                if (c.first >= 0 && c.first < kDice) values[(size_t)c.first] = c.second;
                else mpc::log("Dust: program '%s' sets parameter %d, which programs do not hold", name, c.first);
            }
            addProgram(name, std::move(values));
        };
        const float mu = 1.0f;   // Curve: Mu-Law
        program("Init", {});
        // SAMP: vintage samplers
        program("SAMP Dusty 12", {{kBits, 12}, {kRate, 26000}, {kDrive, 3}, {kAlias, 40}, {kLp, 12000}});
        program("SAMP Crunch 8", {{kBits, 8}, {kRate, 18000}, {kDrive, 8}, {kAlias, 60}, {kLp, 9000}});
        program("SAMP Warm 40k", {{kBits, 16}, {kRate, 40000}, {kDrive, 10}, {kAlias, 20}, {kLp, 11000}});
        program("SAMP Twelve Bit Grit", {{kBits, 12}, {kRate, 26000}, {kDrive, 9}, {kAlias, 70}, {kLp, 16000}});
        program("SAMP Mu-Law Eight", {{kBits, 8}, {kCurve, mu}, {kDrive, 4}, {kLp, 10000}});
        program("SAMP Long Sample", {{kRate, 15000}, {kDrive, 2}, {kAlias, 50}, {kLp, 7000}});
        program("SAMP Pitched Down", {{kBits, 12}, {kRate, 12000}, {kDrive, 3}, {kAlias, 60}, {kLp, 6000},
                                      {kWidth, 80}});
        program("SAMP Floppy Disk", {{kBits, 8}, {kRate, 16000}, {kDrive, 5}, {kAlias, 45}, {kLp, 7500}});
        program("SAMP Hot Converter", {{kBits, 16}, {kRate, 44100}, {kDrive, 14}, {kAlias, 0}, {kLp, 16000}});
        program("SAMP Studio Rack", {{kBits, 14}, {kRate, 32000}, {kDrive, 5}, {kAlias, 10}, {kLp, 15000}});
        program("SAMP Grainy Keys", {{kRate, 20000}, {kDrive, 2}, {kAlias, 35}, {kJitter, 15}, {kLp, 9000}});
        program("SAMP Dark Sampler", {{kBits, 12}, {kDrive, 4}, {kAlias, 25}, {kLp, 5000}});
        // DRUM: drums and loops
        program("DRUM Crunchy Kit", {{kBits, 7}, {kRate, 24000}, {kDrive, 14}, {kAlias, 85}, {kLp, 14000}});
        program("DRUM Hard Hats", {{kRate, 32000}, {kDrive, 6}, {kAlias, 100}, {kLp, 18000}});
        program("DRUM Punch 12", {{kBits, 12}, {kRate, 26000}, {kDrive, 12}, {kAlias, 50}, {kLp, 11000}});
        program("DRUM Dirty Break", {{kBits, 9}, {kRate, 18000}, {kDrive, 8}, {kAlias, 55}, {kLp, 9000},
                                     {kCrackle, 15}, {kNoise, 10}});
        program("DRUM Mu Snap", {{kBits, 7}, {kRate, 26000}, {kCurve, mu}, {kDrive, 6}, {kAlias, 40}, {kLp, 14000}});
        program("DRUM Boom Lofi", {{kRate, 12000}, {kDrive, 9}, {kLp, 4500}});
        program("DRUM Bitty Loop", {{kBits, 6}, {kDrive, 4}, {kAlias, 50}});
        program("DRUM Parallel Crush", {{kBits, 5}, {kRate, 16000}, {kDrive, 10}, {kAlias, 80}, {kLp, 12000},
                                        {kMix, 40}});
        program("DRUM Tight Mono", {{kRate, 24000}, {kDrive, 7}, {kAlias, 35}, {kLp, 11000}, {kWidth, 0}});
        program("DRUM Sizzle Top", {{kBits, 12}, {kRate, 36000}, {kDrive, 2}, {kAlias, 100}, {kJitter, 30},
                                    {kLp, 20000}});
        // LOFI: lo-fi beats: soft, dusty, a little warped
        program("LOFI Chill Keys", {{kBits, 11}, {kRate, 20000}, {kDrive, 3}, {kAlias, 25}, {kLp, 6500},
                                    {kCrackle, 10}, {kNoise, 15}, {kWobble, 25}, {kWidth, 80}});
        program("LOFI Study Beat", {{kDrive, 5}, {kLp, 8000}, {kCrackle, 20}, {kNoise, 10}, {kWobble, 15}});
        program("LOFI Rainy Day", {{kBits, 12}, {kRate, 18000}, {kDrive, 2}, {kAlias, 20}, {kLp, 5500},
                                   {kCrackle, 25}, {kNoise, 25}, {kWobble, 20}, {kWidth, 70}});
        program("LOFI Dusty Loop", {{kBits, 9}, {kRate, 16000}, {kDrive, 6}, {kAlias, 45}, {kLp, 7000},
                                    {kCrackle, 30}, {kNoise, 15}, {kWobble, 10}});
        program("LOFI Faded Memory", {{kRate, 14000}, {kDrive, 2}, {kLp, 4500}, {kCrackle, 15}, {kNoise, 30},
                                      {kWobble, 40}, {kWidth, 60}});
        program("LOFI Warm Haze", {{kBits, 13}, {kRate, 24000}, {kDrive, 7}, {kAlias, 15}, {kLp, 7500}, {kNoise, 12},
                                   {kWobble, 30}});
        program("LOFI Bedroom", {{kBits, 11}, {kCurve, mu}, {kDrive, 4}, {kAlias, 35}, {kLp, 9000}, {kCrackle, 8},
                                 {kNoise, 8}, {kWobble, 12}});
        program("LOFI Late Night", {{kRate, 12000}, {kDrive, 3}, {kAlias, 25}, {kLp, 5000}, {kCrackle, 20},
                                    {kNoise, 20}, {kWobble, 18}, {kWidth, 50}});
        program("LOFI Soft Focus", {{kBits, 14}, {kRate, 16000}, {kAlias, 10}, {kLp, 4000}, {kWobble, 35},
                                    {kWidth, 80}});
        program("LOFI Jazz Sample", {{kBits, 12}, {kDrive, 4}, {kAlias, 35}, {kLp, 7000}, {kCrackle, 35},
                                     {kNoise, 20}, {kWobble, 8}});
        program("LOFI Sleepy Pad", {{kBits, 12}, {kRate, 11025}, {kDrive, 1}, {kAlias, 40}, {kLp, 3500},
                                    {kJitter, 10}, {kNoise, 15}, {kWobble, 50}});
        program("LOFI Thrift Sampler", {{kBits, 8}, {kRate, 20000}, {kDrive, 6}, {kAlias, 50}, {kLp, 8500},
                                        {kCrackle, 12}, {kNoise, 18}, {kWobble, 20}});
        // VINYL: records
        program("VINYL Vinyl Sampler", {{kBits, 12}, {kRate, 26000}, {kDrive, 4}, {kAlias, 40}, {kLp, 9000},
                                        {kCrackle, 45}, {kNoise, 30}, {kWobble, 35}});
        program("VINYL Clean Pressing", {{kBits, 16}, {kRate, 44100}, {kDrive, 2}, {kAlias, 0}, {kLp, 16000},
                                         {kCrackle, 8}, {kNoise, 10}, {kWobble, 5}});
        program("VINYL Worn Record", {{kBits, 14}, {kRate, 32000}, {kDrive, 3}, {kAlias, 10}, {kLp, 9000},
                                      {kCrackle, 50}, {kNoise, 40}, {kWobble, 25}});
        program("VINYL Warped LP", {{kBits, 14}, {kRate, 30000}, {kDrive, 2}, {kAlias, 10}, {kLp, 12000},
                                    {kCrackle, 15}, {kNoise, 15}, {kWobble, 80}});
        program("VINYL Dust Storm", {{kBits, 12}, {kRate, 26000}, {kDrive, 3}, {kLp, 11000}, {kCrackle, 80},
                                     {kNoise, 30}, {kWobble, 10}});
        program("VINYL Old 78", {{kRate, 16000}, {kDrive, 6}, {kAlias, 20}, {kLp, 4000}, {kCrackle, 60}, {kNoise, 55},
                                 {kWobble, 30}, {kWidth, 0}});
        program("VINYL Surface Hiss", {{kBits, 16}, {kRate, 44100}, {kAlias, 0}, {kLp, 18000}, {kCrackle, 5},
                                       {kNoise, 60}});
        program("VINYL Crate Dig", {{kRate, 20000}, {kDrive, 7}, {kAlias, 50}, {kLp, 8000}, {kCrackle, 30},
                                    {kNoise, 12}, {kWobble, 10}, {kWidth, 85}});
        program("VINYL Mono Pressing", {{kBits, 14}, {kRate, 26000}, {kDrive, 3}, {kAlias, 15}, {kCrackle, 20},
                                        {kNoise, 15}, {kWobble, 10}, {kWidth, 0}});
        program("VINYL Hot Cut", {{kBits, 13}, {kRate, 32000}, {kDrive, 12}, {kAlias, 20}, {kLp, 14000},
                                  {kCrackle, 20}, {kNoise, 10}, {kWobble, 5}});
        // RADIO: phones, radios and small speakers
        program("RADIO Phone Line", {{kBits, 8}, {kRate, 8000}, {kCurve, mu}, {kDrive, 6}, {kAlias, 70}, {kLp, 3400},
                                     {kNoise, 8}, {kWidth, 0}});
        program("RADIO Broken Radio", {{kBits, 6}, {kRate, 11000}, {kCurve, mu}, {kDrive, 9}, {kAlias, 50},
                                       {kJitter, 55}, {kLp, 2800}, {kCrackle, 25}, {kNoise, 35}, {kWobble, 60},
                                       {kWidth, 40}});
        program("RADIO AM Band", {{kRate, 11025}, {kDrive, 8}, {kAlias, 20}, {kLp, 4500}, {kNoise, 25}, {kWobble, 10},
                                  {kWidth, 0}});
        program("RADIO Walkie Talkie", {{kBits, 6}, {kRate, 8000}, {kCurve, mu}, {kDrive, 14}, {kAlias, 40},
                                        {kJitter, 20}, {kLp, 3000}, {kNoise, 30}, {kWidth, 0}});
        program("RADIO Intercom", {{kBits, 7}, {kRate, 9000}, {kDrive, 12}, {kAlias, 60}, {kLp, 3200}, {kNoise, 12},
                                   {kWidth, 0}});
        program("RADIO Megaphone", {{kBits, 5}, {kRate, 12000}, {kDrive, 18}, {kLp, 4000}, {kWidth, 0}});
        program("RADIO Distant Station", {{kBits, 9}, {kRate, 14000}, {kCurve, mu}, {kDrive, 4}, {kAlias, 20},
                                          {kJitter, 10}, {kLp, 3800}, {kCrackle, 10}, {kNoise, 40}, {kWobble, 35},
                                          {kWidth, 30}});
        program("RADIO Old Speaker", {{kRate, 16000}, {kDrive, 10}, {kAlias, 10}, {kLp, 5000}, {kNoise, 5},
                                      {kWidth, 0}});
        program("RADIO Voicemail", {{kBits, 7}, {kRate, 8000}, {kCurve, mu}, {kDrive, 8}, {kJitter, 35}, {kLp, 3400},
                                    {kNoise, 15}, {kWidth, 0}});
        // GAME: game consoles and home computers
        program("GAME Game Console", {{kBits, 4}, {kDrive, 2}, {kAlias, 100}, {kLp, 16000}});
        program("GAME Handheld", {{kBits, 4}, {kRate, 16000}, {kDrive, 4}, {kAlias, 100}, {kLp, 9000}, {kWidth, 0}});
        program("GAME Arcade", {{kBits, 6}, {kRate, 32000}, {kDrive, 6}, {kAlias, 90}, {kLp, 18000}});
        program("GAME Chip Voice", {{kBits, 5}, {kRate, 11025}, {kDrive, 3}, {kAlias, 100}, {kLp, 12000}});
        program("GAME Home Computer", {{kBits, 8}, {kRate, 20000}, {kDrive, 2}, {kAlias, 80}, {kLp, 12000}});
        program("GAME Cartridge", {{kOut, -4}, {kBits, 3}, {kRate, 32000}, {kCurve, mu}, {kAlias, 100}, {kLp, 20000}});
        program("GAME Pocket Synth", {{kBits, 6}, {kRate, 8000}, {kDrive, 4}, {kAlias, 100}, {kLp, 6000},
                                      {kWidth, 50}});
        program("GAME Boss Fight", {{kBits, 5}, {kCurve, mu}, {kDrive, 10}, {kAlias, 100}, {kLp, 14000}});
        // CRUSH: bits and rate taken to the edge
        program("CRUSH Bit Shred", {{kBits, 3}, {kRate, 44100}, {kDrive, 6}, {kAlias, 0}, {kLp, 20000}});
        program("CRUSH Rate Shred", {{kBits, 16}, {kRate, 2500}, {kAlias, 100}, {kLp, 20000}});
        program("CRUSH Mu Grind", {{kBits, 3}, {kRate, 16000}, {kCurve, mu}, {kDrive, 12}, {kAlias, 60}});
        program("CRUSH Jitter Smear", {{kBits, 8}, {kRate, 6000}, {kDrive, 4}, {kAlias, 100}, {kJitter, 80},
                                       {kLp, 12000}});
        program("CRUSH Half Crushed", {{kBits, 2}, {kRate, 4000}, {kDrive, 6}, {kAlias, 100}, {kJitter, 40},
                                       {kLp, 6000}, {kMix, 45}});
        program("CRUSH Fuzz Converter", {{kBits, 6}, {kRate, 26000}, {kDrive, 24}, {kAlias, 50}, {kLp, 9000}});
        program("CRUSH Robot", {{kBits, 4}, {kRate, 6000}, {kCurve, mu}, {kDrive, 8}, {kAlias, 100}, {kLp, 8000},
                                {kWidth, 0}});
        program("CRUSH Broken DAC", {{kBits, 5}, {kRate, 9000}, {kDrive, 10}, {kAlias, 100}, {kJitter, 60},
                                     {kLp, 15000}});
        program("CRUSH Glitch Dust", {{kBits, 4}, {kRate, 12000}, {kDrive, 4}, {kAlias, 100}, {kJitter, 25},
                                      {kLp, 20000}, {kCrackle, 40}, {kNoise, 10}});
        program("CRUSH One Bit", {{kBits, 1}, {kDrive, 6}, {kAlias, 50}, {kLp, 8000}});
        // ALIAS: aliasing as the sound, mixed under the dry
        program("ALIAS Aliased Air", {{kBits, 14}, {kRate, 6000}, {kDrive, 0}, {kAlias, 100}, {kLp, 16000},
                                      {kMix, 65}});
        program("ALIAS Shimmer Fold", {{kBits, 16}, {kRate, 9000}, {kAlias, 100}, {kLp, 20000}, {kMix, 50}});
        program("ALIAS Metal Air", {{kBits, 12}, {kRate, 4500}, {kDrive, 2}, {kAlias, 100}, {kLp, 18000},
                                    {kMix, 40}});
        program("ALIAS Ghost Images", {{kBits, 16}, {kRate, 15000}, {kAlias, 100}, {kJitter, 20}, {kLp, 20000},
                                       {kMix, 70}});
        program("ALIAS Inharmonic", {{kBits, 14}, {kRate, 3000}, {kAlias, 100}, {kLp, 12000}, {kMix, 35}});
        program("ALIAS Glass", {{kBits, 16}, {kRate, 7000}, {kAlias, 100}, {kJitter, 5}, {kLp, 20000}, {kWobble, 20},
                                {kMix, 55}});
        program("ALIAS Fizz", {{kBits, 12}, {kRate, 20000}, {kDrive, 3}, {kAlias, 100}, {kJitter, 35}, {kLp, 20000},
                               {kMix, 80}});
        program("ALIAS Wide Fold", {{kBits, 14}, {kRate, 5000}, {kAlias, 100}, {kJitter, 10}, {kLp, 16000},
                                    {kWobble, 40}, {kMix, 60}});
    }

    // What the Dice may roll and over what range (shared/peacock/dice.h). Motion is what moves
    // or randomises the sound over time: Wobble and the clock's Jitter. Sound is the rest of
    // the converter and the record. Never rolled: Output, Mix, the Viz parameters and the
    // dice's own two. Bits and Rate stay in the useful lo-fi zone: Bits under 7 comes up about
    // one roll in eight, Rate under 8 kHz one in nine, and takeDice() keeps the two hard ends
    // apart. Crackle and Noise stay under -50 dBFS RMS.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.lin(kBits, kDiceSound, 6.0f, 14.0f);
        d.log(kRate, kDiceSound, 6500.0f, 40000.0f);
        d.pick(kCurve, kDiceSound, {0, 0, 0, 1});
        d.lin(kDrive, kDiceSound, 0.0f, 12.0f);
        d.lin(kAlias, kDiceSound, 0.0f, 80.0f);
        d.log(kLp, kDiceSound, 3000.0f, 18000.0f);
        d.lin(kCrackle, kDiceSound, 5.0f, 40.0f).rest(0.0f, 0.6f);
        d.lin(kNoise, kDiceSound, 5.0f, 35.0f).rest(0.0f, 0.6f);
        d.lin(kWidth, kDiceSound, 50.0f, 100.0f);
        d.lin(kWobble, kDiceMotion, 5.0f, 70.0f).rest(0.0f, 0.5f);
        d.lin(kJitter, kDiceMotion, 0.0f, 30.0f);
    }

    // A press of Dice (audio thread). A roll may crush the bits or the rate hard, not both:
    // together they leave little of the input. A patch that was already there stays.
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clamp(getInt(kDiceMode), 0, (int)peacock::kNumDiceModes - 1);
        auto crushed = [this] { return get(kBits) < kHardBits && get(kRate) < kHardRate; };
        const bool wasCrushed = crushed();
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        if (crushed() && !wasCrushed) set(kRate, kHardRate);
    }

    // ---- control rate -----------------------------------------------------------------

    // Advances the smoothers and the wobble glide by one sub-block of n samples, and sets
    // every per-sample ramp so it lands on the new value at the end of the sub-block.
    void updateControls(int n, bool snap)
    {
        const float outDb = out_.follow(get(kOut), n);
        const float mix = mix_.follow(get(kMix) * 0.01f, n);
        const float bits = bits_.follow(get(kBits), n);
        const float rate = rate_.follow(get(kRate), n);
        const float drive = drive_.follow(get(kDrive), n);
        const float alias = alias_.follow(get(kAlias) * 0.01f, n);
        const float jitter = jitter_.follow(get(kJitter) * 0.01f, n);
        const float lpHz = lp_.follow(get(kLp), n);
        const float crackle = crackle_.follow(get(kCrackle) * 0.01f, n);
        const float noise = noise_.follow(get(kNoise) * 0.01f, n);
        const float width = width_.follow(get(kWidth) * 0.01f, n);

        // The converter: hold rate, jitter depth, step size and curve.
        incBase_ = clamp(rate / sr_, 1.0e-4f, 1.0f);
        jitterDepth_ = jitter;
        quant_.setBits(bits);
        quant_.mu = getInt(kCurve) != 0;

        // Filters. Both are recomputed only while something that shapes them moves; their
        // coefficients then ramp per sample across the sub-block.
        const float aaHz = 0.45f * rate;
        if (!filtValid_ || aaHz != aaHz_ || lpHz != lpHz_)
        {
            aaHz_ = aaHz;
            lpHz_ = lpHz;
            filtValid_ = true;
            filtRamping_ = !snap;
            BiquadCoeffs aa[dust::kAaSections], lp[dust::kLpSections];
            ch_[0].aa.design((double)sr_, aaHz, dust::kAaQ, aa);
            ch_[0].lp.design((double)sr_, lpHz, dust::kLpQ, lp);
            for (Channel& c : ch_)
            {
                if (snap) { c.aa.set(aa); c.lp.set(lp); }
                else { c.aa.rampTo(aa, n); c.lp.rampTo(lp, n); }
            }
        }
        else if (filtRamping_)   // landed: the steady state runs without the ramp
        {
            filtRamping_ = false;
            for (Channel& c : ch_) { c.aa.land(); c.lp.land(); }
        }

        // Wobble, as a delay excursion in samples. The swing and the base delay that makes
        // room for it glide together (GlideSmoother), so turning the knob bends the pitch
        // smoothly instead of stepping it.
        const float depth = wobbleS_.follow(get(kWobble) * 0.01f, n);
        wobbleDepth_ = depth;
        const float swing = depth * kWobbleSwingMs * 0.001f * sr_;
        const float driftAmp = depth * kWobbleDriftMs * 0.001f * sr_;
        wobbleOsc_.renormalise();
        wobbleAmp_.to(swing, n);
        driftPos_.to(driftAmp * drift_.step(), n);
        baseDelay_.to(1.0f + swing + driftAmp, n);

        // Vinyl wear. Both stages are skipped while the knobs and their ramps sit at zero.
        crackleProb_.to(crackle > 0.0f ? kCrackleEvents * crackle * std::sqrt(crackle) / sr_ : 0.0f, n);
        crackleGain_.to(kCrackleGain * crackle, n);
        noiseGain_.to(noise > 0.0f ? kNoiseRef * noise * std::sqrt(noise) : 0.0f, n);
        // The gate opens on the knob and closes once the ramps are inaudible (-140 dB), not
        // once they are exactly zero: a ramp to zero lands within rounding error of it.
        wearActive_ = crackle > 0.0f || noise > 0.0f
                   || crackleGain_.value > 1.0e-7f || noiseGain_.value > 1.0e-7f;

        driveGain_.to(dbToGain(drive), n);
        wetGain_.to(dbToGain(-kDriveComp * drive), n);
        aliasRamp_.to(alias, n);
        widthRamp_.to(width, n);
        mixRamp_.to(mix, n);
        outGain_.to(dbToGain(outDb), n);
        const bool wantDry = mix < 1.0f || mixRamp_.value < 1.0f;
        dryActive_ = wantDry;

        if (snap)
        {
            for (Ramp* r : {&wobbleAmp_, &driftPos_, &baseDelay_, &crackleProb_, &crackleGain_, &noiseGain_,
                            &driveGain_, &wetGain_, &aliasRamp_, &widthRamp_, &mixRamp_, &outGain_})
                r->land(n);
            for (Channel& c : ch_) { c.aa.land(); c.lp.land(); }
            filtRamping_ = false;
        }
    }

    // The wobble delay for this sub-block. Left and right wobble in quadrature, so a warped
    // record moves the two sides at different moments instead of pumping them together.
    void renderModulation(int n)
    {
        for (int i = 0; i < n; ++i)
        {
            wobbleOsc_.step();
            const float base = baseDelay_.next() + driftPos_.next();
            const float a = wobbleAmp_.next();
            delay_[0][i] = base + a * wobbleOsc_.s;
            delay_[1][i] = base + a * (0.92f * wobbleOsc_.s + 0.39f * wobbleOsc_.c);   // 0.4 rad apart
            dryDelay_[i] = base;
        }
    }

    // ---- audio rate --------------------------------------------------------------------

    // Drive, anti-alias filter, converter, reconstruction filter and the wobble delay.
    // kRamp: the filter coefficients are ramping this sub-block (Rate or Lowpass moved).
    template <bool kRamp> DUST_INLINE void convert(float* x0, float* x1, int n)
    {
        Ramp g = driveGain_, al = aliasRamp_;
        Channel& c0 = ch_[0];
        Channel& c1 = ch_[1];
        const dust::Quantiser q = quant_;
        const float inc = incBase_, jit = jitterDepth_;
        float err = crushErr_, ref = crushRef_;
        for (int i = 0; i < n; ++i)
        {
            const float gain = g.next(), a = al.next();
            const float d0 = x0[i] * gain, d1 = x1[i] * gain;
            // Anti-alias filter, crossfaded out by Alias.
            const float f0 = c0.aa.process<kRamp>(d0), f1 = c1.aa.process<kRamp>(d1);
            const float v0 = f0 + a * (d0 - f0), v1 = f1 + a * (d1 - f1);
            // Sample and hold, clip, quantise. The converter only works on a hold.
            if (c0.sampler.step(inc, jit)) c0.sampler.held = q.process(dust::converterClip(v0));
            if (c1.sampler.step(inc, jit)) c1.sampler.held = q.process(dust::converterClip(v1));
            const float h0 = c0.sampler.held, h1 = c1.sampler.held;
            err += (h0 - v0) * (h0 - v0) + (h1 - v1) * (h1 - v1);
            ref += v0 * v0 + v1 * v1;
            // Reconstruction filter, then the wobble delay.
            c0.wet.write(c0.lp.process<kRamp>(h0));
            c1.wet.write(c1.lp.process<kRamp>(h1));
            x0[i] = c0.wet.read(delay_[0][i]);
            x1[i] = c1.wet.read(delay_[1][i]);
        }
        driveGain_ = g;
        aliasRamp_ = al;
        crushErr_ = err;
        crushRef_ = ref;
    }

    void processStereo(float (*x)[kSub], int n)
    {
        float* x0 = x[0];
        float* x1 = x[1];
        for (int i = 0; i < n; ++i)   // the dry line is always written, so Mix can wake any time
        {
            ch_[0].dry.write(x0[i]);
            ch_[1].dry.write(x1[i]);
        }

        if (filtRamping_) convert<true>(x0, x1, n);
        else convert<false>(x0, x1, n);

        // Vinyl wear: clicks and pops, then surface noise.
        if (wearActive_)
        {
            Ramp pr = crackleProb_, cg = crackleGain_, ng = noiseGain_;
            Channel& c0 = ch_[0];
            Channel& c1 = ch_[1];
            for (int i = 0; i < n; ++i)
            {
                const float p = pr.next(), cgain = cg.next(), ngain = ng.next();
                x0[i] += cgain * c0.crackle.process(p) + ngain * c0.noise.process();
                x1[i] += cgain * c1.crackle.process(p) + ngain * c1.noise.process();
            }
        }
        crackleProb_.land(n);
        crackleGain_.land(n);
        noiseGain_.land(n);

        // Width (mid/side on the wet), the Drive makeup, the dry mix and the output gain.
        Ramp wd = widthRamp_, wg = wetGain_, mx = mixRamp_, og = outGain_;
        float peak = peak_;
        for (int i = 0; i < n; ++i)
        {
            const float w = wd.next(), gw = wg.next(), m = mx.next(), g = og.next();
            const float mid = 0.5f * (x0[i] + x1[i]), side = 0.5f * (x0[i] - x1[i]) * w;
            float y0 = (mid + side) * gw, y1 = (mid - side) * gw;
            if (dryActive_)
            {
                // The whole sub-block is already in the dry line, so sample i is (n - 1 - i)
                // further back than its own delay says.
                const float d = dryDelay_[i] + (float)(n - 1 - i);
                const float dry0 = ch_[0].dry.read(d), dry1 = ch_[1].dry.read(d);
                y0 = dry0 + (y0 - dry0) * m;
                y1 = dry1 + (y1 - dry1) * m;
            }
            y0 *= g;
            y1 *= g;
            x0[i] = y0;
            x1[i] = y1;
            const float a0 = std::fabs(y0), a1 = std::fabs(y1);
            peak = a0 > peak ? a0 : peak;
            peak = a1 > peak ? a1 : peak;
        }
        peak_ = peak;
        widthRamp_ = wd;
        wetGain_ = wg;
        mixRamp_ = mx;
        outGain_ = og;
    }

    // ---- state -------------------------------------------------------------------------

    Channel ch_[kChannels];
    float sr_ = 44100.0f, controlRate_ = 44100.0f / kSub;
    bool fresh_ = true;

    ControlSmoother out_, mix_, bits_, rate_, drive_, alias_, jitter_, lp_, crackle_, noise_, width_;
    GlideSmoother wobbleS_;

    dust::Quantiser quant_;
    float incBase_ = 1.0f, jitterDepth_ = 0.0f;
    float aaHz_ = 0.0f, lpHz_ = 0.0f;
    bool filtValid_ = false, filtRamping_ = false;

    dust::QuadOsc wobbleOsc_;
    dust::SmoothRandom drift_;
    float wobbleDepth_ = 0.0f;
    Ramp wobbleAmp_, driftPos_, baseDelay_;
    float delay_[kChannels][kSub] = {};
    float dryDelay_[kSub] = {};

    Ramp crackleProb_, crackleGain_, noiseGain_;
    bool wearActive_ = false;

    Ramp driveGain_, wetGain_, aliasRamp_, widthRamp_, mixRamp_, outGain_;
    bool dryActive_ = false;

    float peak_ = 0.0f, crushErr_ = 0.0f, crushRef_ = 0.0f, spinPhase_ = 0.0f;
    float crushErrMs_ = 0.0f, crushRefMs_ = 0.0f;
    peacock::VizValue level_, crush_, spin_;

    peacock::Dice dice_;
    uint32_t frames_ = 0;   // samples processed: varies each roll
};

MPC_PLUGIN_ENTRY(Dust)
