// Veil - ensemble chorus for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Up to six modulated voices read one stereo ring at slightly different, slowly moving delays
// and are spread across the stereo field. Three modes shape the movement, Drift keeps the
// voices from ever locking together, and Character colours the path.
//
// Signal flow (per sample, stereo):
//
//   write = kneeClip(character.pre(input + Feedback x wet))        Feedback tops out at 0.75
//
//   for each active voice v:
//     delay_v = Delay (halved in Dimension) + depth x (1 + m_v) / 2 + drift_v
//     read the ring at delay_v with a cubic interpolation, both channels at once
//     add it to the wet sum with the voice's equal-power pan gains x kVoiceNorm[voices]
//
//   wet = tone(lowCut(character.post(wet sum)))
//   out = (dry + (wet - dry) x Mix) x Output
//
// kVoiceNorm (veil_dsp.h) is what keeps the wet level still when Voices changes. 1 / sqrt(N)
// would be exact for uncorrelated voices, but the voices read the same ring milliseconds
// apart, so the low end sums coherently and 1 / sqrt(N) leaves six voices up to 3 dB louder
// than two. The table is 1 / sqrt(N) with that measured excess taken out, referred to three
// voices (the default before Init) so the programs of that time kept their level. Measured
// spread across 2..6 voices is 1.2 dB or less in every mode (see README).
//
// Nothing in here jumps. The voices' LFO phases are fixed for the life of the instance
// (veil_dsp.h explains the phase wheel), the per-voice delay, depth, pan gains and the three
// mode weights are all smoothed, and Character crossfades between filters that always run.
// A Voices, Mode or Character move is therefore a 40 ms morph, not an edit.
//
// Dice (shared/peacock/dice.h). Motion is the movement: Rate (0.1 to 2.5 Hz), Depth (20 to
// 90 %) and Drift. Sound is everything that shapes the voices: Mode, Voices, Delay (5 to 22 ms,
// chorus and doubling, never the flanger end), Width (50 to 100 %), Character, Tone, Low Cut
// and a little Feedback. Mix and Output are never rolled, and programs stop before Dice, so a
// program change keeps Dice Mode. After an All or Motion roll, Depth is lowered where Rate x
// Depth would bend the pitch past a chorus into vibrato (takeDice).
//
// Parameters (order and ids are permanent):
//    0 out     Output      -24..12 dB              master level (the host nudges it on load)
//    1 mix     Mix         0..100 %                dry/wet
//    2 mode    Mode        Chorus/Ensemble/Dim     what the voices' LFOs do
//    3 voices  Voices      2/3/4/6                 how many voices read the ring
//    4 rate    Rate        0.05..10 Hz             LFO speed
//    5 depth   Depth       0..100 %                modulation span (6 / 4 / 2 ms by mode)
//    6 delay   Delay       2..30 ms                shortest read delay (halved in Dimension)
//    7 drift   Drift       0..100 %                slow random walk and per-voice rate offset
//    8 width   Width       0..100 %                pan spread; 0 % is mono
//    9 char    Character   Clean/Warm/BBD          colour of the path
//   10 tone    Tone        -100..100 %             darker (-) or thinner (+) wet
//   11 lowcut  Low Cut     20..800 Hz              keeps the wet out of the bass
//   12 fb      Feedback    0..100 %                voice sum back into the ring
//   13 vphase  Viz Phase   0..1                    LFO phase of voice 1
//   14 vlvl    Viz Level   0..1                    wet peak
//   15 dice    Dice        Off/On                  momentary: roll a patch
//   16 dmode   Dice Mode   All..Nudge              what a roll touches

#include "mpc_plugin.h"

#include "dsp/biquad.h"
#include "dsp/math.h"
#include "dsp/smoother.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"

#include "veil_dsp.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <utility>

using namespace mpc::dsp;
using veil::Character;

namespace {

enum ParamIndex
{
    kOut = 0, kMix, kMode, kVoices, kRate, kDepth, kDelay, kDrift, kWidth, kChar, kTone, kLowCut,
    kFb, kVizPhase, kVizLvl,
    kDice, kDiceMode,             // the Dice button (momentary) and what it rolls
    kNumParams,
    kNumSoundParams = kVizPhase   // what a program carries
};
static_assert(kVizPhase == 13 && kDice == 15 && kNumParams == 17, "DESIGN.md order");

enum Mode { kChorus = 0, kEnsemble, kDimension };
enum { kVoices2 = 0, kVoices3, kVoices4, kVoices6 };
enum { kClean = 0, kWarm, kBbd };

// A roll keeps Rate x Depth / 100 under this, so the pitch bends like a chorus rather than a
// vibrato: about 29 cents at most in Ensemble, 19 in Chorus, 4 in Dimension (the peak pitch
// deviation is 49, 32 and 7 cents per Hz at Depth 100, README "Modes").
constexpr float kDiceMaxRateDepth = 0.6f;

// Modulation span at Depth 100 %, in milliseconds, per mode. The read delay sweeps from Delay
// to Delay + span, so it never gets shorter than Delay.
constexpr float kModeSpanMs[3] = {6.0f, 4.0f, 2.0f};
// Dimension halves the base delay: wide and still rather than deep.
constexpr float kModeDelayScale[3] = {1.0f, 1.0f, 0.5f};
// Ensemble's second LFO: Rate x 7.3 at a quarter of the depth (the string-machine shimmer).
constexpr float kFastRatio = 7.3f;
constexpr float kEnsSlow = 0.8f, kEnsFast = 0.2f;   // peak of their sum is 1

constexpr float kMaxDriftMs = 1.5f;
constexpr float kMaxFeedback = 0.75f;
constexpr double kRingSeconds = 0.1;                // Delay 30 ms + span 6 ms + drift, with room

} // namespace

class Veil : public mpc::Plugin
{
public:
    Veil() : mpc::Plugin(makeInfo())
    {
        using mpc::boolParam;
        using mpc::choiceParam;
        using mpc::floatParam;
        using mpc::logParam;
        // The defaults are Init: a plain two-voice stereo chorus with every extra off.
        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(floatParam("mix", "Mix", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(choiceParam("mode", "Mode", {"Chorus", "Ensemble", "Dimension"}, kChorus));
        // The labels carry the word "Voices" so the SDK tools never read them as numbers.
        addParam(choiceParam("voices", "Voices", {"2 Voices", "3 Voices", "4 Voices", "6 Voices"}, kVoices2));
        addParam(logParam("rate", "Rate", 0.05f, 10.0f, 0.5f, "Hz", 2));
        addParam(floatParam("depth", "Depth", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(logParam("delay", "Delay", 2.0f, 30.0f, 9.0f, "ms", 1));
        addParam(floatParam("drift", "Drift", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("width", "Width", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(choiceParam("char", "Character", {"Clean", "Warm", "BBD"}, kClean));
        addParam(floatParam("tone", "Tone", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("lowcut", "Low Cut", 20.0f, 800.0f, 150.0f, "Hz", 0));
        addParam(floatParam("fb", "Feedback", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(peacock::vizParam("vphase", "Viz Phase"));
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Veil: parameter count mismatch");

        addPrograms();
        setupDice();
    }

    // One program: Init's values with `overrides` on top, so a row names only what differs and
    // always carries every sound parameter. A row cannot come up short: the vector is sized here,
    // not by the row. (Before this, a vector one value short loaded every later value onto the
    // wrong parameter, and nothing in the SDK noticed.) The vector stops before the Viz
    // parameters, which the plugin writes, and before Dice and Dice Mode, so a program change
    // leaves the player's Dice Mode where they put it.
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
        d.pick(kMode, kDiceSound, {kChorus, kChorus, kEnsemble, kEnsemble, kDimension});
        d.pick(kVoices, kDiceSound, {kVoices2, kVoices3, kVoices3, kVoices4, kVoices6});
        d.log(kDelay, kDiceSound, 5, 22);                    // chorus to doubling; flanging is a program's
        d.lin(kWidth, kDiceSound, 50, 100);
        d.pick(kChar, kDiceSound, {kClean, kClean, kWarm, kWarm, kBbd});
        d.lin(kTone, kDiceSound, -50, 30).rest(0, 0.5f);
        d.log(kLowCut, kDiceSound, 60, 300);
        d.lin(kFb, kDiceSound, 0, 35).rest(0, 0.6f);         // a little body, never a resonance

        d.log(kRate, kDiceMotion, 0.1f, 2.5f);
        d.lin(kDepth, kDiceMotion, 20, 90);
        d.lin(kDrift, kDiceMotion, 0, 60).rest(0, 0.4f);
    }

    // A press of Dice (audio thread). Every range is safe on its own; what is not is Rate and
    // Depth both high, which bends the pitch into a vibrato. After an All or Motion roll Depth
    // comes down to keep Rate x Depth under kDiceMaxRateDepth (Depth is Motion too, so the clamp
    // stays inside the group that was rolled). Nudge varies whatever is there, a program's
    // vibrato included, so it is left alone.
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clampIndex(getInt(kDiceMode), peacock::kNumDiceModes);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        if (mode != peacock::kDiceAll && mode != peacock::kDiceMotionOnly) return;
        const float rate = get(kRate);
        if (rate * get(kDepth) * 0.01f > kDiceMaxRateDepth)
        {
            set(kDepth, 100.0f * kDiceMaxRateDepth / rate);
            dice_.mark(kDepth);
        }
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = sampleRate;
        int capacity = 1 << 12;
        while ((double)capacity < sampleRate * kRingSeconds) capacity <<= 1;
        ring_.prepare(capacity);
        maxDelay_ = (float)ring_.capacity() - 8.0f;

        bank_.prepare(sampleRate);
        character_.prepare(sampleRate);
        character_.select((Character)getInt(kChar), true);

        baseIn_.setTime(20.0f, sampleRate);
        spanIn_.setTime(20.0f, sampleRate);
        setVoiceTargets(true);                        // also sets fbScale_
        mix_.setTime(20.0f, sampleRate);  mix_.snap(get(kMix) * 0.01f);
        gain_.setTime(20.0f, sampleRate); gain_.snap(dbToGain(get(kOut)));
        fb_.setTime(30.0f, sampleRate);   fb_.snap(get(kFb) * 0.01f * kMaxFeedback * fbScale_);
        tone_ = get(kTone) * 0.01f;
        toneLpA_.snap(toneLpCoeff(tone_));
        toneHpA_.snap(toneHpCoeff(tone_));
        toneLeak_ = std::exp(-1.0f / (0.03f * (float)sampleRate));
        lowCutHz_ = get(kLowCut);
        setLowCut(lowCutHz_);

        duckLen_ = (int)(0.01 * sampleRate);
        vizPhase_.prepare(sampleRate, 0.0f);
        vizLevel_.prepare(sampleRate, 300.0f);
        clearDspState();
    }

    // Called on resume and after a program change or state load. The clear itself runs in
    // process() behind a 10 ms fade of the wet signal, so a program change never clicks.
    void reset() override
    {
        clearRequested_.store(true, std::memory_order_release);
        vizPhase_.reset();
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
        character_.select((Character)getInt(kChar), false);
        bank_.tickDrift(n);
        setVoiceTargets(false);
        mix_.setTarget(get(kMix) * 0.01f);
        gain_.setTarget(dbToGain(get(kOut)));
        fb_.setTarget(get(kFb) * 0.01f * kMaxFeedback * fbScale_);

        const int shape = settledShape();
        const float rateHz = get(kRate);
        const float driftAmount = get(kDrift) * 0.01f;
        for (int k = 0; k < veil::kMaxVoices; ++k)
        {
            const float scale = 1.0f + driftAmount * veil::kRateOffset[k];
            inc_[k] = rateHz * scale / (float)sr_;
        }
        // A phase accumulator is linear, so a voice nobody can hear advances by the whole
        // block at once and costs nothing per sample.
        for (int k = 0; k < veil::kMaxVoices; ++k)
        {
            if (audible_[k]) continue;
            veil::Voice& v = bank_.v[k];
            v.phase = wrapPhase(v.phase + inc_[k] * (float)n);
            v.fastPhase = wrapPhase(v.fastPhase + inc_[k] * kFastRatio * (float)n);
        }

        // Low Cut: a 2-pole high pass on the wet, its cutoff smoothed in the log domain over
        // ~30 ms. Its coefficients are worked out per block, and while the cutoff glides they
        // move there sample by sample from where the last block left them. Stepped once per
        // block, a quick turn of the knob clicked at every block boundary.
        const float cutTarget = get(kLowCut);
        lowCutHz_ *= std::pow(cutTarget / lowCutHz_, 1.0f - std::exp(-(float)n / (0.03f * (float)sr_)));
        const BiquadCoeffs cutFrom = lowCut_[0].coeffs();
        const BiquadCoeffs cutTo = BiquadCoeffs::highpass(sr_, lowCutHz_);
        const bool cutGliding = cutFrom.b0 != cutTo.b0 || cutFrom.b1 != cutTo.b1 || cutFrom.b2 != cutTo.b2 ||
                                cutFrom.a1 != cutTo.a1 || cutFrom.a2 != cutTo.a2;
        const float invN = 1.0f / (float)n;

        // Tone: a smoothed tilt that sets a one-pole low pass (darker, 20 kHz down to 1.2 kHz)
        // or high pass (thinner, 0 up to 1 kHz along 1000 x tone^2). At 0 both are transparent.
        // Its two coefficients ramp across the block like Low Cut's.
        const float toneTarget = get(kTone) * 0.01f;
        tone_ += (toneTarget - tone_) * (1.0f - std::exp(-(float)n / (0.03f * (float)sr_)));
        toneLpA_.setTarget(toneLpCoeff(tone_), n);
        toneHpA_.setTarget(toneHpCoeff(tone_), n);

        // What is still gliding this block. A smoother that has reached its target returns the
        // same number for every sample of the block, so it is read once here instead of being
        // stepped 512 times; most blocks move nothing at all. This is where a sample's fixed
        // cost goes, and it halved it.
        const bool levelGliding = mix_.isSmoothing() || gain_.isSmoothing();
        const float mixFixed = mix_.value(), gainFixed = gain_.value();
        const bool fbOn = fb_.isSmoothing() || fb_.value() != 0.0f;
        const bool baseGliding = baseIn_.isSmoothing(), spanInGliding = spanIn_.isSmoothing();
        const bool depthGliding = bank_.depth.isSmoothing() || spanInGliding;
        const float spanFixed = 0.5f * bank_.depth.value();
        // The tilt is out of circuit while both ends are transparent and the high pass holds
        // nothing. Its memory is never cleared under the signal: out of circuit the low pass
        // follows the wet, so it comes back in where the wet is (restarting it from 0 clicked
        // when Tone left 0 for darker), and once the high pass's cutoff is down to 0 Hz what it
        // still holds dies away over ~30 ms instead of staying on as an offset.
        const bool hpOff = !toneHpA_.isRamping() && toneHpA_.value() == 0.0f;
        if (hpOff)
            for (int c = 0; c < 2; ++c)
                if (std::fabs(toneHp_[c]) < 1.0e-9f) toneHp_[c] = 0.0f;
        const bool hpLeak = hpOff && (toneHp_[0] != 0.0f || toneHp_[1] != 0.0f);
        const bool toneOn = toneLpA_.isRamping() || toneHpA_.isRamping() || toneLpA_.value() < 1.0f ||
                            toneHpA_.value() > 0.0f || hpLeak;

        float peak = 0.0f;

        // ----- per sample ---------------------------------------------------------------------
        for (int i = 0; i < n; ++i)
        {
            const float dryL = inL[i], dryR = inR[i];   // read before writing (in place)
            float mix = mixFixed, gain = gainFixed;
            if (levelGliding) { mix = mix_.process(); gain = gain_.process(); }

            float x[2] = {dryL, dryR};
            if (fbOn)
            {
                const float fb = fb_.process();
                x[0] += fb * wet_[0];
                x[1] += fb * wet_[1];
            }
            character_.processPre(x);
            for (int c = 0; c < 2; ++c) ring_.put(c, ring_.write, veil::kneeClip(x[c]));
            ++ring_.write;

            if (spanInGliding) bank_.depth.setTarget(spanIn_.process());
            const float span = depthGliding ? 0.5f * bank_.depth.process() : spanFixed;
            const float base = baseGliding ? baseIn_.process() : 0.0f;
            float wCh = 0.0f, wEn = 0.0f, wDi = 0.0f;
            if (shape < 0)
            {
                wCh = bank_.wChorus.process();
                wEn = bank_.wEnsemble.process();
                wDi = bank_.wDimension.process();
            }
            float wet[2] = {0.0f, 0.0f};
            for (int a = 0; a < numAudible_; ++a)
            {
                const int k = audibleOrder_[a];
                veil::Voice& v = bank_.v[k];
                v.phase += inc_[k];
                if (v.phase >= 1.0f) v.phase -= 1.0f;
                v.fastPhase += inc_[k] * kFastRatio;   // at Rate 10 Hz that is still 0.0017
                if (v.fastPhase >= 1.0f) v.fastPhase -= 1.0f;
                // One mode is settled almost always, and then only its own shape is worth
                // computing. The switch is a per-block constant, so it costs nothing.
                float m;
                switch (shape)
                {
                    case kChorus:    m = veil::sine01(v.phase); break;
                    case kEnsemble:  m = kEnsSlow * veil::sine01(v.phase)
                                       + kEnsFast * veil::sine01(v.fastPhase); break;
                    case kDimension: m = veil::tri01(v.phase); break;
                    default:                               // mid-morph between two modes
                    {
                        const float slow = veil::sine01(v.phase);
                        m = wCh * slow + wEn * (kEnsSlow * slow + kEnsFast * veil::sine01(v.fastPhase))
                          + wDi * veil::tri01(v.phase);
                        break;
                    }
                }
                if (baseGliding) v.delay.setTarget(base + driftSamples_ * v.driftTarget);
                float d = v.delay.process() + span * (1.0f + m);
                if (d < 3.0f) d = 3.0f;
                else if (d > maxDelay_) d = maxDelay_;
                float l, r;
                ring_.readStereo(d, l, r);
                wet[0] += v.gainL.process() * l;
                wet[1] += v.gainR.process() * r;
            }

            character_.processPost(wet);
            if (cutGliding)
            {
                const float f = (float)(i + 1) * invN;
                BiquadCoeffs k;
                k.b0 = cutFrom.b0 + (cutTo.b0 - cutFrom.b0) * f;
                k.b1 = cutFrom.b1 + (cutTo.b1 - cutFrom.b1) * f;
                k.b2 = cutFrom.b2 + (cutTo.b2 - cutFrom.b2) * f;
                k.a1 = cutFrom.a1 + (cutTo.a1 - cutFrom.a1) * f;
                k.a2 = cutFrom.a2 + (cutTo.a2 - cutFrom.a2) * f;
                lowCut_[0].setCoeffs(k);
                lowCut_[1].setCoeffs(k);
            }
            wet[0] = lowCut_[0].process(wet[0]);
            wet[1] = lowCut_[1].process(wet[1]);
            if (toneOn)
            {
                const float toneLpA = toneLpA_.next(), toneHpA = toneHpA_.next();
                for (int c = 0; c < 2; ++c)
                {
                    toneLp_[c] += toneLpA * (wet[c] - toneLp_[c]);
                    const float y = toneLp_[c];
                    if (hpLeak) toneHp_[c] *= toneLeak_;
                    toneHp_[c] += toneHpA * (y - toneHp_[c]);
                    wet[c] = y - toneHp_[c];
                }
            }
            else
                for (int c = 0; c < 2; ++c) toneLp_[c] = wet[c];

            if (duckLeft_ > 0)
            {
                const float duck = veil::smooth((float)(duckLeft_ - 1) / (float)duckLen_);
                wet[0] *= duck;
                wet[1] *= duck;
                if (--duckLeft_ == 0) clearDspState();
            }
            wet_[0] = wet[0];
            wet_[1] = wet[1];

            const float a = std::fabs(wet[0]) > std::fabs(wet[1]) ? std::fabs(wet[0]) : std::fabs(wet[1]);
            if (a > peak) peak = a;
            outL[i] = (dryL + (wet[0] - dryL) * mix) * gain;
            outR[i] = (dryR + (wet[1] - dryR) * mix) * gain;
        }
        if (cutGliding) setLowCut(lowCutHz_);         // exactly where the ramp was heading
        // A one-pole can stall an ulp short of its target; these two land on it, so a settled
        // Delay and Depth hand the voices exactly the targets they had before they moved.
        if (baseGliding && std::fabs(baseIn_.target() - baseIn_.value()) < 1.0e-3f) baseIn_.snap(baseIn_.target());
        if (spanInGliding && std::fabs(spanIn_.target() - spanIn_.value()) < 1.0e-3f) spanIn_.snap(spanIn_.target());

        // ----- per block: visualiser -----------------------------------------------------------
        vizPhase_.update(*this, kVizPhase, bank_.v[0].phase, n);
        vizLevel_.update(*this, kVizLvl, peacock::levelToUnit(peak), n);
        dice_.publish(n, (float)sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Veil";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'v', 'E', 'l');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.tailSamples = 0;   // unknown: depends on Feedback
        return info;
    }

    static int clampIndex(int i, int n) { return i < 0 ? 0 : (i >= n ? n - 1 : i); }

    // The one mode in force for this whole block, or -1 while two of them are crossfading.
    // Both the value and the target have to be settled: a block that started on Chorus and
    // crossfades inside itself has to take the general path, or the modulation would step
    // where the block boundary is.
    int settledShape() const
    {
        if (!bank_.wChorus.isSmoothing() && bank_.wChorus.value() >= 1.0f) return kChorus;
        if (!bank_.wEnsemble.isSmoothing() && bank_.wEnsemble.value() >= 1.0f) return kEnsemble;
        if (!bank_.wDimension.isSmoothing() && bank_.wDimension.value() >= 1.0f) return kDimension;
        return -1;
    }

    float onePole(float hz) const
    {
        const float a = 1.0f - std::exp(-2.0f * 3.14159265f * hz / (float)sr_);
        return a > 1.0f ? 1.0f : a;
    }

    // The tilt's two coefficients at a smoothed Tone of t (-1..1): 1 and 0 are transparent.
    float toneLpCoeff(float t) const { return t < 0.0f ? onePole(20000.0f * std::pow(0.06f, -t)) : 1.0f; }
    float toneHpCoeff(float t) const { return t > 0.0f ? onePole(1000.0f * t * t) : 0.0f; }

    void setLowCut(float hz)
    {
        const BiquadCoeffs c = BiquadCoeffs::highpass(sr_, hz);
        for (int ch = 0; ch < 2; ++ch) lowCut_[ch].setCoeffs(c);
    }

    // Per-voice delay, pan gains and the mode weights, from the current parameters. `snap`
    // (prepare only) sets them without a glide; otherwise every one of them is a target and
    // the smoothers get there over 30 to 40 ms, which is what makes Voices and Mode silent.
    void setVoiceTargets(bool snap)
    {
        const int mode = clampIndex(getInt(kMode), 3);
        const int vi = clampIndex(getInt(kVoices), 4);
        const int count = veil::kVoiceCounts[vi];
        const float width = get(kWidth) * 0.01f;
        const float norm = veil::kVoiceNorm[vi];
        const float baseSamples = get(kDelay) * kModeDelayScale[mode] * 0.001f * (float)sr_;
        const float driftSamples = get(kDrift) * 0.01f * kMaxDriftMs * 0.001f * (float)sr_;
        const float span = get(kDepth) * 0.01f * kModeSpanMs[mode] * 0.001f * (float)sr_;
        const float* pan = mode == kDimension ? veil::kDimPan[vi] : veil::kSpreadPan[vi];
        // Delay and Depth reach the voices through a second smoother each: one one-pole alone
        // starts a glide at full speed, so the read position's speed (the pitch) stepped and a
        // quick turn of either knob clicked. Two in a row start it from standing.
        if (snap) { baseIn_.snap(baseSamples); spanIn_.snap(span); }
        else { baseIn_.setTarget(baseSamples); spanIn_.setTarget(span); }
        const float base = baseIn_.value();
        driftSamples_ = driftSamples;

        float gl[veil::kMaxVoices] = {0, 0, 0, 0, 0, 0}, gr[veil::kMaxVoices] = {0, 0, 0, 0, 0, 0};
        float coherent = 0.0f;
        for (int i = 0; i < count; ++i)
        {
            float l, r;
            equalPowerPan(pan[i] * width, l, r);
            const int slot = veil::kSlots[vi][i];
            gl[slot] = l * norm;
            gr[slot] = r * norm;
            coherent += l * norm;
        }
        // Below the frequency where the voices' delays differ the voice sum is coherent, and
        // its gain per channel is that sum, which reaches 1.73 at six voices with Width 0.
        // Dividing the feedback by it keeps the loop gain at or under kMaxFeedback for every
        // voice count and Width, so Feedback 100 % never turns into an oscillator. (The pan
        // tables are symmetric, so the two channels' sums are equal.)
        fbScale_ = 1.0f / (coherent > 1.0f ? coherent : 1.0f);
        // A voice is audible while either gain is away from zero, target or current: that is
        // what the per-sample loop runs. A silent one keeps its delay snapped to the target,
        // so when its gain lifts off zero it is already reading in the right place.
        numAudible_ = 0;
        for (int k = 0; k < veil::kMaxVoices; ++k)
        {
            veil::Voice& v = bank_.v[k];
            const float delay = base + driftSamples * v.driftTarget;
            const bool on = gl[k] != 0.0f || gr[k] != 0.0f || v.gainL.value() != 0.0f || v.gainR.value() != 0.0f;
            if (snap || !on) { v.delay.snap(delay); v.gainL.snap(gl[k]); v.gainR.snap(gr[k]); }
            else { v.delay.setTarget(delay); v.gainL.setTarget(gl[k]); v.gainR.setTarget(gr[k]); }
            audible_[k] = on;
            if (on) audibleOrder_[numAudible_++] = k;
        }
        const float w[3] = {mode == kChorus ? 1.0f : 0.0f, mode == kEnsemble ? 1.0f : 0.0f,
                            mode == kDimension ? 1.0f : 0.0f};
        if (snap)
        {
            bank_.depth.snap(span);
            bank_.wChorus.snap(w[0]); bank_.wEnsemble.snap(w[1]); bank_.wDimension.snap(w[2]);
        }
        else
        {
            bank_.depth.setTarget(spanIn_.value());
            bank_.wChorus.setTarget(w[0]); bank_.wEnsemble.setTarget(w[1]); bank_.wDimension.setTarget(w[2]);
        }
    }

    // Empties the ring (free: it just forgets) and every filter memory. Audio thread.
    void clearDspState()
    {
        ring_.clear();
        character_.reset();
        for (int c = 0; c < 2; ++c)
        {
            lowCut_[c].reset();
            toneLp_[c] = toneHp_[c] = 0.0f;
            wet_[c] = 0.0f;
        }
    }

    double sr_ = 44100.0;
    float maxDelay_ = 8000.0f;
    veil::Ring ring_;
    veil::VoiceBank bank_;
    veil::CharacterStage character_;
    float inc_[veil::kMaxVoices] = {0, 0, 0, 0, 0, 0};
    bool audible_[veil::kMaxVoices] = {false, false, false, false, false, false};
    int audibleOrder_[veil::kMaxVoices] = {0, 0, 0, 0, 0, 0};
    int numAudible_ = 0;

    Biquad lowCut_[2];
    Smoother mix_, gain_, fb_;
    float tone_ = 0.0f, lowCutHz_ = 150.0f, fbScale_ = 1.0f;
    Smoother baseIn_, spanIn_;              // Delay and Depth in samples, before the voices' own
    float driftSamples_ = 0.0f;             // Drift's reach in samples, this block
    LinearRamp toneLpA_, toneHpA_;          // the tilt's coefficients, ramped across each block
    float toneLeak_ = 0.99924f;             // per sample: a stopped high pass lets go in ~30 ms
    float toneLp_[2] = {0, 0}, toneHp_[2] = {0, 0};
    float wet_[2] = {0, 0};                 // last wet sample, the feedback signal

    std::atomic<bool> clearRequested_{false};
    int duckLeft_ = 0, duckLen_ = 441;

    peacock::Dice dice_;
    uint32_t frames_ = 0;         // seeds each roll

    peacock::VizValue vizPhase_, vizLevel_;
};

// The factory bank. Init first (the host selects program 0 on load), then one block per
// category; each row names only what differs from Init (Mix 50, Chorus, 2 Voices, Rate 0.5 Hz,
// Depth 50, Delay 9 ms, Drift 0, Width 100, Clean, Tone 0, Low Cut 150 Hz, Feedback 0).
void Veil::addPrograms()
{
    const float ens = kEnsemble, dim = kDimension;
    const float v3 = kVoices3, v4 = kVoices4, v6 = kVoices6;
    const float warm = kWarm, bbd = kBbd;

    program("Init", {});

    // Chorus: one sine per voice, the classic.
    program("CHORUS Wide Chorus", {{kMix, 45}, {kVoices, v4}, {kRate, 0.35f}, {kDepth, 60}, {kDelay, 12},
                                   {kDrift, 20}, {kTone, 10}, {kLowCut, 120}});
    program("CHORUS Classic Stereo", {{kRate, 0.6f}, {kDepth, 60}, {kDelay, 7}, {kChar, warm}});
    program("CHORUS Slow Lush", {{kMix, 55}, {kVoices, v3}, {kRate, 0.2f}, {kDepth, 80}, {kDelay, 14}, {kDrift, 20},
                                 {kChar, warm}, {kLowCut, 120}});
    program("CHORUS Bright Sparkle", {{kMix, 40}, {kVoices, v3}, {kRate, 0.9f}, {kDepth, 40}, {kDelay, 6},
                                      {kTone, 30}, {kLowCut, 250}});
    program("CHORUS Clean Guitar", {{kMix, 45}, {kRate, 0.8f}, {kDepth, 45}, {kDelay, 8}, {kTone, 10},
                                    {kLowCut, 200}});
    program("CHORUS Keys Sway", {{kRate, 0.45f}, {kDepth, 70}, {kDelay, 10}, {kChar, warm}, {kTone, -10}});
    program("CHORUS Quad Spread", {{kMix, 45}, {kVoices, v4}, {kDepth, 55}, {kDelay, 11}, {kDrift, 15}});
    program("CHORUS Six Voice Wash", {{kVoices, v6}, {kRate, 0.3f}, {kDepth, 60}, {kDelay, 13}, {kDrift, 30},
                                      {kChar, warm}});
    program("CHORUS Mono Chorus", {{kVoices, v3}, {kRate, 0.7f}, {kDelay, 8}, {kWidth, 0}});
    program("CHORUS Narrow Shimmer", {{kMix, 35}, {kVoices, v4}, {kRate, 1.2f}, {kDepth, 25}, {kDelay, 6},
                                      {kWidth, 50}, {kTone, 20}});
    program("CHORUS Dark Velvet", {{kVoices, v3}, {kRate, 0.35f}, {kDepth, 65}, {kDelay, 12}, {kChar, warm},
                                   {kTone, -40}, {kLowCut, 100}});
    program("CHORUS Synth Lead", {{kMix, 40}, {kRate, 1.5f}, {kDepth, 30}, {kDelay, 5}, {kLowCut, 250}});
    program("CHORUS Bass Safe", {{kMix, 45}, {kDepth, 45}, {kDelay, 8}, {kLowCut, 300}});
    program("CHORUS Lazy Swirl", {{kMix, 55}, {kVoices, v3}, {kRate, 0.12f}, {kDepth, 90}, {kDelay, 16},
                                  {kDrift, 25}, {kChar, warm}});

    // Ensemble: a fast second LFO on every voice, the string-machine shimmer.
    program("ENSEMBLE Silk Ensemble", {{kMode, ens}, {kVoices, v3}, {kDrift, 25}, {kChar, warm}});
    program("ENSEMBLE String Machine", {{kMix, 60}, {kMode, ens}, {kVoices, v6}, {kRate, 0.8f}, {kDepth, 70},
                                        {kDelay, 8}, {kDrift, 45}, {kChar, bbd}, {kTone, -10}, {kLowCut, 200}});
    program("ENSEMBLE String Pad", {{kMix, 60}, {kMode, ens}, {kVoices, v3}, {kRate, 0.6f}, {kDepth, 65},
                                    {kDelay, 8}, {kDrift, 30}, {kChar, warm}, {kTone, -10}});
    program("ENSEMBLE Choir Breath", {{kMix, 55}, {kMode, ens}, {kVoices, v6}, {kRate, 0.4f}, {kDepth, 60},
                                      {kDelay, 11}, {kDrift, 50}, {kChar, warm}, {kTone, -20}});
    program("ENSEMBLE Glass Shimmer", {{kMix, 45}, {kMode, ens}, {kVoices, v4}, {kRate, 0.7f}, {kDepth, 45},
                                       {kDelay, 6}, {kTone, 25}, {kLowCut, 250}});
    program("ENSEMBLE Warm Organ", {{kMode, ens}, {kVoices, v3}, {kRate, 0.9f}, {kDepth, 40}, {kDelay, 7},
                                    {kDrift, 15}, {kChar, warm}});
    program("ENSEMBLE Slow Ensemble", {{kMode, ens}, {kVoices, v4}, {kRate, 0.25f}, {kDepth, 75}, {kDelay, 10},
                                       {kDrift, 35}, {kChar, warm}});
    program("ENSEMBLE Tape Strings", {{kMix, 55}, {kMode, ens}, {kVoices, v3}, {kRate, 0.55f}, {kDepth, 60},
                                      {kDrift, 40}, {kChar, bbd}, {kTone, -25}});
    program("ENSEMBLE Bright Strings", {{kMix, 45}, {kMode, ens}, {kVoices, v6}, {kRate, 0.6f}, {kDrift, 25},
                                        {kTone, 15}});
    program("ENSEMBLE Subtle Ensemble", {{kMix, 30}, {kMode, ens}, {kVoices, v3}, {kDepth, 35}, {kDelay, 8},
                                         {kDrift, 20}, {kChar, warm}});
    program("ENSEMBLE Wide Choir", {{kMix, 60}, {kMode, ens}, {kVoices, v6}, {kRate, 0.35f}, {kDepth, 80},
                                    {kDelay, 14}, {kDrift, 60}, {kChar, warm}, {kTone, -15}, {kLowCut, 120}});
    program("ENSEMBLE Mono Strings", {{kMix, 55}, {kMode, ens}, {kVoices, v3}, {kRate, 0.7f}, {kDepth, 60},
                                      {kDelay, 8}, {kDrift, 25}, {kWidth, 0}, {kChar, bbd}});

    // Dimension: antiphase pairs at a shallow depth, width with almost no wobble.
    program("DIM Dimension Air", {{kMix, 40}, {kMode, dim}, {kVoices, v4}, {kRate, 0.6f}, {kDepth, 70},
                                  {kDelay, 14}, {kDrift, 15}, {kTone, 15}, {kLowCut, 180}});
    program("DIM Subtle Width", {{kMix, 35}, {kMode, dim}, {kVoices, v3}, {kRate, 0.4f}, {kDepth, 40},
                                 {kDelay, 11}, {kDrift, 20}, {kChar, warm}});
    program("DIM Wide Stereo", {{kMode, dim}, {kDepth, 60}, {kDelay, 12}});
    program("DIM Still Air", {{kMix, 40}, {kMode, dim}, {kVoices, v4}, {kRate, 0.3f}, {kDelay, 16}, {kTone, 10}});
    program("DIM Bus Glue", {{kMix, 25}, {kMode, dim}, {kRate, 0.4f}, {kDepth, 40}, {kDelay, 10}, {kChar, warm},
                             {kLowCut, 200}});
    program("DIM Big Stereo", {{kMix, 55}, {kMode, dim}, {kVoices, v6}, {kDepth, 80}, {kDelay, 18}, {kDrift, 10}});
    program("DIM Vocal Width", {{kMix, 35}, {kMode, dim}, {kVoices, v4}, {kRate, 0.6f}, {kDepth, 45}, {kTone, 15},
                                {kLowCut, 250}});
    program("DIM Dark Width", {{kMix, 45}, {kMode, dim}, {kVoices, v3}, {kRate, 0.45f}, {kDepth, 60},
                               {kDelay, 13}, {kChar, warm}, {kTone, -35}});
    program("DIM Fast Spread", {{kMix, 40}, {kMode, dim}, {kRate, 1.5f}, {kDepth, 35}, {kDelay, 8}});
    program("DIM Vintage Space", {{kMix, 45}, {kMode, dim}, {kVoices, v4}, {kDepth, 55}, {kDelay, 12},
                                  {kChar, bbd}, {kTone, -10}});

    // Doubling: long delays, little depth, Drift doing the work. A second take, not a sweep.
    program("DOUBLE Tight Double", {{kMix, 45}, {kRate, 0.3f}, {kDepth, 15}, {kDelay, 18}, {kDrift, 40}});
    program("DOUBLE Wide Double", {{kRate, 0.25f}, {kDepth, 20}, {kDelay, 25}, {kDrift, 50}});
    program("DOUBLE Vocal Thickener", {{kMix, 35}, {kVoices, v4}, {kRate, 0.4f}, {kDepth, 20}, {kDelay, 20},
                                       {kDrift, 45}, {kTone, 10}, {kLowCut, 250}});
    program("DOUBLE Gang Vocals", {{kVoices, v6}, {kRate, 0.3f}, {kDepth, 25}, {kDelay, 28}, {kDrift, 70},
                                   {kChar, warm}});
    program("DOUBLE Slapback Pair", {{kMix, 40}, {kRate, 0.15f}, {kDepth, 10}, {kDelay, 30}, {kDrift, 20},
                                     {kWidth, 80}});
    program("DOUBLE Guitar Double", {{kRate, 0.35f}, {kDepth, 15}, {kDelay, 22}, {kDrift, 60}, {kChar, warm},
                                     {kLowCut, 180}});
    program("DOUBLE Loose Unison", {{kMix, 45}, {kMode, ens}, {kVoices, v3}, {kRate, 0.2f}, {kDepth, 30},
                                    {kDelay, 20}, {kDrift, 80}});
    program("DOUBLE Mono Thick", {{kMix, 40}, {kVoices, v3}, {kRate, 0.25f}, {kDepth, 20}, {kDelay, 16},
                                  {kDrift, 50}, {kWidth, 0}});
    program("DOUBLE Drifting Twins", {{kRate, 0.1f}, {kDepth, 25}, {kDelay, 24}, {kDrift, 100}});

    // Flange: the shortest delays with feedback, a resonant comb that sweeps.
    program("FLANGE Flange Veil", {{kRate, 0.25f}, {kDepth, 100}, {kDelay, 2.5f}, {kWidth, 70}, {kLowCut, 60},
                                   {kFb, 60}});
    program("FLANGE Jet Sweep", {{kRate, 0.15f}, {kDepth, 100}, {kDelay, 2}, {kWidth, 60}, {kLowCut, 40},
                                 {kFb, 75}});
    program("FLANGE Slow Flange", {{kRate, 0.08f}, {kDepth, 90}, {kDelay, 3}, {kLowCut, 60}, {kFb, 50}});
    program("FLANGE Metal Comb", {{kMix, 55}, {kRate, 0.3f}, {kDelay, 2}, {kWidth, 40}, {kTone, 20},
                                  {kLowCut, 80}, {kFb, 85}});
    program("FLANGE Soft Flange", {{kMix, 40}, {kVoices, v3}, {kRate, 0.2f}, {kDepth, 80}, {kDelay, 3.5f},
                                   {kChar, warm}, {kFb, 25}});
    program("FLANGE Tape Flange", {{kRate, 0.12f}, {kDepth, 100}, {kDelay, 2.5f}, {kWidth, 50}, {kChar, bbd},
                                   {kLowCut, 50}, {kFb, 40}});
    program("FLANGE Fast Flange", {{kMix, 45}, {kRate, 1.2f}, {kDepth, 60}, {kDelay, 2.5f}, {kLowCut, 80},
                                   {kFb, 55}});
    program("FLANGE Dark Flange", {{kVoices, v3}, {kRate, 0.2f}, {kDepth, 85}, {kDelay, 3}, {kChar, warm},
                                   {kTone, -40}, {kLowCut, 60}, {kFb, 65}});
    program("FLANGE Stereo Flange", {{kVoices, v4}, {kRate, 0.18f}, {kDepth, 90}, {kDelay, 2.2f}, {kLowCut, 50},
                                     {kFb, 60}});
    program("FLANGE Resonator", {{kMix, 45}, {kRate, 0.05f}, {kDepth, 30}, {kDelay, 4}, {kWidth, 30}, {kTone, 30},
                                 {kLowCut, 100}, {kFb, 90}});

    // Vibrato: wet only, one voice a side, the two sides a half cycle apart. Low Cut open, or
    // the bass would go.
    program("VIBRATO Gentle Vibrato", {{kMix, 100}, {kRate, 5}, {kDepth, 12}, {kDelay, 5}, {kLowCut, 20}});
    program("VIBRATO Singer Vibrato", {{kMix, 100}, {kRate, 5.5f}, {kDepth, 18}, {kDelay, 5}, {kChar, warm},
                                       {kLowCut, 20}});
    program("VIBRATO Tape Wobble", {{kMix, 100}, {kRate, 0.8f}, {kDepth, 60}, {kDelay, 6}, {kDrift, 60},
                                    {kChar, bbd}, {kTone, -20}, {kLowCut, 20}});
    program("VIBRATO Warble", {{kMix, 100}, {kRate, 3}, {kDepth, 35}, {kDelay, 5}, {kLowCut, 20}});
    program("VIBRATO Seasick", {{kMix, 100}, {kRate, 0.9f}, {kDepth, 100}, {kDelay, 10}, {kDrift, 50},
                                {kChar, warm}, {kLowCut, 20}});
    program("VIBRATO Fast Tremble", {{kMix, 100}, {kRate, 8}, {kDepth, 8}, {kDelay, 4}, {kLowCut, 20}});
    program("VIBRATO Ensemble Vibe", {{kMix, 100}, {kMode, ens}, {kRate, 0.7f}, {kDepth, 40}, {kDelay, 6},
                                      {kLowCut, 20}});
    program("VIBRATO Chorus Vibe", {{kMix, 80}, {kRate, 6}, {kDepth, 15}, {kDelay, 5}, {kLowCut, 40}});

    // Vintage: Warm and BBD, darker, a little noisy on purpose.
    program("VINTAGE Vintage BBD", {{kVoices, v3}, {kRate, 0.6f}, {kDepth, 65}, {kDelay, 6}, {kDrift, 35},
                                    {kWidth, 85}, {kChar, bbd}, {kTone, -20}, {kLowCut, 220}, {kFb, 10}});
    program("VINTAGE Bucket Chorus", {{kDepth, 55}, {kDelay, 7}, {kChar, bbd}, {kTone, -10}});
    program("VINTAGE Dusty Ensemble", {{kMix, 55}, {kMode, ens}, {kVoices, v3}, {kRate, 0.6f}, {kDepth, 55},
                                       {kDelay, 8}, {kDrift, 30}, {kChar, bbd}, {kTone, -30}});
    program("VINTAGE Lo-Fi Wobble", {{kMix, 60}, {kRate, 1.1f}, {kDepth, 45}, {kDelay, 6}, {kDrift, 50},
                                     {kChar, bbd}, {kTone, -50}, {kLowCut, 250}});
    program("VINTAGE Warm Tape", {{kMix, 45}, {kRate, 0.3f}, {kDepth, 40}, {kDelay, 10}, {kDrift, 40},
                                  {kChar, warm}, {kTone, -20}});
    program("VINTAGE Old Pedal", {{kRate, 0.9f}, {kDepth, 70}, {kDelay, 5}, {kWidth, 60}, {kChar, bbd}, {kFb, 15}});
    program("VINTAGE Faded Strings", {{kMix, 60}, {kMode, ens}, {kVoices, v6}, {kRate, 0.45f}, {kDepth, 65},
                                      {kDelay, 10}, {kDrift, 50}, {kChar, bbd}, {kTone, -40}});
    program("VINTAGE Murky Dim", {{kMix, 45}, {kMode, dim}, {kVoices, v4}, {kDepth, 60}, {kDelay, 12},
                                  {kChar, bbd}, {kTone, -30}});
    program("VINTAGE Cassette Drift", {{kVoices, v3}, {kRate, 0.2f}, {kDepth, 35}, {kDelay, 12}, {kDrift, 90},
                                       {kChar, warm}, {kTone, -35}});

    // FX: the far ends of every control.
    program("FX Deep Swirl", {{kMix, 55}, {kVoices, v6}, {kRate, 0.18f}, {kDepth, 85}, {kDelay, 20}, {kDrift, 60},
                              {kWidth, 90}, {kChar, warm}, {kTone, -15}, {kLowCut, 100}, {kFb, 15}});
    program("FX Underwater", {{kMix, 65}, {kVoices, v4}, {kRate, 0.25f}, {kDepth, 100}, {kDelay, 18},
                              {kDrift, 40}, {kChar, warm}, {kTone, -70}, {kLowCut, 80}, {kFb, 30}});
    program("FX Haunted Choir", {{kMix, 70}, {kMode, ens}, {kVoices, v6}, {kRate, 0.15f}, {kDepth, 100},
                                 {kDelay, 25}, {kDrift, 100}, {kChar, warm}, {kTone, -25}, {kFb, 35}});
    program("FX Telephone Swirl", {{kOut, 3}, {kMix, 70}, {kVoices, v3}, {kRate, 0.6f}, {kDepth, 70}, {kDelay, 8},
                                   {kChar, bbd}, {kTone, 60}, {kLowCut, 600}});
    program("FX Metallic Shimmer", {{kVoices, v6}, {kRate, 2}, {kDepth, 20}, {kDelay, 3}, {kTone, 40},
                                    {kLowCut, 300}, {kFb, 70}});
    program("FX Drunk Tape", {{kMix, 80}, {kRate, 0.35f}, {kDepth, 100}, {kDelay, 15}, {kDrift, 100},
                              {kChar, bbd}, {kTone, -30}, {kLowCut, 60}});
    program("FX Spin Ensemble", {{kMix, 60}, {kMode, ens}, {kVoices, v6}, {kRate, 4}, {kDepth, 30}, {kDelay, 6},
                                 {kDrift, 20}});
    program("FX Ghost Wash", {{kMix, 75}, {kMode, dim}, {kVoices, v6}, {kRate, 0.1f}, {kDepth, 100}, {kDelay, 30},
                              {kDrift, 80}, {kChar, warm}, {kTone, -40}, {kFb, 40}});
}

MPC_PLUGIN_ENTRY(Veil)
