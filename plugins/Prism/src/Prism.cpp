// Prism - spectral effect for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Prism splits the sound into its spectrum, plays with the light, and puts it back together:
// freeze a moment into a shimmering chord, blur it in time into a haze, let every partial drift
// out of tune on its own slow path, shift and stretch the harmonics, thin them to a glassy
// skeleton. The engine (prism_dsp.h) is a phase-locked phase vocoder: 2048-point frames every 512
// samples, each partial found as a peak and moved with its whole lobe.
//
// Signal flow (per channel):
//
//   in + Feedback x knee(wet) -> STFT -> |X|, phase advance -> Blur (fast rise, Blur-time fall,
//   Swell slows the rise) -> Freeze (crossfade to a captured spectrum, recaptured on a tempo
//   division with Retrig) -> peaks: frequency f -> f x (f / root)^Stretch x Pitch + Shift, then
//   x Drift's path -> Thin (regions under the loudest peak fade) -> Tilt -> inverse STFT -> wet
//   out = (dry delayed by the latency + (wet - dry) x Mix) x Output
//
// Latency: 2560 samples (58 ms) on both paths, reported to the host (prism_dsp.h says why).
//
// Parameters (order and ids are permanent):
//    0 out     Output      -24..12 dB      master level (the host nudges it on load: harmless)
//    1 mix     Mix         0..100 %        dry/wet
//    2 blur    Blur        10 ms..30 s     how long each partial takes to fall 60 dB: echo to haze
//    3 freeze  Freeze      Off/On          hold the spectrum (waits for sound if pressed in silence)
//    4 drift   Drift       0..200 ct       how far each partial wanders from its pitch
//    5 drate   Drift Rate  0.02..8 Hz      how fast the partials wander
//    6 pitch   Pitch       -24..24 st      transposes every partial (the harmonics stay harmonic)
//    7 shift   Shift       -999..999 Hz    moves every partial by the same Hz (harmonics turn to metal)
//    8 stretch Stretch     -100..100 %     spreads (+) or squeezes (-) the partials above the lowest
//    9 thin    Thin        0..100 %        keeps only the strongest partials
//   10 tilt    Tilt        -100..100 %     spectral tilt about 1 kHz, up to +-6 dB per octave, loudness kept
//   11 swell   Swell       0..100 %        slows Blur's rise, up to Blur's own time
//   12 fb      Feedback    0..100 %        the wet back into the input, 58 ms later
//   13 spread  Spread      0..100 %        right channel's partials drift on their own paths
//   14 bsync   Blur Sync   Off/On          Blur from Blur Div at the host tempo
//   15 bdiv    Blur Div    1/64..2/1       Blur's time with Blur Sync on
//   16 retrig  Retrig      Off, 1/16..4/1  Freeze captures again on every division
//   17 vfrz    Viz Freeze  0..1            how frozen the sound is
//   18 vlvl    Viz Level   0..1            wet peak
//   19-42 vb1..vb24  Viz Band 1..24        the wet spectrum in 24 bands, 43 Hz to 20 kHz
//   43 dice    Dice        Off/On          momentary: roll a patch
//   44 dmode   Dice Mode   All..Nudge      what a roll touches

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"

#include "prism_dsp.h"

#include <atomic>
#include <cmath>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

using namespace mpc::dsp;

namespace {

enum ParamIndex
{
    kOut = 0, kMix, kBlur, kFreeze, kDrift, kDriftRate, kPitch, kShift, kStretch, kThin, kTilt, kSwell,
    kFeedback, kSpread, kBlurSync, kBlurDiv, kRetrig,
    kVizFreeze, kVizLevel, kVizBand1,
    kDice = kVizBand1 + prism::kVizBands, kDiceMode,
    kNumParams,
    kNumSoundParams = kVizFreeze   // what a program carries
};
static_assert(kVizFreeze == 17 && kDice == 43 && kNumParams == 45, "DESIGN.md order");

// Retrig choices and their length in quarter notes.
const char* const kRetrigNames[] = {"Off", "1/16", "1/8", "1/4", "1/2", "1/1", "2/1", "4/1"};
const float kRetrigBeats[] = {0.0f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f};
constexpr int kNumRetrig = 8;
enum { kRetrigOff = 0, kRetrig16, kRetrig8, kRetrig4, kRetrig2, kRetrig1, kRetrig2Bars, kRetrig4Bars };

constexpr float kMaxLoopGain = 0.85f;

// A capture after a division boundary waits until three quarters of the analysis frame lie after
// it, so the frame holds the new chord rather than the end of the old one.
constexpr int kRetrigDelay = prism::kN * 3 / 4;

} // namespace

class Prism : public mpc::Plugin
{
public:
    Prism() : mpc::Plugin(makeInfo())
    {
        using mpc::floatParam;
        using mpc::logParam;
        using mpc::boolParam;
        using mpc::choiceParam;
        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(floatParam("mix", "Mix", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(logParam("blur", "Blur", 10.0f, 30000.0f, 800.0f, "ms", 0));
        addParam(boolParam("freeze", "Freeze", false));
        addParam(floatParam("drift", "Drift", 0.0f, 200.0f, 6.0f, "ct", 1, 0.5f));
        addParam(logParam("drate", "Drift Rate", 0.02f, 8.0f, 0.25f, "Hz", 2));
        addParam(floatParam("pitch", "Pitch", -24.0f, 24.0f, 0.0f, "st", 2));
        // -999, not -1000: "-1000.0 Hz" needs 132 px in the skin's 122 px value box, so the
        // readout was cut on the hardware. 999 Hz is the same metal and keeps the 0.1 Hz readout.
        addParam(floatParam("shift", "Shift", -999.0f, 999.0f, 0.0f, "Hz", 1));
        addParam(floatParam("stretch", "Stretch", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("thin", "Thin", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("tilt", "Tilt", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("swell", "Swell", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("fb", "Feedback", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("spread", "Spread", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(boolParam("bsync", "Blur Sync", false));
        addParam(choiceParam("bdiv", "Blur Div", divisionNames(), kDivisionQuarter));
        addParam(choiceParam("retrig", "Retrig", std::vector<std::string>(kRetrigNames, kRetrigNames + kNumRetrig), kRetrigOff));
        addParam(peacock::vizParam("vfrz", "Viz Freeze"));
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        for (int b = 0; b < prism::kVizBands; ++b)
        {
            const std::string id = "vb" + std::to_string(b + 1), name = "Viz Band " + std::to_string(b + 1);
            addParam(peacock::vizParam(id.c_str(), name.c_str()));
        }
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Prism: parameter count mismatch");

        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = sampleRate;
        engine_.set(settings(120.0));
        engine_.prepare(sampleRate);
        engine_.clearDry();
        vizFreeze_.prepare(sampleRate, 0.0f);
        vizLevel_.prepare(sampleRate, 300.0f);
        lastStep_ = -1;
        freeRun_ = 0.0;
    }

    // Resume, program change, state load: the wet fades out, empties and fades back in (the dry
    // path plays on), so a program change never clicks.
    void reset() override
    {
        clearRequested_.store(true, std::memory_order_release);
        vizFreeze_.reset();
        vizLevel_.reset();
        bandTick_ = (int)(sr_ / 30.0);   // like VizValue: the first report a screen tick after a load
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        return peacock::valueWithUnit(param(index), plainValue, out);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        const float* inL = ctx.inputs[0];
        const float* inR = ctx.numInputs > 1 ? ctx.inputs[1] : ctx.inputs[0];
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];

        takeDice();
        frames_ += (uint32_t)n;
        if (clearRequested_.exchange(false, std::memory_order_acq_rel)) engine_.requestClear();

        const double bpm = ctx.transport.bpm > 1.0 ? ctx.transport.bpm : 120.0;
        engine_.set(settings(bpm));
        retrigger(ctx, bpm);
        engine_.process(inL, inR, outL, outR, n);

        vizFreeze_.update(*this, kVizFreeze, engine_.freezeAmount(), n);
        vizLevel_.update(*this, kVizLevel, peacock::levelToUnit(engine_.takeWetPeak()), n);
        publishBands(n);
        dice_.publish(n, (float)sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Prism";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'p', 'R', 's');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.latencySamples = prism::kLatency;
        info.tailSamples = 0;   // unknown: Blur up to 30 s, Freeze forever
        return info;
    }

    prism::Settings settings(double bpm) const
    {
        prism::Settings s;
        s.blurMs = get(kBlur);
        if (getBool(kBlurSync))
            s.blurMs = clamp(1000.0f * beatsToSeconds(divisionBeats(getInt(kBlurDiv)), bpm), 10.0f, 30000.0f);
        s.swell = get(kSwell) * 0.01f;
        s.pitchSt = get(kPitch);
        s.shiftHz = get(kShift);
        s.stretch = get(kStretch) * 0.01f;
        s.thin = get(kThin) * 0.01f;
        s.tilt = get(kTilt) * 0.01f;
        s.driftCents = get(kDrift);
        s.driftHz = get(kDriftRate);
        s.spread = get(kSpread) * 0.01f;
        s.feedback = get(kFeedback) * 0.01f * kMaxLoopGain;
        s.mix = get(kMix) * 0.01f;
        s.gain = dbToGain(get(kOut));
        s.freeze = getBool(kFreeze);
        return s;
    }

    // Retrig: a capture on every division boundary while Freeze is on, locked to the host's bar
    // position while the transport plays and counted from the tempo while it is stopped.
    void retrigger(const mpc::ProcessContext& ctx, double bpm)
    {
        const int r = clamp(getInt(kRetrig), 0, kNumRetrig - 1);
        if (r == kRetrigOff || !getBool(kFreeze)) { lastStep_ = -1; return; }
        const double beats = (double)kRetrigBeats[r];
        const double perSample = bpm / 60.0 / sr_;
        const mpc::Transport& t = ctx.transport;
        double start;
        if (t.playing && t.ppqValid) { start = t.ppqPos; freeRun_ = start; }
        else start = freeRun_;
        const double end = start + perSample * (double)ctx.numFrames;
        freeRun_ = end;
        const long stepEnd = (long)std::floor(end / beats);
        if (lastStep_ >= 0 && stepEnd != lastStep_)
        {
            // The boundary's offset in this block.
            const double at = ((double)stepEnd * beats - start) / perSample;
            engine_.retrigger(kRetrigDelay + (int)(at > 0.0 ? at : 0.0));
        }
        lastStep_ = stepEnd;
    }

    // The 24 bands: the most changed reported first, at most kBandReports per 1/30 s.
    void publishBands(int n)
    {
        bandTick_ -= n;
        if (bandTick_ > 0) return;
        bandTick_ = (int)(sr_ / 30.0);
        const float* b = engine_.bands();
        for (int k = 0; k < prism::kVizBands; ++k)
        {
            // Rise at once, fall over about 250 ms.
            const float fallen = bandShown_[k] - 0.12f;
            bandHeld_[k] = b[k] > fallen ? b[k] : (fallen > 0.0f ? fallen : 0.0f);
        }
        for (int r = 0; r < kBandReports; ++r)
        {
            int best = -1;
            float most = 1.0f / 64.0f;
            for (int k = 0; k < prism::kVizBands; ++k)
            {
                const float d = std::fabs(bandHeld_[k] - bandShown_[k]);
                if (d > most) { most = d; best = k; }
            }
            if (best < 0) break;
            bandShown_[best] = bandHeld_[best];
            setNormalised(kVizBand1 + best, bandHeld_[best]);
            notifyHostParameterChanged(kVizBand1 + best);
        }
    }

    // One program: Init's values with `overrides` on top. The vector stops before the Viz
    // parameters and before Dice and Dice Mode, so a program change keeps the player's Dice Mode.
    void program(const char* name, std::initializer_list<std::pair<int, float>> overrides)
    {
        std::vector<float> v((size_t)kNumSoundParams);
        for (int i = 0; i < kNumSoundParams; ++i) v[(size_t)i] = param(i).def;
        for (const auto& o : overrides)
            if (o.first >= 0 && o.first < kNumSoundParams) v[(size_t)o.first] = o.second;
        addProgram(name, std::move(v));
    }

    void addPrograms();

    // Dice: Sound rolls the spectrum's shape, Motion the drift and Freeze's tempo retriggering.
    // Output, Mix and Freeze are never rolled, so a roll changes the sound, not how loud it is
    // or whether it holds.
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.log(kBlur, kDiceSound, 150.0f, 12000.0f);                  // a softened echo to a haze
        d.lin(kSwell, kDiceSound, 0.0f, 45.0f).rest(0.0f, 0.5f);     // half the time the attack stays
        d.pick(kPitch, kDiceSound, {0, 0, 0, 0, 0, 12, 12, -12, 7, -5, 19});
        d.lin(kShift, kDiceSound, -180.0f, 180.0f).rest(0.0f, 0.65f); // metal now and then
        d.lin(kStretch, kDiceSound, -35.0f, 60.0f).rest(0.0f, 0.5f);
        d.lin(kThin, kDiceSound, 0.0f, 85.0f).rest(0.0f, 0.4f);
        d.lin(kTilt, kDiceSound, -60.0f, 10.0f).rest(0.0f, 0.3f);    // brighter would sharpen drums past 0 dBFS
        d.lin(kFeedback, kDiceSound, 0.0f, 55.0f).rest(0.0f, 0.5f);
        d.pick(kBlurSync, kDiceSound, {0, 0, 0, 1});
        d.pick(kBlurDiv, kDiceSound, {kDivisionEighth, kDivisionQuarter, kDivisionHalf, kDivisionBar, kDivisionBar,
                                      kDivisionBar + 1});
        d.log(kDrift, kDiceMotion, 3.0f, 90.0f);                     // a chorus of partials to a cloud
        d.log(kDriftRate, kDiceMotion, 0.05f, 2.0f);
        d.lin(kSpread, kDiceMotion, 20.0f, 100.0f);
        d.pick(kRetrig, kDiceMotion, {kRetrigOff, kRetrigOff, kRetrigOff, kRetrig16, kRetrig8, kRetrig4, kRetrig4,
                                      kRetrig2, kRetrig1});
    }

    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clamp(getInt(kDiceMode), 0, (int)peacock::kNumDiceModes - 1);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        // Pitch down and Shift down together push the bass below 0 Hz, where it is lost (a roll
        // of -12 st and -150 Hz came out 11 dB quieter): Shift then turns upwards instead.
        if (mode != peacock::kDiceMotionOnly && get(kPitch) < 0.0f && get(kShift) < 0.0f)
        {
            set(kShift, -get(kShift));
            dice_.mark(kShift);
        }
    }

    static constexpr int kBandReports = 8;

    double sr_ = 44100.0, freeRun_ = 0.0;
    long lastStep_ = -1;
    prism::Engine engine_;
    std::atomic<bool> clearRequested_{false};
    peacock::Dice dice_;
    uint32_t frames_ = 0;
    int bandTick_ = 0;
    float bandHeld_[prism::kVizBands] = {}, bandShown_[prism::kVizBands] = {};
    peacock::VizValue vizFreeze_, vizLevel_;
};

// The factory bank: Init, then category blocks. Each row is Init's values with the listed
// overrides; Output levels the bank on a drum loop over a pad (tests/check.py "programs").
void Prism::addPrograms()
{
    program("Init", {});

    // Blur: every partial lingers and falls on its own, from a softened echo to a haze.
    program("BLUR Soft Echo", {{kOut, -0.5f}, {kMix, 45}, {kBlur, 350}, {kDrift, 4}});
    program("BLUR Haze Wash", {{kOut, 0.5f}, {kMix, 60}, {kBlur, 4000}, {kDrift, 10}, {kTilt, -20}});
    program("BLUR Smeared Keys", {{kOut, 1.5f}, {kMix, 55}, {kBlur, 1500}, {kDrift, 8}, {kSwell, 25}, {kSpread, 70}});
    program("BLUR Night Fog", {{kOut, 5}, {kMix, 70}, {kBlur, 12000}, {kDrift, 12}, {kTilt, -45}, {kSwell, 40}});
    program("BLUR Tape Ghost", {{kMix, 50}, {kBlur, 900}, {kDrift, 18}, {kDriftRate, 0.4f}, {kTilt, -30}});
    program("BLUR Eighth Smear", {{kMix, 50}, {kDrift, 5}, {kBlurSync, 1}, {kBlurDiv, kDivisionEighth}});
    program("BLUR Bar Wash", {{kOut, 1.5f}, {kMix, 55}, {kDrift, 8}, {kSwell, 20}, {kBlurSync, 1},
                             {kBlurDiv, kDivisionBar}});
    program("BLUR Endless Room", {{kOut, 0.5f}, {kMix, 40}, {kBlur, 30000}, {kDrift, 8}, {kTilt, -10}, {kSpread, 100}});
    program("BLUR Slow Breath", {{kOut, 3.5f}, {kMix, 65}, {kBlur, 2500}, {kDrift, 6}, {kSwell, 80}});
    program("BLUR Dust Trails", {{kOut, 0.5f}, {kMix, 45}, {kBlur, 6000}, {kDrift, 20}, {kDriftRate, 0.15f},
                                {kThin, 25}, {kTilt, 25}});

    // Freeze: a held spectrum, most of them caught again on every bar or beat (Retrig).
    program("FREEZE Bar Chords", {{kMix, 70}, {kBlur, 1200}, {kFreeze, 1}, {kDrift, 6}, {kRetrig, kRetrig1}});
    program("FREEZE Quarter Steps", {{kOut, 1}, {kMix, 60}, {kBlur, 300}, {kFreeze, 1}, {kDrift, 4},
                                    {kRetrig, kRetrig4}});
    program("FREEZE Glass Stutter", {{kOut, 3}, {kMix, 55}, {kFreeze, 1}, {kThin, 60}, {kTilt, 30},
                                    {kRetrig, kRetrig16}});
    program("FREEZE Octave Steps", {{kOut, 0.5f}, {kMix, 50}, {kBlur, 800}, {kFreeze, 1}, {kDrift, 10}, {kPitch, 12},
                                   {kRetrig, kRetrig2}});
    program("FREEZE Drone Lock", {{kOut, 1}, {kMix, 75}, {kBlur, 3000}, {kFreeze, 1}, {kDrift, 20},
                                 {kDriftRate, 0.1f}, {kTilt, -20}, {kSpread, 100}, {kRetrig, kRetrig4Bars}});
    program("FREEZE Ice Shimmer", {{kOut, 0.5f}, {kMix, 60}, {kFreeze, 1}, {kDrift, 14}, {kPitch, 12}, {kTilt, 20},
                                  {kFeedback, 35}, {kRetrig, kRetrig2Bars}});
    program("FREEZE Frozen Fifths", {{kOut, 1.5f}, {kMix, 55}, {kFreeze, 1}, {kDrift, 5}, {kPitch, 7}, {kThin, 30},
                                    {kRetrig, kRetrig1}});
    program("FREEZE Sub Hold", {{kOut, 1}, {kMix, 55}, {kFreeze, 1}, {kDrift, 6}, {kPitch, -12}, {kTilt, -40},
                               {kRetrig, kRetrig2Bars}});
    program("FREEZE Press To Hold", {{kMix, 80}, {kBlur, 2000}, {kDrift, 10}, {kSpread, 80}});

    // Drift: every partial wanders out of tune on its own slow path.
    program("DRIFT Partial Chorus", {{kOut, -0.5f}, {kMix, 50}, {kBlur, 200}, {kDrift, 15}, {kDriftRate, 0.6f},
                                    {kSpread, 80}});
    program("DRIFT Seasick", {{kMix, 55}, {kBlur, 600}, {kDrift, 60}, {kDriftRate, 0.2f}});
    program("DRIFT Detuned Cloud", {{kOut, 0.5f}, {kMix, 65}, {kBlur, 4000}, {kDrift, 120}, {kDriftRate, 0.12f},
                                   {kSpread, 100}});
    program("DRIFT Warble", {{kMix, 50}, {kBlur, 150}, {kDrift, 35}, {kDriftRate, 2.5f}});
    program("DRIFT Dissolve", {{kOut, 4.5f}, {kMix, 70}, {kBlur, 9000}, {kDrift, 200}, {kDriftRate, 0.05f},
                              {kTilt, -20}, {kSwell, 30}});
    program("DRIFT Old Cassette", {{kOut, -0.5f}, {kMix, 60}, {kBlur, 400}, {kDrift, 25}, {kDriftRate, 0.35f},
                                  {kThin, 15}, {kTilt, -50}});
    program("DRIFT Wide Unison", {{kOut, -0.5f}, {kMix, 50}, {kBlur, 80}, {kDrift, 10}, {kDriftRate, 1.2f},
                                 {kSpread, 100}});
    program("DRIFT Flutter Bloom", {{kOut, 0.5f}, {kMix, 45}, {kBlur, 1200}, {kDrift, 50}, {kDriftRate, 6}});
    program("DRIFT Slow Melt", {{kOut, 0.5f}, {kMix, 60}, {kBlur, 2000}, {kDrift, 80}, {kDriftRate, 0.03f},
                               {kSpread, 60}});

    // Glass: thinned to the strongest partials, bright, often an octave up.
    program("GLASS Skeleton", {{kOut, 1.5f}, {kMix, 60}, {kBlur, 600}, {kThin, 85}, {kTilt, 30}});
    program("GLASS Crystal Keys", {{kOut, 1.5f}, {kMix, 50}, {kBlur, 1200}, {kPitch, 12}, {kThin, 60}, {kTilt, 40}});
    program("GLASS Bell Strings", {{kOut, 1}, {kMix, 55}, {kBlur, 2500}, {kStretch, 45}, {kThin, 50}});
    program("GLASS Prism Air", {{kOut, 1}, {kMix, 35}, {kBlur, 3000}, {kDrift, 10}, {kPitch, 24}, {kThin, 70},
                               {kTilt, 60}});
    program("GLASS Harmonics", {{kOut, 1.5f}, {kMix, 70}, {kBlur, 300}, {kDrift, 3}, {kThin, 95}});
    program("GLASS Frost Lines", {{kOut, 1.5f}, {kMix, 55}, {kBlur, 6000}, {kDrift, 20}, {kDriftRate, 0.3f},
                                 {kThin, 75}, {kTilt, 50}});
    program("GLASS Celesta", {{kOut, 1.5f}, {kMix, 45}, {kBlur, 800}, {kPitch, 12}, {kStretch, 20}, {kThin, 40},
                             {kTilt, 25}});
    program("GLASS Shards", {{kOut, 2}, {kMix, 50}, {kBlur, 400}, {kShift, 50}, {kStretch, 80}, {kThin, 80}});
    program("GLASS Fifth Glow", {{kOut, 1.5f}, {kMix, 45}, {kBlur, 1800}, {kPitch, 7}, {kThin, 55}, {kFeedback, 20}});

    // Shift: the partials moved, kept harmonic (Pitch) or bent to metal (Shift, Stretch).
    program("SHIFT Octave Up", {{kOut, 1.5f}, {kMix, 50}, {kBlur, 100}, {kDrift, 3}, {kPitch, 12}});
    program("SHIFT Octave Down", {{kOut, 2}, {kMix, 50}, {kBlur, 100}, {kDrift, 3}, {kPitch, -12}, {kTilt, -10}});
    program("SHIFT Metal Ring", {{kOut, 1.5f}, {kMix, 60}, {kBlur, 300}, {kDrift, 0}, {kShift, 120}});
    program("SHIFT Robot Choir", {{kOut, 2.5f}, {kMix, 60}, {kBlur, 500}, {kDrift, 20}, {kShift, -90}, {kThin, 30}});
    program("SHIFT Inharmonic", {{kOut, 1}, {kMix, 55}, {kBlur, 800}, {kShift, 40}, {kStretch, -40}});
    program("SHIFT Cascade Up", {{kOut, 1.5f}, {kMix, 45}, {kBlur, 1500}, {kPitch, 12}, {kTilt, -25}, {kFeedback, 55}});
    program("SHIFT Falling Fourths", {{kOut, 1}, {kMix, 50}, {kBlur, 1200}, {kPitch, -5}, {kFeedback, 60}});
    program("SHIFT Dial Tone", {{kOut, 2}, {kMix, 55}, {kBlur, 150}, {kDrift, 0}, {kShift, 333}, {kThin, 50}});
    program("SHIFT Bent Strings", {{kOut, 0.5f}, {kMix, 55}, {kBlur, 600}, {kDrift, 6}, {kStretch, 35}});

    // Ghost: dark, distant layers that sit under a track.
    program("GHOST Underwater", {{kOut, 1}, {kMix, 60}, {kBlur, 3000}, {kDrift, 20}, {kDriftRate, 0.2f}, {kTilt, -80}});
    program("GHOST Distant Choir", {{kOut, 3}, {kMix, 50}, {kBlur, 8000}, {kDrift, 25}, {kThin, 30}, {kTilt, -50},
                                   {kSwell, 50}});
    program("GHOST Fading Memory", {{kOut, 2.5f}, {kMix, 45}, {kBlur, 15000}, {kDrift, 30}, {kDriftRate, 0.08f},
                                   {kTilt, -60}, {kSwell, 60}});
    program("GHOST Hollow Body", {{kOut, 0.5f}, {kMix, 55}, {kBlur, 1000}, {kStretch, -20}, {kThin, 50}, {kTilt, -35}});
    program("GHOST Whisper Trail", {{kOut, 1.5f}, {kMix, 40}, {kBlur, 5000}, {kThin, 20}, {kTilt, 40}, {kSwell, 30},
                                   {kFeedback, 20}});
    program("GHOST Low Spirit", {{kOut, 1.5f}, {kMix, 35}, {kBlur, 6000}, {kDrift, 15}, {kPitch, -24}, {kTilt, -30}});
    program("GHOST Phantom Pad", {{kOut, 3.5f}, {kMix, 55}, {kBlur, 20000}, {kDrift, 40}, {kDriftRate, 0.15f},
                                 {kSwell, 35}, {kSpread, 100}});
    program("GHOST Breathing Room", {{kOut, 2.5f}, {kMix, 50}, {kBlur, 2500}, {kTilt, -20}, {kSwell, 90},
                                    {kFeedback, 25}});
    program("GHOST Static Veil", {{kOut, 1}, {kMix, 40}, {kBlur, 30000}, {kDrift, 60}, {kThin, 10}, {kTilt, -70}});

    // FX: the far corners.
    program("FX Glitch Freeze", {{kOut, 2.5f}, {kMix, 60}, {kBlur, 10}, {kFreeze, 1}, {kDrift, 0}, {kStretch, 30},
                                {kRetrig, kRetrig16}});
    program("FX Alien Radio", {{kOut, 1.5f}, {kMix, 70}, {kBlur, 200}, {kDrift, 80}, {kDriftRate, 4}, {kShift, 600},
                              {kThin, 60}});
    program("FX Spectral Rise", {{kOut, 1.5f}, {kMix, 50}, {kBlur, 6000}, {kPitch, 12}, {kTilt, -30}, {kFeedback, 75}});
    program("FX Black Hole", {{kOut, 2.5f}, {kMix, 55}, {kBlur, 20000}, {kPitch, -12}, {kTilt, -40}, {kFeedback, 70}});
    program("FX Broken Prism", {{kOut, 3}, {kMix, 65}, {kDrift, 40}, {kShift, -60}, {kStretch, -80}, {kThin, 40}});
    program("FX Laser Harp", {{kOut, 3}, {kMix, 55}, {kBlur, 800}, {kStretch, 100}, {kThin, 90}, {kTilt, 50}});
    program("FX Shattered Time", {{kOut, 2}, {kMix, 60}, {kFreeze, 1}, {kDrift, 120}, {kDriftRate, 8},
                                 {kRetrig, kRetrig8}});
    program("FX Endless Climb", {{kOut, 0.5f}, {kMix, 45}, {kBlur, 3000}, {kPitch, 7}, {kThin, 30}, {kFeedback, 70}});
    program("FX Tape Spectre", {{kOut, -0.5f}, {kMix, 60}, {kBlur, 300}, {kDrift, 150}, {kDriftRate, 5}, {kThin, 30},
                               {kTilt, -40}});
}

MPC_PLUGIN_ENTRY(Prism)
