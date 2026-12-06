// Moire - phaser, flanger and through-zero tape flange for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Moire is the interference pattern two moving grids make, and that is what phasing is: the
// sound and a copy of itself, one of them bent, sliding over each other. Four modes make that
// interference four ways, one engine's worth of code each, and one Motion section moves all
// four: an LFO on the bar, the input's own level, and a drift that never repeats.
//
//   Phaser   1 to 8 notches: 2 to 16 first-order allpasses in series, summed with the dry.
//            Notches sit at f tan((2k+1) pi / 2N) for an N-stage chain (moire_dsp.h), so moving
//            the stages' corner f moves every notch at once and keeps their ratios. Spread fans
//            the stage pairs apart in frequency, which spreads the notches.
//   Flanger  one short modulated delay summed with the dry: comb notches at (2k+1) / 2d,
//            from a metallic jet at 0.1 ms to a soft doubling at 20 ms.
//   Tape     two heads on one tape: a fixed one at Delay and a moving one that passes it. The
//            relative delay goes through zero twice a cycle, and because the wet is their
//            difference the two cancel there: the hallmark of a through-zero flange, a hole in
//            the middle of the sweep that a plugin flanger cannot make.
//   Barber   three phaser voices on one ramp, a third of a cycle apart, each faded in at the
//            bottom of its climb and out at the top (sin^2, which sums to a constant 1.5). The
//            notches rise (or fall) forever without ever coming back: a Shepard phaser. Where
//            Helix's barber pole moves the spectrum itself and takes the pitch with it, this one
//            leaves the sound where it is and only moves the holes in it.
//
// Signal flow, per sample, per channel. One feedback node serves every mode, so what Feedback
// does is always the classic thing for the mode that is sounding:
//
//   u    = dry + Feedback x knee(hp25(wet[n-1]))        signed feedback, bounded by the knee
//   wet  = knee(tone(w_ph ap(u) + w_bar barber(u) + w_fl delay(u) + w_tp 0.5 (fixed - moving)))
//   out  = (dry + (wet - dry) x Mix) x Output
//
// Mix is a straight crossfade with the dry the engine saw, not a delayed copy of it, so Mix 50 %
// puts equal amplitudes of dry and wet together: the classic full-depth notch. No latency.
//
// Motion. One value s in -1..1 per channel, built at control rate (16 samples) and ramped per
// sample: s = Depth x LFO + Env>Sweep x follower + 0.6 Drift x drift + 0.25 Wobble x wow.
//   - The LFO has the set's seven shapes. Free, it runs at Rate; synced and with the transport
//     playing, its phase is the song position over Division, so it is locked to the bar at any
//     block size. Stereo puts the right channel's LFO up to 180 degrees later.
//   - The follower is the peak of max(|L|, |R|) with Attack and Release, its level in dB over a
//     36 dB window whose top sits at -48 x Sensitivity dBFS (Tide's law, so the two feel alike).
//     Env>Sweep is signed: the sweep opens upwards or ducks downwards with the playing.
//   - Drift is the set's drift (peacock/analog.h), one lane per channel at Drift Rate, so the
//     two sides wander apart and no two passes of a bar are the same. This is the plugin's
//     premise, so Init carries 15 % of it.
//   - Wobble is a slow wow (a sine at Wobble Rate plus a little drift of its own) on the delay in
//     Flanger and Tape, a worn tape machine; in Phaser and Barber it leans on the corner
//     frequency instead, so the control is never dead.
// The sweep reaches the engines as: log2 f = log2(Centre) + 1.25 s octaves (Phaser), log2 d =
// log2(Delay) + 1.2 s octaves (Flanger), moving = Delay x (1 + s) (Tape: zero relative delay
// wherever s passes 0, whatever Depth is), and in Barber the LFO's phase is the climb itself,
// with s minus its LFO term bending the voices as they go.
//
// What bounds it. Feedback maps to at most 0.85 of loop gain, the recirculating signal passes a
// 25 Hz high pass (an even allpass chain passes DC with gain +1, so positive feedback would
// otherwise stack the bass up by 1 / (1 - g)) and then the knee, which is transparent below 0.7
// and bends towards 0.97. tests/check.py sweeps every mode at Feedback +-100 % and measures the
// peak gain.
//
// Dice (shared/peacock/dice.h). Sound is what the interference is: Mode, Notches, Centre, Delay,
// Feedback, Spread, Tone. Motion is what moves it: Rate, Sync, Division, Shape, Depth, Stereo,
// Attack, Release, Sensitivity, Env>Sweep, Drift, Drift Rate, Wobble, Wobble Rate. Output, Mix,
// the Viz values and the dice's own two are never rolled, and programs stop before Dice, so a
// program change keeps Dice Mode.
//
// Parameters (order and ids are permanent):
//    0 out     Output      -24..12 dB      master level (the host nudges it on load: harmless)
//    1 mix     Mix         0..100 %        dry/wet, phase-matched: 50 % is the classic notch
//    2 mode    Mode        Phaser..Barber  which interference; a change crossfades over 30 ms
//    3 notch   Notches     1..8            Phaser and Barber: 2 allpass stages each
//    4 centre  Centre      60..6000 Hz     Phaser and Barber: the sweep's middle (Barber: its foot)
//    5 delay   Delay       0.1..20 ms      Flanger: the comb; Tape: the fixed head
//    6 fb      Feedback    -100..100 %     signed: + rings, - hollows
//    7 spread  Spread      0..100 %        Phaser and Barber: the notch spacing; delays: L/R apart
//    8 depth   Depth       0..100 %        how far the LFO moves the sweep
//    9 sync    Sync        Off/On          Rate from Division and tempo (On) or from Rate (Off)
//   10 rate    Rate        0.01..20 Hz     the LFO's speed when free
//   11 div     Division    1/64..2/1       one LFO cycle per division when Sync is on
//   12 shape   Shape       Sine..Drift     the set's seven shapes (Barber: Saw Dn falls)
//   13 stereo  Stereo      0..100 %        the right channel's LFO phase, up to 180 degrees
//   14 atk     Attack      0.5..200 ms     the follower's rise
//   15 rel     Release     10..3000 ms     its fall
//   16 sens    Sensitivity 0..100 %        where its window sits (50 %: -24 dBFS opens it fully)
//   17 env     Env>Sweep   -100..100 %     signed: the playing opens or ducks the sweep
//   18 drift   Drift       0..100 %        the wander that makes no two passes the same
//   19 drate   Drift Rate  0.02..5 Hz      how fast it wanders
//   20 wobble  Wobble      0..100 %        wow on the delay (Phaser: on the corner)
//   21 wrate   Wobble Rate 0.05..8 Hz      the wow's speed
//   22 tone    Tone        -100..100 %     the wet darker (-) or thinner (+)
//   23 vswl    Viz Sweep L 0..1            where the left sweep is, log 20 Hz..20 kHz
//   24 vswr    Viz Sweep R 0..1            the right sweep, likewise
//   25 vlfo    Viz LFO     0..1            the LFO's phase
//   26 venv    Viz Env     0..1            the follower
//   27 vfrng   Viz Fringe  0..1            |Feedback|: how hard the fringes glow
//   28 vlvl    Viz Level   0..1            wet peak
//   29 dice    Dice        Off/On          momentary: roll a patch
//   30 dmode   Dice Mode   All..Nudge      what a roll touches

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/smoother.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/viz.h"
#include "../../../shared/peacock/units.h"

#include "moire_dsp.h"

#include <atomic>
#include <cmath>
#include <initializer_list>
#include <utility>

using namespace mpc::dsp;
using peacock::analog::f4;

static inline f4 splat4(float x) { return f4{} + x; }

namespace {

enum ParamIndex
{
    kOut = 0, kMix, kMode, kNotches, kCentre, kDelay, kFb, kSpread, kDepth, kSync, kRate, kDiv, kShape,
    kStereo, kAttack, kRelease, kSens, kEnv, kDrift, kDriftRate, kWobble, kWobbleRate, kTone,
    kVizSweepL, kVizSweepR, kVizLfo, kVizEnv, kVizFringe, kVizLvl,
    kDice, kDiceMode,
    kNumParams,
    kNumSoundParams = kVizSweepL   // what a program carries
};
static_assert(kVizSweepL == 23 && kDice == 29 && kNumParams == 31, "DESIGN.md order");

enum Mode { kPhaser = 0, kFlanger, kTape, kBarber, kNumModes };
// Indices in dsp/tempo.h's division table.
enum
{
    kDiv16th = 4, kDiv8thT = 5, kDiv8th = 7, kDiv4thT = 8, kDiv8thD = 9, kDiv4th = 10, kDiv2nd = 13,
    kDiv2ndD = 14, kDiv1Bar = 15, kDiv2Bars = 16
};

constexpr int kCtrl = 32;                  // control period in samples
constexpr int kBarberVoices = 3;           // lane 0 of a Chain is the Phaser's, 1..3 these
constexpr float kMaxLoopGain = 0.85f;
constexpr float kFbHighPassHz = 25.0f;
constexpr float kPhaserOct = 1.25f;        // the LFO's reach into the corner frequency, each way
constexpr float kFlangerOct = 1.2f;        // and into the delay
constexpr float kSpreadOct = 1.5f;         // how far Spread fans the outer stage pair
constexpr float kWobbleOct = 0.12f;        // Wobble's reach in Phaser and Barber
constexpr double kHeadSamplesPerSample = 0.3; // how fast a delay head may travel
constexpr float kFollowWindowDb = 36.0f;
constexpr float kCentreMin = 60.0f, kCentreMax = 6000.0f;
constexpr float kDelayMinMs = 0.1f, kDelayMaxMs = 20.0f;
constexpr float kLog2CentreFloor = 4.321928f;   // 20 Hz
constexpr float kLog2CentreCeil = 13.5f;        // 11.6 kHz: the stages stay inside the band

// The smoothed controls. Two one-poles in series each (a glide that starts at full speed puts a
// kink in the sweep), stepped once per control tick.
enum Ctrl
{
    cNotch = 0, cCentre, cDelay, cFb, cSpread, cTone, cDepth, cEnv, cDrift, cWobble, cStereo, cSens,
    cNumControls
};

// Time constant per control, ms.
//
// The notch count glides twice as long as anything else, because it travels through filters
// rather than along one. Each pair the tap crosses is a fade between two taps two stages apart,
// and what is left of the per-tick residue scales with how fast the count moves: 40 ms measures
// 56 dB under a 220 Hz sine, 80 ms puts it under 64 dB with room to spare, and the knob still
// arrives where it was turned inside a fifth of a second. A recalled program does not wait for
// it -- clearDspState snaps every control while the wet is silent.
constexpr float kControlMs[cNumControls] = {80.0f, 25.0f, 25.0f, 30.0f, 40.0f, 20.0f, 25.0f, 25.0f,
                                            25.0f, 25.0f, 50.0f, 50.0f};

} // namespace

class Moire : public mpc::Plugin
{
public:
    Moire() : mpc::Plugin(makeInfo())
    {
        using mpc::floatParam;
        using mpc::logParam;
        using mpc::intParam;
        using mpc::boolParam;
        using mpc::choiceParam;
        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(floatParam("mix", "Mix", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(choiceParam("mode", "Mode", {"Phaser", "Flanger", "Tape", "Barber"}, kPhaser));
        addParam(intParam("notch", "Notches", 1, moire::kMaxNotches, 4));
        addParam(logParam("centre", "Centre", kCentreMin, kCentreMax, 400.0f, "Hz", 0));
        addParam(logParam("delay", "Delay", kDelayMinMs, kDelayMaxMs, 3.0f, "ms", 2));
        addParam(floatParam("fb", "Feedback", -100.0f, 100.0f, 40.0f, "%", 0));
        addParam(floatParam("spread", "Spread", 0.0f, 100.0f, 25.0f, "%", 0));
        addParam(floatParam("depth", "Depth", 0.0f, 100.0f, 60.0f, "%", 0));
        addParam(boolParam("sync", "Sync", false));
        addParam(logParam("rate", "Rate", 0.01f, 20.0f, 0.15f, "Hz", 2));
        addParam(choiceParam("div", "Division", divisionNames(), kDiv1Bar));
        addParam(choiceParam("shape", "Shape", {"Sine", "Triangle", "Saw Up", "Saw Dn", "Square", "S&H", "Drift"},
                             moire::kSine));
        addParam(floatParam("stereo", "Stereo", 0.0f, 100.0f, 35.0f, "%", 0));
        addParam(logParam("atk", "Attack", 0.5f, 200.0f, 10.0f, "ms", 1));
        addParam(logParam("rel", "Release", 10.0f, 3000.0f, 300.0f, "ms", 0));
        addParam(floatParam("sens", "Sensitivity", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("env", "Env>Sweep", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("drift", "Drift", 0.0f, 100.0f, 15.0f, "%", 0));
        addParam(logParam("drate", "Drift Rate", 0.02f, 5.0f, 0.2f, "Hz", 2));
        addParam(floatParam("wobble", "Wobble", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("wrate", "Wobble Rate", 0.05f, 8.0f, 0.5f, "Hz", 2));
        addParam(floatParam("tone", "Tone", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(peacock::vizParam("vswl", "Viz Sweep L"));
        addParam(peacock::vizParam("vswr", "Viz Sweep R"));
        addParam(peacock::vizParam("vlfo", "Viz LFO"));
        addParam(peacock::vizParam("venv", "Viz Env"));
        addParam(peacock::vizParam("vfrng", "Viz Fringe"));
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Moire: parameter count mismatch");

        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = sampleRate;
        // Room for the longest moving head (Tape at Delay 20 ms reaches 40 ms, the Flanger's
        // sweep 20 x 2^1.2 = 46 ms) with the wow on top, rounded up to a power of two.
        int capacity = 1 << 12;
        while ((double)capacity < sampleRate * 0.12) capacity <<= 1;
        for (int c = 0; c < 2; ++c) ring_[c].prepare(capacity);
        maxDelay_ = sampleRate * 0.1;

        mix_.setTime(20.0f, sampleRate);  mix_.snap(get(kMix) * 0.01f);
        gain_.setTime(20.0f, sampleRate); gain_.snap(dbToGain(get(kOut)));

        for (int i = 0; i < cNumControls; ++i)
        {
            const float n = kControlMs[i] * 0.001f * (float)sampleRate / (float)kCtrl;
            ctrlCoef_[i] = n <= 1.0f ? 1.0f : 1.0f - std::exp(-2.0f / n);   // two poles at half the glide
        }
        readTargets();
        for (int i = 0; i < cNumControls; ++i) mid_[i] = cur_[i] = target_[i];

        drift_.seed(0, 0x51A3u);
        drift_.seed(1, 0x9E37u);
        drift_.seed(2, 0x2545u);
        drift_.seed(3, 0x7F4Au);
        driftRateSet_ = 0.0f;

        const float glideTicks = 0.03f * (float)sampleRate / (float)kCtrl;   // 30 ms
        slew_ = 1.0f - std::exp(-(float)kCtrl / (0.003f * (float)sampleRate));  // two 3 ms poles
        lfoGlide_ = std::exp(-1.0f / (glideTicks > 1.0f ? glideTicks : 1.0f));
        weightStep_ = 1.0f / (glideTicks > 1.0f ? glideTicks : 1.0f);
        for (int m = 0; m < kNumModes; ++m) weight_[m] = (m == getInt(kMode)) ? 1.0f : 0.0f;
        for (int m = 0; m < kNumModes; ++m) weightRamp_[m].snap(weight_[m]);

        for (int c = 0; c < 2; ++c)
        {
            tilt_[c].prepare(sampleRate, get(kTone) * 0.01f);
            fbHp_[c].set(kFbHighPassHz, sampleRate);
            fbHp_[c].reset();
        }
        fb_.snap(get(kFb) * 0.01f * kMaxLoopGain);   // a Ramp: it walks per control tick
        duckLen_ = (int)(0.01 * sampleRate);
        inRampLen_ = (int)(0.01 * sampleRate);

        lfoPhase_ = 0.0;
        lfoInc_ = 0.0;
        wowPhase_ = 0.0;
        barberPhase_ = 0.0;
        env_ = 0.0f;
        follow_ = 0.0f;
        lastShape_ = getInt(kShape);
        lfoOffset_[0] = lfoOffset_[1] = 0.0f;
        snapMotion();

        vizSweepL_.prepare(sampleRate, 0.0f);
        vizSweepR_.prepare(sampleRate, 0.0f);
        vizLfo_.prepare(sampleRate, 0.0f);
        vizEnv_.prepare(sampleRate, 300.0f);
        vizFringe_.prepare(sampleRate, 0.0f);
        vizLevel_.prepare(sampleRate, 300.0f);
        clearDspState();
        ctrlLeft_ = 0;
    }

    // Called on resume and after a program change or state load. The clear itself runs in
    // process() behind a 10 ms fade of the wet, so a program change never clicks.
    void reset() override
    {
        clearRequested_.store(true, std::memory_order_release);
        vizSweepL_.reset();
        vizSweepR_.reset();
        vizLfo_.reset();
        vizEnv_.reset();
        vizFringe_.reset();
        vizLevel_.reset();
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
    }

    // The MPC shows value text without the unit label, so the unit goes into the text.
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
        if (clearRequested_.exchange(false, std::memory_order_acq_rel) && duckLeft_ == 0) duckLeft_ = duckLen_;

        // ----- per block: parameters ----------------------------------------------------------
        mix_.setTarget(get(kMix) * 0.01f);
        gain_.setTarget(dbToGain(get(kOut)));
        atkCoef_ = 1.0f - std::exp(-1.0f / (get(kAttack) * 0.001f * (float)sr_));
        relCoef_ = 1.0f - std::exp(-1.0f / (get(kRelease) * 0.001f * (float)sr_));
        const float driftRate = get(kDriftRate);
        if (driftRate != driftRateSet_)
        {
            drift_.setRate(driftRate, (float)sr_ / (float)kCtrl);
            driftRateSet_ = driftRate;
        }
        readTargets();
        shape_ = getInt(kShape);
        mode_ = getInt(kMode);
        wowInc_ = (double)get(kWobbleRate) / sr_;

        const bool sync = getBool(kSync);
        const float beats = divisionBeats(getInt(kDiv));
        lfoInc_ = sync ? (double)safeBpm(ctx.transport.bpm) / (60.0 * (double)beats * sr_)
                       : (double)get(kRate) / sr_;
        const bool locked = sync && ctx.transport.playing && ctx.transport.ppqValid;
        const double blockPhase = locked ? ctx.transport.ppqPos / (double)beats : 0.0;

        float peak = 0.0f;

        // ----- per sample, in control segments ------------------------------------------------
        int i = 0;
        while (i < n)
        {
            if (ctrlLeft_ == 0)
            {
                controlTick(locked ? blockPhase + (double)(i + kCtrl) * lfoInc_ : 0.0, locked);
                ctrlLeft_ = kCtrl;
                glide_.start(kCtrl);
            }
            const int end = i + (ctrlLeft_ < n - i ? ctrlLeft_ : n - i);
            ctrlLeft_ -= end - i;
            for (; i < end; ++i)
            {
                const float dry[2] = {inL[i], inR[i]};   // read before writing (in place)
                const float s = glide_.next();           // where every control ramp is in this tick
                const float mix = mix_.process();
                const float gain = gain_.process();
                const float fb = fb_.at(s);
                const float mag = std::fabs(dry[0]) > std::fabs(dry[1]) ? std::fabs(dry[0]) : std::fabs(dry[1]);
                env_ += (mag > env_ ? atkCoef_ : relCoef_) * (mag - env_);

                float ramp = 1.0f;
                if (inRampLeft_ > 0)
                {
                    ramp = moire::smooth((float)(inRampLen_ - inRampLeft_ + 1) / (float)inRampLen_);
                    --inRampLeft_;
                }
                const float pos = posRamp_.at(s);        // which pair the tap sits between
                int lo = (int)pos;
                if (lo > moire::kMaxNotches - 1) lo = moire::kMaxNotches - 1;
                const float frac = pos - (float)lo;
                const int used = frac > 0.0f ? (2 * lo + 4 < moire::kMaxStages ? 2 * lo + 4
                                                                               : moire::kMaxStages)
                                             : 2 * lo + 2;
                const float wPh = weightRamp_[kPhaser].at(s), wFl = weightRamp_[kFlanger].at(s);
                const float wTp = weightRamp_[kTape].at(s), wBar = weightRamp_[kBarber].at(s);
                const float bw[kBarberVoices] = {barberGain_[0].at(s), barberGain_[1].at(s),
                                                 barberGain_[2].at(s)};

                float wet[2];
                for (int c = 0; c < 2; ++c)
                {
                    const float u = (dry[c] + fb * moire::kneeClip(fbHp_[c].process(wetPrev_[c]))) * ramp;
                    // Lane 0 is the Phaser's chain, 1..3 the Barber's: one f4 of allpasses.
                    const f4 ap = chain_[c].process(u + f4{}, used, needed_, 2 * lo + 1, frac, s);
                    float w = wPh * ap[0] + wBar * (bw[0] * ap[1] + bw[1] * ap[2] + bw[2] * ap[3]);
                    ring_[c].put(u);
                    const double dFl = delayFl_[c].at(s), dFx = delayFx_[c].at(s), dTp = delayTp_[c].at(s);
                    if (wFl > 0.0f) w += wFl * ring_[c].read(dFl);
                    if (wTp > 0.0f) w += wTp * 0.5f * (ring_[c].read(dFx) - ring_[c].read(dTp));
                    // The knee bounds everything: it is transparent below 0.7, so a notch's
                    // depth and Tape's null are untouched, and it is what the feedback node
                    // reads, so no setting can run away.
                    w = moire::kneeClip(tilt_[c].process(w, s));
                    wetPrev_[c] = w;
                    wet[c] = w;
                }
                ++ring_[0].write;
                ++ring_[1].write;

                if (duckLeft_ > 0)
                {
                    const float duck = moire::smooth((float)(duckLeft_ - 1) / (float)duckLen_);
                    wet[0] *= duck;
                    wet[1] *= duck;
                    if (--duckLeft_ == 0) clearDspState();
                }

                const float a = std::fabs(wet[0]) > std::fabs(wet[1]) ? std::fabs(wet[0]) : std::fabs(wet[1]);
                if (a > peak) peak = a;
                outL[i] = (dry[0] + (wet[0] - dry[0]) * mix) * gain;
                outR[i] = (dry[1] + (wet[1] - dry[1]) * mix) * gain;
            }
        }
        if (!locked) lfoPhase_ = std::fmod(lfoPhase_, 65536.0);   // free-running: keep it small
        wowPhase_ -= std::floor(wowPhase_);
        barberPhase_ -= std::floor(barberPhase_);

        // ----- per block: visualiser -----------------------------------------------------------
        vizSweepL_.update(*this, kVizSweepL, moire::vizHz(sweepHz_[0]), n);
        vizSweepR_.update(*this, kVizSweepR, moire::vizHz(sweepHz_[1]), n);
        vizLfo_.update(*this, kVizLfo, (float)(lfoPhase_ - std::floor(lfoPhase_)), n);
        vizEnv_.update(*this, kVizEnv, follow_, n);
        vizFringe_.update(*this, kVizFringe, std::fabs(get(kFb)) * 0.01f, n);
        vizLevel_.update(*this, kVizLvl, peacock::levelToUnit(peak), n);
        dice_.publish(n, (float)sr_, [this](int k) { notifyHostParameterChanged(k); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Moire";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'm', 'O', 'i');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.tailSamples = 0;   // unknown: depends on Feedback
        return info;
    }

    // Every smoothed control's target, once per block.
    void readTargets()
    {
        target_[cNotch] = (float)getInt(kNotches);
        target_[cCentre] = std::log2(get(kCentre));
        const double delaySamples = (double)get(kDelay) * 0.001 * sr_;
        target_[cDelay] = (float)std::log2(delaySamples > 4.0 ? delaySamples : 4.0);
        target_[cFb] = get(kFb) * 0.01f;
        target_[cSpread] = get(kSpread) * 0.01f;
        target_[cTone] = get(kTone) * 0.01f;
        target_[cDepth] = get(kDepth) * 0.01f;
        target_[cEnv] = get(kEnv) * 0.01f;
        target_[cDrift] = get(kDrift) * 0.01f;
        target_[cWobble] = get(kWobble) * 0.01f;
        target_[cStereo] = get(kStereo) * 0.01f;
        target_[cSens] = get(kSens) * 0.01f;
    }

    // prepare(): put every motion value where its parameters say, with nothing in flight.
    void snapMotion()
    {
        for (int m = 0; m < kNumModes; ++m) weightRamp_[m].snap(weight_[m]);
        for (int v = 0; v < kBarberVoices; ++v) barberGain_[v].snap(v == 0 ? 1.0f : 0.0f);
        lfoOut_[0] = lfoOut_[1] = lfoMid_[0] = lfoMid_[1] = lfoTarget_[0] = lfoTarget_[1] = 0.0f;
        for (int c = 0; c < 2; ++c)
        {
            sweepHz_[c] = get(kCentre);
            const double d = (double)get(kDelay) * 0.001 * sr_;
            delayFl_[c].snap(d > 4.0 ? d : 4.0);
            delayFx_[c].snap(d > 8.0 ? std::floor(d + 0.5) : 8.0);
            delayTp_[c].snap(delayFx_[c].ends());
        }
        f4 a[moire::kMaxStages];
        posRamp_.snap((float)(getInt(kNotches) - 1));
        needed_ = 2 * getInt(kNotches);
        stageCoefs(a, splat4(std::log2(get(kCentre))), (float)getInt(kNotches), get(kSpread) * 0.01f, needed_);
        for (int c = 0; c < 2; ++c) chain_[c].snap(a, needed_);
    }

    // The 16 allpass coefficients of the four voices (one lane each) for corners at log2(hz),
    // `notches` notch pairs and Spread. Pair j takes a corner of its own, fanned out over
    // +-kSpreadOct octaves in frequency order, so the notches spread apart instead of keeping
    // the ratios the formula gives.
    //
    // The count is a glide, not a step, so `notches` passes through every value between the two
    // ends and the fan has to hold up at all of them. Two guards do it: the position is capped
    // at the top of the range, since 2 / (notches - 1) is as large as it likes just above one
    // pair and would otherwise park the upper pairs at the ceiling and sweep them back down
    // through the top of the band -- a 30 ms band of noise 23 dB under a pad that stops at
    // 400 Hz, which is what sent Notches 8 -> 1 past the click detector; and the fan itself
    // closes as the count comes down to one pair, which has nothing to fan out from.
    // A head target the head can actually reach from where it is: see the heads above.
    static double headStep(double want, double from, double most)
    {
        const double d = want - from;
        return d > most ? from + most : (d < -most ? from - most : want);
    }

    void stageCoefs(f4* a, f4 logHz, float notches, float spread, int needed) const
    {
        using peacock::analog::clampv;
        const float span = notches > 1.0f ? 2.0f / (notches - 1.0f) : 0.0f;
        const float fan = notches - 1.0f < 1.0f ? notches - 1.0f : 1.0f;
        const float invSr = 1.0f / (float)sr_;
        for (int k = 0; k < needed; ++k)
        {
            const float j = (float)(k / 2);
            const float p = span > 0.0f ? j * span - 1.0f : 0.0f;
            const float off = spread * kSpreadOct * fan * (p > 1.0f ? 1.0f : p);
            const f4 lg = clampv(logHz + off, kLog2CentreFloor, kLog2CentreCeil);
            const f4 x = clampv(peacock::analog::fastExp2(lg) * invSr, 0.0f, 0.45f);
            a[k] = 1.0f - 2.0f * peacock::analog::onePoleG<f4>(x);
        }
    }

    // One control tick: everything the next kCtrl samples glide to.
    void controlTick(double lockedPhase, bool locked)
    {
        for (int k = 0; k < cNumControls; ++k)
        {
            mid_[k] += ctrlCoef_[k] * (target_[k] - mid_[k]);
            cur_[k] += ctrlCoef_[k] * (mid_[k] - cur_[k]);
        }

        // LFO. Free or stopped, the phase runs on; locked, it is the song position. Any other
        // jump (a relocation, Sync, Division, Shape) is caught by comparing with where the phase
        // would have been and glides away over 30 ms.
        const double expected = lfoPhase_ + (double)kCtrl * lfoInc_;
        const double phase = locked ? lockedPhase : expected;
        const bool jumped = std::fabs(phase - expected) > 1.0e-4 || shape_ != lastShape_;
        lfoPhase_ = phase;
        lastShape_ = shape_;
        const double off = 0.5 * (double)cur_[cStereo];
        const float lanes[2] = {moire::lfoShape(shape_, phase), moire::lfoShape(shape_, phase + off)};
        for (int c = 0; c < 2; ++c)
        {
            if (jumped) lfoOffset_[c] = lfoTarget_[c] - lanes[c];     // keep the value where it was
            lfoTarget_[c] = lanes[c] + lfoOffset_[c];
            lfoOffset_[c] *= lfoGlide_;
            lfoMid_[c] += slew_ * (lfoTarget_[c] - lfoMid_[c]);       // two 3 ms poles round
            lfoOut_[c] += slew_ * (lfoMid_[c] - lfoOut_[c]);          // Square and S&H steps
        }

        // Follower: dB over a 36 dB window whose top falls with Sensitivity (Tide's law).
        const float top = -48.0f * cur_[cSens];
        const float lvl = 20.0f * std::log10(env_ + 1.0e-9f);
        const float u = (lvl - (top - kFollowWindowDb)) * (1.0f / kFollowWindowDb);
        follow_ = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);

        // Drift (two lanes, one per channel) and the wow (its own lane plus a sine).
        const f4 dr = drift_.next();
        wowPhase_ += (double)kCtrl * wowInc_;
        const float wow = 0.8f * peacock::analog::sinTurns<float>((float)(wowPhase_ - std::floor(wowPhase_)))
                        + 0.2f * dr[2];

        // The sweep, per channel: everything but the LFO first, because Barber climbs on the
        // LFO's phase instead of its value.
        float aux[2], s[2];
        for (int c = 0; c < 2; ++c)
        {
            aux[c] = cur_[cEnv] * follow_ + 0.6f * cur_[cDrift] * dr[c];
            s[c] = aux[c] + cur_[cDepth] * lfoOut_[c];
        }

        // Mode weights: a one-hot target 30 ms away.
        for (int m = 0; m < kNumModes; ++m)
        {
            const float d = ((m == mode_) ? 1.0f : 0.0f) - weight_[m];
            weight_[m] += d > weightStep_ ? weightStep_ : (d < -weightStep_ ? -weightStep_ : d);
        }
        for (int m = 0; m < kNumModes; ++m) weightRamp_[m].to(weight_[m]);
        const bool delays = weight_[kFlanger] > 0.0f || weight_[kTape] > 0.0f;
        const bool phaser = weight_[kPhaser] > 0.0f;
        const bool barber = weight_[kBarber] > 0.0f;

        // The notch count's position on the chain: 0 at one notch pair, 7 at eight, and every
        // value between while the knob glides. It rides the tick's S-curve like everything else,
        // and the pair it lands between is worked out per sample rather than per tick.
        //
        // That is the whole trick, and it took three tries to see it. The output is a crossfade
        // between the tap after 2(lo+1) stages and the tap two stages later, and a fade of 1 at
        // one pair is the very same filter as a fade of 0 at the next -- so the crossing is
        // continuous if and only if it happens at the sample where the fade reaches the end.
        // Choosing the pair once per tick misses that sample by up to a tick's worth of travel,
        // and the leftover is a step: a click per pair crossed, eight notches down to one firing
        // seven of them, 26 dB under a 220 Hz sine. Nothing about the shape of the fade helps,
        // and slowing the glide only makes each step smaller. Reading the position per sample
        // puts the crossing exactly where it belongs, and there is no step left to shrink.
        const float notches = cur_[cNotch] < 1.0f ? 1.0f : (cur_[cNotch] > 8.0f ? 8.0f : cur_[cNotch]);
        posRamp_.to(notches - 1.0f);
        // The pair past the tap runs only while the count is on the move. It is there so that a
        // pair coming into use has been following the signal rather than answering it with a
        // transient; standing still on a whole number of pairs there is nothing to come into
        // use, and leaving it out takes a quarter off the cost of the chain.
        const float pStart = posRamp_.v, pEnd = posRamp_.ends();
        const bool moving = pEnd != pStart || pEnd != std::floor(pEnd);
        const float hi = pStart > pEnd ? pStart : pEnd;
        needed_ = 2 * (int)hi + (moving ? 6 : 2);
        if (needed_ > moire::kMaxStages) needed_ = moire::kMaxStages;

        // Barber: three voices a third of a cycle apart on one climb, each windowed by sin^2,
        // which makes the three gains add to 1.5 at every point of the climb. Saw Dn turns the
        // climb into a fall.
        const float dir = shape_ == moire::kSawDown ? -1.0f : 1.0f;
        barberPhase_ += (double)dir * (double)kCtrl * lfoInc_;
        const float climb = 2.0f + 3.0f * cur_[cDepth];        // octaves of travel
        float barberOct[kBarberVoices];
        for (int v = 0; v < kBarberVoices; ++v)
        {
            double p = barberPhase_ + (double)v / (double)kBarberVoices;
            p -= std::floor(p);
            const float win = peacock::analog::sinTurns<float>(0.5f * (float)p);   // sin(pi p)
            barberGain_[v].to(win * win * (1.0f / 1.5f));
            barberOct[v] = climb * (float)p;
        }

        // The four voices' corners, one lane each: the Phaser's sweep and the Barber's climb.
        // While neither is sounding the coefficients snap instead of gliding, so a voice is
        // already where it is wanted when its mode fades in.
        f4 coefs[moire::kMaxStages];
        const float wobOct = cur_[cWobble] * kWobbleOct * wow;
        for (int c = 0; c < 2; ++c)
        {
            const float ph = cur_[cCentre] + kPhaserOct * s[c] + wobOct;
            const float bar = cur_[cCentre] + 0.5f * aux[c] + wobOct;
            stageCoefs(coefs, f4{ph, bar + barberOct[0], bar + barberOct[1], bar + barberOct[2]},
                       notches, cur_[cSpread], needed_);
            if (phaser || barber) chain_[c].to(coefs, needed_);
            else chain_[c].snap(coefs, needed_);
            if (mode_ == kPhaser) sweepHz_[c] = std::exp2(clampLog(ph));
            else if (mode_ == kBarber) sweepHz_[c] = std::exp2(clampLog(bar + barberOct[1]));
        }

        // Flanger and Tape heads. Spread puts the two sides' delays apart; the wow rides on top.
        //
        // A head can only travel so fast across the tape, and the limit below is what gives it
        // that mass. Without it a jumping LFO shape asks the moving head to teleport -- at Depth
        // 60 on a 3 ms delay that is 86 samples in the 6 ms the LFO's slew takes, which is a
        // splice, and it measured 37 dB above the same depth and rate on a sine. The limit is in
        // samples of travel per sample of tape, which is the unit that separates the two: the
        // fastest sweep the knobs allow (20 Hz at Depth 100) moves the head 0.22 of a sample per
        // sample and passes untouched, while a jumping edge wants 0.93 and comes out as a glide
        // of about 20 ms instead. The Doppler of a fast sweep is the sound of a flanger and is
        // left alone; only the teleport is taken away.
        const double maxHeadStep = kHeadSamplesPerSample * (double)kCtrl;
        const double base = std::exp2((double)cur_[cDelay]);
        const float wobDelay = 1.0f + 0.25f * cur_[cWobble] * wow;
        for (int c = 0; c < 2; ++c)
        {
            const double sp = 1.0 + (c == 0 ? -1.0 : 1.0) * 0.25 * (double)cur_[cSpread];
            // Tape's fixed head reads at a whole number of samples, where the interpolator is
            // exact, which is what lets the moving head cancel against it. That makes the Delay
            // knob step it a whole sample at a time, and a whole sample is a splice: it was the
            // loudest thing a Tape sweep put above 9 kHz. The same speed limit spreads each step
            // over a few samples, and since the limit does nothing once the knob stops, the head
            // still comes to rest exactly on the sample it needs.
            const double fixed = headStep(clampDelay(std::floor(base * sp + 0.5)),
                                          delayFx_[c].ends(), maxHeadStep);
            double fl = base * sp * std::exp2((double)(kFlangerOct * s[c])) * (double)wobDelay;
            double tp = fixed * (1.0 + (double)s[c]) * (double)wobDelay;
            fl = headStep(clampDelay(fl), delayFl_[c].ends(), maxHeadStep);
            tp = headStep(clampDelay(tp), delayTp_[c].ends(), maxHeadStep);
            if (delays)
            {
                delayFl_[c].to(fl);
                delayFx_[c].to(fixed);
                delayTp_[c].to(tp);
            }
            else
            {
                delayFl_[c].snap(fl);
                delayFx_[c].snap(fixed);
                delayTp_[c].snap(tp);
            }
            if (mode_ == kFlanger || mode_ == kTape)
            {
                // The comb's first notch: 1 / 2d for the Flanger, and for Tape the relative
                // delay, which flies off the top of the ruler as the heads pass each other.
                const double d = mode_ == kTape ? std::fabs(tp - fixed) : fl;
                sweepHz_[c] = d > 0.02 ? (float)(sr_ / (2.0 * d)) : 20000.0f;
            }
        }

        fb_.to(cur_[cFb] * kMaxLoopGain);
        for (int c = 0; c < 2; ++c) tilt_[c].to(cur_[cTone], sr_);
    }

    static float clampLog(float lg)
    {
        return lg < kLog2CentreFloor ? kLog2CentreFloor : (lg > kLog2CentreCeil ? kLog2CentreCeil : lg);
    }

    double clampDelay(double d) const { return d < 4.0 ? 4.0 : (d > maxDelay_ ? maxDelay_ : d); }

    // One program: Init's values with `overrides` on top, so a row names only what differs and
    // always carries every sound parameter. The vector stops before the Viz parameters, which
    // the plugin writes, and before Dice and Dice Mode, so a program change leaves the player's
    // Dice Mode where they put it.
    void program(const char* name, std::initializer_list<std::pair<int, float>> overrides)
    {
        std::vector<float> v((size_t)kNumSoundParams);
        for (int i = 0; i < kNumSoundParams; ++i) v[(size_t)i] = param(i).def;
        for (const auto& o : overrides)
            if (o.first >= 0 && o.first < kNumSoundParams) v[(size_t)o.first] = o.second;
        addProgram(name, std::move(v));
    }

    void addPrograms();

    // What the Dice may roll and over what range (shared/peacock/dice.h).
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        // Sound: what the interference is.
        d.pick(kMode, kDiceSound, {kPhaser, kPhaser, kPhaser, kFlanger, kFlanger, kTape, kTape, kBarber});
        d.lin(kNotches, kDiceSound, 2, 8);
        d.log(kCentre, kDiceSound, 120, 2200);             // the musical half of the dial
        d.log(kDelay, kDiceSound, 0.3f, 12);               // jet to doubling
        d.lin(kFb, kDiceSound, -80, 80).rest(0, 0.15f);    // both signs, short of the ceiling
        d.lin(kSpread, kDiceSound, 0, 80).rest(0, 0.25f);
        d.lin(kTone, kDiceSound, -55, 40).rest(0, 0.3f);
        // Motion: what moves it.
        d.pick(kSync, kDiceMotion, {0, 0, 1});
        d.log(kRate, kDiceMotion, 0.03f, 3);
        d.pick(kDiv, kDiceMotion, {kDiv8th, kDiv4th, kDiv2nd, kDiv1Bar, kDiv1Bar, kDiv2Bars, kDiv2Bars});
        d.pick(kShape, kDiceMotion, {moire::kSine, moire::kSine, moire::kSine, moire::kTri, moire::kTri,
                                     moire::kSawUp, moire::kSawDown, moire::kSquare, moire::kSampleHold,
                                     moire::kDriftShape, moire::kDriftShape});
        d.lin(kDepth, kDiceMotion, 25, 100);
        d.lin(kStereo, kDiceMotion, 0, 90).rest(0, 0.2f);
        d.log(kAttack, kDiceMotion, 2, 80);
        d.log(kRelease, kDiceMotion, 60, 1200);
        d.lin(kSens, kDiceMotion, 30, 80);
        d.lin(kEnv, kDiceMotion, -70, 70).rest(0, 0.45f);
        d.lin(kDrift, kDiceMotion, 0, 70).rest(0, 0.15f);
        d.log(kDriftRate, kDiceMotion, 0.05f, 1.2f);
        d.lin(kWobble, kDiceMotion, 0, 60).rest(0, 0.4f);
        d.log(kWobbleRate, kDiceMotion, 0.1f, 3);
    }

    // A press of Dice (audio thread). The one fix-up the ranges need: Tape with a long fixed
    // head and a deep sweep reaches delays where the comb is an echo, so a rolled Tape keeps its
    // Delay under 8 ms, and a rolled Barber keeps its Centre low enough to have somewhere to
    // climb. Everything else is bounded by the knee whatever it lands on.
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clamp(getInt(kDiceMode), 0, (int)peacock::kNumDiceModes - 1);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        if (getInt(kMode) == kTape && get(kDelay) > 8.0f)
        {
            set(kDelay, 8.0f);
            dice_.mark(kDelay);
        }
        if (getInt(kMode) == kBarber && get(kCentre) > 600.0f)
        {
            set(kCentre, 600.0f);
            dice_.mark(kCentre);
        }
    }

    // Empties every delay and filter memory. Audio thread; runs behind the 10 ms duck.
    void clearDspState()
    {
        for (int c = 0; c < 2; ++c)
        {
            ring_[c].clear();
            tilt_[c].prepare(sr_, get(kTone) * 0.01f);
            fbHp_[c].reset();
            wetPrev_[c] = 0.0f;
            chain_[c].reset();
        }
        env_ = 0.0f;

        // The wet is silent here, so everything the patch asks for arrives at once instead of
        // gliding: a program change is a fresh start, not a slide out of the program before it.
        readTargets();
        for (int i = 0; i < cNumControls; ++i) mid_[i] = cur_[i] = target_[i];
        mode_ = getInt(kMode);
        for (int m = 0; m < kNumModes; ++m) weight_[m] = (m == mode_) ? 1.0f : 0.0f;
        shape_ = lastShape_ = getInt(kShape);
        fb_.snap(cur_[cFb] * kMaxLoopGain);
        snapMotion();
        inRampLeft_ = inRampLen_;
    }

    double sr_ = 44100.0, maxDelay_ = 4410.0;
    double lfoPhase_ = 0.0, lfoInc_ = 0.0, wowPhase_ = 0.0, wowInc_ = 0.0, barberPhase_ = 0.0;

    moire::Ring ring_[2];
    moire::Chain chain_[2];           // one per channel; the four voices are its lanes
    moire::Tilt tilt_[2];
    moire::OnePoleHp fbHp_[2];
    moire::RampD delayFl_[2], delayFx_[2], delayTp_[2];
    moire::Ramp weightRamp_[kNumModes], barberGain_[kBarberVoices], fb_;
    peacock::analog::Drift<f4> drift_;

    Smoother mix_, gain_;

    float target_[cNumControls] = {}, mid_[cNumControls] = {}, cur_[cNumControls] = {};
    float ctrlCoef_[cNumControls] = {};
    float weight_[kNumModes] = {}, weightStep_ = 1.0f;
    float lfoTarget_[2] = {}, lfoMid_[2] = {}, lfoOut_[2] = {}, lfoOffset_[2] = {};
    float slew_ = 1.0f, lfoGlide_ = 0.0f;
    float env_ = 0.0f, follow_ = 0.0f, atkCoef_ = 1.0f, relCoef_ = 1.0f, driftRateSet_ = 0.0f;
    float wetPrev_[2] = {}, sweepHz_[2] = {400.0f, 400.0f};
    moire::Glide glide_;
    moire::Ramp posRamp_;
    int needed_ = 8, shape_ = 0, lastShape_ = 0, mode_ = 0, ctrlLeft_ = 0;

    std::atomic<bool> clearRequested_{false};
    peacock::Dice dice_;
    uint32_t frames_ = 0;         // seeds each roll
    int duckLeft_ = 0, duckLen_ = 441;
    int inRampLeft_ = 0, inRampLen_ = 441;

    peacock::VizValue vizSweepL_, vizSweepR_, vizLfo_, vizEnv_, vizFringe_, vizLevel_;
};

// The factory bank. Init first (the host selects program 0 on load), then one block per
// category; each row names only what differs from Init (Phaser, 4 notches, Centre 400 Hz,
// Delay 3 ms, Feedback 40 %, Spread 25 %, Depth 60 %, a free 0.15 Hz sine, Stereo 35 %,
// Drift 15 % at 0.2 Hz, Mix 50 %).
void Moire::addPrograms()
{
    const float fl = kFlanger, tp = kTape, bar = kBarber;

    program("Init", {});

    // Phasers: the slow ones that sit under an electric piano, a pad or a whole mix.
    program("PHASE Slow Keys", {{kNotches, 4}, {kCentre, 500}, {kRate, 0.09f}, {kDepth, 55}, {kFb, 35}});
    program("PHASE Four Holes", {{kNotches, 2}, {kCentre, 700}, {kRate, 0.2f}, {kDepth, 70}, {kFb, 20},
                                 {kSpread, 0}});
    program("PHASE Deep Eight", {{kNotches, 8}, {kCentre, 300}, {kRate, 0.07f}, {kDepth, 65}, {kFb, 55},
                                 {kSpread, 40}, {kStereo, 60}});
    program("PHASE Glass Sheet", {{kNotches, 6}, {kCentre, 1200}, {kRate, 0.05f}, {kDepth, 40}, {kFb, 60},
                                  {kTone, 25}, {kStereo, 80}});
    program("PHASE Hollow Keys", {{kNotches, 4}, {kCentre, 420}, {kFb, -70}, {kRate, 0.12f}, {kDepth, 70},
                                  {kTone, -20}});
    program("PHASE Wide Vintage", {{kNotches, 3}, {kCentre, 600}, {kRate, 0.3f}, {kDepth, 80}, {kFb, 45},
                                   {kStereo, 100}, {kSpread, 10}});
    program("PHASE Breathing Pad", {{kNotches, 5}, {kCentre, 350}, {kRate, 0.04f}, {kDepth, 85}, {kFb, 50},
                                    {kDrift, 35}, {kStereo, 70}});
    program("PHASE Still Air", {{kNotches, 6}, {kCentre, 900}, {kDepth, 12}, {kRate, 0.02f}, {kFb, 65},
                                {kDrift, 45}, {kDriftRate, 0.08f}, {kMix, 40}});

    // Flangers: the comb, from soft doubling to metal.
    program("FLANGE Soft Double", {{kMode, fl}, {kDelay, 9}, {kDepth, 35}, {kRate, 0.18f}, {kFb, 15},
                                   {kStereo, 60}});
    program("FLANGE Classic", {{kMode, fl}, {kDelay, 3}, {kDepth, 60}, {kRate, 0.25f}, {kFb, 55}});
    program("FLANGE Metal Comb", {{kMode, fl}, {kDelay, 0.6f}, {kDepth, 70}, {kRate, 0.4f}, {kFb, 80},
                                  {kTone, 20}, {kOut, -1.5f}});
    program("FLANGE Negative", {{kMode, fl}, {kDelay, 2}, {kDepth, 65}, {kRate, 0.2f}, {kFb, -75},
                                {kTone, -15}});
    program("FLANGE Wide Sweep", {{kMode, fl}, {kDelay, 5}, {kDepth, 100}, {kRate, 0.07f}, {kFb, 45},
                                  {kStereo, 100}, {kSpread, 50}});
    program("FLANGE Chorus Edge", {{kMode, fl}, {kDelay, 12}, {kDepth, 25}, {kRate, 0.5f}, {kFb, 0},
                                   {kDrift, 40}, {kStereo, 80}});
    program("FLANGE Bar Sweep", {{kMode, fl}, {kSync, 1}, {kDiv, kDiv2Bars}, {kDelay, 4}, {kDepth, 85},
                                 {kFb, 60}, {kStereo, 50}});
    program("FLANGE Drum Jet", {{kMode, fl}, {kDelay, 1.2f}, {kDepth, 55}, {kRate, 0.8f}, {kFb, 70},
                                {kTone, 30}, {kMix, 40}});

    // Tape: the two heads, and the hole where they pass.
    program("TAPE Through Zero", {{kMode, tp}, {kDelay, 4}, {kDepth, 90}, {kRate, 0.1f}, {kFb, 20},
                                  {kMix, 100}});
    program("TAPE Slow Pass", {{kMode, tp}, {kDelay, 8}, {kDepth, 70}, {kRate, 0.04f}, {kFb, 10},
                               {kMix, 100}, {kStereo, 40}});
    program("TAPE Break Flange", {{kMode, tp}, {kDelay, 2.5f}, {kDepth, 100}, {kRate, 0.2f}, {kFb, 35},
                                  {kMix, 100}, {kTone, -10}});
    program("TAPE Two Machines", {{kMode, tp}, {kDelay, 6}, {kDepth, 60}, {kRate, 0.06f}, {kFb, 0},
                                  {kWobble, 45}, {kWobbleRate, 0.7f}, {kMix, 100}});
    program("TAPE Bar Zero", {{kMode, tp}, {kSync, 1}, {kDiv, kDiv1Bar}, {kDelay, 3}, {kDepth, 100},
                              {kFb, 25}, {kMix, 100}, {kStereo, 30}});
    program("TAPE Worn Reel", {{kMode, tp}, {kDelay, 10}, {kDepth, 50}, {kRate, 0.03f}, {kFb, 15},
                               {kWobble, 70}, {kDrift, 50}, {kTone, -35}, {kMix, 100}});
    program("TAPE Half Speed", {{kMode, tp}, {kSync, 1}, {kDiv, kDiv2Bars}, {kDelay, 12}, {kDepth, 80},
                                {kFb, -30}, {kMix, 100}, {kTone, -20}});
    program("TAPE Drum Suck", {{kMode, tp}, {kDelay, 1.5f}, {kDepth, 100}, {kRate, 0.5f}, {kFb, 45},
                               {kMix, 100}, {kTone, 15}});

    // Jets: the shortest combs at high feedback.
    program("JET Jet Stream", {{kMode, fl}, {kDelay, 0.3f}, {kDepth, 80}, {kRate, 0.3f}, {kFb, 88},
                               {kTone, 25}, {kStereo, 70}, {kMix, 70}, {kOut, -2.5f}});
    program("JET Afterburner", {{kMode, fl}, {kDelay, 0.5f}, {kDepth, 100}, {kRate, 0.15f}, {kFb, 95},
                                {kTone, 35}, {kMix, 60}, {kOut, -2}});
    program("JET Dive", {{kMode, fl}, {kDelay, 1.4f}, {kDepth, 100}, {kShape, moire::kSawDown},
                         {kRate, 0.1f}, {kFb, 88}, {kTone, -20}, {kStereo, 60}, {kMix, 70}});
    program("JET Climb", {{kMode, fl}, {kDelay, 0.7f}, {kDepth, 90}, {kShape, moire::kSawUp},
                          {kRate, 0.16f}, {kFb, 82}, {kTone, 30}, {kDrift, 25}, {kMix, 65}, {kOut, -1}});
    program("JET Ring Phase", {{kNotches, 8}, {kCentre, 1800}, {kDepth, 50}, {kRate, 0.6f}, {kFb, 92},
                               {kSpread, 0}, {kTone, 20}, {kMix, 70}});
    program("JET Hollow Tube", {{kMode, fl}, {kDelay, 0.8f}, {kDepth, 40}, {kRate, 0.1f}, {kFb, -90},
                                {kTone, -10}, {kMix, 80}});
    program("JET Snare Zip", {{kMode, fl}, {kDelay, 0.4f}, {kDepth, 70}, {kRate, 1.2f}, {kFb, 80},
                              {kEnv, 60}, {kAttack, 2}, {kRelease, 90}, {kMix, 55}, {kOut, -1.5f}});
    program("JET Sync Whip", {{kMode, fl}, {kSync, 1}, {kDiv, kDiv4th}, {kShape, moire::kSawUp}, {kDelay, 0.5f},
                              {kDepth, 90}, {kFb, 86}, {kMix, 60}, {kOut, -3}});

    // Barber: the climb that never comes back.
    program("BARBER Endless Rise", {{kMode, bar}, {kNotches, 4}, {kCentre, 120}, {kDepth, 70}, {kRate, 0.12f},
                                    {kFb, 30}, {kStereo, 55}, {kMix, 60}});
    program("BARBER Endless Fall", {{kMode, bar}, {kNotches, 3}, {kCentre, 160}, {kDepth, 85},
                                    {kShape, moire::kSawDown}, {kRate, 0.08f}, {kFb, 40}, {kTone, -25},
                                    {kMix, 70}});
    program("BARBER Glacial Climb", {{kMode, bar}, {kNotches, 6}, {kCentre, 90}, {kDepth, 100}, {kRate, 0.03f},
                                     {kFb, 45}, {kDrift, 30}, {kMix, 65}});
    program("BARBER Bar Pole", {{kMode, bar}, {kSync, 1}, {kDiv, kDiv2Bars}, {kNotches, 4}, {kCentre, 150},
                                {kDepth, 80}, {kFb, 35}, {kMix, 60}});
    program("BARBER Fast Spin", {{kMode, bar}, {kNotches, 3}, {kCentre, 200}, {kDepth, 50}, {kRate, 0.9f},
                                 {kFb, 25}, {kStereo, 80}, {kMix, 55}});
    program("BARBER Deep Shepard", {{kMode, bar}, {kNotches, 8}, {kCentre, 80}, {kDepth, 100}, {kRate, 0.06f},
                                    {kFb, 55}, {kTone, -15}, {kMix, 70}});
    program("BARBER Sinking Keys", {{kMode, bar}, {kNotches, 5}, {kCentre, 140}, {kDepth, 85},
                                    {kShape, moire::kSawDown}, {kRate, 0.05f}, {kFb, 40}, {kDrift, 40},
                                    {kMix, 60}});
    program("BARBER Wide Pole", {{kMode, bar}, {kNotches, 4}, {kCentre, 110}, {kDepth, 90}, {kRate, 0.08f},
                                 {kFb, 30}, {kStereo, 100}, {kSpread, 60}, {kMix, 60}});

    // Env: the playing moves the sweep.
    program("ENV Snare Phase", {{kNotches, 4}, {kCentre, 300}, {kDepth, 0}, {kEnv, 85}, {kAttack, 2},
                                {kRelease, 140}, {kFb, 55}, {kMix, 60}});
    program("ENV Duck Sweep", {{kNotches, 6}, {kCentre, 1400}, {kDepth, 0}, {kEnv, -80}, {kAttack, 5},
                               {kRelease, 260}, {kFb, 50}});
    program("ENV Kick Flange", {{kMode, fl}, {kDelay, 1.5f}, {kDepth, 0}, {kEnv, 90}, {kAttack, 1},
                                {kRelease, 110}, {kFb, 70}, {kMix, 55}});
    program("ENV Breath Phase", {{kNotches, 5}, {kCentre, 500}, {kDepth, 25}, {kRate, 0.05f}, {kEnv, 55},
                                 {kAttack, 40}, {kRelease, 900}, {kFb, 45}, {kSens, 65}});
    program("ENV Pump Tape", {{kMode, tp}, {kDelay, 3}, {kDepth, 20}, {kEnv, 70}, {kAttack, 3},
                              {kRelease, 180}, {kFb, 25}, {kMix, 100}});
    program("ENV Vocal Wash", {{kNotches, 8}, {kCentre, 700}, {kDepth, 30}, {kRate, 0.09f}, {kEnv, 45},
                               {kAttack, 25}, {kRelease, 600}, {kFb, 60}, {kStereo, 70}, {kTone, 15}});
    program("ENV Hat Zip", {{kMode, fl}, {kDelay, 0.4f}, {kDepth, 0}, {kEnv, 100}, {kAttack, 1},
                            {kRelease, 60}, {kFb, 75}, {kSens, 70}, {kMix, 45}});
    program("ENV Slow Swell", {{kNotches, 4}, {kCentre, 250}, {kDepth, 15}, {kRate, 0.03f}, {kEnv, 65},
                               {kAttack, 80}, {kRelease, 1500}, {kFb, 50}, {kDrift, 30}});

    // Drift: no LFO worth the name, only the wander.
    program("DRIFT Unsteady Keys", {{kNotches, 4}, {kCentre, 450}, {kDepth, 0}, {kDrift, 75},
                                    {kDriftRate, 0.15f}, {kFb, 45}, {kStereo, 60}});
    program("DRIFT Two Tapes", {{kMode, tp}, {kDelay, 7}, {kDepth, 10}, {kDrift, 85}, {kDriftRate, 0.1f},
                                {kFb, 15}, {kWobble, 40}, {kMix, 100}});
    program("DRIFT Lost Phase", {{kNotches, 6}, {kCentre, 600}, {kDepth, 20}, {kRate, 0.02f}, {kDrift, 100},
                                 {kDriftRate, 0.05f}, {kFb, 55}, {kStereo, 90}, {kTone, -20}});
    program("DRIFT Wandering Comb", {{kMode, fl}, {kDelay, 4}, {kDepth, 0}, {kDrift, 90}, {kDriftRate, 0.3f},
                                     {kFb, 50}, {kStereo, 70}});
    program("DRIFT Sea Sick", {{kMode, fl}, {kDelay, 6}, {kDepth, 30}, {kRate, 0.07f}, {kDrift, 70},
                               {kWobble, 80}, {kWobbleRate, 1.1f}, {kFb, 35}, {kTone, -25}});
    program("DRIFT Sand Phase", {{kNotches, 8}, {kCentre, 900}, {kDepth, 25}, {kShape, moire::kDriftShape},
                                 {kRate, 0.4f}, {kDrift, 60}, {kFb, 40}, {kStereo, 80}});
    program("DRIFT Stepped Sweep", {{kNotches, 4}, {kCentre, 500}, {kSync, 1}, {kDiv, kDiv8th},
                                    {kShape, moire::kSampleHold}, {kDepth, 90}, {kFb, 50}, {kDrift, 40}});
    program("DRIFT Cold Room", {{kMode, bar}, {kNotches, 6}, {kCentre, 100}, {kDepth, 40}, {kRate, 0.02f},
                                {kDrift, 90}, {kDriftRate, 0.07f}, {kFb, 50}, {kTone, -30}, {kMix, 65}});

    // Lo-fi: worn, narrow, dulled.
    program("LOFI Dusty Tape", {{kMode, tp}, {kDelay, 9}, {kDepth, 40}, {kRate, 0.05f}, {kWobble, 90},
                                {kWobbleRate, 1.4f}, {kFb, 20}, {kTone, -50}, {kMix, 100}});
    program("LOFI Thin Phase", {{kNotches, 4}, {kCentre, 1100}, {kDepth, 60}, {kRate, 0.2f}, {kFb, 50},
                                {kTone, 70}, {kMix, 70}});
    program("LOFI Radio Comb", {{kMode, fl}, {kDelay, 1.8f}, {kDepth, 45}, {kRate, 0.3f}, {kFb, 65},
                                {kTone, 60}, {kMix, 80}, {kOut, 1}});
    program("LOFI Warped Vinyl", {{kMode, tp}, {kDelay, 5}, {kDepth, 55}, {kRate, 0.33f}, {kWobble, 100},
                                  {kWobbleRate, 0.55f}, {kFb, 10}, {kTone, -30}, {kMix, 100}});
    program("LOFI Dark Phase", {{kNotches, 6}, {kCentre, 260}, {kDepth, 50}, {kRate, 0.08f}, {kFb, 60},
                                {kTone, -70}, {kStereo, 50}});
    program("LOFI Cassette Flange", {{kMode, fl}, {kDelay, 7}, {kDepth, 30}, {kRate, 0.12f}, {kWobble, 65},
                                     {kDrift, 55}, {kFb, 25}, {kTone, -40}});
    program("LOFI Narrow Jet", {{kMode, fl}, {kDelay, 0.9f}, {kDepth, 60}, {kRate, 0.45f}, {kFb, 78},
                                {kTone, 60}, {kStereo, 0}, {kMix, 65}});
    program("LOFI Tired Motor", {{kMode, tp}, {kDelay, 14}, {kDepth, 65}, {kRate, 0.02f}, {kWobble, 75},
                                 {kDrift, 65}, {kFb, -25}, {kTone, -45}, {kMix, 100}});

    // Effects: the far ends of the knobs.
    program("FX Sheet Metal", {{kNotches, 8}, {kCentre, 2600}, {kDepth, 80}, {kRate, 1.6f}, {kFb, 95},
                               {kSpread, 0}, {kTone, 30}, {kMix, 80}, {kOut, -2}});
    program("FX Zero Hole", {{kMode, tp}, {kDelay, 1}, {kDepth, 100}, {kSync, 1}, {kDiv, kDiv4th},
                             {kShape, moire::kTri}, {kFb, 55}, {kMix, 100}, {kOut, 1.5f}});
    program("FX Phase Siren", {{kNotches, 2}, {kCentre, 800}, {kDepth, 100}, {kRate, 3.5f}, {kFb, 90},
                               {kStereo, 100}, {kMix, 85}, {kOut, -2}});
    program("FX Grid Lock", {{kNotches, 5}, {kSync, 1}, {kDiv, kDiv16th}, {kShape, moire::kSquare},
                             {kCentre, 600}, {kDepth, 100}, {kFb, 70}, {kMix, 75}});
    program("FX Underwater", {{kMode, fl}, {kDelay, 16}, {kDepth, 90}, {kRate, 0.06f}, {kFb, 80},
                              {kTone, -85}, {kMix, 100}, {kOut, -2}});
    program("FX Infinite Hole", {{kMode, bar}, {kNotches, 8}, {kCentre, 70}, {kDepth, 100}, {kRate, 0.015f},
                                 {kFb, 70}, {kDrift, 60}, {kMix, 100}, {kOut, -2}});
    program("FX Shivered Glass", {{kNotches, 7}, {kCentre, 3200}, {kDepth, 70}, {kShape, moire::kSampleHold},
                                  {kSync, 1}, {kDiv, kDiv16th}, {kFb, 85}, {kTone, 45}, {kMix, 80}});
    program("FX Reverse Suck", {{kMode, tp}, {kDelay, 18}, {kDepth, 100}, {kShape, moire::kSawDown},
                                {kRate, 0.08f}, {kFb, -85}, {kTone, -30}, {kMix, 100}, {kOut, -2}});
}

MPC_PLUGIN_ENTRY(Moire)
