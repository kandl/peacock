// Relic - a disintegrating tape loop for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Relic records what you play onto a loop of tape and lets the loop decay with every pass:
// the highs dull, the oxide flakes off in dropouts that stay at the same place on the tape,
// saturation compounds, hiss rises and the transport wavers. It is the live-input twin of
// Loom's Tape engine.
//
// The model (relic_dsp.h) is a tape that moves under a record head and a play head:
//
//   the tape moves at Speed x (1 + wow + flutter) cells per sample (varispeed: pitch and time)
//   the record head writes every cell it crosses:
//       cell = clip(spots(dc(lp(makeup x sat(keep x smear(loop) + record x input)))))
//   the play head reads one loop length behind it (Hermite), or backwards one loop at a time
//   wet  = tone(play head) + hiss
//   out  = (dry + (wet - dry) x Mix) x Output
//
// keep and record are the Record mode's gains: Always keeps Feedback of the old loop and
// records the input; Hold and Capture keep the whole loop and record nothing; a capture
// records one fresh loop over the old (keep 0, record 1) and hands back. Fade takes a fixed
// level off every pass in every mode. What one pass does to the loop:
//
//   Darken     a one-pole low pass (14.8 kHz at Init, down to 1.8 kHz): compounding pass by pass
//   Saturation Loom's tape curve, small-signal gain exactly 1, then what it took off the
//              peaks put back (30 ms of energy before and after it): compounding on the peaks
//   Dropouts   spots on the loop that take a fraction off on every pass and so thin, then vanish
//   Smear      two allpasses per channel: energy kept, transients spread further every pass
//   Hiss       not on the loop: the tape's own floor, under the play head, louder as the tape ages
//
// Wear scales all four parts; the tape's age (0..1, Viz Wear) grows with every pass at Wear's
// rate and raises the hiss and the rate of new dropouts. Restore gives the loop fresh tape:
// age 0, no spots; what has already worn into the sound stays in it.
//
// The loop has unity gain below the darkening: a worn loop is duller, not quieter, unless Fade
// asks for it.
//
// Parameters (order and ids are permanent):
//    0 out     Output       -24..12 dB        master level
//    1 mix     Mix          0..100 %          dry/wet
//    2 level   Level        -24..12 dB        input level onto the tape (drives Saturation)
//    3 rec     Record       Always/Capture/Hold
//    4 capt    Capture      press: record one fresh loop when input comes (any mode)
//    5 sync    Sync         Off/On            Length (On) or Time (Off)
//    6 len     Length       1/16..16/1        loop length at the host tempo (N/1: N bars)
//    7 time    Time         0.05..45 s        free loop length
//    8 fb      Feedback     0..100 %          Always: how much of the loop survives a pass
//    9 fade    Fade         0..100 %          level lost on every pass, up to 3 dB
//   10 wear    Wear         0..100 %          the macro: how fast everything below ages
//   11 dark    Darken       0..100 %          high-frequency loss per pass
//   12 drops   Dropouts     0..100 %          how often and how deep the oxide flakes
//   13 sat     Saturation   0..100 %          compounding saturation per pass
//   14 hiss    Hiss         0..100 %          the tape's noise floor, rising with age
//   15 rest    Restore      press: fresh tape (age 0, dropouts gone)
//   16 speed   Speed        25..200 %         varispeed, pitch and time together, glides
//   17 rev     Reverse      Off/On            the play head reads each loop backwards
//   18 smear   Smear        0..100 %          diffusion on every pass
//   19 wow     Wow          0..100 %          slow random speed wander (up to 2.5 %)
//   20 wowr    Wow Rate     0.05..5 Hz
//   21 flut    Flutter      0..100 %          fast capstan flutter (up to 0.4 %)
//   22 flutr   Flutter Rate 2..25 Hz
//   23 tone    Tone         -100..100 %       darker (-) or thinner (+) playback
//   24 vpos    Viz Pos      0..1              the play head's place on the loop
//   25 vwear   Viz Wear     0..1              the tape's age
//   26..31     Viz Drop 1..6  0..1            dropout n's place on the loop, (1 + 31 x place) / 32; 0 none
//   32 vin     Viz Input    0..1              input peak onto the tape
//   33 dice    Dice         press: roll a new patch
//   34 dmode   Dice Mode    All/Sound/Motion/Nudge
//
// Dice (shared/peacock/dice.h): Sound is the loop and how it wears (length, feedback, fade,
// Wear and its parts, speed, smear, tone); Motion is how the transport moves (Wow, Flutter,
// their rates, Reverse). Output, Mix, Level, Record, Capture and Restore are never rolled.
// Programs stop before the Viz parameters, so browsing keeps the Dice Mode.

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/smoother.h"
#include "dsp/svf.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"

#include "relic_dsp.h"

#include <atomic>
#include <cmath>

using namespace mpc::dsp;

namespace {

enum ParamIndex
{
    kOut = 0, kMix, kLevel, kRecord, kCapture, kSync, kLength, kTime, kFeedback, kFade,
    kWear, kDarken, kDropouts, kSaturation, kHiss, kRestore,
    kSpeed, kReverse, kSmear, kWow, kWowRate, kFlutter, kFlutRate, kTone,
    kVizPos, kVizWear, kVizDrop1, kVizDrop2, kVizDrop3, kVizDrop4, kVizDrop5, kVizDrop6, kVizInput,
    kDice, kDiceMode, kNumParams
};
static_assert(kTone == 23 && kVizPos == 24 && kVizInput == 32 && kDice == 33 && kNumParams == 35, "DESIGN order");
constexpr int kNumVizDrops = kVizDrop6 - kVizDrop1 + 1;
static_assert(kNumVizDrops == relic::Spots::kMax, "one Viz Drop per spot");

enum { kAlways = 0, kCaptureMode, kHold };
enum
{
    kLen16 = 0, kLen8, kLen4, kLen2, kLen1Bar, kLen2Bars, kLen3Bars, kLen4Bars, kLen6Bars, kLen8Bars,
    kLen12Bars, kLen16Bars, kNumLengths
};
// Note values in quarter notes; bars in bars of the host's time signature.
const float kLenNotes[] = {0.25f, 0.5f, 1.0f, 2.0f};
const float kLenBars[] = {1.0f, 2.0f, 3.0f, 4.0f, 6.0f, 8.0f, 12.0f, 16.0f};
static_assert(sizeof(kLenNotes) / sizeof(float) + sizeof(kLenBars) / sizeof(float) == kNumLengths, "Length list");

constexpr double kMaxLoopSeconds = 45.0;     // at 44.1 kHz: a 2^21-cell tape, 16 MiB stereo
constexpr int64_t kMaxTapeCells = 1 << 22;   // 32 MiB at the most (48 kHz and up)
constexpr double kMinLoopSeconds = 0.05;

// Smear's allpasses (ms). Each channel's pair sums to kApTotalMs, which the loop's read takes off.
constexpr float kApMs[2][2] = {{19.3f, 41.7f}, {23.9f, 37.1f}};
constexpr float kApTotalMs = 61.0f;
constexpr float kSmearGain = 0.7f;            // the allpasses' gain at Smear 100 %

constexpr float kCaptureThreshold = 0.003f;  // -50 dBFS: an armed capture starts on input above it
constexpr float kWowPeak = 0.025f;           // Wow 100 %: speed error up to about 2.9 % (50 cents)
constexpr float kFlutPeak = 0.004f;          // Flutter 100 %: about 0.5 % (8 cents)
constexpr float kFadeDbPerPass = 3.0f;       // Fade 100 %

} // namespace

class Relic : public mpc::Plugin
{
public:
    Relic() : mpc::Plugin(makeInfo())
    {
        using mpc::boolParam;
        using mpc::choiceParam;
        using mpc::floatParam;
        using mpc::logParam;
        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(floatParam("mix", "Mix", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("level", "Level", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(choiceParam("rec", "Record", {"Always", "Capture", "Hold"}, kAlways));
        addParam(boolParam("capt", "Capture", false));
        addParam(boolParam("sync", "Sync", true));
        addParam(choiceParam("len", "Length", {"1/16", "1/8", "1/4", "1/2", "1/1", "2/1", "3/1", "4/1",
                                               "6/1", "8/1", "12/1", "16/1"}, kLen1Bar));
        addParam(logParam("time", "Time", 0.05f, 45.0f, 2.0f, "s", 2));
        addParam(floatParam("fb", "Feedback", 0.0f, 100.0f, 60.0f, "%", 0));
        addParam(floatParam("fade", "Fade", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("wear", "Wear", 0.0f, 100.0f, 25.0f, "%", 0));
        addParam(floatParam("dark", "Darken", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("drops", "Dropouts", 0.0f, 100.0f, 30.0f, "%", 0));
        addParam(floatParam("sat", "Saturation", 0.0f, 100.0f, 40.0f, "%", 0));
        addParam(floatParam("hiss", "Hiss", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(boolParam("rest", "Restore", false));
        addParam(logParam("speed", "Speed", 25.0f, 200.0f, 100.0f, "%", 0));
        addParam(boolParam("rev", "Reverse", false));
        addParam(floatParam("smear", "Smear", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("wow", "Wow", 0.0f, 100.0f, 10.0f, "%", 0));
        addParam(logParam("wowr", "Wow Rate", 0.05f, 5.0f, 0.6f, "Hz", 2));
        addParam(floatParam("flut", "Flutter", 0.0f, 100.0f, 5.0f, "%", 0));
        addParam(logParam("flutr", "Flutter Rate", 2.0f, 25.0f, 7.0f, "Hz", 1));
        addParam(floatParam("tone", "Tone", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(peacock::vizParam("vpos", "Viz Pos"));
        addParam(peacock::vizParam("vwear", "Viz Wear"));
        addParam(peacock::vizParam("vdrop1", "Viz Drop 1"));
        addParam(peacock::vizParam("vdrop2", "Viz Drop 2"));
        addParam(peacock::vizParam("vdrop3", "Viz Drop 3"));
        addParam(peacock::vizParam("vdrop4", "Viz Drop 4"));
        addParam(peacock::vizParam("vdrop5", "Viz Drop 5"));
        addParam(peacock::vizParam("vdrop6", "Viz Drop 6"));
        addParam(peacock::vizParam("vin", "Viz Input"));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Relic: parameter count mismatch");
        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = sampleRate;
        int64_t capacity = 1 << 16;
        while ((double)capacity < sampleRate * (kMaxLoopSeconds + 1.0) && capacity < kMaxTapeCells) capacity <<= 1;
        tape_.prepare(capacity);
        maxLoop_ = std::fmin(kMaxLoopSeconds * sampleRate, (double)capacity - 0.5 * sampleRate);

        apTotal_ = (int)std::lround(kApTotalMs * 0.001 * sampleRate);
        for (int c = 0; c < 2; ++c)
        {
            const int first = (int)std::lround(kApMs[c][0] * 0.001 * sampleRate);
            ap_[c][0].prepare(first);
            ap_[c][1].prepare(apTotal_ - first);
        }
        minLoop_ = std::fmax(kMinLoopSeconds * sampleRate, (double)apTotal_ + 64.0);

        loop_.prepare(sampleRate);
        loop_.snap(targetLoop(120.0, 4, 4));
        Lprev_ = loop_.current();
        spots_.prepare(sampleRate);
        capture_.prepare(sampleRate);
        reverse_.prepare(sampleRate);
        wobble_.prepare(sampleRate, 0x5EED1u);

        mix_.setTime(20.0f, sampleRate);        mix_.snap(get(kMix) * 0.01f);
        gain_.setTime(20.0f, sampleRate);       gain_.snap(dbToGain(get(kOut)));
        level_.setTime(20.0f, sampleRate);      level_.snap(dbToGain(get(kLevel)));
        keep_.setTime(30.0f, sampleRate);       keep_.snap(keepTarget());
        rec_.setTime(30.0f, sampleRate);        rec_.snap(recTarget());
        smear_.setTime(80.0f, sampleRate);      smear_.snap(get(kSmear) * 0.01f);
        wowAmt_.setTime(200.0f, sampleRate);    wowAmt_.snap(get(kWow) * 0.01f * kWowPeak);
        flutAmt_.setTime(200.0f, sampleRate);   flutAmt_.snap(get(kFlutter) * 0.01f * kFlutPeak);
        sat_.setTime(40.0f, sampleRate);        sat_.snap(effective(kSaturation));
        hissGain_.setTime(60.0f, sampleRate);   hissGain_.snap(0.0f);
        dark_ = effective(kDarken);
        aDark_ = onePole(20000.0f * std::exp2(-3.5f * dark_));
        aDark_ += (1.0f - aDark_) * (1.0f - std::fmin(1.0f, dark_ * 8.0f));
        drive_ = 1.0f + 1.5f * sat_.target();
        invDrive_ = 1.0f / drive_;
        tone_ = get(kTone) * 0.01f;
        toneLpA_ = 1.0f;
        toneHpA_ = 0.0f;
        speed1_ = speed2_ = get(kSpeed) * 0.01;
        speedC_ = 1.0 - std::exp(-1.0 / (0.09 * sampleRate));
        for (int c = 0; c < 2; ++c)
            for (int k = 0; k < 2; ++k) aaf_[c][k].setSampleRate(sampleRate);
        aafSpeed_ = -1.0f;

        // Loop DC blocker at 1 Hz: a 30 Hz kick loses 0.005 dB a pass, so a held loop keeps its
        // low end for an hour. The input's own blocker (5 Hz) keeps DC off the tape.
        loopDcR_ = 1.0f - 2.0f * relic::kPi * 1.0f / (float)sampleRate;
        inDcR_ = 1.0f - 2.0f * relic::kPi * 5.0f / (float)sampleRate;
        hissLpA_ = onePole(7000.0f);
        satEnvA_ = 1.0f - std::exp(-1.0f / (0.03f * (float)sampleRate));
        duckLen_ = (int)(0.01 * sampleRate);
        inRampLen_ = (int)(0.01 * sampleRate);

        vizPos_.prepare(sampleRate, 0.0f);
        vizWear_.prepare(sampleRate, 0.0f);
        for (peacock::VizValue& v : vizDrop_) v.prepare(sampleRate, 0.0f);
        vizInput_.prepare(sampleRate, 300.0f);
        clearDspState();
    }

    // Called on resume and after a program change or state load. The clear itself runs in
    // process() behind a 10 ms fade of the wet signal, so a program change never clicks.
    void reset() override
    {
        for (int b : {kDice, kCapture, kRestore})
            if (getNormalised(b) >= 0.5f) setNormalised(b, 0.0f);   // a recalled On is not a press
        clearRequested_.store(true, std::memory_order_release);
        vizPos_.reset();
        vizWear_.reset();
        for (peacock::VizValue& v : vizDrop_) v.reset();
        vizInput_.reset();
    }

    // The MPC shows value text without the unit label, so the unit goes into the text.
    bool formatValue(int index, float plainValue, std::string& out) override
    {
        return peacock::valueWithUnit(param(index), plainValue, out);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        takeDice();
        takeButtons();
        frames_ += (uint32_t)ctx.numFrames;
        const int n = ctx.numFrames;
        const float* inL = ctx.inputs[0];
        const float* inR = ctx.numInputs > 1 ? ctx.inputs[1] : ctx.inputs[0];
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];

        if (clearRequested_.exchange(false, std::memory_order_acq_rel) && duckLeft_ == 0) duckLeft_ = duckLen_;

        // ----- per block: parameters ----------------------------------------------------------
        const int mode = clampIndex(getInt(kRecord), 3);
        if (mode != lastMode_)
        {
            if (mode == kCaptureMode) capture_.arm();
            else capture_.cancel();
            lastMode_ = mode;
        }
        loop_.setTarget(targetLoop(ctx.transport.bpm, ctx.transport.timeSigNumerator, ctx.transport.timeSigDenominator));
        const double speedTarget = (double)get(kSpeed) * 0.01;

        mix_.setTarget(get(kMix) * 0.01f);
        gain_.setTarget(dbToGain(get(kOut)));
        level_.setTarget(dbToGain(get(kLevel)));
        keep_.setTarget(keepTarget());
        rec_.setTarget(recTarget());
        smear_.setTarget(get(kSmear) * 0.01f);
        wowAmt_.setTarget(get(kWow) * 0.01f * kWowPeak);
        flutAmt_.setTarget(get(kFlutter) * 0.01f * kFlutPeak);
        sat_.setTarget(effective(kSaturation));
        wobble_.setRates(get(kWowRate), get(kFlutRate));
        spots_.advance(n);
        reverse_.setWanted(getBool(kReverse), phi_, loop_.current());

        // Darken: the per-pass low pass, 20 kHz x 2^(-3.5 x Wear x Darken), and an exact wire as
        // the amount reaches 0 (a one-pole at 20 kHz would still take 0.5 dB off 10 kHz a pass).
        const float darkTarget = effective(kDarken);
        dark_ += (darkTarget - dark_) * (1.0f - std::exp(-(float)n / (0.03f * (float)sr_)));
        float aDark = onePole(20000.0f * std::exp2(-3.5f * dark_));
        aDark += (1.0f - aDark) * (1.0f - std::fmin(1.0f, dark_ * 8.0f));
        // The coefficient and the drive ramp across the block (a step would put a corner on the
        // tape, replayed on every pass).
        const float aDarkStep = (aDark - aDark_) / (float)n;
        const float driveEnd = 1.0f + 1.5f * sat_.target();
        const float driveStep = (driveEnd - drive_) / (float)n, invDriveStep = (1.0f / driveEnd - invDrive_) / (float)n;
        const bool satOn = sat_.target() > 0.0f || sat_.isSmoothing();
        if (!satOn) satPre_ = satPost_ = 0.0f;

        // Smear's allpasses run only while Smear is (or was lately) above 0. Switched on, their
        // lines are filled from the tape as if they had run at gain 0 all along; switched off
        // once their gain has been exactly 0 for longer than they are long, when they are a pure
        // delay that the read takes back. Either way the loop's signal does not move.
        if (!apOn_ && (smear_.target() > 0.0f || smear_.isSmoothing())) startAllpasses();
        else if (apOn_ && smear_.target() == 0.0f && !smear_.isSmoothing() && apIdleCells_ > apTotal_ + 4) apOn_ = false;

        // Hiss: Wear x Hiss, from -49 dBFS RMS on fresh tape to -35 dBFS at full age (both at 100 %).
        hissGain_.setTarget(effective(kHiss) * (0.0035f + 0.014f * age_) * (1.0f / 0.32f));

        // The input's anti-alias filter: at speed v the tape samples the input at v x sr, so
        // the input is band-limited to 0.42 v sr (two 12 dB/oct sections) below unit speed.
        // It fades in and out over 5 ms (switched, it would step between the filtered and the
        // plain input); switched on, it starts from rest and is heard once it has settled.
        const float aafSpeed = (float)std::fmin(1.0, speed2_);
        if (std::fabs(aafSpeed - aafSpeed_) > 0.002f)
        {
            aafSpeed_ = aafSpeed;
            for (int c = 0; c < 2; ++c)
                for (int k = 0; k < 2; ++k) aaf_[c][k].set(0.42f * aafSpeed * (float)sr_, 0.296f);
        }
        const bool aafWant = aafSpeed_ < 0.98f;
        if (aafWant && !aafRun_)
        {
            aafRun_ = true;
            for (int c = 0; c < 2; ++c)
                for (int k = 0; k < 2; ++k) aaf_[c][k].reset();
        }
        const float aafStep = (aafWant ? 1.0f : -1.0f) / (0.005f * (float)sr_);

        // Tone (Cryo's): one-pole low pass 20 kHz down to 1.2 kHz, or high pass up to 1 kHz,
        // on the playback only; exactly transparent at 0. The low pass blends into a wire near 0
        // (20 kHz is not one), and both coefficients ramp across the block: a coefficient that
        // steps puts a corner in the output.
        const float toneTarget = get(kTone) * 0.01f;
        tone_ += (toneTarget - tone_) * (1.0f - std::exp(-(float)n / (0.03f * (float)sr_)));
        float toneLpA = 1.0f, toneHpA = 0.0f;
        if (tone_ < 0.0f)
        {
            toneLpA = onePole(20000.0f * std::pow(1200.0f / 20000.0f, -tone_));
            toneLpA += (1.0f - toneLpA) * (1.0f - std::fmin(1.0f, -tone_ * 8.0f));
        }
        else if (tone_ > 0.0f) toneHpA = onePole(1000.0f * tone_ * tone_);
        const float invN = 1.0f / (float)n;
        const float toneLpStep = (toneLpA - toneLpA_) * invN, toneHpStep = (toneHpA - toneHpA_) * invN;

        float inPeak = 0.0f;

        // ----- per sample ---------------------------------------------------------------------
        for (int i = 0; i < n; ++i)
        {
            const float dryL = inL[i], dryR = inR[i];   // read before writing (in place)
            const float mix = mix_.process();
            const float gain = gain_.process();
            const float lvl = level_.process();
            const float keepMode = keep_.process();
            const float recMode = rec_.process();
            const float apG = kSmearGain * smear_.process();
            const float wowA = wowAmt_.process();
            const float flutA = flutAmt_.process();
            const float satA = sat_.process();
            aDark_ += aDarkStep;
            drive_ += driveStep;
            invDrive_ += invDriveStep;
            const float aDark = aDark_, drive = drive_, invDrive = invDrive_;
            const float hissG = hissGain_.process();

            // The input onto the tape: level, DC blocked, band-limited below unit speed, kept
            // four samples deep for the record head's Hermite (one sample late).
            float x[2] = {dryL * lvl, dryR * lvl};
            if (inRampLeft_ > 0)
            {
                const float r = relic::smooth((float)(inRampLen_ - inRampLeft_ + 1) / (float)inRampLen_);
                x[0] *= r;
                x[1] *= r;
                --inRampLeft_;
            }
            if (aafRun_) aafMix_ = std::fmin(1.0f, std::fmax(0.0f, aafMix_ + aafStep));
            for (int c = 0; c < 2; ++c)
            {
                float y = x[c] - inDcX_[c] + inDcR_ * inDcY_[c];
                inDcX_[c] = x[c];
                inDcY_[c] = y;
                if (aafRun_)
                {
                    const float f = aaf_[c][1].process(aaf_[c][0].process(y, SVF::Mode::Lowpass), SVF::Mode::Lowpass);
                    y += aafMix_ * (f - y);
                }
                float* h = hist_[c];
                h[0] = h[1]; h[1] = h[2]; h[2] = h[3]; h[3] = y;
                x[c] = y;
            }
            const float peak = std::fmax(std::fabs(x[0]), std::fabs(x[1]));
            inPeak = std::fmax(inPeak, peak);
            capture_.listen(peak, kCaptureThreshold);
            const float cb = capture_.advance();
            const float keep = keepMode * (1.0f - cb);
            const float rec = recMode + (1.0f - recMode) * cb;

            // The transport.
            speed1_ += speedC_ * (speedTarget - speed1_);
            speed2_ += speedC_ * (speed1_ - speed2_);
            const double v = speed2_ * (1.0 + (double)wobble_.next(wowA, flutA));
            const double phiPrev = phi_;
            phi_ += v;
            float oldW, newW;
            const double L = loop_.next(oldW, newW);
            const bool jumping = oldW > 0.0f;
            const double invL = 1.0 / L;
            // The loop's own read: one loop back, less the allpasses' delay while they run. On a
            // whole cell (the loop length lands on one) it reads the cell itself, not a Hermite.
            // While the length glides, each cell takes the length at the instant the tape passed
            // it (between the last sample's and this one's): a sample that writes no cell, or
            // two, would otherwise jolt the read and fill the loop with fine grit.
            const double apDelay = apOn_ ? (double)apTotal_ : 0.0;
            const double back = L - apDelay, backOld = loop_.from - apDelay;
            const double backPrev = jumping ? back : Lprev_ - apDelay;   // a jump crossfades instead
            Lprev_ = L;
            const int64_t backCells = (int64_t)back;
            const bool whole = !jumping && (double)backCells == back && backPrev == back;

            // The record head: every cell the tape moved past it this sample.
            const int64_t last = relic::floorI(phi_);
            while (nextCell_ <= last)
            {
                const int64_t c = nextCell_++;
                const float t = (float)(((double)c - phiPrev) / v);
                float src[2];
                if (whole) tape_.read(c - backCells, src);
                else
                {
                    tape_.read((double)c - (backPrev + (double)t * (back - backPrev)), src);
                    if (jumping)
                    {
                        float o[2];
                        tape_.read((double)c - backOld, o);
                        src[0] = newW * src[0] + oldW * o[0];
                        src[1] = newW * src[1] + oldW * o[1];
                    }
                }
                const float g = spots_.gain(cellPhase_);
                float y[2], pre = 0.0f, post = 0.0f;
                for (int ch = 0; ch < 2; ++ch)
                {
                    const float s = apOn_ ? ap_[ch][1].process(ap_[ch][0].process(src[ch], apG), apG) : src[ch];
                    float w = keep * s + rec * relic::hermite(hist_[ch], t);
                    if (satOn)
                    {
                        const float d = w + satA * (relic::tapeSat(w * drive) * invDrive - w);
                        pre += w * w;
                        post += d * d;
                        w = d;
                    }
                    y[ch] = w;
                }
                // The saturation's makeup: what the curve took off the peaks (30 ms of energy
                // before and after it, both channels) goes back on, so the loop keeps its level
                // and the next pass drives the curve as hard again: the saturation compounds.
                if (satOn)
                {
                    satPre_ += satEnvA_ * (pre - satPre_);
                    satPost_ += satEnvA_ * (post - satPost_);
                    const float makeup = std::fmin(2.0f, std::sqrt((satPre_ + 1.0e-10f) / (satPost_ + 1.0e-10f)));
                    y[0] *= makeup;
                    y[1] *= makeup;
                }
                for (int ch = 0; ch < 2; ++ch)
                {
                    // The darkening comes last, so it also dulls what the curve just added.
                    lp_[ch] += aDark * (y[ch] - lp_[ch]);
                    y[ch] = lp_[ch];
                    const float blocked = y[ch] - dcX_[ch] + loopDcR_ * dcY_[ch];
                    dcX_[ch] = y[ch];
                    dcY_[ch] = blocked;
                    y[ch] = relic::kneeClip(blocked * g);
                }
                if (apOn_ && apG == 0.0f) ++apIdleCells_;
                else apIdleCells_ = 0;
                tape_.put(c, y[0], y[1]);
                capture_.onCell(L);
                cellPhase_ += invL;
                if (cellPhase_ >= 1.0)
                {
                    cellPhase_ -= 1.0;
                    onPass(L);
                }
            }

            // The play head.
            float wet[2];
            tape_.read(phi_ - L + 1.0, wet);   // the record head writes the input one sample late
            if (jumping)
            {
                float o[2];
                tape_.read(phi_ - loop_.from + 1.0, o);
                wet[0] = newW * wet[0] + oldW * o[0];
                wet[1] = newW * wet[1] + oldW * o[1];
            }
            reverse_.process(tape_, phi_, L, wet);

            // Hiss: one draw gives both channels 16 bits of noise each; a one-pole at 7 kHz
            // softens it (white noise has no DC to take off).
            float noise[2] = {0.0f, 0.0f};
            if (hissG > 0.0f)
            {
                const uint32_t r = relic::nextRandom(rng_);
                noise[0] = (float)(int16_t)(r & 0xFFFFu) * (hissG * hissUnder_ / 32768.0f);
                noise[1] = (float)(int16_t)(r >> 16) * (hissG * hissUnder_ / 32768.0f);
            }
            toneLpA_ += toneLpStep;
            toneHpA_ += toneHpStep;
            for (int c = 0; c < 2; ++c)
            {
                toneLp_[c] += toneLpA_ * (wet[c] - toneLp_[c]);
                float y = toneLp_[c];
                toneHp_[c] += toneHpA_ * (y - toneHp_[c]);
                y -= toneHp_[c];
                hissLp_[c] += hissLpA_ * (noise[c] - hissLp_[c]);
                wet[c] = y + hissLp_[c];
            }

            if (duckLeft_ > 0)
            {
                const float duck = relic::smooth((float)(duckLeft_ - 1) / (float)duckLen_);
                wet[0] *= duck;
                wet[1] *= duck;
                if (--duckLeft_ == 0) clearDspState();
            }

            outL[i] = (dryL + (wet[0] - dryL) * mix) * gain;
            outR[i] = (dryR + (wet[1] - dryR) * mix) * gain;
        }
        if (aafRun_ && !aafWant && aafMix_ <= 0.0f) aafRun_ = false;
        for (int c = 0; c < 2; ++c)
        {
            if (std::fabs(lp_[c]) < 1.0e-20f) lp_[c] = 0.0f;
            if (std::fabs(toneLp_[c]) < 1.0e-20f) toneLp_[c] = 0.0f;
            if (std::fabs(toneHp_[c]) < 1.0e-20f) toneHp_[c] = 0.0f;
        }

        // ----- per block: the hiss under the play head, the visualiser ---------------------------
        double headPhase = cellPhase_;
        if (reverse_.on && reverse_.mix > 0.5f)
        {
            headPhase += (reverse_.position(phi_) - phi_) / loop_.current();
            headPhase -= std::floor(headPhase);
        }
        hissUnder_ = spots_.gain(headPhase);   // no oxide, no hiss
        vizPos_.update(*this, kVizPos, (float)headPhase, n);
        vizWear_.update(*this, kVizWear, age_, n);
        for (int k = 0; k < kNumVizDrops; ++k)
        {
            const relic::Spots::Spot& s = spots_.s[k];
            const bool shown = k < spots_.n && s.fade > 0.3f;
            vizDrop_[k].update(*this, kVizDrop1 + k, shown ? (1.0f + 31.0f * s.at) / 32.0f : 0.0f, n);
        }
        vizInput_.update(*this, kVizInput, peacock::levelToUnit(inPeak), n);
        dice_.publish(n, (float)sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Relic";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'r', 'L', 'c');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.tailSamples = 0;   // unknown: a held loop plays for ever
        return info;
    }

    static int clampIndex(int i, int n) { return i < 0 ? 0 : (i >= n ? n - 1 : i); }

    // A parameter of the wear, scaled by the Wear macro (0..1).
    float effective(int part) const { return get(kWear) * get(part) * 1.0e-4f; }

    float keepTarget() const
    {
        const float fade = dbToGain(-kFadeDbPerPass * get(kFade) * 0.01f);
        return (getInt(kRecord) == kAlways ? get(kFeedback) * 0.01f : 1.0f) * fade;
    }
    float recTarget() const { return getInt(kRecord) == kAlways ? 1.0f : 0.0f; }

    // The loop length in cells for the current parameters and tempo, a whole number of cells.
    double targetLoop(double bpm, int sigNum, int sigDen) const
    {
        double secs;
        if (getBool(kSync))
        {
            const int k = clampIndex(getInt(kLength), kNumLengths);
            double beats;
            if (k < kLen1Bar) beats = kLenNotes[k];
            else
            {
                const double barBeats = (sigNum > 0 && sigDen > 0) ? (double)sigNum * 4.0 / (double)sigDen : 4.0;
                beats = (double)kLenBars[k - kLen1Bar] * std::fmin(16.0, std::fmax(1.0, barBeats));
            }
            secs = (double)beatsToSeconds((float)beats, bpm);
        }
        else secs = (double)get(kTime);
        const double cells = std::floor(secs * sr_ + 0.5);
        return cells < minLoop_ ? std::ceil(minLoop_) : (cells > maxLoop_ ? std::floor(maxLoop_) : cells);
    }

    float onePole(float hz) const
    {
        const float a = 1.0f - std::exp(-2.0f * relic::kPi * hz / (float)sr_);
        return a > 1.0f ? 1.0f : a;
    }

    // One pass of the loop is done: the tape ages at Wear's rate, and now and then a new spot
    // of oxide flakes off (more often on older tape).
    void onPass(double loopCells)
    {
        const float wear = get(kWear) * 0.01f;
        age_ += (1.0f - age_) * 0.04f * wear;
        const float drop = effective(kDropouts);
        if (drop <= 0.0f || spots_.n >= relic::Spots::kMax) return;
        if (relic::random01(rng_) >= drop * (0.3f + 0.7f * age_)) return;
        const float at = relic::random01(rng_);
        const float widthCells = (0.012f + 0.05f * relic::random01(rng_)) * (float)sr_;
        const float half = std::fmin(0.1f, 0.5f * widthCells / (float)loopCells);
        const float depth = std::fmin(0.85f, 0.15f + 0.55f * relic::random01(rng_) * std::sqrt(drop));
        spots_.add(at, half, depth);
    }

    // Capture and Restore are presses: the plugin sets them back to Off and tells the host.
    void takeButtons()
    {
        if (getNormalised(kCapture) >= 0.5f)
        {
            setNormalised(kCapture, 0.0f);
            dice_.mark(kCapture);
            capture_.arm();
        }
        if (getNormalised(kRestore) >= 0.5f)
        {
            setNormalised(kRestore, 0.0f);
            dice_.mark(kRestore);
            restore();
        }
    }

    // Fills the allpasses' lines with what they would hold had they run at gain 0 all along,
    // so switching them into the loop changes nothing until Smear moves their gain.
    void startAllpasses()
    {
        const int64_t back = (int64_t)std::llround(loop_.current()) - apTotal_;
        for (int ch = 0; ch < 2; ++ch)
        {
            relic::Allpass& a = ap_[ch][0];
            relic::Allpass& b = ap_[ch][1];
            float v[2];
            for (int k = 1; k <= a.delay; ++k)
            {
                tape_.read(nextCell_ - k - back, v);
                a.prime(k, v[ch]);
            }
            for (int k = 1; k <= b.delay; ++k)
            {
                tape_.read(nextCell_ - k - a.delay - back, v);
                b.prime(k, v[ch]);
            }
        }
        apOn_ = true;
        apIdleCells_ = 0;
    }

    void restore()
    {
        spots_.restore();
        age_ = 0.0f;
    }

    // Empties the tape (free: positions before the next cell read as silence) and every memory
    // of the loop's path; the input fades in over 10 ms so the first cells written start from
    // silence. A Capture mode arms again. Audio thread.
    void clearDspState()
    {
        tape_.clear(nextCell_);
        for (int c = 0; c < 2; ++c)
        {
            ap_[c][0].reset();
            ap_[c][1].reset();
            lp_[c] = dcX_[c] = dcY_[c] = 0.0f;
            for (float& h : hist_[c]) h = 0.0f;
            toneLp_[c] = toneHp_[c] = 0.0f;
        }
        satPre_ = satPost_ = 0.0f;
        spots_.reset();
        age_ = 0.0f;
        capture_.reset();
        if (getInt(kRecord) == kCaptureMode) capture_.arm();
        lastMode_ = getInt(kRecord);
        reverse_.reset();
        inRampLeft_ = inRampLen_;
    }

    // Programs: keyed overrides of the defaults, so a row lists only what differs from Init and
    // cannot be the wrong length. A program covers every parameter before the Viz values.
    void addPrograms()
    {
        auto program = [this](const char* name, std::initializer_list<std::pair<int, float>> overrides) {
            std::vector<float> values((size_t)numParams());
            for (int i = 0; i < numParams(); ++i) values[(size_t)i] = param(i).def;
            for (const auto& o : overrides) values[(size_t)o.first] = o.second;
            values.resize(kVizPos);
            addProgram(name, std::move(values));
        };
        program("Init", {});

        // ECHO: a tape echo whose repeats wear as they go round.
        program("ECHO Worn Quarter", {{kMix, 35}, {kLength, kLen4}, {kFeedback, 45}, {kWear, 35}, {kDarken, 60},
                                      {kHiss, 20}, {kWow, 15}});
        program("ECHO Eighth Tape", {{kMix, 30}, {kLength, kLen8}, {kFeedback, 40}, {kWear, 30}, {kDarken, 55},
                                     {kDropouts, 10}, {kSaturation, 30}, {kFlutter, 15}});
        program("ECHO Half Bar Haze", {{kMix, 35}, {kLength, kLen2}, {kFeedback, 55}, {kWear, 45}, {kDarken, 70},
                                       {kSmear, 25}, {kTone, -20}});
        program("ECHO Drifting Space", {{kMix, 35}, {kSync, 0}, {kTime, 0.42f}, {kFeedback, 60}, {kWear, 40},
                                        {kSaturation, 55}, {kWow, 25}, {kWowRate, 0.8f}, {kFlutter, 20}});
        program("ECHO Slow Wobble", {{kMix, 35}, {kLength, kLen4}, {kFeedback, 50}, {kWow, 45}, {kWowRate, 0.35f},
                                     {kDropouts, 15}});
        program("ECHO Dark Dub", {{kOut, -2.5f}, {kMix, 35}, {kLength, kLen4}, {kFeedback, 70}, {kWear, 50}, {kDarken, 85},
                                  {kSaturation, 50}, {kTone, -35}});
        program("ECHO Sixteenth Grit", {{kMix, 30}, {kLength, kLen16}, {kFeedback, 55}, {kWear, 50}, {kSaturation, 70},
                                        {kHiss, 15}, {kTone, -10}});
        program("ECHO Dotted Drift", {{kMix, 35}, {kSync, 0}, {kTime, 0.75f}, {kFeedback, 45}, {kWear, 30},
                                      {kWow, 20}, {kWowRate, 0.45f}});

        // LOOP: a phrase kept and played back, overdubbed or captured, wearing gently.
        program("LOOP One Bar Keeper", {{kOut, -2.5f}, {kFeedback, 85}, {kWear, 15}, {kDarken, 35}, {kSaturation, 25}});
        program("LOOP Two Bar Layers", {{kLength, kLen2Bars}, {kFeedback, 90}, {kWear, 20}, {kDarken, 40}});
        program("LOOP Captured Phrase", {{kMix, 60}, {kRecord, kCaptureMode}, {kWear, 20}});
        program("LOOP Captured Two Bars", {{kOut, 2.0f}, {kMix, 55}, {kRecord, kCaptureMode}, {kLength, kLen2Bars}, {kWear, 30},
                                           {kDarken, 60}, {kWow, 15}});
        program("LOOP Overdub Haze", {{kOut, -2.5f}, {kFeedback, 92}, {kWear, 30}, {kSmear, 30}, {kTone, -10}});
        program("LOOP Half Bar Cycle", {{kOut, -4.0f}, {kMix, 45}, {kLength, kLen2}, {kFeedback, 88}, {kWear, 25}, {kWow, 15}});
        program("LOOP Free Three Seconds", {{kSync, 0}, {kTime, 3.0f}, {kFeedback, 85}, {kWear, 20}, {kFlutter, 10}});
        program("LOOP Four Bar Bed", {{kOut, 2.0f}, {kMix, 45}, {kLength, kLen4Bars}, {kFeedback, 80}, {kWear, 25}, {kDarken, 60},
                                      {kSmear, 15}});

        // DECAY: one loop kept and left to fall apart, pass by pass.
        program("DECAY Disintegration", {{kOut, 2.0f}, {kMix, 60}, {kRecord, kCaptureMode}, {kLength, kLen2Bars}, {kFade, 8}, {kWear, 70},
                                         {kDarken, 55}, {kDropouts, 60}, {kSaturation, 45}, {kHiss, 35}, {kWow, 15}});
        program("DECAY Slow Erosion", {{kMix, 55}, {kRecord, kCaptureMode}, {kWear, 40}, {kDarken, 70},
                                       {kDropouts, 40}, {kSaturation, 30}});
        program("DECAY Dropout Garden", {{kOut, -4.0f}, {kMix, 55}, {kFeedback, 95}, {kWear, 80}, {kDarken, 30}, {kDropouts, 90},
                                         {kSaturation, 20}, {kHiss, 20}});
        program("DECAY Saturated Memory", {{kOut, -6.0f}, {kMix, 55}, {kFeedback, 90}, {kLevel, 3}, {kWear, 60}, {kDarken, 40},
                                           {kDropouts, 20}, {kSaturation, 85}});
        program("DECAY Dulling Repeats", {{kOut, -3.5f}, {kMix, 55}, {kFeedback, 93}, {kWear, 70}, {kDarken, 100}, {kDropouts, 10},
                                          {kSaturation, 20}, {kHiss, 15}});
        program("DECAY Fading Bars", {{kMix, 55}, {kLength, kLen2Bars}, {kFeedback, 100}, {kFade, 50}, {kWear, 40},
                                      {kDarken, 60}});
        program("DECAY Rust Loop", {{kMix, 55}, {kRecord, kCaptureMode}, {kWear, 85}, {kDarken, 70}, {kDropouts, 70},
                                    {kHiss, 60}, {kTone, -20}});
        program("DECAY Smeared Ruin", {{kMix, 55}, {kFeedback, 92}, {kWear, 60}, {kDarken, 65}, {kDropouts, 35},
                                       {kSmear, 50}, {kWow, 20}});

        // GHOST: what is left of a sound, far away: diffused, dark, quiet in the highs.
        program("GHOST Far Room", {{kMix, 40}, {kFeedback, 85}, {kWear, 45}, {kDarken, 80}, {kSmear, 80}});
        program("GHOST Whisper Loop", {{kOut, -5.0f}, {kMix, 50}, {kLevel, 3}, {kFeedback, 88}, {kWear, 60}, {kDarken, 90},
                                       {kHiss, 70}, {kTone, -40}});
        program("GHOST Half Speed Shade", {{kMix, 45}, {kSpeed, 50}, {kFeedback, 80}, {kWear, 55}, {kDarken, 70},
                                           {kSmear, 40}, {kTone, -20}});
        program("GHOST Memory Pad", {{kMix, 55}, {kRecord, kCaptureMode}, {kWear, 50}, {kDarken, 70}, {kSmear, 70},
                                     {kWow, 25}, {kWowRate, 0.3f}});
        program("GHOST Vapour Trail", {{kMix, 45}, {kFeedback, 90}, {kWear, 40}, {kDarken, 60}, {kSmear, 90},
                                       {kWow, 30}, {kWowRate, 0.2f}, {kTone, -30}});
        program("GHOST Distant Choir", {{kMix, 45}, {kLength, kLen2Bars}, {kSpeed, 75}, {kFeedback, 85}, {kWear, 50},
                                        {kDarken, 75}, {kSmear, 60}, {kWow, 20}});
        program("GHOST Backward Breath", {{kMix, 45}, {kReverse, 1}, {kFeedback, 80}, {kWear, 45}, {kDarken, 75},
                                          {kSmear, 50}, {kTone, -15}});
        program("GHOST Snowed Under", {{kOut, -5.0f}, {kMix, 50}, {kLength, kLen2}, {kFeedback, 90}, {kWear, 65}, {kDarken, 85},
                                       {kHiss, 85}, {kSmear, 35}});

        // CASSETTE: a worn tape deck: wow, flutter, saturation and hiss.
        program("CASSETTE Warped Tape", {{kMix, 40}, {kLength, kLen4}, {kFeedback, 40}, {kWear, 50}, {kSaturation, 50},
                                         {kHiss, 40}, {kWow, 55}, {kWowRate, 0.5f}, {kFlutter, 25}});
        program("CASSETTE Seasick", {{kMix, 50}, {kLength, kLen2}, {kFeedback, 60}, {kWear, 35}, {kWow, 90},
                                     {kWowRate, 0.3f}, {kFlutter, 20}});
        program("CASSETTE Chewed Tape", {{kMix, 45}, {kFeedback, 70}, {kWear, 70}, {kDropouts, 80}, {kWow, 40},
                                         {kFlutter, 40}, {kFlutRate, 9.0f}});
        program("CASSETTE Dusty Deck", {{kMix, 40}, {kLength, kLen4}, {kFeedback, 50}, {kWear, 60}, {kDarken, 70},
                                        {kHiss, 70}, {kWow, 20}});
        program("CASSETTE Pocket Deck", {{kMix, 45}, {kLength, kLen2}, {kFeedback, 45}, {kWear, 40}, {kSaturation, 45},
                                     {kWow, 30}, {kWowRate, 0.9f}, {kFlutter, 50}, {kFlutRate, 11.0f}});
        program("CASSETTE Sunbleached", {{kMix, 45}, {kFeedback, 75}, {kWear, 55}, {kDarken, 60}, {kSaturation, 60},
                                         {kWow, 35}, {kTone, -15}});
        program("CASSETTE Third Dub", {{kOut, -1.5f}, {kMix, 50}, {kFeedback, 80}, {kLevel, 3}, {kWear, 75}, {kDarken, 70},
                                       {kSaturation, 70}, {kHiss, 50}, {kWow, 20}});
        program("CASSETTE Wobble Keys", {{kMix, 50}, {kLength, kLen2}, {kFeedback, 30}, {kWear, 30}, {kWow, 70},
                                         {kWowRate, 1.2f}, {kFlutter, 15}});

        // DYING: the machine winding down: slow, wavering, losing the signal.
        program("DYING Running Down", {{kMix, 55}, {kSpeed, 60}, {kFeedback, 85}, {kWear, 60}, {kDarken, 60},
                                       {kDropouts, 40}, {kWow, 50}, {kWowRate, 0.4f}});
        program("DYING Last Pass", {{kOut, 2.0f}, {kMix, 60}, {kRecord, kCaptureMode}, {kFade, 70}, {kWear, 80}, {kDarken, 75},
                                    {kDropouts, 50}, {kHiss, 40}});
        program("DYING Quarter Speed", {{kOut, 3.0f}, {kMix, 50}, {kLength, kLen2}, {kSpeed, 25}, {kFeedback, 75}, {kWear, 50},
                                        {kDarken, 50}, {kWow, 30}});
        program("DYING Failing Motor", {{kMix, 50}, {kSpeed, 85}, {kFeedback, 80}, {kWear, 50}, {kWow, 100},
                                        {kWowRate, 0.15f}, {kFlutter, 60}, {kFlutRate, 5.0f}});
        program("DYING Burnt Capstan", {{kMix, 50}, {kFeedback, 80}, {kWear, 65}, {kSaturation, 80}, {kFlutter, 80},
                                        {kFlutRate, 16.0f}, {kWow, 25}});
        program("DYING Deep Sleep", {{kMix, 55}, {kLength, kLen2}, {kSpeed, 35}, {kFeedback, 85}, {kWear, 60},
                                     {kDarken, 80}, {kSmear, 50}, {kWow, 35}, {kWowRate, 0.2f}});
        program("DYING Flaking Away", {{kOut, -3.0f}, {kMix, 55}, {kFeedback, 95}, {kFade, 30}, {kWear, 100}, {kDarken, 50},
                                       {kDropouts, 100}, {kSaturation, 30}, {kHiss, 40}});
        program("DYING Melting Bar", {{kMix, 55}, {kSpeed, 70}, {kFeedback, 90}, {kWear, 55}, {kDarken, 65},
                                      {kWow, 70}, {kWowRate, 0.2f}, {kSmear, 20}});

        // REVERSE: the play head reads every loop backwards.
        program("REVERSE Backwards Bar", {{kMix, 45}, {kReverse, 1}, {kWear, 30}});
        program("REVERSE Inverted Haze", {{kMix, 45}, {kReverse, 1}, {kFeedback, 75}, {kWear, 40}, {kDarken, 70},
                                          {kSmear, 60}});
        program("REVERSE Half Bar Swell", {{kMix, 45}, {kReverse, 1}, {kLength, kLen2}, {kFeedback, 70}, {kWear, 35},
                                           {kSmear, 25}, {kTone, -15}});
        program("REVERSE Slow Rewind", {{kMix, 50}, {kReverse, 1}, {kLength, kLen2}, {kSpeed, 50}, {kFeedback, 70},
                                        {kWear, 45}, {kWow, 30}});
        program("REVERSE Captured Retro", {{kOut, 1.5f}, {kMix, 55}, {kReverse, 1}, {kRecord, kCaptureMode}, {kWear, 35},
                                           {kDarken, 60}, {kDropouts, 40}});
        program("REVERSE Worn Rewind", {{kOut, -1.0f}, {kMix, 50}, {kReverse, 1}, {kFeedback, 85}, {kWear, 75}, {kDarken, 60},
                                        {kDropouts, 60}, {kSaturation, 50}, {kHiss, 45}});
        program("REVERSE Two Bar Mirror", {{kMix, 45}, {kReverse, 1}, {kLength, kLen2Bars}, {kFeedback, 65},
                                           {kWear, 30}, {kWow, 20}});
        program("REVERSE Ghost Reverse", {{kMix, 45}, {kReverse, 1}, {kFeedback, 85}, {kWear, 50}, {kDarken, 85},
                                          {kSmear, 80}, {kTone, -30}});

        // FX: the tape as an instrument.
        program("FX Quarter Speed Lo-Fi", {{kMix, 50}, {kLength, kLen4}, {kSpeed, 25}, {kFeedback, 60}, {kWear, 40},
                                           {kSaturation, 60}});
        program("FX Sixteenth Stutter", {{kOut, -5.5f}, {kMix, 50}, {kLength, kLen16}, {kFeedback, 88}, {kWear, 30}, {kDarken, 40}});
        program("FX Radio Ghost", {{kOut, 1.5f}, {kMix, 50}, {kFeedback, 70}, {kWear, 70}, {kDarken, 50}, {kSaturation, 80},
                                   {kHiss, 50}, {kTone, 60}});
        program("FX Tape Doubler", {{kMix, 40}, {kSync, 0}, {kTime, 0.06f}, {kFeedback, 10}, {kWear, 10}, {kWow, 30},
                                    {kWowRate, 1.5f}, {kFlutter, 30}});
        program("FX Shredded", {{kOut, -3.5f}, {kMix, 50}, {kLength, kLen8}, {kFeedback, 85}, {kWear, 100}, {kDarken, 30},
                                {kDropouts, 100}, {kSaturation, 40}});
        program("FX Overdriven Loop", {{kOut, -8.5f}, {kMix, 50}, {kLevel, 9}, {kFeedback, 75}, {kWear, 80}, {kDarken, 30},
                                       {kSaturation, 100}, {kTone, -10}});
        program("FX Comb Tape", {{kMix, 40}, {kSync, 0}, {kTime, 0.07f}, {kFeedback, 85}, {kWear, 30}, {kDarken, 60},
                                 {kWow, 10}});
        program("FX Reverse Stutter", {{kMix, 50}, {kReverse, 1}, {kLength, kLen8}, {kFeedback, 75}, {kWear, 35},
                                       {kSaturation, 40}});
    }

    // What the Dice may roll and over what range (shared/peacock/dice.h).
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.pick(kSync, kDiceSound, {1, 1, 1, 1, 0});
        // Loops of up to 2 bars or 4 s: at half speed a roll is heard within 8 s of fresh tape.
        d.pick(kLength, kDiceSound, {kLen4, kLen2, kLen2, kLen1Bar, kLen1Bar, kLen1Bar, kLen2Bars, kLen2Bars});
        d.log(kTime, kDiceSound, 0.5f, 4.0f);
        d.lin(kFeedback, kDiceSound, 35, 85);
        d.lin(kFade, kDiceSound, 0, 30).rest(0, 0.7f);
        d.lin(kWear, kDiceSound, 15, 80);
        d.lin(kDarken, kDiceSound, 15, 85);
        d.lin(kDropouts, kDiceSound, 0, 75).rest(0, 0.25f);
        d.lin(kSaturation, kDiceSound, 0, 75);
        d.lin(kHiss, kDiceSound, 0, 60).rest(0, 0.25f);
        d.pick(kSpeed, kDiceSound, {100, 100, 100, 100, 100, 100, 50, 50, 75, 200});
        d.lin(kSmear, kDiceSound, 0, 60).rest(0, 0.55f);
        d.lin(kTone, kDiceSound, -50, 20).rest(0, 0.35f);

        d.lin(kWow, kDiceMotion, 0, 60);
        d.log(kWowRate, kDiceMotion, 0.1f, 2.0f);
        d.lin(kFlutter, kDiceMotion, 0, 50);
        d.log(kFlutRate, kDiceMotion, 3.0f, 14.0f);
        d.pick(kReverse, kDiceMotion, {0, 0, 0, 0, 1});
    }

    // A press of Dice (audio thread).
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clampIndex(getInt(kDiceMode), (int)peacock::kNumDiceModes);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
    }

    double sr_ = 44100.0, maxLoop_ = 45.0 * 44100.0, minLoop_ = 2205.0;
    int apTotal_ = 1940;

    relic::Tape tape_;
    relic::LoopLength loop_;
    relic::Allpass ap_[2][2];
    relic::Spots spots_;
    relic::Capture capture_;
    relic::ReverseHeads reverse_;
    relic::Wobble wobble_;
    SVF aaf_[2][2];
    float aafSpeed_ = -1.0f;
    double Lprev_ = 0.0;
    float aafMix_ = 0.0f;
    bool aafRun_ = false;

    double phi_ = 0.0;               // the tape's position under the record head, cells
    int64_t nextCell_ = 1;           // the next cell the record head writes
    double cellPhase_ = 0.0;         // that cell's place on the loop, 0..1
    double speed1_ = 1.0, speed2_ = 1.0, speedC_ = 0.0;
    float age_ = 0.0f;
    int lastMode_ = -1;
    uint32_t rng_ = 0x1BADB002u;

    Smoother mix_, gain_, level_, keep_, rec_, smear_, wowAmt_, flutAmt_, sat_, hissGain_;
    float dark_ = 0.0f, tone_ = 0.0f;
    float hist_[2][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}};
    float inDcX_[2] = {0, 0}, inDcY_[2] = {0, 0}, inDcR_ = 0.9993f;
    float lp_[2] = {0, 0}, dcX_[2] = {0, 0}, dcY_[2] = {0, 0}, loopDcR_ = 0.99986f;
    float satPre_ = 0.0f, satPost_ = 0.0f, satEnvA_ = 0.00075f;
    float toneLp_[2] = {0, 0}, toneHp_[2] = {0, 0}, toneLpA_ = 1.0f, toneHpA_ = 0.0f;
    float aDark_ = 1.0f, drive_ = 1.0f, invDrive_ = 1.0f;
    float hissLp_[2] = {0, 0}, hissLpA_ = 0.6f, hissUnder_ = 1.0f;
    bool apOn_ = false;              // Smear's allpasses are in the loop
    int64_t apIdleCells_ = 0;        // cells since their gain was last above 0

    std::atomic<bool> clearRequested_{false};
    int duckLeft_ = 0, duckLen_ = 441;
    int inRampLeft_ = 0, inRampLen_ = 441;

    peacock::VizValue vizPos_, vizWear_, vizDrop_[kNumVizDrops], vizInput_;
    peacock::Dice dice_;
    uint32_t frames_ = 0;
};

MPC_PLUGIN_ENTRY(Relic)
