// Swarm - detune cloud for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Up to sixteen copies of the input, each held at its own constant pitch offset (a true pitch
// shift, not a chorus's vibrato), so they beat against each other the way detuned oscillators
// do, and each wandering on its own slow random path. From a subtle thickening to a supersaw
// wall from one oscillator to a seasick choir. swarm_dsp.h explains the shifter.
//
// Signal flow (per sample, stereo):
//
//   the input goes into a ring; for each sounding voice v (16 in the cloud, 4 in the interval
//   cloud):
//     pitch_v = Detune x shape_v(Voices) + Drift x drift_v(t) + Wobble x wow(t) (+ Interval)
//     its tap's delay changes by 1 - 2^(pitch_v / 1200) per sample, plus its Smear offset;
//     near the edge of its range it splices to an aligned tap (swarm_dsp.h)
//     read the ring there (cubic), weigh by its equal-power pan at Spread
//
//   cloud = level x sum of the 16;  wet = cloud + Int Level x interval cloud + wash
//   wash  = the feedback loop (below), fed by the cloud
//   wet  -> Low Cut -> Tone -> knee
//   out  = (dry x cos(Mix) + wet x sin(Mix)) x Output   (nothing bends the dry: the knee is the wet's)
//
// Voices. Slot k of the cloud has a fixed pan and a fixed Smear position (the tables below),
// so a Voices change only fades voices in or out; what moves is the detune each voice is
// given, which re-spreads over 60 ms (the flock re-forming). The detunes of N voices are
// symmetric: pairs at +-a, the odd voice of an odd count at 0, the outer pair at +-Detune / 2,
// the inner ones a little irregular so their beats never fall into a pattern.
//
// Drift is the set's drift: peacock::analog::Drift, slow filtered noise per voice, the same
// wander Mirage's and Ember's oscillators have. Wobble is one shared wow (a sine with a little
// of its own drift) that sways the whole cloud together, against the dry, like worn tape.
// Neither is an LFO per voice: nothing in the cloud ever repeats.
//
// Level. Detuned copies of sustained sound add as power, so each voice gets
// sqrt(2 / sum of the voices' fade gains squared) (the 2 undoes the equal-power pan): the wet
// is as loud as the input. Copies of a drum hit a few milliseconds apart add partly as
// amplitude instead; the plugin measures how much and takes it out (controlImpl, "Level").
// Measured within 1.5 dB from 2 to 16 voices on drums and on a chord (tests/check.py, level).
//
// Feedback. The cloud fed straight back into its own ring cannot be bounded by its gains:
// detuned copies that go round again and again stay partly in phase (up then down lands where
// down then up does, at the same delay), so a gain that let a wash ring for seconds also let
// some frequencies grow (measured: a tail held at -11 dBFS for good after its input stopped),
// and a gain safe for those left tails a fraction of a second long. So the cloud feeds a loop
// of its own: four more voices, each with its own ring, each handing what it plays to the
// next. That is a rotation, which can neither gain nor lose, so every pass is exactly the loop
// gain, through a 60 Hz high pass and the Damping low pass, with a knee in each ring. Each voice
// detunes again by its share of Detune and its own drift, and the four detunes and drifts sum
// to zero round the loop, so a tail spreads into a slowly beating wash around the cloud's
// pitches instead of climbing away. A pass takes 31 to 53 ms plus the tap. Feedback sets the
// tail on a log scale (loopGain): measured on a chord after it stops, about 16 dB a second at
// 50 %, 7 at 75 %, 4 at 100 % (Damping 40), after a first drop of 11 dB as the cloud stops.
// The loop is fed sqrt(1 - gain^2) of the cloud, so its rings stay at the cloud's level whatever
// the Feedback, and is heard at Feedback / 2 per voice. The interval cloud is not fed in (it
// would climb into a shimmer: that is Halo's).
//
// Parameters (order and ids are permanent):
//    0 out      Output       -24..12 dB             master level (the host nudges it on load)
//    1 mix      Mix          0..100 %               dry/wet
//    2 voices   Voices       2..16 Voices           copies in the cloud
//    3 detune   Detune       0..100 ct              total spread of their pitches (fine below 20)
//    4 smear    Smear        0..80 ms               how far apart in time the copies sit
//    5 spread   Spread       0..100 %               how far apart in the stereo field
//    6 grain    Grain        0..100 %               smooth shifting to audible grains
//    7 drift    Drift        0..100 %               each copy's own slow pitch wander (to 50 ct)
//    8 drate    Drift Rate   0.02..2 Hz             how fast it wanders
//    9 wobble   Wobble       0..100 %               a shared wow, the whole cloud sways (to 30 ct)
//   10 wrate    Wobble Rate  0.05..8 Hz             its speed
//   11 intvl    Interval     Oct Down..Oct Up       where the second, smaller cloud sits
//   12 intlvl   Int Level    0..100 %               its level (0: off, costs nothing)
//   13 fb       Feedback     0..100 %               the cloud round a detuning loop: a wash
//   14 damp     Damping      0..100 %               darkens each pass of the loop
//   15 tone     Tone         -100..100 %            darker (-) or thinner (+) wet
//   16 lowcut   Low Cut      20..800 Hz             keeps the cloud out of the bass
//   17..32 vp1..vp16  Viz Pitch 1..16               voice k's pitch offset, 0 when it is off
//   33..48 va1..va16  Viz Amp 1..16                 voice k's level
//   49 vlvl     Viz Level    0..1                   wet peak
//   50 dice     Dice         Off/On                 momentary: roll a patch
//   51 dmode    Dice Mode    All..Nudge             what a roll touches

#include "mpc_plugin.h"

#include "dsp/biquad.h"
#include "dsp/math.h"
#include "dsp/smoother.h"

#include "../../../shared/peacock/analog.h"
#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"

#include "swarm_dsp.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

using namespace mpc::dsp;
using swarm::f4;
using swarm::kMainVoices;
using swarm::kIntVoices;
using swarm::kSlots;
using swarm::kSub;
using swarm::kVecs;

namespace {

enum ParamIndex
{
    kOut = 0, kMix, kVoices, kDetune, kSmear, kSpread, kGrain, kDrift, kDriftRate, kWobble, kWobbleRate,
    kInterval, kIntLevel, kFb, kDamp, kTone, kLowCut,
    kVizPitch1, kVizAmp1 = kVizPitch1 + kMainVoices, kVizLevel = kVizAmp1 + kMainVoices,
    kDice, kDiceMode,             // the Dice button (momentary) and what it rolls
    kNumParams,
    kNumSoundParams = kVizPitch1  // what a program carries
};
static_assert(kVizPitch1 == 17 && kVizLevel == 49 && kDice == 50 && kNumParams == 52, "DESIGN.md order");

constexpr int kMinVoices = 2;                 // Voices choice index i is i + 2 voices
constexpr float kDriftCents = 50.0f;          // Drift 100 %: peaks near +-50 ct, 20 ct RMS
constexpr float kWobbleCents = 30.0f;         // Wobble 100 %: +-30 ct
constexpr float kMaxFeedback = 0.992f;        // the loop's gain per pass at Feedback 100 %
constexpr float kPanMakeup = 1.41421356f;     // equal-power pans halve a voice's power; this puts it back
constexpr float kCohSeconds = 1.0f;           // how long the level estimate listens (see Level)

// The Mix law. Every copy in the cloud sits at its own pitch, so the wet is decorrelated from
// the dry and the two add as power, not as amplitude: a straight crossfade (dry + (wet - dry) x
// Mix) loses 3 dB in the middle, and Swarm measured -4.4 LU against the input at Init (Mix 50 %)
// where the set's other 50 % Mix effects lose 0.5 to 2.1 LU. An equal-power crossfade holds the
// sum: the two gains square to 1 at every setting, and 0 and 100 % are exactly as they were.
// Both are computed per block and smoothed in gain space over 20 ms, so Mix still cannot click.
// Nothing limits the sum: at Mix 0 the output is the input x Output, sample for sample, and the
// set's -1 dBFS rule is met by the programs' levels (the wet's own knee bounds the cloud).
inline float wetGain(float mix) { return std::sin(mix * 1.5707963f); }
inline float dryGain(float mix) { return std::cos(mix * 1.5707963f); }
constexpr float kRhoStart = 0.25f;            // its guess before it has heard anything
constexpr float kLoopTailRange = 110.0f;      // how much longer a tail rings at Feedback 100 % than near 0
// The loop voices' own delays: unrelated lengths, so the passes never fall into one echo.
constexpr float kLoopMs[swarm::kLoopVoices] = {31.0f, 37.0f, 43.0f, 53.0f};

enum { kOctDown = 0, kFifthDown, kFourthDown, kFourthUp, kFifthUp, kOctUp, kNumIntervals };
constexpr float kIntervalSemis[kNumIntervals] = {-12.0f, -7.0f, -5.0f, 5.0f, 7.0f, 12.0f};

// Each slot's pan at Spread 100 %. Slots come in pairs on opposite sides, so every even count is
// balanced and every count spreads from the outside in: 2 voices are hard left and right, more
// voices fill in between. Pair p's magnitude is kPairPan[p]; the left voice of an even pair is
// the flat one (see detuneShape), so both sides get flats and sharps.
constexpr float kPairPan[8] = {1.0f, 0.35f, 0.7f, 0.12f, 0.85f, 0.5f, 0.22f, 0.6f};
// Each slot's place within Smear (0: no offset, 1: the full Smear). Pairs share one, mirrored,
// so the two sides of the cloud lag by the same amount on average.
constexpr float kPairSmear[8] = {0.4f, 0.8f, 0.15f, 0.65f, 0.3f, 0.95f, 0.05f, 0.55f};
// Inner pairs sit a little off the even grid, so the beats between them never fall in step.
constexpr float kPairJitter[8] = {0.0f, 0.09f, -0.07f, 0.05f, -0.1f, 0.06f, -0.04f, 0.08f};
// The interval cloud sits a little behind the cloud, the way a second section answers.
constexpr float kIntervalLagMs = 7.0f;
// The fastest Smear moves a tap, in delay per sample: 0.06 bends the pitch by about a semitone.
constexpr float kSmearBend = 0.06f;

// Slot k's pitch, in units of Detune, when n voices sound: -0.5 .. 0.5, symmetric.
float detuneShape(int n, int k)
{
    if ((n & 1) && k == n - 1) return 0.0f;           // the odd voice of an odd count: in tune
    const int p = k / 2;
    float a = 0.5f * (float)(n - 1 - 2 * p) / (float)(n - 1);
    a *= 1.0f + kPairJitter[p];
    const bool left = (k & 1) == 0;
    const bool flat = ((p & 1) == 0) == left;
    return flat ? -a : a;
}

float slotPan(int k) { return (((k / 2) & 1) == 0) == ((k & 1) == 0) ? -kPairPan[k / 2] : kPairPan[k / 2]; }
float slotSmear(int k) { return (k & 1) ? 1.0f - kPairSmear[k / 2] : kPairSmear[k / 2]; }

// Viz Pitch: 42 frames, 0 for a voice that is off, 1..41 its height with 21 on the horizon (no
// offset). The scale is a square root of the offset up to +-60 ct, so a 15 ct cloud still
// spreads over a third of the sky.
constexpr int kPitchFrames = 42;
constexpr float kVizCents = 60.0f;
constexpr int kAmpFrames = 16;

} // namespace

class Swarm : public mpc::Plugin
{
public:
    Swarm() : mpc::Plugin(makeInfo())
    {
        using mpc::boolParam;
        using mpc::choiceParam;
        using mpc::floatParam;
        using mpc::logParam;
        // The defaults are Init: eight voices 15 ct apart, drifting gently, half wet.
        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(floatParam("mix", "Mix", 0.0f, 100.0f, 50.0f, "%", 0));
        std::vector<std::string> counts;
        for (int v = kMinVoices; v <= kMainVoices; ++v) counts.push_back(std::to_string(v) + " Voices");
        // The labels carry the word "Voices" so the SDK tools never read them as numbers.
        addParam(choiceParam("voices", "Voices", counts, 8 - kMinVoices));
        // Skew 0.5: the first 45 % of the knob covers 0..20 ct, where detune is subtle.
        addParam(floatParam("detune", "Detune", 0.0f, 100.0f, 15.0f, "ct", 1, 0.5f));
        addParam(floatParam("smear", "Smear", 0.0f, 80.0f, 4.0f, "ms", 1, 0.5f));
        addParam(floatParam("spread", "Spread", 0.0f, 100.0f, 80.0f, "%", 0));
        addParam(floatParam("grain", "Grain", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("drift", "Drift", 0.0f, 100.0f, 20.0f, "%", 0));
        addParam(logParam("drate", "Drift Rate", 0.02f, 2.0f, 0.2f, "Hz", 2));
        addParam(floatParam("wobble", "Wobble", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("wrate", "Wobble Rate", 0.05f, 8.0f, 0.5f, "Hz", 2));
        addParam(choiceParam("intvl", "Interval", {"Oct Down", "5th Down", "4th Down", "4th Up", "5th Up", "Oct Up"},
                             kOctDown));
        addParam(floatParam("intlvl", "Int Level", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("fb", "Feedback", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("damp", "Damping", 0.0f, 100.0f, 40.0f, "%", 0));
        addParam(floatParam("tone", "Tone", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(logParam("lowcut", "Low Cut", 20.0f, 800.0f, 60.0f, "Hz", 0));
        for (int k = 0; k < kMainVoices; ++k)
        {
            const std::string id = "vp" + std::to_string(k + 1), name = "Viz Pitch " + std::to_string(k + 1);
            addParam(peacock::vizParam(id.c_str(), name.c_str()));
        }
        for (int k = 0; k < kMainVoices; ++k)
        {
            const std::string id = "va" + std::to_string(k + 1), name = "Viz Amp " + std::to_string(k + 1);
            addParam(peacock::vizParam(id.c_str(), name.c_str()));
        }
        addParam(peacock::vizParam("vlvl", "Viz Level"));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Swarm: parameter count mismatch");

        for (int k = 0; k < kSlots; ++k)
        {
            const int s = k < kMainVoices ? k : (k - kMainVoices) % 4;
            pan_[k] = slotPan(s);
            smearPos_[k] = slotSmear(s);
        }
        addPrograms();
        setupDice();
    }

    // One program: Init's values with `overrides` on top, so a row names only what differs and
    // always carries every sound parameter (Veil's keyed rows). The vector stops before the Viz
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

    // What the Dice may roll and over what range (shared/peacock/dice.h).
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        auto v = [](int n) { return (float)(n - kMinVoices); };
        d.pick(kVoices, kDiceSound, {v(3), v(4), v(5), v(6), v(6), v(8), v(8), v(8), v(10), v(12), v(12), v(16)});
        d.log(kDetune, kDiceSound, 4.0f, 60.0f);
        d.log(kSmear, kDiceSound, 1.0f, 40.0f);
        d.lin(kSpread, kDiceSound, 40.0f, 100.0f);
        d.lin(kGrain, kDiceSound, 0.0f, 70.0f).rest(0.0f, 0.5f);
        d.pick(kInterval, kDiceSound, {kOctDown, kOctDown, kFifthDown, kFourthUp, kFifthUp, kOctUp, kOctUp});
        d.lin(kIntLevel, kDiceSound, 15.0f, 70.0f).rest(0.0f, 0.6f);
        d.lin(kTone, kDiceSound, -50.0f, 30.0f).rest(0.0f, 0.5f);
        d.lin(kFb, kDiceSound, 0.0f, 60.0f).rest(0.0f, 0.6f);
        d.lin(kDamp, kDiceSound, 20.0f, 70.0f);
        d.log(kLowCut, kDiceSound, 30.0f, 250.0f);

        d.lin(kDrift, kDiceMotion, 0.0f, 70.0f).rest(0.0f, 0.15f);
        d.log(kDriftRate, kDiceMotion, 0.05f, 1.2f);
        d.lin(kWobble, kDiceMotion, 0.0f, 50.0f).rest(0.0f, 0.5f);
        d.log(kWobbleRate, kDiceMotion, 0.1f, 3.0f);
    }

    // A press of Dice (audio thread).
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clampIndex(getInt(kDiceMode), peacock::kNumDiceModes);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = sampleRate;
        ring_.prepare(1 << 14);                       // 371 ms: Smear 80 + range 40 + search, with room
        an_.prepare(1 << 12);
        loop_.prepare(1 << 14);                       // the loop: 53 + range 40 + search
        loopAn_.prepare(1 << 12);
        for (int j = 0; j < kVecs; ++j)
            for (int l = 0; l < 4; ++l)
            {
                const int s = 4 * j + l;
                drift_[j].seed(l, 0x51A7u + 7919u * (uint32_t)s);
            }
        wobDrift_.seed(0, 0xB0BB1Eu);
        const float ctl = (float)sampleRate / (float)kSub;
        aFade_ = 1.0f - std::exp(-1.0f / (0.025f * ctl));
        aShape_ = 1.0f - std::exp(-1.0f / (0.06f * ctl));
        aGlide_ = 1.0f - std::exp(-1.0f / (0.04f * ctl));
        aSmear_ = 1.0f - std::exp(-1.0f / (0.06f * ctl));
        aCut_ = 1.0f - std::exp(-1.0f / (0.03f * ctl));
        smearStepMs_ = kSmearBend * 1000.0f / ctl;
        aCoh_ = 1.0f - std::exp(-1.0f / (kCohSeconds * ctl));
        rho_ = kRhoStart;
        cohP_ = cohE_ = cohD_ = 0.0f;
        sums_ = Sums{};

        mixW_.setTime(20.0f, sampleRate); mixW_.snap(wetGain(get(kMix) * 0.01f));
        mixD_.setTime(20.0f, sampleRate); mixD_.snap(dryGain(get(kMix) * 0.01f));
        gain_.setTime(20.0f, sampleRate); gain_.snap(dbToGain(get(kOut)));
        fb_.setTime(30.0f, sampleRate);
        fb_.snap(get(kFb) * 0.01f);
        tone_ = get(kTone) * 0.01f;
        toneDark_ = std::fmin(std::fmax(-10.0f * tone_, 0.0f), 1.0f);
        toneThin_ = std::fmin(std::fmax(10.0f * tone_, 0.0f), 1.0f);
        toneLpA_ = onePole(20000.0f * std::pow(0.06f, std::fmax(-tone_, 0.0f)));
        toneHpA_ = onePole(1000.0f * std::fmax(tone_ * tone_ * (tone_ > 0.0f ? 1.0f : 0.0f), 0.01f));
        fbHpA_ = onePole(60.0f);

        duckLen_ = (int)(0.01 * sampleRate);
        for (peacock::VizValue& z : vizPitch_) z.prepare(sampleRate, 0.0f, 20.0f);
        for (peacock::VizValue& z : vizAmp_) z.prepare(sampleRate, 250.0f, 20.0f);
        vizLevel_.prepare(sampleRate, 300.0f);
        readParams();
        snapControl();
        ring_.clear();
        an_.clear();
        clearDspState();
    }

    // Called on resume and after a program change or state load. The clear itself runs in
    // process() between a 10 ms fade of the wet out and a 10 ms fade back in, so a program
    // change never clicks.
    void reset() override
    {
        clearRequested_.store(true, std::memory_order_release);
        for (peacock::VizValue& z : vizPitch_) z.reset();
        for (peacock::VizValue& z : vizAmp_) z.reset();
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
        if (clearRequested_.exchange(false, std::memory_order_acq_rel) && duckLeft_ == 0) duckLeft_ = 2 * duckLen_;

        // ----- per block: parameters ----------------------------------------------------------
        readParams();
        mixW_.setTarget(wetGain(get(kMix) * 0.01f));
        mixD_.setTarget(dryGain(get(kMix) * 0.01f));
        gain_.setTarget(dbToGain(get(kOut)));
        fb_.setTarget(fbAmount_);

        // Low Cut: a 2-pole high pass on the wet, its cutoff smoothed in the log domain over
        // ~30 ms in control() (per block, as Veil's is, a jump clicked at a 512 block: measured).
        // Tone: a smoothed tilt, a one-pole low pass (darker, 20 kHz down to 1.2 kHz) or high
        // pass (thinner, 10 Hz up to 1 kHz along 1000 x tone^2). Both filters always run and the
        // first tenth of each side blends its filter in. Blends and coefficients ramp across the
        // block, so at 0 the wet passes untouched and nothing steps or kinks on the way through.
        // (Switched in and out at 0 with coefficients set per block, as Veil's are, a sweep
        // through 0 clicked at -37 dB, measured; the high pass, its cutoff falling towards 0 Hz,
        // froze holding an offset.)
        tone_ += (get(kTone) * 0.01f - tone_) * (1.0f - std::exp(-(float)n / (0.03f * (float)sr_)));
        const float dark = tone_ < 0.0f ? -tone_ : 0.0f, thin = tone_ > 0.0f ? tone_ : 0.0f;
        const float inv = 1.0f / (float)n;
        const float lpStep = (onePole(20000.0f * std::pow(0.06f, dark)) - toneLpA_) * inv;
        const float hpStep = (onePole(1000.0f * std::fmax(thin * thin, 0.01f)) - toneHpA_) * inv;
        const float darkStep = (std::fmin(10.0f * dark, 1.0f) - toneDark_) * inv;
        const float thinStep = (std::fmin(10.0f * thin, 1.0f) - toneThin_) * inv;
        // Damping: the loop's low pass, 18 kHz at 0 % down to 1.2 kHz at 100 %.
        const float dampA = onePole(18000.0f * std::pow(1200.0f / 18000.0f, get(kDamp) * 0.01f));

        const bool levelGliding = mixW_.isSmoothing() || mixD_.isSmoothing() || gain_.isSmoothing();
        const float wetFixed = mixW_.value(), dryFixed = mixD_.value(), gainFixed = gain_.value();
        float peak = 0.0f;
        Sums sum = sums_;                   // this sub-block's sums for the level and the loop
        float corr = corr_, corrStep = corrStep_;

        // ----- per sample ---------------------------------------------------------------------
        for (int i = 0; i < n; ++i)
        {
            if (subLeft_ == 0)
            {
                sums_ = sum;
                corr_ = corr;
                control();
                sum = Sums{};
                corrStep = corrStep_;
                subLeft_ = kSub;
            }
            --subLeft_;

            // A program change: the wet fades out, the plugin clears, the wet fades back in. The
            // loop's input fades with it, so its emptied rings fill from silence.
            float duck = 1.0f;
            if (duckLeft_ > 0)
            {
                if (--duckLeft_ == duckLen_) clearDspState();
                duck = swarm::smoothstep((float)std::abs(duckLeft_ - duckLen_) / (float)duckLen_);
            }

            const float dryL = inL[i], dryR = inR[i];   // read before writing (in place)
            float wetMix = wetFixed, dryMix = dryFixed, gain = gainFixed;
            if (levelGliding) { wetMix = mixW_.process(); dryMix = mixD_.process(); gain = gain_.process(); }

            ring_.put(dryL, dryR);
            an_.push(dryL + dryR);

            f4 aL{}, aR{};
            for (int q = 0; q < numRunMain_; ++q) bank_.step(runMain_[q], ring_, aL, aR, sum.pw);
            const float ml = swarm::hsum(aL), mr = swarm::hsum(aR);
            float wet[2] = {ml, mr};
            if (bank_.run[swarm::kIntVec])
            {
                f4 bL{}, bR{};
                bank_.step(swarm::kIntVec, ring_, bL, bR, sum.pw);
                wet[0] += swarm::hsum(bL);
                wet[1] += swarm::hsum(bR);
            }

            sum.cl += wet[0] * wet[0] + wet[1] * wet[1];
            corr += corrStep;
            wet[0] *= corr;
            wet[1] *= corr;

            // The loop (see Feedback above). Its rings always take the cloud, so it starts from
            // the present whenever Feedback comes up.
            const float cL = ml * corr * duck, cR = mr * corr * duck;
            if (bank_.run[swarm::kLoopVec])
            {
                const float fb = fb_.process();
                if (fb != feedFor_)                   // only while Feedback moves
                {
                    feedFor_ = fb;
                    loopGain_ = loopGain(fb);
                    feed_ = std::sqrt(1.0f - loopGain_ * loopGain_);
                }
                const float g = loopGain_, feed = feed_;
                f4 yL{}, yR{}, unused{};
                bank_.step(swarm::kLoopVec, loop_, yL, yR, unused);
                wet[0] += 0.5f * fb * swarm::hsum(yL);
                wet[1] += 0.5f * fb * swarm::hsum(yR);
                const f4 nL = __builtin_shufflevector(yL, yL, 1, 2, 3, 0);   // voice k hears voice k + 1
                const f4 nR = __builtin_shufflevector(yR, yR, 1, 2, 3, 0);
                loopHpL_ += fbHpA_ * (nL - loopHpL_);
                loopHpR_ += fbHpA_ * (nR - loopHpR_);
                loopLpL_ += dampA * ((nL - loopHpL_) - loopLpL_);
                loopLpR_ += dampA * ((nR - loopHpR_) - loopLpR_);
                const f4 wL = swarm::kneeClip(feed * cL + g * loopLpL_);
                const f4 wR = swarm::kneeClip(feed * cR + g * loopLpR_);
                loop_.put(wL, wR);
                loopAn_.push(wL + wR);
            }
            else
            {
                fb_.process();
                const f4 wL = f4{} + cL, wR = f4{} + cR;
                loop_.put(wL, wR);
                loopAn_.push(wL + wR);
            }

            wet[0] = lowCut_[0].process(wet[0]);
            wet[1] = lowCut_[1].process(wet[1]);
            toneLpA_ += lpStep;
            toneHpA_ += hpStep;
            toneDark_ += darkStep;
            toneThin_ += thinStep;
            for (int c = 0; c < 2; ++c)
            {
                toneLp_[c] += toneLpA_ * (wet[c] - toneLp_[c]);
                const float y = wet[c] + toneDark_ * (toneLp_[c] - wet[c]);
                toneHp_[c] += toneHpA_ * (y - toneHp_[c]);
                wet[c] = y - toneThin_ * toneHp_[c];
            }

            wet[0] = swarm::kneeClip(wet[0]);    // the cloud's peaks bend before full scale
            wet[1] = swarm::kneeClip(wet[1]);

            wet[0] *= duck;
            wet[1] *= duck;

            const float a = std::fabs(wet[0]) > std::fabs(wet[1]) ? std::fabs(wet[0]) : std::fabs(wet[1]);
            if (a > peak) peak = a;
            outL[i] = (dryL * dryMix + wet[0] * wetMix) * gain;
            outR[i] = (dryR * dryMix + wet[1] * wetMix) * gain;
        }

        sums_ = sum;
        corr_ = corr;

        // ----- per block: visualiser -----------------------------------------------------------
        for (int k = 0; k < kMainVoices; ++k)
        {
            const bool on = onS_[k] > 0.02f;
            float pitch = 0.0f, amp = 0.0f;
            if (on)
            {
                const float c = centsNow_[k];
                const float mag = std::sqrt(std::fmin(std::fabs(c), kVizCents) / kVizCents);
                const float u = 0.5f + 0.5f * (c < 0.0f ? -mag : mag);
                pitch = (1.0f + std::round(u * (float)(kPitchFrames - 2))) / (float)(kPitchFrames - 1);
                const float lvl = peacock::levelToUnit(0.5f * swarm::Bank::get(bank_.peak, k) * onS_[k], -48.0f);
                amp = std::round(lvl * (float)(kAmpFrames - 1)) / (float)(kAmpFrames - 1);
            }
            vizPitch_[k].update(*this, kVizPitch1 + k, pitch, n);
            vizAmp_[k].update(*this, kVizAmp1 + k, amp, n);
        }
        for (int j = 0; j < kVecs; ++j) bank_.peak[j] = f4{};
        vizLevel_.update(*this, kVizLevel, peacock::levelToUnit(peak), n);
        dice_.publish(n, (float)sr_, [this](int i) { notifyHostParameterChanged(i); });
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Swarm";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 's', 'W', 'm');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.tailSamples = 0;   // unknown: depends on Feedback
        return info;
    }

    static int clampIndex(int i, int n) { return i < 0 ? 0 : (i >= n ? n - 1 : i); }

    // The loop's gain per pass. Feedback sets how long a wash rings, on a log scale: a pass
    // takes about 60 ms, so 0.985 at 100 % rings for about 27 s before Damping takes its share,
    // and every quarter of the knob cuts that by about 3.2 (50 %: 0.85, 2.6 s). A plain
    // Feedback x 0.985 left half the knob without a tail (measured: gone in 0.3 s at 50 %).
    static float loopGain(float fb) { return std::pow(kMaxFeedback, std::pow(kLoopTailRange, 1.0f - fb)); }

    float onePole(float hz) const
    {
        const float a = 1.0f - std::exp(-2.0f * 3.14159265f * hz / (float)sr_);
        return a > 1.0f ? 1.0f : a;
    }

    void setLowCut(float hz)
    {
        const BiquadCoeffs c = BiquadCoeffs::highpass(sr_, hz);
        for (int ch = 0; ch < 2; ++ch) lowCut_[ch].setCoeffs(c);
    }

    // Once per block: the parameters control() works from.
    void readParams()
    {
        voices_ = kMinVoices + clampIndex(getInt(kVoices), kMainVoices - kMinVoices + 1);
        cutTarget_ = get(kLowCut);
        detune_ = get(kDetune);
        smearMs_ = get(kSmear);
        spread_ = get(kSpread) * 0.01f;
        grain_ = get(kGrain) * 0.01f;
        driftAmt_ = get(kDrift) * 0.01f;
        wobbleAmt_ = get(kWobble) * 0.01f;
        intLevel_ = get(kIntLevel) * 0.01f;
        interval_ = clampIndex(getInt(kInterval), kNumIntervals);
        fbAmount_ = get(kFb) * 0.01f;
        const float ctl = (float)sr_ / (float)kSub;
        const float driftRate = get(kDriftRate);
        if (driftRate != driftRateSet_)
        {
            driftRateSet_ = driftRate;
            for (auto& dr : drift_) dr.setRate(driftRate, ctl);
        }
        const float wobRate = get(kWobbleRate);
        wobInc_ = wobRate / ctl;
        if (wobRate != wobRateSet_)
        {
            wobRateSet_ = wobRate;
            wobDrift_.setRate(0.5f * wobRate, ctl);
        }
        // Grain: the splice rules. At 0 a tap lives as long as its range allows and every new one
        // is aligned by correlation; towards 100 % taps are cut short (1.5 s down to 25 ms), a
        // growing share of splices (Grain squared) skip the alignment and land anywhere in a wider
        // range, and they cross in 2.5 ms instead of 12: audible grains, at every pitch. (Making
        // the search narrower instead left high notes smooth while low ones went grainy:
        // measured flat from Grain 25 to 50 at 1 kHz.)
        const float g = grain_;
        const float ms = 0.001f * (float)sr_;
        const float W = (16.0f + 24.0f * g) * ms;
        const float Wi = W > 30.0f * ms ? W : 30.0f * ms;
        const float life = g > 0.002f ? 1500.0f * std::pow(25.0f / 1500.0f, g) * ms : 0.0f;
        for (int i = 0; i < 3; ++i)
        {
            swarm::SpliceRule* r = &rules_[i];
            const float w = i == 0 ? W : Wi;
            r->dmin = 8.0f;
            r->dmax = 8.0f + w;
            r->xfade = (12.0f - 9.5f * g) * ms;
            // The search spans a period of 50 Hz in the cloud; the interval and loop voices,
            // which splice far more often (an octave up crosses its range every 30 ms), look
            // within 10 ms, a period of 100 Hz, at half the cost.
            const float cap = (i == 0 ? 20.0f : 10.0f) * ms;
            r->span = 0.5f * w < cap ? 0.5f * w : cap;
            r->scatter = 0.8f * w * g;
            r->life = life;
            r->align = 1.0f - g * g;
        }
    }

    // Every kSub samples: smooth the slow targets, move the drift and the wow, set where every
    // voice goes over the next kSub samples, and decide its splices. Runs on absolute sample
    // time, so the result does not depend on the host's block size.
    void control() { controlImpl(false); }
    void snapControl() { controlImpl(true); }

    void controlImpl(bool snap)
    {
        if (!snap) bank_.advance(kSub);   // first: it reads the last sub-block's run, rate and ramps
        const int n = voices_;
        auto glide = [snap](float& v, float target, float a) { v = snap ? target : v + (target - v) * a; };

        if (snap || std::fabs(lowCutHz_ - cutTarget_) > 1.0e-3f * cutTarget_)
        {
            lowCutHz_ = snap ? cutTarget_ : lowCutHz_ * std::pow(cutTarget_ / lowCutHz_, aCut_);
            setLowCut(lowCutHz_);
        }

        // Which voices sound, each with its fade gain.
        float sumSq = 0.0f;
        for (int k = 0; k < kMainVoices; ++k)
        {
            const float target = k < n ? 1.0f : 0.0f;
            glide(onS_[k], target, aFade_);
            if (std::fabs(onS_[k] - target) < 1.0e-5f) onS_[k] = target;
            sumSq += onS_[k] * onS_[k];
            if (k < n) glide(shapeS_[k], detuneShape(n, k), aShape_);
        }
        const float norm = kPanMakeup / std::sqrt(sumSq > 1.0f ? sumSq : 1.0f);

        glide(detuneS_, detune_, aGlide_);
        glide(driftS_, driftAmt_, aGlide_);
        glide(wobbleS_, wobbleAmt_, aGlide_);
        // Smear moves every tap, so it bends the pitch while it moves: two poles, so the bend
        // starts and ends smoothly, and at most kSmearBend (about a semitone) however far it goes.
        glide(smearS1_, smearMs_, aSmear_);
        if (snap) smearS_ = smearMs_;
        else
        {
            const float step = (smearS1_ - smearS_) * aSmear_;
            smearS_ += step > smearStepMs_ ? smearStepMs_ : (step < -smearStepMs_ ? -smearStepMs_ : step);
        }
        if (snap || std::fabs(spreadS_ - spread_) > 1.0e-5f || !pansSet_)
        {
            glide(spreadS_, spread_, aGlide_);
            for (int k = 0; k < kSlots; ++k) equalPowerPan(pan_[k] * spreadS_, panL_[k], panR_[k]);
            pansSet_ = true;
        }

        // The interval cloud: a change of Interval fades it out, moves it while silent, and
        // fades it back in, rather than sliding it a fifth or an octave.
        if (snap) intShown_ = interval_;
        if (interval_ != intShown_ && intS_ < 1.0e-4f) intShown_ = interval_;
        glide(intS_, interval_ == intShown_ ? intLevel_ : 0.0f, aFade_);
        if (intS_ < 1.0e-5f && intLevel_ == 0.0f) intS_ = 0.0f;
        const float intCents = 100.0f * kIntervalSemis[intShown_];

        // Drift and wow, once per control period.
        f4 dv[kVecs];
        for (int j = 0; j < kVecs; ++j) dv[j] = drift_[j].next();
        wobPhase_ += wobInc_;
        if (wobPhase_ >= 1.0f) wobPhase_ -= 1.0f;
        const float wob = 0.8f * peacock::analog::sinTurns(wobPhase_) + 0.35f * wobDrift_.next();

        const float driftC = driftS_ * kDriftCents, wobC = wobbleS_ * kWobbleCents * wob;
        float cents[kSlots];
        for (int k = 0; k < kMainVoices; ++k) cents[k] = detuneS_ * shapeS_[k] + driftC * dv[k >> 2][k & 3] + wobC;
        for (int j = 0; j < kIntVoices; ++j)
        {
            const int k = kMainVoices + j;
            cents[k] = intCents + detuneS_ * detuneShape(4, j) + driftC * dv[k >> 2][k & 3] + wobC;
        }
        // The loop's voices: their share of Detune and their own drift, both summing to zero
        // round the loop, and no wow (the cloud that feeds them has it already).
        {
            const f4 lv = dv[swarm::kLoopVec];
            const float mean = 0.25f * swarm::hsum(lv);
            for (int j = 0; j < swarm::kLoopVoices; ++j)
                cents[swarm::kLoopSlot + j] = detuneS_ * detuneShape(4, j) + driftC * (lv[j] - mean);
        }
        for (int k = 0; k < kMainVoices; ++k) centsNow_[k] = cents[k];

        // Where each voice goes by the end of this period.
        float rateEnd[kSlots], offEnd[kSlots], glEnd[kSlots], grEnd[kSlots];
        for (int j = 0; j < kVecs; ++j)
        {
            f4 cj;
            for (int l = 0; l < 4; ++l) cj[l] = cents[4 * j + l];
            const f4 r = 1.0f - peacock::analog::fastExp2(cj * (1.0f / 1200.0f));
            for (int l = 0; l < 4; ++l) rateEnd[4 * j + l] = r[l];
        }
        const float ms = 0.001f * (float)sr_;
        for (int k = 0; k < kMainVoices; ++k)
        {
            const float g = onS_[k] * norm;
            glEnd[k] = g * panL_[k];
            grEnd[k] = g * panR_[k];
            offEnd[k] = smearS_ * ms * smearPos_[k];
        }
        for (int j = 0; j < kIntVoices; ++j)
        {
            const int k = kMainVoices + j;
            const float g = 0.5f * kPanMakeup * intS_;   // four voices: power Int Level squared of the cloud's
            glEnd[k] = g * panL_[k];
            grEnd[k] = g * panR_[k];
            offEnd[k] = (kIntervalLagMs + smearS_ * smearPos_[k]) * ms;
        }
        // The loop's voices are summed lane by lane in process(): unit gains, no pan (each keeps
        // the left and right it was fed).
        const bool loopOn = fbAmount_ > 0.0f || fb_.value() > 0.0f || fb_.isSmoothing();
        for (int j = 0; j < swarm::kLoopVoices; ++j)
        {
            const int k = swarm::kLoopSlot + j;
            glEnd[k] = grEnd[k] = loopOn ? 1.0f : 0.0f;
            offEnd[k] = kLoopMs[j] * ms;
        }

        // Level. The gains above make the wet as loud as the input when the voices are unrelated
        // (detuned sustained sound adds as power). Copies of a drum hit a few milliseconds apart
        // are not unrelated below a few hundred hertz: they add partly as amplitude, and 16
        // voices of a drum loop came out 5 to 6 dB louder than 2 (measured). So the plugin
        // listens: it compares the power the cloud makes with the sum of its voices' own powers,
        // and the excess, over what the voice gains would give fully in-phase copies, is how
        // coherent the copies are (rho, up to 1, averaged over kCohSeconds so a slow beat is not
        // flattened). The wet is scaled by 1 / sqrt(1 + rho x that in-phase excess), the
        // excess taken from the gains each control period, so a Voices change is levelled at
        // once and only rho is slow. Copies that partly cancel (two unshifted taps whose delays
        // put a kick's fundamental out of phase: 1.7 dB down, measured) make rho negative; the
        // lift that gives is held to 1.5 dB.
        if (!snap)
        {
            const float ind = swarm::hsum(sums_.pw);
            if (ind > (float)kSub * 1.0e-10f)
            {
                cohP_ += aCoh_ * (ind - cohP_);
                cohE_ += aCoh_ * ((sums_.cl - ind) - cohE_);
                cohD_ += aCoh_ * (inPhaseExcess(bank_) * ind - cohD_);
                if (cohD_ > 0.05f * cohP_)
                {
                    const float r = cohE_ / cohD_;
                    rho_ = r < -1.0f ? -1.0f : (r > 1.0f ? 1.0f : r);
                }
            }
        }
        rhoS_ += snap ? rho_ - rhoS_ : aCoh_ * (rho_ - rhoS_);    // a second pole: beats barely move it
        const float excess = 1.0f + rhoS_ * inPhaseExcess(glEnd, grEnd);
        const float corrTarget = 1.0f / std::sqrt(excess > 0.7f ? excess : 0.7f);
        if (snap) { corr_ = corrTarget; corrStep_ = 0.0f; }
        else corrStep_ = (corrTarget - corr_) * (1.0f / (float)kSub);

        // Which vectors run: any lane heard now or about to be.
        numRunMain_ = 0;
        bool active[kSlots], starting[kVecs];
        for (int j = 0; j < kVecs; ++j)
        {
            bool on = false;
            for (int l = 0; l < 4; ++l)
            {
                const int k = 4 * j + l;
                on = on || glEnd[k] != 0.0f || grEnd[k] != 0.0f || swarm::Bank::get(bank_.gl, k) != 0.0f
                        || swarm::Bank::get(bank_.gr, k) != 0.0f;
            }
            if (j == swarm::kLoopVec) on = loopOn;
            if (j == swarm::kLoopVec && on && !bank_.run[j])
                loopHpL_ = loopHpR_ = loopLpL_ = loopLpR_ = f4{};   // a loop starting again starts clean
            starting[j] = on && !bank_.run[j];
            bank_.run[j] = on;
            if (on && j < swarm::kMainVecs) runMain_[numRunMain_++] = j;
            for (int l = 0; l < 4; ++l) active[4 * j + l] = on;
        }

        if (snap)
        {
            for (int k = 0; k < kSlots; ++k)
            {
                swarm::Bank::set(bank_.rate, k, rateEnd[k]);
                swarm::Bank::set(bank_.off, k, offEnd[k]);
                swarm::Bank::set(bank_.gl, k, glEnd[k]);
                swarm::Bank::set(bank_.gr, k, grEnd[k]);
            }
            for (int j = 0; j < kVecs; ++j)
                bank_.rateStep[j] = bank_.offStep[j] = bank_.glStep[j] = bank_.grStep[j] = f4{};
            bank_.reset(rules_);
        }
        else
        {
            bank_.splice(kSub, rateEnd, active, rules_, swarm::InputSource{ring_, an_}, loop_, loopAn_);
            const float inv = 1.0f / (float)kSub;
            for (int j = 0; j < kVecs; ++j)
            {
                if (!bank_.run[j])
                {
                    bank_.rateStep[j] = bank_.offStep[j] = bank_.glStep[j] = bank_.grStep[j] = f4{};
                    continue;
                }
                f4 r, o, l, rr;
                for (int q = 0; q < 4; ++q)
                {
                    const int k = 4 * j + q;
                    r[q] = rateEnd[k];
                    o[q] = offEnd[k];
                    l[q] = glEnd[k];
                    rr[q] = grEnd[k];
                }
                if (starting[j])
                {
                    // Stopped, its pitch and Smear offset stayed where they were; jumped to now,
                    // silent, rather than swept there over one period as its gains come up
                    // (that swept fast enough to click, -50 dB: measured on program changes).
                    bank_.rate[j] = r;
                    bank_.off[j] = o;
                }
                bank_.rateStep[j] = (r - bank_.rate[j]) * inv;
                bank_.offStep[j] = (o - bank_.off[j]) * inv;
                bank_.glStep[j] = (l - bank_.gl[j]) * inv;
                bank_.grStep[j] = (rr - bank_.gr[j]) * inv;
            }
        }

        sums_ = Sums{};
    }

    // How much louder than the sum of their own powers the voices would be if they were all
    // the same signal: (sum of gains)^2 over sum of squared gains, less one, per channel and
    // per cloud (the interval cloud is at another pitch, never in phase with the cloud).
    static float inPhaseExcess(const float* gl, const float* gr)
    {
        float sl = 0.0f, sr = 0.0f, il = 0.0f, ir = 0.0f, sq = 0.0f;
        for (int k = 0; k < swarm::kLoopSlot; ++k)
        {
            if (k < kMainVoices) { sl += gl[k]; sr += gr[k]; }
            else { il += gl[k]; ir += gr[k]; }
            sq += gl[k] * gl[k] + gr[k] * gr[k];
        }
        return sq > 1.0e-12f ? (sl * sl + sr * sr + il * il + ir * ir) / sq - 1.0f : 0.0f;
    }
    static float inPhaseExcess(const swarm::Bank& b)
    {
        float gl[kSlots], gr[kSlots];
        for (int k = 0; k < kSlots; ++k)
        {
            gl[k] = swarm::Bank::get(b.gl, k);
            gr[k] = swarm::Bank::get(b.gr, k);
        }
        return inPhaseExcess(gl, gr);
    }

    // Empties the loop (behind the duck) and every filter memory, and starts every tap afresh.
    // The input ring is kept: it holds only the input, which the new taps can read at once.
    // (Emptied, it clicked: each tap stepped from silence into the sound as the point where
    // the writing restarted passed it, 10 to 100 ms after the change, measured.)
    void clearDspState()
    {
        loop_.clear();
        loopAn_.clear();
        bank_.reset(rules_);
        for (int c = 0; c < 2; ++c)
        {
            lowCut_[c].reset();
            toneLp_[c] = toneHp_[c] = 0.0f;
        }
        loopHpL_ = loopHpR_ = loopLpL_ = loopLpR_ = f4{};
    }

    double sr_ = 44100.0;
    swarm::Ring ring_;
    swarm::Analysis an_;
    swarm::LoopRings loop_;
    swarm::Analysis4 loopAn_;
    swarm::Bank bank_;
    swarm::SpliceRule rules_[3];            // the cloud's, the interval cloud's, the loop's
    peacock::analog::Drift<f4> drift_[kVecs];
    peacock::analog::Drift<float> wobDrift_;

    // per block
    int voices_ = 8, interval_ = 0;
    float detune_ = 15.0f, smearMs_ = 4.0f, spread_ = 0.8f, grain_ = 0.0f, driftAmt_ = 0.2f, wobbleAmt_ = 0.0f;
    float intLevel_ = 0.0f, fbAmount_ = 0.0f;
    float driftRateSet_ = -1.0f, wobRateSet_ = -1.0f, wobInc_ = 0.0f;

    // per control period
    int subLeft_ = 0;
    float aFade_ = 0.1f, aShape_ = 0.1f, aGlide_ = 0.1f, aSmear_ = 0.1f, smearStepMs_ = 0.04f, smearS1_ = 0.0f;
    float onS_[kMainVoices] = {};
    float shapeS_[kMainVoices] = {};
    float centsNow_[kMainVoices] = {};
    float pan_[kSlots] = {}, smearPos_[kSlots] = {}, panL_[kSlots] = {}, panR_[kSlots] = {};
    float detuneS_ = 0.0f, driftS_ = 0.0f, wobbleS_ = 0.0f, smearS_ = 0.0f, spreadS_ = 0.0f, intS_ = 0.0f;
    bool pansSet_ = false;
    int intShown_ = 0;
    float wobPhase_ = 0.0f;
    int runMain_[swarm::kMainVecs] = {0, 1, 2, 3};
    int numRunMain_ = 0;
    float aCoh_ = 0.001f, rho_ = 0.0f, rhoS_ = 0.0f, cohP_ = 0.0f, cohE_ = 0.0f, cohD_ = 0.0f;
    float corr_ = 1.0f, corrStep_ = 0.0f;
    // Per sub-block sums for the level estimate: each voice's own power (lanes), the wet's.
    struct Sums
    {
        f4 pw{};
        float cl = 0.0f;
    };
    Sums sums_;

    // per sample
    Biquad lowCut_[2];
    Smoother mixW_, mixD_, gain_, fb_;
    float tone_ = 0.0f, toneDark_ = 0.0f, toneThin_ = 0.0f, toneLpA_ = 1.0f, toneHpA_ = 0.0f;
    float lowCutHz_ = 60.0f, cutTarget_ = 60.0f, aCut_ = 0.03f, fbHpA_ = 0.01f;
    float toneLp_[2] = {0, 0}, toneHp_[2] = {0, 0};
    f4 loopHpL_{}, loopHpR_{}, loopLpL_{}, loopLpR_{};
    float feedFor_ = -1.0f, feed_ = 1.0f, loopGain_ = 0.0f;   // the loop at this Feedback (loopGain)

    std::atomic<bool> clearRequested_{false};
    int duckLeft_ = 0, duckLen_ = 441;

    peacock::Dice dice_;
    uint32_t frames_ = 0;         // seeds each roll

    peacock::VizValue vizPitch_[kMainVoices], vizAmp_[kMainVoices], vizLevel_;
};

// The factory bank. Init first (the host selects program 0 on load), then one block per
// category; each row names only what differs from Init.
void Swarm::addPrograms()
{
    auto V = [](int n) { return (float)(n - kMinVoices); };
    const float od = kOctDown, fd = kFifthDown, qd = kFourthDown, qu = kFourthUp, fu = kFifthUp, ou = kOctUp;

    program("Init", {});

    // Thicken: a few cents and a few milliseconds, felt more than heard, under a vocal, a pad,
    // keys or a bus.
    program("THICKEN Vocal Double", {{kMix, 35}, {kVoices, V(4)}, {kDetune, 8}, {kSmear, 12}, {kSpread, 60},
                                     {kDrift, 15}, {kTone, 5}, {kLowCut, 150}});
    program("THICKEN Silk Pad", {{kMix, 40}, {kDetune, 10}, {kSmear, 6}, {kSpread, 90}, {kDriftRate, 0.12f},
                                 {kTone, -10}});
    program("THICKEN Keys Glue", {{kMix, 35}, {kVoices, V(6)}, {kDetune, 6}, {kSmear, 3}, {kSpread, 70}, {kDrift, 10},
                                  {kLowCut, 120}});
    program("THICKEN Tape Twins", {{kMix, 45}, {kVoices, V(2)}, {kDetune, 12}, {kSmear, 18}, {kSpread, 100},
                                   {kDrift, 30}, {kDriftRate, 0.3f}, {kWobble, 10}, {kWobbleRate, 0.4f}, {kTone, -20}});
    program("THICKEN Lead Fattener", {{kMix, 45}, {kVoices, V(6)}, {kDetune, 18}, {kSmear, 2}, {kSpread, 50},
                                      {kDrift, 8}, {kLowCut, 200}});
    program("THICKEN Bass Halo", {{kVoices, V(4)}, {kDetune, 10}, {kSmear, 5}, {kSpread, 100}, {kTone, -15},
                                  {kLowCut, 220}});
    program("THICKEN Drum Bus", {{kMix, 25}, {kVoices, V(3)}, {kDetune, 6}, {kSmear, 1}, {kSpread, 60}, {kDrift, 0},
                                 {kTone, 10}, {kLowCut, 300}});
    program("THICKEN Breath", {{kMix, 30}, {kVoices, V(10)}, {kDetune, 5}, {kSmear, 9}, {kDrift, 25},
                               {kDriftRate, 0.08f}, {kTone, -25}});

    // Supersaw: the unison stack, wet and wide, for leads, stabs and chords.
    program("SUPERSAW Rave Wall", {{kOut, 1}, {kMix, 100}, {kVoices, V(16)}, {kDetune, 100}, {kSmear, 3},
                                     {kSpread, 100}, {kWobble, 15}, {kWobbleRate, 0.3f}, {kTone, 10}, {kLowCut, 120}});
    program("SUPERSAW Trance Stack", {{kOut, 1.5}, {kMix, 85}, {kVoices, V(12)}, {kDetune, 45}, {kSmear, 1},
                                      {kSpread, 100}, {kDrift, 5}, {kLowCut, 150}});
    program("SUPERSAW Seven Saws", {{kMix, 80}, {kVoices, V(7)}, {kDetune, 35}, {kSmear, 0}, {kSpread, 90}});
    program("SUPERSAW Dark Unison", {{kMix, 75}, {kVoices, V(10)}, {kDetune, 30}, {kSmear, 2}, {kDrift, 15},
                                     {kTone, -40}});
    program("SUPERSAW Rave Stab", {{kOut, 2}, {kMix, 90}, {kVoices, V(14)}, {kDetune, 60}, {kSmear, 0.5f},
                                   {kSpread, 100}, {kTone, 15}, {kLowCut, 200}});
    program("SUPERSAW Analog Drift", {{kMix, 80}, {kDetune, 25}, {kDrift, 45}, {kDriftRate, 0.4f}});
    program("SUPERSAW Octave Stack", {{kMix, 85}, {kVoices, V(12)}, {kDetune, 40}, {kInterval, ou}, {kIntLevel, 45}});
    program("SUPERSAW Sub Stack", {{kMix, 75}, {kDetune, 30}, {kInterval, od}, {kIntLevel, 40}, {kLowCut, 100}});

    // Widen: little detune, the copies spread in time and space, a mono source made wide.
    program("WIDEN Mono To Wide", {{kVoices, V(2)}, {kDetune, 4}, {kSmear, 14}, {kSpread, 100}, {kDrift, 0}});
    program("WIDEN Stereo Air", {{kMix, 40}, {kVoices, V(6)}, {kDetune, 6}, {kSmear, 10}, {kSpread, 100}, {kTone, 25},
                                 {kLowCut, 250}});
    program("WIDEN Wide Vocal", {{kMix, 35}, {kVoices, V(4)}, {kDetune, 9}, {kSmear, 22}, {kSpread, 100}, {kDrift, 12},
                                 {kLowCut, 200}});
    program("WIDEN Pad Panorama", {{kMix, 55}, {kVoices, V(12)}, {kDetune, 12}, {kSmear, 25}, {kSpread, 100},
                                   {kDrift, 25}});
    program("WIDEN Guitar Spread", {{kMix, 45}, {kVoices, V(4)}, {kDetune, 7}, {kSmear, 16}, {kSpread, 100},
                                    {kDrift, 10}, {kLowCut, 180}});
    program("WIDEN Hat Spray", {{kMix, 40}, {kVoices, V(6)}, {kDetune, 20}, {kSpread, 100}, {kTone, 30},
                                {kLowCut, 500}});
    program("WIDEN Keys Halo", {{kMix, 45}, {kDetune, 10}, {kSmear, 30}, {kSpread, 90}, {kDrift, 18}, {kTone, -15}});
    program("WIDEN Bass Mono Safe", {{kMix, 45}, {kVoices, V(4)}, {kDetune, 8}, {kSmear, 8}, {kSpread, 100},
                                     {kLowCut, 300}});

    // Seasick: every copy wandering on its own and the whole cloud swaying, out of tune on
    // purpose. Tape, cassettes, warped records, fever.
    program("SEASICK Warped Tape", {{kMix, 70}, {kVoices, V(6)}, {kDrift, 55}, {kDriftRate, 0.25f}, {kWobble, 40},
                                    {kWobbleRate, 0.35f}, {kTone, -25}});
    program("SEASICK Queasy Keys", {{kMix, 75}, {kDetune, 20}, {kDrift, 70}, {kDriftRate, 0.5f}, {kWobble, 25},
                                    {kWobbleRate, 0.8f}});
    program("SEASICK Melted Pad", {{kMix, 85}, {kVoices, V(12)}, {kDetune, 25}, {kSmear, 20}, {kDrift, 80},
                                   {kDriftRate, 0.1f}, {kWobble, 30}, {kWobbleRate, 0.12f}, {kTone, -20}});
    program("SEASICK Old Cassette", {{kMix, 60}, {kVoices, V(4)}, {kDetune, 8}, {kDrift, 35}, {kDriftRate, 0.6f},
                                     {kWobble, 50}, {kWobbleRate, 1.2f}, {kTone, -45}, {kLowCut, 120}});
    program("SEASICK Lost Signal", {{kMix, 80}, {kVoices, V(6)}, {kDetune, 30}, {kGrain, 20}, {kDrift, 60},
                                    {kDriftRate, 1.5f}, {kWobble, 20}, {kWobbleRate, 5}, {kTone, 10}});
    program("SEASICK Swaying Choir", {{kMix, 80}, {kVoices, V(10)}, {kDrift, 30}, {kWobble, 70}, {kWobbleRate, 0.18f},
                                      {kInterval, od}, {kIntLevel, 25}});
    program("SEASICK Vinyl Warp", {{kOut, -2}, {kMix, 100}, {kVoices, V(3)}, {kDetune, 5}, {kDrift, 20}, {kWobble, 60},
                                   {kWobbleRate, 0.55f}, {kTone, -30}});
    program("SEASICK Fever Dream", {{kOut, -0.5f}, {kMix, 90}, {kVoices, V(16)}, {kDetune, 45}, {kSmear, 35}, {kDrift, 100},
                                    {kDriftRate, 0.3f}, {kWobble, 45}, {kWobbleRate, 0.25f}, {kFb, 30}});

    // Choir: many voices and the interval cloud, an octave or a fifth away, for pads and vocals.
    program("CHOIR Octave Choir", {{kMix, 70}, {kVoices, V(12)}, {kDetune, 18}, {kSmear, 18}, {kDrift, 30},
                                   {kInterval, ou}, {kIntLevel, 50}, {kTone, -10}});
    program("CHOIR Low Monks", {{kOut, -1.5f}, {kMix, 70}, {kDetune, 14}, {kSmear, 25}, {kInterval, od}, {kIntLevel, 60},
                                {kTone, -35}});
    program("CHOIR Fifth Voices", {{kMix, 65}, {kVoices, V(10)}, {kDetune, 16}, {kDrift, 25}, {kInterval, fu},
                                   {kIntLevel, 45}});
    program("CHOIR Fourth Hymn", {{kOut, -1}, {kMix, 65}, {kVoices, V(10)}, {kDetune, 12}, {kSmear, 20}, {kDrift, 25},
                                  {kInterval, qu}, {kIntLevel, 40}, {kFb, 25}});
    program("CHOIR Angel Air", {{kOut, 2.5}, {kMix, 75}, {kVoices, V(14)}, {kDetune, 22}, {kSmear, 30}, {kDrift, 35},
                                {kInterval, ou}, {kIntLevel, 35}, {kTone, 20}, {kLowCut, 250}});
    program("CHOIR Distant Chant", {{kOut, -0.5f}, {kMix, 75}, {kDetune, 20}, {kSmear, 35}, {kInterval, qd}, {kIntLevel, 40},
                                    {kFb, 45}, {kDamp, 65}, {kTone, -30}});
    program("CHOIR Ghost Unison", {{kMix, 85}, {kVoices, V(16)}, {kDetune, 28}, {kSmear, 40}, {kDrift, 45},
                                   {kDriftRate, 0.1f}, {kTone, -20}});
    program("CHOIR Vocoder Bloom", {{kMix, 80}, {kVoices, V(12)}, {kDetune, 10}, {kGrain, 15}, {kDrift, 15},
                                    {kInterval, od}, {kIntLevel, 30}, {kFb, 20}});

    // Wash: the cloud round its detuning loop. Tails that build into a slowly beating haze.
    program("WASH Endless Choir", {{kMix, 80}, {kVoices, V(12)}, {kDetune, 20}, {kSmear, 20}, {kDrift, 30}, {kFb, 95},
                                   {kDamp, 50}});
    program("WASH Beating Haze", {{kMix, 70}, {kDetune, 25}, {kFb, 80}});
    program("WASH Slow Bloom", {{kMix, 65}, {kVoices, V(10)}, {kSmear, 30}, {kDrift, 25}, {kDriftRate, 0.06f},
                                {kFb, 85}, {kDamp, 60}, {kTone, -20}});
    program("WASH Bright Mist", {{kOut, 2}, {kMix, 60}, {kDetune, 30}, {kFb, 75}, {kDamp, 10}, {kTone, 20},
                                 {kLowCut, 300}});
    program("WASH Dark Ocean", {{kMix, 75}, {kVoices, V(12)}, {kDetune, 35}, {kWobble, 15}, {kWobbleRate, 0.1f},
                                {kFb, 90}, {kDamp, 85}, {kTone, -50}});
    program("WASH Drum Smear", {{kMix, 35}, {kVoices, V(6)}, {kDetune, 20}, {kSmear, 10}, {kFb, 65}, {kDamp, 55},
                                {kLowCut, 200}});
    program("WASH Frozen Keys", {{kMix, 60}, {kDetune, 12}, {kDrift, 15}, {kFb, 100}, {kDamp, 45}});
    program("WASH Sub Bloom", {{kMix, 60}, {kDetune, 18}, {kInterval, od}, {kIntLevel, 45}, {kFb, 70}, {kDamp, 70},
                               {kTone, -25}});

    // Crowd: long Smear, every copy its own take, a section or a crowd from one voice.
    program("CROWD Stadium", {{kOut, 1.5}, {kMix, 75}, {kVoices, V(16)}, {kDetune, 30}, {kSmear, 70}, {kSpread, 100},
                              {kDrift, 40}, {kLowCut, 150}});
    program("CROWD Gang Vocal", {{kMix, 55}, {kDetune, 22}, {kSmear, 35}, {kDrift, 45}, {kLowCut, 180}});
    program("CROWD Many Hands", {{kMix, 50}, {kVoices, V(12)}, {kSmear, 45}, {kSpread, 100}, {kGrain, 10},
                                 {kLowCut, 200}});
    program("CROWD String Section", {{kMix, 60}, {kVoices, V(12)}, {kDetune, 18}, {kSmear, 28}, {kDrift, 35},
                                     {kDriftRate, 0.3f}, {kTone, -15}});
    program("CROWD Unison Shout", {{kMix, 50}, {kVoices, V(6)}, {kDetune, 25}, {kSmear, 20}, {kSpread, 70},
                                   {kTone, 10}});
    program("CROWD Marching Band", {{kMix, 55}, {kVoices, V(10)}, {kDetune, 20}, {kSmear, 55}, {kDrift, 30},
                                    {kDriftRate, 0.7f}, {kLowCut, 120}});
    program("CROWD School Choir", {{kMix, 60}, {kVoices, V(14)}, {kDetune, 26}, {kSmear, 50}, {kDrift, 50},
                                   {kInterval, ou}, {kIntLevel, 25}});
    program("CROWD Echo Throng", {{kMix, 60}, {kVoices, V(16)}, {kDetune, 40}, {kSmear, 80}, {kDrift, 35}, {kFb, 30}});

    // Broken: Grain up, the splices heard as grains and stutters, for glitchy percussion and
    // torn textures.
    program("BROKEN Shredded", {{kMix, 80}, {kVoices, V(10)}, {kDetune, 50}, {kSmear, 15}, {kGrain, 100}});
    program("BROKEN Bitter Grains", {{kOut, -1}, {kMix, 60}, {kDetune, 25}, {kGrain, 60}, {kTone, 15}});
    program("BROKEN Stutter Cloud", {{kMix, 70}, {kVoices, V(12)}, {kSmear, 30}, {kGrain, 85}});
    program("BROKEN Glitch Choir", {{kOut, -1.5f}, {kMix, 70}, {kVoices, V(10)}, {kDetune, 20}, {kGrain, 55}, {kDrift, 30},
                                    {kInterval, fd}, {kIntLevel, 40}});
    program("BROKEN Torn Tape", {{kMix, 70}, {kVoices, V(6)}, {kDetune, 12}, {kGrain, 45}, {kDrift, 40}, {kWobble, 45},
                                 {kWobbleRate, 0.9f}, {kTone, -30}});
    program("BROKEN Crushed Drums", {{kMix, 45}, {kVoices, V(4)}, {kDetune, 35}, {kSmear, 6}, {kGrain, 75},
                                     {kLowCut, 150}});
    program("BROKEN Granular Haze", {{kMix, 75}, {kVoices, V(16)}, {kDetune, 30}, {kSmear, 40}, {kGrain, 65}, {kFb, 40},
                                     {kDamp, 55}});
    program("BROKEN Faulty Chorus", {{kMix, 55}, {kDetune, 10}, {kGrain, 35}, {kDrift, 55}, {kDriftRate, 1.6f}});

    // FX: past where the knobs usually stop.
    program("FX Octave Ghost", {{kOut, -5}, {kMix, 100}, {kVoices, V(4)}, {kDetune, 5}, {kSmear, 0}, {kInterval, ou},
                                {kIntLevel, 100}});
    program("FX Sub Drop", {{kOut, -2}, {kMix, 60}, {kDetune, 8}, {kInterval, od}, {kIntLevel, 100}, {kLowCut, 20}});
    program("FX Vibrato Swarm", {{kOut, -1.5}, {kMix, 100}, {kWobble, 100}, {kWobbleRate, 6}});
    program("FX Siren Cloud", {{kMix, 90}, {kVoices, V(16)}, {kDetune, 100}, {kDrift, 100}, {kDriftRate, 2}});
    program("FX Infinite Fifths", {{kOut, -1.5}, {kMix, 70}, {kInterval, fu}, {kIntLevel, 70}, {kFb, 90}, {kDamp, 35}});
    program("FX Detuned Delay", {{kMix, 50}, {kVoices, V(2)}, {kDetune, 30}, {kSmear, 80}, {kFb, 60}});
    program("FX Radio Ghosts", {{kOut, 8}, {kMix, 80}, {kVoices, V(12)}, {kDetune, 60}, {kGrain, 40}, {kWobble, 20},
                                {kWobbleRate, 3}, {kTone, 60}, {kLowCut, 600}});
    program("FX Black Hole", {{kOut, -2}, {kMix, 100}, {kVoices, V(16)}, {kDetune, 80}, {kSmear, 60}, {kDrift, 60},
                              {kFb, 100}, {kDamp, 90}, {kTone, -70}});
}

MPC_PLUGIN_ENTRY(Swarm)
