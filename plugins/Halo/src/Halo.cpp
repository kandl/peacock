// Halo.cpp - shimmer reverb for Akai MPC standalone hardware, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Signal flow (docs/DESIGN.md, Halo):
//
//   in -> pre-delay (ms, or a note division with Sync) -> 4 series allpass diffusers per channel
//      -> (x freeze input fade) -> soft clip -> 8-line FDN tank (an allpass at the end of each line)
//      -> wet taps (+ a little of the diffused input for the onset) -> width (mid/side) -> ducking
//      -> wet limiter (-1 dBFS) -> mix -> output gain
//
//   shimmer: wet taps -> two voices, A and B, each a stereo halo::GrainShifter (halo_shift.h: 3
//            overlapping 180 ms grains at random read offsets) behind its own input filter, a
//            third-order Butterworth (halo::Butter3, 18 dB per octave):
//              up      low pass min(0.42 fs, 9.1 kHz) / ratio, so nothing folds back
//              down    high pass kDownFloorHz / ratio: its output stops at kDownFloorHz, so a
//                      falling cascade loses everything below that on every trip and cannot pile
//                      up as sub-bass
//              Detune  low pass 7 kHz
//            A voice at zero weight is not run (it wakes without replaying its old ring).
//            Up and down voices climb (or fall): their sum -> 7 kHz low pass -> x shimmer gain ->
//            the tank input before the soft clip, so every trip round shifts again. Detune voices
//            go to the wet output instead (see kVoices). A/B Mix shares the energy between the
//            voices (equal power), so up + down at once is as loud as either alone.
//            Step (a note division) adds a read offset to every grain, so each climb arrives one
//            division after the last; the offset is the division minus the rest of the loop
//            (the grains' mean delay, the 64-frame shimmer FIFO and the tank's first pass, whose
//            8 echoes centre on the mean line length).
//
// The tank's data shape and per-sample work are documented in halo_dsp.h. Control maths
// (all per block, never per sample):
//
//   Decay       lambda = -ln(1000) / RT60 nepers per second; line i gets
//               g_i = exp(lambda * len_i / fs) / sqrt(8), so every line loses 60 dB in RT60
//               seconds whatever its length (the 1/sqrt(8) makes the Hadamard orthonormal).
//               lambda gets back the small loss Hi Damp and Low Cut take at 1 kHz, so Decay is
//               the RT60 at 1 kHz.
//   Hi Damp     each line's one-pole low pass (DC gain 1) is solved so its loss at Hi Damp is
//               kDampDbPerSec dB per second of tail on every line, at every Size. The extra loss
//               rises as (1 - cos w): highs well above Hi Damp die fast, mids are barely touched.
//   Low Cut     each line's one-pole high pass loses kLowCutDbPerSec dB per second at Low Cut,
//               rising as (Low Cut / f)^2 below it.
//   Shimmer     the shimmer loop is tank -> voices -> tank, so its energy gain per climb (a
//               "rung") is s^2 * A * kShiftEnergy * (wA^2 + wB^2 of the voices that climb), where
//               A = kTankEnergy / (1 - g_mean^2) is the tank's energy gain at the current Decay
//               and Size and wA = cos(A/B Mix * pi / 2), wB = sin(..). s is set so that a rung
//               carries rho = 0.9 * Shimmer when every voice climbs: below 1 at 100 % for any
//               Decay, so the loop is bounded by design and the input soft clip only catches
//               transients. A uses the tank's slowest decay (between Low Cut and Hi Damp, where
//               the filters take nothing), not the 1 kHz Decay: with an up and a down voice the
//               energy can stay in that band, so rho must hold there. The grains' random read offsets keep the voices incoherent, so an up
//               and a down voice (+12 then -12 is no shift at all) add energy, never amplitude,
//               around the tank's resonances. Detune voices: copies at Shimmer x w, tail and
//               copies scaled to keep the wet's loudness.
//   Diffusion   input allpass coefficient 0.8 x Diffusion, in-loop allpasses 0.75 x Diffusion,
//               onset blend 0.35 x Diffusion.
//   Freeze      input to the tank fades out over 50 ms while lambda crossfades to the hold rate:
//               0 plus a level-holding trim (PI on the energy leaving all 8 lines, target
//               captured when the fade ends, -30..+6 dB/s). The trim cancels what shimmer adds
//               and damping takes, so a frozen chord neither grows nor dies. Damping and shimmer
//               stay; Low Cut glides to 20 Hz while frozen so the chord's bass is held too, by
//               the share of the climbing energy that goes up: a falling voice keeps Low Cut as
//               the floor of its cascade.
//   Size        line lengths glide (one-pole, 150 ms, slew limit 0.12 samples per sample) to
//               integer targets: turning Size bends the tail's pitch a little, never clicks.
//   Pre-Delay   Pre-Delay ms, or with Sync the Division at the host tempo (at most 2 s). A new
//               time crossfades from the old read tap to the new one over 30 ms: no glide, no
//               pitch bend, no click.
//   Voices      a new interval reaches the shifter's next grains (each grain keeps the ratio it
//               started with), so it crossfades in over one grain; the input filter's mode and
//               cutoff ramp over a chunk; routing weights glide (40 ms).
//   reset()     (program change, state load, resume) fades the wet path out over 256 samples,
//               then clears the tank: no click when a program is picked while a tail rings.
//
// Compatibility: parameter 5 (id "intv") was Interval with six choices; it is now Voice A and
// its first six choices keep their meaning (Oct+5th, once +12 left and +19 right, is +19 on
// both sides). Projects saved before Voice B, A/B Mix, Sync, Division and Step load with their
// defaults: B silent, no sync, no step, which is the old single-voice shimmer.
//
// Init (program 0, the defaults): a 4 s hall at Size 70 % with one Oct Up voice at Shimmer 40 %,
// Mix 35 %, no line modulation, no ducking, no Sync or Step. The bank (addPrograms) is keyed
// overrides of Init in category blocks: SHIM, DUAL, STEP, DARK, WASH, FREEZE, HALL, ROOM. The ten
// programs of the first bank keep their values (Shimmer Hall is the old defaults).
//
// Dice (shared/peacock/dice.h): Sound rolls the space (Decay, Size, Pre-Delay, Diffusion, Hi
// Damp, Low Cut, Width, Ducking, Sync, Division) and the voices (Shimmer, Voice A, Voice B, A/B
// Mix); Motion rolls Mod Depth, Mod Rate and Step. Output, Mix, Freeze and the Viz value are
// never rolled. fixRoll() then keeps Decay within what the Size can hold, less Shimmer the
// longer the Decay, and the line modulation a slow chorus. Programs stop before the Dice
// controls, so browsing keeps the Dice Mode.
//
// CPU: per sample 8 line reads (4 linear, 4 cubic), 8 in-loop allpasses, 8 one-pole pairs, a
// 24-add Hadamard, 8 input allpasses, per sounding voice 2 x 3 grain reads and a stereo
// third-order filter (a voice at zero weight costs nothing), 2 two-pole filters. Per block, the exp/log/sqrt work runs only for values
// that moved (Memo); a settled block runs none.

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/tempo.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/viz.h"
#include "halo_dsp.h"
#include "halo_shift.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

enum ParamIndex
{
    kOut = 0,     // dB, -24..12
    kMix,         // %, wet amount
    kDecay,       // s, RT60 of the tank
    kSize,        // %, scales the 8 line lengths 0.2x..1x
    kShimmer,     // %, energy per shimmer climb
    kVoiceA,      // choice, pitch of voice A (id "intv": once Interval)
    kPreDelay,    // ms before the diffusers (Sync Off)
    kDiffusion,   // %, input and in-loop allpass amount (and the onset blend)
    kHiDamp,      // Hz, where the tail's highs start to die faster
    kLowCut,      // Hz, where the tail's lows start to die faster
    kModDepth,    // %, line modulation depth (0..40 samples)
    kModRate,     // Hz, line modulation rate
    kWidth,       // %, side level of the wet
    kDucking,     // %, wet reduction while the input plays (up to 24 dB)
    kFreeze,      // bool, hold the tail
    kVizEnergy,   // viz: wet peak
    kVoiceB,      // choice, pitch of voice B
    kVoiceMix,    // %, energy share of voice B (0 = A only)
    kSync,        // bool, pre-delay from Division and tempo
    kDivision,    // choice, synced pre-delay
    kStep,        // choice, time between climbs (Off = as fast as the tank allows)
    kDice,        // bool, momentary: a press rolls a random patch (shared/peacock/dice.h)
    kDiceMode,    // choice, what a press rolls: All, Sound, Motion, Nudge
    kNumParams
};
static_assert(kStep == 20 && kDice == 21 && kNumParams == 23, "DESIGN.md order");

enum VoiceChoice
{
    kOctUp = 0, kFifthUp, kOctFifthUp, kTwoOctUp, kOctDown, kDetune,   // the old Interval list
    kFourthUp, kFourthDown, kFifthDown, kOctFifthDown, kTwoOctDown, kNumVoiceChoices
};

struct VoiceSpec
{
    const char* name;
    float ratioL, ratioR;   // pitch shifter ratios
    bool climbs;            // true: back into the tank; false: copies to the output (Detune)
};

// Detune is the one choice whose copies go to the output instead of round the loop. In the
// loop, +8 cents on one side and -8 on the other land back on the original pitch after one
// trip each way: that is plain feedback around the tank's resonances, and it howled (+23 dBFS
// at Shimmer 100 %, Decay 30 s, Low Cut 20 Hz, Mod Depth 0; any +a / -b pair did, because a
// few cents is a fraction of a hertz in the bass). As output copies, +8 cents on the left and
// -8 on the right of the tail give the chorus with no glide and no feedback.
const VoiceSpec kVoices[kNumVoiceChoices] = {
    {"Oct Up",   2.0f, 2.0f, true},                      // +12
    {"5th Up",   1.49830708f, 1.49830708f, true},        // +7
    {"Oct+5 Up", 2.99661415f, 2.99661415f, true},        // +19
    {"2 Oct Up", 4.0f, 4.0f, true},                      // +24
    {"Oct Dn",   0.5f, 0.5f, true},                      // -12
    {"Detune",   1.00463167f, 0.99538968f, false},       // +8 cents L, -8 cents R
    {"4th Up",   1.33483985f, 1.33483985f, true},        // +5
    {"4th Dn",   0.74915354f, 0.74915354f, true},        // -5
    {"5th Dn",   0.66741993f, 0.66741993f, true},        // -7
    {"Oct+5 Dn", 0.33370996f, 0.33370996f, true},        // -19
    {"2 Oct Dn", 0.25f, 0.25f, true},                    // -24
};

// Step: Off, then note divisions (dsp/tempo.h beats). The time between climbs.
struct StepSpec { const char* name; float beats; };
const StepSpec kSteps[] = {
    {"Off", 0.0f}, {"1/16", 0.25f}, {"1/8T", 0.33333f}, {"1/8", 0.5f}, {"1/4T", 0.66667f},
    {"1/8D", 0.75f}, {"1/4", 1.0f}, {"1/4D", 1.5f}, {"1/2", 2.0f},
};
constexpr int kNumSteps = (int)(sizeof(kSteps) / sizeof(kSteps[0]));

constexpr float kLn1000 = 6.90775528f;
constexpr float kNepersPerDb = 0.115129255f;
constexpr float kTwoPi = 6.28318531f;
constexpr float kHalfPi = 1.57079633f;

constexpr float kSizeMin = 0.2f;                // Size 0 % = 0.2x the base lengths
constexpr float kLnSizeRange = 1.60943791f;     // ln 5: Size 100 % = 1x
constexpr float kSizeSmoothSec = 0.15f;
constexpr float kMaxSlew = 0.12f;               // samples of length change per sample (~2 st bend)
constexpr float kControlSmoothSec = 0.08f;      // Decay, Hi Damp, Low Cut, Mod Depth
constexpr float kMaxPreSec = 2.0f;              // longest pre-delay (synced divisions are clamped)
constexpr float kPreFadeSec = 0.03f;            // crossfade between pre-delay taps

constexpr float kDampDbPerSec = 15.0f;
constexpr float kLowCutDbPerSec = 15.0f;
constexpr float kLnFreezeLowCut = 2.99573227f;  // ln 20 Hz
constexpr float kFreezeFadeSec = 0.05f;
constexpr int kKillFadeSamples = 256;

constexpr float kMaxDiffusion = 0.8f;           // input allpass coefficient at Diffusion 100 %
constexpr float kLoopDiffusion = 0.75f;         // in-loop allpass coefficient at Diffusion 100 %
constexpr float kEarlyGain = 0.35f;             // diffused input in the wet at Diffusion 100 %
constexpr float kInputClip = 3.0f;              // tank input soft clip: linear to ~1, flat at +-3
constexpr float kTankEnergy = 0.27f;            // A = kTankEnergy / (1 - g^2), measured (tests: calib)
constexpr float kShiftEnergy = 1.1f;            // energy through a climbing voice + filters, measured (tests: calib)
constexpr float kCopyEnergy = 1.1f;             // energy through a Detune voice, measured (tests: calib)
constexpr float kRhoMax = 0.9f;                 // energy per shimmer climb at Shimmer 100 %
constexpr float kShimPostHz = 7000.0f;
constexpr float kDownFloorHz = 80.0f;           // a falling voice keeps nothing below this
constexpr int kChunk = 64;                      // frames per pass inside a block
constexpr int kShimDelay = 64;                  // the shimmer return lags the taps by this many frames
constexpr int kFifoMask = 127;

#ifndef HALO_GRAIN_MS
#define HALO_GRAIN_MS 180.0f
#endif
#ifndef HALO_JITTER_MS
#define HALO_JITTER_MS 20.0f
#endif
constexpr float kGrainMs = HALO_GRAIN_MS;       // grain length (halo_shift.h)
constexpr float kJitterMs = HALO_JITTER_MS;     // random extra read delay per grain
constexpr float kMaxStepSec = 2.0f;             // longest Step (divisions are clamped)

// Dice clamps (fixRoll): the longest Decay for a Size, the most Shimmer for a Decay, and the
// most line modulation.
constexpr float kDiceDecayBase = 1.5f;          // s: Decay at most 1.5 + 10.5 x (Size / 100)^2
constexpr float kDiceDecaySpan = 10.5f;
constexpr float kDiceShimKneeSec = 4.0f;        // Shimmer at most 80 % up to 4 s of Decay,
constexpr float kDiceShimMax = 80.0f;           // 25 points less for every 3x longer
constexpr float kDiceShimFall = 25.0f;
constexpr float kDiceModProduct = 50.0f;        // Mod Depth % x Mod Rate Hz

constexpr float kDuckMaxReduction = 0.937f;     // 1 - 10^(-24/20)
constexpr float kDuckSens = 4.0f;               // full reduction at an input peak of -12 dBFS
constexpr float kDuckAttackMs = 8.0f;
constexpr float kDuckReleaseMs = 350.0f;
// The wet limiter: the tank's input clip lets it hold up to +-3, and an up and a down voice at
// Shimmer 100 % on a loud chord reached +9 dBFS before dying away. The wet is held at -1 dBFS
// by a gain that falls at once on the sample that would pass it (a 0.2 ms fall let a climbing
// octave's peaks through by 2.5 dB) and recovers over 250 ms; below the ceiling it does nothing.
constexpr float kWetCeiling = 0.891f;
constexpr float kLimReleaseMs = 250.0f;

// Freeze level hold: PI controller on the tank energy, output in nepers per second.
// Kp = 4, Ki = 4: critically damped at 2 rad/s, slower than the tail's own beating.
constexpr float kAgcKp = 4.0f;
constexpr float kAgcKi = 4.0f;
constexpr float kAgcMin = -3.45f;               // -30 dB/s
constexpr float kAgcMax = 0.69f;                // +6 dB/s
constexpr float kAgcFloor = 1.0e-10f;
constexpr float kEnergySmoothSec = 0.15f;

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// One-pole glide that lands exactly on the target, so settled values compare equal.
void glide(float& state, float target, float c)
{
    state += c * (target - state);
    if (std::fabs(target - state) < 1.0e-5f) state = target;
}

// Caches f(key): the per-block maths runs a transcendental only when its input moved.
struct Memo
{
    float key = std::nanf(""), value = 0.0f;
    template <class F> float operator()(float k, F f)
    {
        if (k != key) { key = k; value = f(k); }
        return value;
    }
};

float inputClip(float x) { return kInputClip * mpc::dsp::softClip(x * (1.0f / kInputClip)); }

std::vector<std::string> voiceNames()
{
    std::vector<std::string> v;
    for (const VoiceSpec& s : kVoices) v.push_back(s.name);
    return v;
}

std::vector<std::string> stepNames()
{
    std::vector<std::string> v;
    for (const StepSpec& s : kSteps) v.push_back(s.name);
    return v;
}

// One shimmer voice: a stereo grain shifter behind its input filter, and its routing weights.
struct Voice
{
    halo::GrainShifter shift;
    halo::Butter3 pre;
    halo::Ramp climbW, copyW;     // into the tank / to the output, each A/B Mix x routing
    float y[2][kChunk] = {};
    int choice = -1;
    bool asleep = false;

    const VoiceSpec& spec() const { return kVoices[choice < 0 ? 0 : choice]; }
    bool audible() const { return climbW.value != 0.0f || climbW.end != 0.0f || copyW.value != 0.0f || copyW.end != 0.0f; }

    // A silent voice costs nothing; on its way back it wakes (halo_shift.h).
    void run(const float* xL, const float* xR, int m)
    {
        if (!audible())
        {
            asleep = true;
            std::memset(y[0], 0, sizeof(float) * (size_t)m);
            std::memset(y[1], 0, sizeof(float) * (size_t)m);
            return;
        }
        if (asleep)
        {
            shift.wake();
            pre.reset();
            pre.snap();
            asleep = false;
        }
        shift.run(xL, xR, pre, y[0], y[1], m);
    }

    void reset()
    {
        pre.reset();
        pre.snap();
        shift.reset();
        asleep = false;
        climbW.finish();
        copyW.finish();
    }
};

} // namespace

class Halo : public mpc::Plugin
{
public:
    Halo() : mpc::Plugin(makeInfo())
    {
        using namespace mpc::dsp;
        addParam(mpc::floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(mpc::floatParam("mix", "Mix", 0.0f, 100.0f, 35.0f, "%", 0));
        addParam(mpc::logParam("decay", "Decay", 0.3f, 30.0f, 4.0f, "s", 1));
        addParam(mpc::floatParam("size", "Size", 0.0f, 100.0f, 70.0f, "%", 0));
        addParam(mpc::floatParam("shim", "Shimmer", 0.0f, 100.0f, 40.0f, "%", 0));
        addParam(mpc::choiceParam("intv", "Voice A", voiceNames(), kOctUp));
        addParam(mpc::logParam("pre", "Pre-Delay", 1.0f, 500.0f, 20.0f, "ms", 0));
        addParam(mpc::floatParam("diff", "Diffusion", 0.0f, 100.0f, 75.0f, "%", 0));
        addParam(mpc::logParam("damp", "Hi Damp", 1000.0f, 18000.0f, 7000.0f, "Hz", 0));
        addParam(mpc::logParam("lowcut", "Low Cut", 20.0f, 1000.0f, 120.0f, "Hz", 0));
        addParam(mpc::floatParam("mdep", "Mod Depth", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::logParam("mrate", "Mod Rate", 0.05f, 5.0f, 0.4f, "Hz", 2));
        addParam(mpc::floatParam("width", "Width", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(mpc::floatParam("duck", "Ducking", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::boolParam("freeze", "Freeze", false));
        addParam(peacock::vizParam("venergy", "Viz Energy"));
        addParam(mpc::choiceParam("vb", "Voice B", voiceNames(), kOctDown));
        addParam(mpc::floatParam("vmix", "A/B Mix", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::boolParam("psync", "Sync", false));
        addParam(mpc::choiceParam("pdiv", "Division", divisionNames(), kDivisionSixteenth));
        addParam(mpc::choiceParam("step", "Step", stepNames(), 0));
        addParam(mpc::boolParam("dice", "Dice", false));
        addParam(mpc::choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Halo: parameter count mismatch");

        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        fs_ = (float)sampleRate;
        fsScale_ = fs_ / 44100.0f;
        tank_.prepare(sampleRate);
        diffuser_.prepare(sampleRate);
        maxPre_ = std::round(kMaxPreSec * fs_);
        preDelay_.prepare((int)maxPre_ + 4);
        preFadeStep_ = 1.0f / (kPreFadeSec * fs_);

        const int len = (int)std::lround(kGrainMs * 0.001f * fs_);
        const float jitter = kJitterMs * 0.001f * fs_;
        maxStep_ = kMaxStepSec * fs_;
        const int capacity = halo::GrainShifter::capacityFor(len, 4.0f, 0.25f, jitter, maxStep_);
        // Each voice its own random sequences and its own place in the grain period, so the two
        // never splice together.
        for (int v = 0; v < 2; ++v)
        {
            halo::GrainShifter& s = voices_[v].shift;
            s.setJitter(jitter);
            s.prepare(capacity, len, 0x5EED1u + 7919u * (uint32_t)v, 0.5f * (float)v / 3.0f);
        }

        duckAtk_ = mpc::dsp::onePoleCoeff(kDuckAttackMs, sampleRate);
        duckRel_ = mpc::dsp::onePoleCoeff(kDuckReleaseMs, sampleRate);
        limRel_ = mpc::dsp::onePoleCoeff(kLimReleaseMs, sampleRate);
        freezeStep_ = 1.0f / (kFreezeFadeSec * fs_);
        cos1k_ = std::cos(kTwoPi * 1000.0f / fs_);
        viz_.prepare(sampleRate, 400.0f);

        clearAndSnap();
        outGain_.snap(mpc::dsp::dbToGain(get(kOut)));
        mix_.snap(get(kMix) * 0.01f);
        resetPending_ = false;
        tankDirty_ = false;
    }

    void reset() override
    {
        if (getNormalised(kDice) >= 0.5f) setNormalised(kDice, 0.0f);   // a recalled On is not a press
        resetPending_ = true;
        viz_.reset();
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        if (n <= 0 || ctx.outputs == nullptr || ctx.outputs[0] == nullptr) return;
        takeDice();
        frames_ += (uint32_t)n;
        bpm_ = mpc::dsp::safeBpm(ctx.transport.bpm);

        if (resetPending_ && (!tankDirty_ || killFade_ <= 0.0f))
        {
            clearAndSnap();
            resetPending_ = false;
            killFade_ = 1.0f;
        }
        const float killStep = resetPending_ ? -1.0f / (float)kKillFadeSamples : 0.0f;

        updateControls(n, false);

        const float* in0 = (ctx.inputs != nullptr && ctx.numInputs > 0) ? ctx.inputs[0] : nullptr;
        const float* in1 = (ctx.inputs != nullptr && ctx.numInputs > 1) ? ctx.inputs[1] : in0;
        float* out0 = ctx.outputs[0];
        float* out1 = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;
        const float freezeStep = freezeTarget_ > freezeMix_ ? freezeStep_ : (freezeTarget_ < freezeMix_ ? -freezeStep_ : 0.0f);
        Voice& va = voices_[0];
        Voice& vb = voices_[1];

        float wetPeak = 0.0f;
        for (int start = 0; start < n; start += kChunk)
        {
            const int m = n - start < kChunk ? n - start : kChunk;
            float dryL[kChunk], dryR[kChunk], dL[kChunk], dR[kChunk], tinL[kChunk], tinR[kChunk], tapL[kChunk], tapR[kChunk];
            float xL[kChunk], xR[kChunk], cpL[kChunk], cpR[kChunk];

            // Input stage. Reads this chunk's input before any of its output is written (in place).
            for (int i = 0; i < m; ++i)
            {
                const float inL = in0 != nullptr ? in0[start + i] : 0.0f;
                const float inR = in1 != nullptr ? in1[start + i] : inL;
                dryL[i] = inL;
                dryR[i] = inR;
                float l, r;
                preDelay_.push(inL, inR);
                preDelay_.read(preTap_, l, r);
                if (preFading_)
                {
                    float l2, r2;
                    preDelay_.read(preNext_, l2, r2);
                    preFade_ = std::fmin(preFade_ + preFadeStep_, 1.0f);
                    l += preFade_ * (l2 - l);
                    r += preFade_ * (r2 - r);
                    if (preFade_ >= 1.0f)
                    {
                        preTap_ = preNext_;
                        preFading_ = false;
                    }
                }
                diffuser_.process(l, r, diffG_.next());
                freezeMix_ = clampf(freezeMix_ + freezeStep, 0.0f, 1.0f);
                const float inGain = 1.0f - freezeMix_;
                dL[i] = l * inGain;
                dR[i] = r * inGain;
            }

            // Shimmer: taps from kShimDelay samples ago -> both voices -> the tank input
            // (climbing voices) or the output (Detune).
            for (int i = 0; i < m; ++i)
            {
                const int k = (fifoPos_ + i - kShimDelay) & kFifoMask;
                xL[i] = fifoL_[k];
                xR[i] = fifoR_[k];
            }
            va.run(xL, xR, m);
            vb.run(xL, xR, m);
            for (int i = 0; i < m; ++i)
            {
                const float ca = va.climbW.next(), cb = vb.climbW.next();
                const float oa = va.copyW.next(), ob = vb.copyW.next();
                const float sg = shimGain_.next();
                const float sl = shimPostL_.process(ca * va.y[0][i] + cb * vb.y[0][i]);
                const float sr = shimPostR_.process(ca * va.y[1][i] + cb * vb.y[1][i]);
                tinL[i] = inputClip(dL[i] + sl * sg);
                tinR[i] = inputClip(dR[i] + sr * sg);
                cpL[i] = oa * va.y[0][i] + ob * vb.y[0][i];
                cpR[i] = oa * va.y[1][i] + ob * vb.y[1][i];
            }

            tank_.run(tinL, tinR, tapL, tapR, m);
            for (int i = 0; i < m; ++i)
            {
                fifoL_[(fifoPos_ + i) & kFifoMask] = tapL[i];
                fifoR_[(fifoPos_ + i) & kFifoMask] = tapR[i];
            }
            fifoPos_ = (fifoPos_ + m) & kFifoMask;

            // Output stage: onset blend, width, ducking, reset fade, mix, output gain.
            for (int i = 0; i < m; ++i)
            {
                const float inL = dryL[i], inR = dryR[i];
                const float pk = std::fmax(std::fabs(inL), std::fabs(inR));
                env_ += (pk > env_ ? duckAtk_ : duckRel_) * (pk - env_);
                const float early = early_.next();
                const float tg = tailGain_.next();
                const float wl = tapL[i] * tg + cpL[i] + early * dL[i];
                const float wr = tapR[i] * tg + cpR[i] + early * dR[i];
                const float mid = 0.5f * (wl + wr);
                const float side = 0.5f * (wl - wr) * width_.next();
                killFade_ = std::fmax(killFade_ + killStep, 0.0f);
                const float g = (1.0f - duck_.next() * std::fmin(env_ * kDuckSens, 1.0f)) * killFade_;
                float wL = (mid + side) * g;
                float wR = (mid - side) * g;
                const float wp = std::fmax(std::fabs(wL), std::fabs(wR));
                if (wp > kWetCeiling || limGain_ < 1.0f)
                {
                    const float t = wp > kWetCeiling ? kWetCeiling / wp : 1.0f;
                    limGain_ = t < limGain_ ? t : limGain_ + limRel_ * (t - limGain_);
                    if (limGain_ > 0.99999f) limGain_ = 1.0f;
                    wL *= limGain_;
                    wR *= limGain_;
                }
                wetPeak = std::fmax(wetPeak, std::fmax(std::fabs(wL), std::fabs(wR)));
                const float mix = mix_.next();
                const float og = outGain_.next();
                out0[start + i] = (inL + (wL - inL) * mix) * og;
                if (out1 != nullptr) out1[start + i] = (inR + (wR - inR) * mix) * og;
            }
        }

        finishBlock(n);
        viz_.update(*this, kVizEnergy, peacock::levelToUnit(wetPeak), n);
        dice_.publish(n, fs_, [this](int i) { notifyHostParameterChanged(i); });
    }

    bool formatValue(int index, float v, std::string& out) override
    {
        char buf[32];
        switch (index)
        {
            case kOut:      std::snprintf(buf, sizeof(buf), "%+.1f dB", std::fabs(v) < 0.05f ? 0.0 : (double)v); break;
            case kDecay:    std::snprintf(buf, sizeof(buf), v < 9.95f ? "%.1f s" : "%.0f s", (double)v); break;
            case kPreDelay: std::snprintf(buf, sizeof(buf), "%.0f ms", (double)v); break;
            case kHiDamp:   std::snprintf(buf, sizeof(buf), "%.1f kHz", (double)v * 0.001); break;
            case kLowCut:   std::snprintf(buf, sizeof(buf), v < 999.5f ? "%.0f Hz" : "%.1f kHz", v < 999.5f ? (double)v : (double)v * 0.001); break;
            case kModRate:  std::snprintf(buf, sizeof(buf), "%.2f Hz", (double)v); break;
            case kVoiceMix:
            {
                const int b = (int)std::lround(v);
                if (b <= 0) std::snprintf(buf, sizeof(buf), "A");
                else if (b >= 100) std::snprintf(buf, sizeof(buf), "B");
                else std::snprintf(buf, sizeof(buf), "%d/%d", 100 - b, b);
                break;
            }
            case kMix: case kSize: case kShimmer: case kDiffusion:
            case kModDepth: case kWidth: case kDucking:
                std::snprintf(buf, sizeof(buf), "%.0f%%", (double)v); break;
            default: return false;
        }
        out = buf;
        return true;
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Halo";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 's', 'k', 'r');
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.tailSamples = 44100 * 30;
        return info;
    }

    // Per block: parameter targets, glides, per-line coefficients. snap = jump to the targets.
    void updateControls(int n, bool snap)
    {
        const float fs = fs_;
        const float nf = (float)n;

        // Glide coefficients for this block length: 20 ms (output, mix), 40 ms, Decay & co.,
        // Size. Output and mix also touch the dry signal, so a reset (program change) lets them
        // glide instead of jumping.
        if (n != coefN_)
        {
            coefN_ = n;
            const auto k = [&](float sec) { return 1.0f - std::exp(-nf / (sec * fs)); };
            cFast_ = k(0.02f);
            cSlow_ = k(0.04f);
            cCtl_ = k(kControlSmoothSec);
            cSize_ = k(kSizeSmoothSec);
            cEnergy_ = k(kEnergySmoothSec);
        }
        const float cSlow = snap ? 1.0f : cSlow_;
        if (!snap)
        {
            outGain_.plan(memoOut_(get(kOut), [](float v) { return mpc::dsp::dbToGain(v); }), cFast_, n);
            mix_.plan(get(kMix) * 0.01f, cFast_, n);
        }
        const float diff01 = get(kDiffusion) * 0.01f;
        width_.plan(get(kWidth) * 0.01f, cSlow, n);
        duck_.plan(get(kDucking) * 0.01f * kDuckMaxReduction, cSlow, n);
        diffG_.plan(diff01 * kMaxDiffusion, cSlow, n);
        early_.plan(diff01 * kEarlyGain, cSlow, n);
        freezeTarget_ = getBool(kFreeze) ? 1.0f : 0.0f;

        const float c = snap ? 1.0f : cCtl_;
        const auto ln = [](float v) { return std::log(v); };
        glide(logDecay_, memoLnDecay_(get(kDecay), ln), c);
        glide(logDamp_, memoLnDamp_(get(kHiDamp), ln), c);
        glide(logLow_, memoLnLow_(get(kLowCut), ln), c);

        // Freeze: where the crossfade will be at the end of this block, and the level hold.
        if (snap) freezeMix_ = freezeTarget_;
        const float fm = freezeTarget_ > freezeMix_ ? std::fmin(freezeMix_ + nf * freezeStep_, 1.0f)
                       : std::fmax(freezeMix_ - nf * freezeStep_, freezeTarget_);
        updateFreezeHold(nf, snap);

        // Voices: intervals, the A/B balance (equal power) and where each one goes.
        for (int v = 0; v < 2; ++v)
        {
            const int choice = mpc::clamp(getInt(v == 0 ? kVoiceA : kVoiceB), 0, kNumVoiceChoices - 1);
            if (choice != voices_[v].choice || snap) applyVoice(voices_[v], choice, snap);
        }
        glide(shim01_, get(kShimmer) * 0.01f, c);
        const float theta = get(kVoiceMix) * 0.01f * kHalfPi;
        const float w[2] = {memoCos_(theta, [](float t) { return std::cos(t); }),
                            memoSin_(theta, [](float t) { return std::sin(t); })};
        float downShare = 0.0f, copy2 = 0.0f;
        float copy[2];
        for (int v = 0; v < 2; ++v)
        {
            const VoiceSpec& s = voices_[v].spec();
            const float w2 = w[v] * w[v];
            downShare += s.climbs && s.ratioL < 1.0f ? w2 : 0.0f;
            copy[v] = s.climbs ? 0.0f : shim01_ * w[v];
            copy2 += copy[v] * copy[v];
        }
        const float rho = kRhoMax * shim01_;
        const auto ex = [](float v) { return std::exp(v); };
        const float tankDecay = memoDecay_(logDecay_, ex);

        // Damping and low cut also take a little at 1 kHz; give it back so Decay is the RT60
        // at 1 kHz (small-signal losses: (1 - cos w) above Hi Damp's shape, (Low Cut / f)^2).
        const float dampCos = memoDampCos_(logDamp_, [fs](float v) {
            return std::cos(kTwoPi * clampf(std::exp(v), 20.0f, 0.49f * fs) / fs); });
        // While frozen, Low Cut glides to 20 Hz so a held chord keeps its bass, by the share of
        // the climbing energy that goes up: a falling voice's cascade sinks to Low Cut and stops.
        glide(freezeLow_, fm * (1.0f - downShare), c);
        const float lowHz = memoLow_(logLow_ + freezeLow_ * (kLnFreezeLowCut - logLow_), ex);
        const float dampNep = kDampDbPerSec * kNepersPerDb;
        const float lowNep = kLowCutDbPerSec * kNepersPerDb;
        const float lowAt1k = std::fmin(lowHz * 0.001f, 1.0f);
        const float lossAt1k = dampNep * (1.0f - cos1k_) / (1.0f - dampCos) + lowNep * lowAt1k * lowAt1k;
        const float lambdaDecay = -kLn1000 / tankDecay + std::fmin(lossAt1k, 0.5f * kLn1000 / tankDecay);
        const float lambda = lambdaDecay + fm * (agcRate_ - lambdaDecay);

        // Per-line coefficients (about 40 exp/sqrt), recomputed only when an input moved.
        const float scale = kSizeMin * memoSize_(get(kSize) * 0.01f * kLnSizeRange, ex) * fsScale_;
        const float cSize = snap ? 1.0f : cSize_;
        const float maxMove = kMaxSlew * nf;
        float lenSum = 0.0f;
        bool changed = snap || lambda != coefKey_[0] || dampCos != coefKey_[1] || lowHz != coefKey_[2];
        for (int i = 0; i < halo::kLines; ++i)
        {
            const float target = std::round((float)halo::kBaseLen[i] * scale);
            const float cur = tank_.len[i];
            float next = cur + cSize * (target - cur);
            if (!snap) next = clampf(next, cur - maxMove, cur + maxMove);
            if (std::fabs(target - next) < 0.01f) next = target;
            lenEnd_[i] = next;
            lenSum += next;
            changed = changed || next != coefLen_[i];
        }
        coefKey_[0] = lambda;
        coefKey_[1] = dampCos;
        coefKey_[2] = lowHz;
        for (int i = 0; i < halo::kLines; ++i)
        {
            const float next = lenEnd_[i];
            const float cur = tank_.len[i];
            coefLen_[i] = next;
            if (changed)
            {
                const float seconds = next / fs;
                gainEnd_[i] = std::exp(lambda * seconds) * halo::kInvSqrt8;

                const float gd2 = std::exp(-2.0f * dampNep * seconds);       // |H|^2 at Hi Damp
                const float b = (1.0f - gd2 * dampCos) / (1.0f - gd2);
                tank_.dampA[i] = 1.0f / (b + std::sqrt(b * b - 1.0f));

                const float gl2 = std::exp(-2.0f * lowNep * seconds);        // |H|^2 at Low Cut
                const float fc = lowHz * std::sqrt(1.0f / gl2 - 1.0f);
                const float p = std::exp(-kTwoPi * fc / fs);
                tank_.hpP[i] = p;
                tank_.hpB[i] = 0.5f * (1.0f + p);
            }

            if (snap)
            {
                tank_.len[i] = next;
                tank_.lenStep[i] = 0.0f;
                tank_.gain[i] = gainEnd_[i];
                tank_.gainStep[i] = 0.0f;
            }
            else
            {
                tank_.lenStep[i] = (next - cur) / nf;
                tank_.gainStep[i] = (gainEnd_[i] - tank_.gain[i]) / nf;
            }
        }

        const float meanSeconds = lenSum / (float)halo::kLines / fs;
        // The shimmer's budget uses lambdaDecay, the loss where neither filter acts (between Low
        // Cut and Hi Damp): the tail's slowest decay. Every frequency's rung stays at or below
        // rho; at 1 kHz, where the filters take back what lambda gave, a rung carries less.
        const float g2 = memoG2_(2.0f * lambdaDecay * meanSeconds, ex);
        const float tankEnergy = kTankEnergy / std::fmax(1.0f - g2, 1.0e-4f);
        shimGain_.plan(memoShim_(rho / (tankEnergy * kShiftEnergy), [](float v) { return std::sqrt(v); }), cSlow, n);
        // Detune voices: copies at Shimmer x w, the sum kept at the tail's loudness.
        const float norm = memoNorm_(copy2, [](float v) { return 1.0f / std::sqrt(1.0f + kCopyEnergy * v); });
        for (int v = 0; v < 2; ++v)
        {
            voices_[v].climbW.plan(voices_[v].spec().climbs ? w[v] : 0.0f, cSlow, n);
            voices_[v].copyW.plan(copy[v] * norm, cSlow, n);
            if (snap) { voices_[v].climbW.finish(); voices_[v].copyW.finish(); }
        }
        tailGain_.plan(norm, cSlow, n);

        // Step: every grain reads one division further back, less the rest of the loop, so each
        // climb lands one division after the one before. The rest of the loop is the voice's own
        // mean delay plus the tank's first pass, whose 8 echoes (equal energy, one per line)
        // centre on the mean line length.
        const float stepBeats = kSteps[mpc::clamp(getInt(kStep), 0, kNumSteps - 1)].beats;
        const float stepSamples = std::fmin(mpc::dsp::beatsToSamples(stepBeats, bpm_, fs), maxStep_);
        const float lineDelay = (float)kShimDelay + lenSum / (float)halo::kLines;
        for (int v = 0; v < 2; ++v)
            for (int ch = 0; ch < 2; ++ch)
            {
                halo::GrainShifter& s = voices_[v].shift;
                s.setOffset(ch, stepBeats > 0.0f ? stepSamples - s.latency(ch) - lineDelay : 0.0f);
            }

        // Modulation.
        const float depthTarget = get(kModDepth) * 0.01f * halo::kMaxModDepth * fsScale_;
        depthEnd_ = tank_.modDepth + c * (depthTarget - tank_.modDepth);
        const float apTarget = diff01 * kLoopDiffusion;
        apGEnd_ = tank_.apG + cSlow * (apTarget - tank_.apG);
        const float rate = get(kModRate);
        for (int k = 0; k < 4; ++k) tank_.lfoInc[k] = rate * halo::kLfoRateMul[k] / fs;

        // Pre-delay: a new time crossfades in from the old tap (see process()).
        const float preSec = getBool(kSync) ? mpc::dsp::beatsToSeconds(mpc::dsp::divisionBeats(getInt(kDivision)), bpm_)
                                            : get(kPreDelay) * 0.001f;
        const float preTarget = clampf(std::round(preSec * fs), 1.0f, maxPre_);
        if (snap)
        {
            preTap_ = preNext_ = preTarget;
            preFading_ = false;
        }
        else if (!preFading_ && preTarget != preTap_)
        {
            preNext_ = preTarget;
            preFade_ = 0.0f;
            preFading_ = true;
        }

        if (snap)
        {
            tank_.modDepth = depthEnd_;
            tank_.modDepthStep = 0.0f;
            tank_.apG = apGEnd_;
            tank_.apGStep = 0.0f;
        }
        else
        {
            tank_.modDepthStep = (depthEnd_ - tank_.modDepth) / nf;
            tank_.apGStep = (apGEnd_ - tank_.apG) / nf;
        }
    }

    // Freeze level hold. Armed once the input fade is complete; holds the tank energy at the
    // value it had then. Held (not zeroed) while unfreezing so the crossfade back is smooth.
    void updateFreezeHold(float nf, bool snap)
    {
        if (snap)
        {
            agcArmed_ = freezeTarget_ > 0.5f;
            agcTarget_ = 0.0f;
            agcI_ = agcRate_ = 0.0f;
            return;
        }
        if (freezeTarget_ > 0.5f && freezeMix_ >= 1.0f)
        {
            if (!agcArmed_)
            {
                agcArmed_ = true;
                agcTarget_ = energyS_;
                agcI_ = 0.0f;
            }
            if (agcTarget_ > kAgcFloor)
            {
                const float err = 0.5f * std::log((agcTarget_ + 1.0e-20f) / (energyS_ + 1.0e-20f));
                agcI_ = clampf(agcI_ + kAgcKi * err * nf / fs_, kAgcMin, kAgcMax);
                agcRate_ = clampf(kAgcKp * err + agcI_, kAgcMin, kAgcMax);
            }
            else
            {
                agcRate_ = 0.0f;
            }
        }
        else if (freezeTarget_ < 0.5f)
        {
            agcArmed_ = false;
            if (freezeMix_ <= 0.0f) agcI_ = agcRate_ = 0.0f;
        }
    }

    // A voice's interval: the shifter ratio (taken up by its next grains) and its input filter.
    void applyVoice(Voice& v, int choice, bool snap)
    {
        v.choice = choice;
        const VoiceSpec& s = kVoices[choice];
        v.shift.setRatio(0, s.ratioL);
        v.shift.setRatio(1, s.ratioR);
        // One filter for both sides: Detune's two ratios differ by cents only.
        if (!s.climbs) v.pre.setLowpass(kShimPostHz, fs_);
        else if (s.ratioL < 1.0f) v.pre.setHighpass(kDownFloorHz / s.ratioL, fs_);
        else v.pre.setLowpass(antiAliasHz(s.ratioL), fs_);
        if (snap) v.pre.snap();
    }

    // Low pass before a shifter: below fold-back (0.42 fs / ratio), and no higher than what the
    // 7 kHz low pass after it keeps (1.3 x 7 kHz / ratio), which removes most of what could alias.
    float antiAliasHz(float ratio) const
    {
        const float r = std::fmax(ratio, 1.0f);
        return std::fmin(std::fmin(0.42f * fs_ / r, 1.3f * kShimPostHz / r), 0.42f * fs_);
    }

    void finishBlock(int n)
    {
        for (int i = 0; i < halo::kLines; ++i)
        {
            tank_.len[i] = lenEnd_[i];
            tank_.gain[i] = gainEnd_[i];
        }
        tank_.modDepth = depthEnd_;
        tank_.apG = apGEnd_;
        for (halo::Ramp* r : {&outGain_, &mix_, &width_, &duck_, &diffG_, &early_, &shimGain_, &tailGain_,
                              &voices_[0].climbW, &voices_[0].copyW, &voices_[1].climbW, &voices_[1].copyW})
            r->finish();
        const float e = tank_.takeEnergy() / (float)n;
        energyS_ += cEnergy_ * (e - energyS_);
        tankDirty_ = true;
    }

    void clearAndSnap()
    {
        limGain_ = 1.0f;
        tank_.clear();
        diffuser_.clear();
        preDelay_.clear();
        shimPostL_.reset();
        shimPostR_.reset();
        shimPostL_.set(kShimPostHz, fs_);
        shimPostR_.set(kShimPostHz, fs_);
        std::memset(fifoL_, 0, sizeof(fifoL_));
        std::memset(fifoR_, 0, sizeof(fifoR_));
        fifoPos_ = 0;
        env_ = 0.0f;
        energyS_ = 0.0f;
        updateControls(1, true);
        for (Voice& v : voices_) v.reset();   // after updateControls: grains start at the new settings
        for (halo::Ramp* r : {&width_, &duck_, &diffG_, &early_, &shimGain_, &tailGain_})
            r->finish();
    }

    // Programs: keyed overrides of the defaults, so a row lists only what differs from Init and
    // cannot be the wrong length. A program covers every parameter before the Dice controls:
    // browsing keeps the Dice Mode. The ten programs of the first bank keep their values.
    void addPrograms()
    {
        auto program = [this](const char* name, std::initializer_list<std::pair<int, float>> overrides) {
            std::vector<float> values((size_t)numParams());
            for (int i = 0; i < numParams(); ++i) values[(size_t)i] = param(i).def;
            for (const auto& o : overrides) values[(size_t)o.first] = o.second;
            values.resize(kDice);
            addProgram(name, std::move(values));
        };
        enum { kOff = 0, kS16, kS8T, kS8, kS4T, kS8D, kS4, kS4D, kS2 };          // Step
        enum { kD32 = 2, kD16T = 3, kD16 = 4, kD8T = 5, kD8 = 7, kD8D = 9 };     // Division

        program("Init", {});

        // Shimmers that climb: octaves, fifths, fourths, twelfths and stacks of them.
        program("SHIM Shimmer Hall", {{kDecay, 6}, {kModDepth, 30}});
        program("SHIM Cathedral Fifths", {{kMix, 40}, {kDecay, 11}, {kSize, 92}, {kShimmer, 35}, {kVoiceA, kFifthUp}, {kPreDelay, 45},
                                          {kDiffusion, 85}, {kHiDamp, 5500}, {kLowCut, 140}, {kModDepth, 35}, {kModRate, 0.3f},
                                          {kVoiceB, kOctUp}, {kVoiceMix, 30}});
        program("SHIM Short Sparkle", {{kMix, 30}, {kDecay, 1.6f}, {kSize, 35}, {kShimmer, 50}, {kPreDelay, 8}, {kDiffusion, 70},
                                       {kHiDamp, 12000}, {kLowCut, 250}, {kModDepth, 20}, {kModRate, 0.8f}, {kWidth, 90},
                                       {kVoiceB, kOctFifthUp}, {kVoiceMix, 20}});
        program("SHIM Bright Octaves", {{kMix, 40}, {kDecay, 7}, {kSize, 85}, {kShimmer, 65}, {kPreDelay, 35}, {kDiffusion, 85},
                                        {kHiDamp, 12000}, {kLowCut, 250}, {kModDepth, 20}, {kModRate, 0.5f}});
        program("SHIM Soft Octave", {{kDecay, 5}, {kSize, 75}, {kShimmer, 25}, {kDiffusion, 90}, {kHiDamp, 4500}, {kLowCut, 100},
                                     {kModDepth, 35}, {kModRate, 0.25f}});
        program("SHIM Rising Fifths", {{kMix, 40}, {kDecay, 7}, {kSize, 85}, {kShimmer, 55}, {kVoiceA, kFifthUp}, {kPreDelay, 30},
                                       {kDiffusion, 80}, {kHiDamp, 7500}, {kLowCut, 160}, {kModDepth, 25}, {kModRate, 0.35f}});
        program("SHIM Rising Fourths", {{kMix, 40}, {kDecay, 6}, {kSize, 80}, {kShimmer, 55}, {kVoiceA, kFourthUp}, {kPreDelay, 25},
                                        {kHiDamp, 8000}, {kLowCut, 150}, {kModDepth, 25}});
        program("SHIM Two Octaves Up", {{kDecay, 5}, {kSize, 75}, {kVoiceA, kTwoOctUp}, {kPreDelay, 15}, {kHiDamp, 11000},
                                        {kLowCut, 300}, {kModDepth, 20}, {kModRate, 0.5f}});
        program("SHIM Twelfth Glow", {{kMix, 40}, {kDecay, 9}, {kSize, 90}, {kShimmer, 45}, {kVoiceA, kOctFifthUp}, {kPreDelay, 35},
                                      {kDiffusion, 85}, {kHiDamp, 9000}, {kLowCut, 220}, {kModDepth, 30}, {kModRate, 0.3f}});
        program("SHIM Octave Stack", {{kMix, 40}, {kDecay, 8}, {kSize, 90}, {kShimmer, 55}, {kPreDelay, 30}, {kHiDamp, 10000},
                                      {kLowCut, 200}, {kModDepth, 25}, {kModRate, 0.3f}, {kVoiceB, kTwoOctUp}, {kVoiceMix, 40}});
        program("SHIM Suspended", {{kMix, 40}, {kDecay, 6.5f}, {kSize, 80}, {kShimmer, 50}, {kVoiceA, kFourthUp}, {kHiDamp, 8000},
                                   {kLowCut, 150}, {kModDepth, 20}, {kVoiceB, kOctUp}, {kVoiceMix, 45}});
        program("SHIM Vocal Halo", {{kMix, 30}, {kDecay, 3.5f}, {kSize, 65}, {kPreDelay, 60}, {kDiffusion, 80}, {kHiDamp, 9000},
                                    {kLowCut, 250}, {kModDepth, 20}, {kDucking, 45}});
        program("SHIM Small Fifths", {{kMix, 30}, {kDecay, 2.5f}, {kSize, 45}, {kShimmer, 60}, {kVoiceA, kFifthUp}, {kPreDelay, 10},
                                      {kDiffusion, 65}, {kHiDamp, 10000}, {kLowCut, 200}, {kModDepth, 15}, {kModRate, 0.6f}});
        program("SHIM Grainy Octave", {{kMix, 40}, {kDecay, 6}, {kSize, 90}, {kShimmer, 55}, {kPreDelay, 40}, {kDiffusion, 25},
                                       {kHiDamp, 9000}, {kLowCut, 150}, {kModDepth, 10}});

        // Up and down at once: voice A climbs, voice B falls.
        program("DUAL Up and Down", {{kMix, 45}, {kDecay, 12}, {kSize, 90}, {kShimmer, 60}, {kPreDelay, 40}, {kDiffusion, 85},
                                     {kHiDamp, 6500}, {kLowCut, 110}, {kModDepth, 35}, {kModRate, 0.3f}, {kVoiceMix, 50},
                                     {kSync, 1}, {kDivision, kD8}});
        program("DUAL Octave Mirror", {{kMix, 40}, {kDecay, 6}, {kSize, 80}, {kShimmer, 45}, {kPreDelay, 25}, {kDiffusion, 80},
                                       {kLowCut, 100}, {kModDepth, 20}, {kVoiceMix, 50}});
        program("DUAL Fifth Mirror", {{kMix, 40}, {kDecay, 7}, {kSize, 85}, {kShimmer, 50}, {kVoiceA, kFifthUp}, {kPreDelay, 30},
                                      {kDiffusion, 85}, {kHiDamp, 6500}, {kLowCut, 90}, {kModDepth, 25}, {kModRate, 0.3f},
                                      {kVoiceB, kFifthDown}, {kVoiceMix, 50}});
        program("DUAL Fourth Mirror", {{kMix, 40}, {kDecay, 6}, {kSize, 80}, {kShimmer, 45}, {kVoiceA, kFourthUp}, {kHiDamp, 7500},
                                       {kLowCut, 110}, {kModDepth, 25}, {kModRate, 0.45f}, {kVoiceB, kFourthDown}, {kVoiceMix, 50}});
        program("DUAL Wide Fifths", {{kMix, 40}, {kDecay, 8}, {kSize, 90}, {kShimmer, 50}, {kVoiceA, kFifthUp}, {kPreDelay, 35},
                                     {kHiDamp, 6000}, {kLowCut, 80}, {kModDepth, 30}, {kModRate, 0.3f}, {kVoiceMix, 40}});
        program("DUAL Open Voicing", {{kMix, 40}, {kDecay, 7}, {kSize, 85}, {kShimmer, 50}, {kPreDelay, 30}, {kLowCut, 90},
                                      {kModDepth, 25}, {kVoiceB, kFifthDown}, {kVoiceMix, 50}});
        program("DUAL Two Way Octaves", {{kDecay, 5}, {kSize, 80}, {kVoiceA, kTwoOctUp}, {kHiDamp, 10000}, {kLowCut, 60},
                                         {kModDepth, 20}, {kModRate, 0.5f}, {kVoiceB, kTwoOctDown}, {kVoiceMix, 50}});
        program("DUAL Twelfths", {{kMix, 40}, {kDecay, 8}, {kSize, 90}, {kShimmer, 45}, {kVoiceA, kOctFifthUp}, {kPreDelay, 40},
                                  {kHiDamp, 8000}, {kLowCut, 70}, {kModDepth, 30}, {kVoiceB, kOctFifthDown}, {kVoiceMix, 50}});
        program("DUAL Up Lean", {{kMix, 40}, {kDecay, 9}, {kSize, 95}, {kShimmer, 55}, {kPreDelay, 45}, {kDiffusion, 90},
                                 {kHiDamp, 8500}, {kLowCut, 130}, {kModDepth, 30}, {kModRate, 0.25f}, {kVoiceMix, 25}});
        program("DUAL Down Lean", {{kMix, 40}, {kDecay, 9}, {kSize, 95}, {kShimmer, 55}, {kPreDelay, 45}, {kDiffusion, 90},
                                   {kHiDamp, 5000}, {kLowCut, 70}, {kModDepth, 30}, {kModRate, 0.25f}, {kVoiceMix, 75}});
        program("DUAL Small Mirror", {{kMix, 30}, {kDecay, 2.2f}, {kSize, 45}, {kShimmer, 50}, {kPreDelay, 8}, {kDiffusion, 70},
                                      {kHiDamp, 11000}, {kLowCut, 180}, {kModDepth, 15}, {kModRate, 0.7f}, {kVoiceMix, 50}});
        program("DUAL Vast Mirror", {{kMix, 50}, {kDecay, 18}, {kSize, 100}, {kShimmer, 55}, {kPreDelay, 90}, {kDiffusion, 95},
                                     {kHiDamp, 6000}, {kLowCut, 100}, {kModDepth, 40}, {kModRate, 0.2f}, {kVoiceMix, 50}});

        // Climbs on the tempo: each one lands a Step after the last.
        program("STEP Stairway", {{kMix, 45}, {kDecay, 14}, {kSize, 85}, {kShimmer, 65}, {kDiffusion, 80}, {kHiDamp, 7500},
                                  {kLowCut, 140}, {kModDepth, 25}, {kModRate, 0.3f}, {kDucking, 30}, {kVoiceB, kFifthUp},
                                  {kVoiceMix, 30}, {kSync, 1}, {kDivision, kD8}, {kStep, kS4}});
        program("STEP Eighth Climb", {{kMix, 40}, {kDecay, 6}, {kSize, 75}, {kShimmer, 60}, {kDiffusion, 70}, {kHiDamp, 9000},
                                      {kLowCut, 160}, {kModDepth, 15}, {kSync, 1}, {kStep, kS8}});
        program("STEP Quarter Fifths", {{kMix, 40}, {kDecay, 8}, {kSize, 80}, {kShimmer, 60}, {kVoiceA, kFifthUp}, {kHiDamp, 8000},
                                        {kLowCut, 140}, {kModDepth, 20}, {kStep, kS4}});
        program("STEP Dotted Octaves", {{kMix, 40}, {kDecay, 7}, {kSize, 85}, {kShimmer, 55}, {kHiDamp, 8000}, {kLowCut, 150},
                                        {kModDepth, 20}, {kSync, 1}, {kDivision, kD8D}, {kStep, kS8D}});
        program("STEP Triplet Rise", {{kDecay, 5}, {kShimmer, 55}, {kDiffusion, 70}, {kHiDamp, 10000}, {kLowCut, 200},
                                      {kModDepth, 10}, {kSync, 1}, {kDivision, kD8T}, {kStep, kS8T}});
        program("STEP Falling Steps", {{kMix, 40}, {kDecay, 8}, {kSize, 85}, {kShimmer, 60}, {kVoiceA, kOctDown}, {kPreDelay, 30},
                                       {kHiDamp, 5000}, {kLowCut, 60}, {kModDepth, 20}, {kStep, kS4}});
        program("STEP Up Down Steps", {{kMix, 40}, {kDecay, 8}, {kSize, 85}, {kShimmer, 55}, {kLowCut, 90}, {kModDepth, 15},
                                       {kVoiceMix, 50}, {kStep, kS8}});
        program("STEP Half Note Halo", {{kMix, 45}, {kDecay, 16}, {kSize, 100}, {kShimmer, 70}, {kPreDelay, 50}, {kDiffusion, 90},
                                        {kHiDamp, 6500}, {kLowCut, 150}, {kModDepth, 30}, {kModRate, 0.25f},
                                        {kVoiceB, kOctFifthUp}, {kVoiceMix, 30}, {kStep, kS2}});
        program("STEP Sixteenth Spiral", {{kDecay, 4}, {kSize, 60}, {kShimmer, 65}, {kVoiceA, kFifthUp}, {kDiffusion, 60},
                                          {kHiDamp, 10000}, {kLowCut, 200}, {kSync, 1}, {kDivision, kD32}, {kStep, kS16}});
        program("STEP Fourth Ladder", {{kMix, 40}, {kDecay, 7}, {kSize, 80}, {kShimmer, 60}, {kVoiceA, kFourthUp}, {kHiDamp, 8000},
                                       {kLowCut, 140}, {kModDepth, 20}, {kDucking, 40}, {kStep, kS4T}});

        // Falling voices and dark tails.
        program("DARK Dark Octave", {{kMix, 38}, {kDecay, 8}, {kSize, 80}, {kShimmer, 45}, {kVoiceA, kOctDown}, {kPreDelay, 25},
                                     {kDiffusion, 80}, {kHiDamp, 3500}, {kLowCut, 50}, {kModDepth, 30}, {kModRate, 0.35f},
                                     {kWidth, 90}, {kVoiceB, kFifthDown}, {kVoiceMix, 25}});
        program("DARK Abyss", {{kMix, 40}, {kDecay, 10}, {kSize, 100}, {kShimmer, 45}, {kVoiceA, kTwoOctDown}, {kPreDelay, 40},
                               {kDiffusion, 90}, {kHiDamp, 2500}, {kLowCut, 40}, {kModDepth, 30}, {kModRate, 0.25f}});
        program("DARK Fifth Descent", {{kMix, 40}, {kDecay, 7}, {kSize, 85}, {kShimmer, 50}, {kVoiceA, kFifthDown}, {kPreDelay, 30},
                                       {kHiDamp, 3000}, {kLowCut, 50}, {kModDepth, 25}});
        program("DARK Fourth Below", {{kDecay, 5}, {kSize, 75}, {kShimmer, 45}, {kVoiceA, kFourthDown}, {kHiDamp, 4000},
                                      {kLowCut, 60}, {kModDepth, 20}});
        program("DARK Undertow", {{kMix, 40}, {kDecay, 9}, {kSize, 95}, {kShimmer, 50}, {kVoiceA, kOctFifthDown}, {kPreDelay, 50},
                                  {kHiDamp, 2000}, {kLowCut, 40}, {kModDepth, 35}, {kVoiceMix, 40}});
        program("DARK Night Hall", {{kMix, 40}, {kDecay, 12}, {kSize, 100}, {kShimmer, 0}, {kPreDelay, 40}, {kDiffusion, 90},
                                    {kHiDamp, 1500}, {kLowCut, 30}, {kModDepth, 30}, {kModRate, 0.2f}});
        program("DARK Low Room", {{kMix, 30}, {kDecay, 2}, {kSize, 40}, {kShimmer, 50}, {kVoiceA, kOctDown}, {kPreDelay, 10},
                                  {kDiffusion, 70}, {kHiDamp, 3000}, {kLowCut, 60}});
        program("DARK Shadow Chorus", {{kMix, 40}, {kDecay, 6}, {kSize, 80}, {kShimmer, 60}, {kVoiceA, kDetune}, {kHiDamp, 2800},
                                       {kLowCut, 60}, {kModDepth, 45}, {kModRate, 0.3f}, {kVoiceB, kFifthDown}, {kVoiceMix, 40}});

        // Detuned washes, ambient beds and ducked pads.
        program("WASH Infinite Bloom", {{kMix, 45}, {kDecay, 30}, {kSize, 100}, {kShimmer, 55}, {kPreDelay, 60}, {kDiffusion, 90},
                                        {kHiDamp, 6000}, {kLowCut, 160}, {kModDepth, 40}, {kModRate, 0.25f},
                                        {kVoiceB, kOctFifthUp}, {kVoiceMix, 35}});
        program("WASH Detune Space", {{kMix, 40}, {kDecay, 7}, {kSize, 85}, {kShimmer, 70}, {kVoiceA, kDetune}, {kPreDelay, 30},
                                      {kDiffusion, 80}, {kHiDamp, 8000}, {kLowCut, 110}, {kModDepth, 50}, {kModRate, 0.6f},
                                      {kVoiceB, kOctUp}, {kVoiceMix, 20}});
        program("WASH Ambient Wash", {{kMix, 50}, {kDecay, 15}, {kSize, 95}, {kShimmer, 35}, {kPreDelay, 80}, {kDiffusion, 90},
                                      {kHiDamp, 5000}, {kLowCut, 180}, {kModDepth, 40}, {kModRate, 0.2f},
                                      {kVoiceB, kOctFifthUp}, {kVoiceMix, 50}});
        program("WASH Ducked Pad", {{kMix, 40}, {kDecay, 9}, {kSize, 80}, {kShimmer, 35}, {kPreDelay, 30}, {kDiffusion, 80},
                                    {kHiDamp, 6500}, {kLowCut, 150}, {kModDepth, 30}, {kDucking, 70}});
        program("WASH Chorus Cloud", {{kMix, 40}, {kShimmer, 80}, {kVoiceA, kDetune}, {kPreDelay, 15}, {kDiffusion, 85},
                                      {kHiDamp, 9000}, {kLowCut, 150}, {kModDepth, 40}, {kModRate, 0.8f}});
        program("WASH Detuned Octaves", {{kMix, 45}, {kDecay, 10}, {kSize, 95}, {kShimmer, 60}, {kVoiceA, kDetune}, {kPreDelay, 40},
                                         {kDiffusion, 90}, {kLowCut, 160}, {kModDepth, 45}, {kModRate, 0.35f},
                                         {kVoiceB, kOctUp}, {kVoiceMix, 50}});
        program("WASH Tape Haze", {{kDecay, 6}, {kSize, 75}, {kShimmer, 50}, {kVoiceA, kDetune}, {kDiffusion, 60}, {kHiDamp, 3000},
                                   {kLowCut, 200}, {kModDepth, 70}, {kModRate, 0.5f}});
        program("WASH Endless Air", {{kMix, 50}, {kDecay, 20}, {kSize, 100}, {kShimmer, 45}, {kPreDelay, 100}, {kDiffusion, 95},
                                     {kHiDamp, 8000}, {kLowCut, 200}, {kModDepth, 40}, {kModRate, 0.2f}, {kDucking, 40},
                                     {kVoiceB, kFifthUp}, {kVoiceMix, 40}});
        program("WASH Ducked Halo", {{kMix, 45}, {kDecay, 12}, {kSize, 95}, {kShimmer, 50}, {kHiDamp, 6500}, {kModDepth, 30},
                                     {kModRate, 0.3f}, {kDucking, 80}, {kVoiceMix, 50}});
        program("WASH Slow Swell", {{kMix, 45}, {kDecay, 14}, {kSize, 100}, {kPreDelay, 250}, {kDiffusion, 100}, {kHiDamp, 5500},
                                    {kLowCut, 140}, {kModDepth, 50}, {kModRate, 0.15f}});

        // Made to be frozen: long tails to catch a chord, Shimmer set for how a held chord moves.
        program("FREEZE Still Chord", {{kMix, 50}, {kDecay, 20}, {kSize, 100}, {kShimmer, 0}, {kPreDelay, 10}, {kDiffusion, 100},
                                       {kHiDamp, 9000}, {kLowCut, 60}, {kModDepth, 20}, {kModRate, 0.3f}});
        program("FREEZE Glass Pad", {{kMix, 50}, {kDecay, 15}, {kSize, 100}, {kShimmer, 20}, {kDiffusion, 95}, {kHiDamp, 12000},
                                     {kLowCut, 150}, {kModDepth, 25}});
        program("FREEZE Dark Drone", {{kMix, 50}, {kDecay, 18}, {kSize, 100}, {kShimmer, 15}, {kVoiceA, kOctDown}, {kHiDamp, 3000},
                                      {kLowCut, 40}, {kModDepth, 30}, {kModRate, 0.2f}});
        program("FREEZE Choir Hold", {{kMix, 50}, {kDecay, 20}, {kSize, 100}, {kShimmer, 50}, {kVoiceA, kDetune}, {kLowCut, 100},
                                      {kModDepth, 40}, {kModRate, 0.3f}});
        program("FREEZE Rising Pad", {{kMix, 50}, {kDecay, 12}, {kSize, 90}, {kShimmer, 35}, {kHiDamp, 8000}, {kModDepth, 20}});
        program("FREEZE Fifth Drone", {{kMix, 50}, {kDecay, 16}, {kSize, 100}, {kShimmer, 20}, {kVoiceA, kFifthUp}, {kHiDamp, 6000},
                                       {kLowCut, 60}, {kModDepth, 25}, {kVoiceB, kFifthDown}, {kVoiceMix, 50}});
        program("FREEZE Wide Hold", {{kMix, 55}, {kDecay, 30}, {kSize, 100}, {kShimmer, 0}, {kDiffusion, 90}, {kHiDamp, 6000},
                                     {kLowCut, 80}, {kModDepth, 50}, {kModRate, 0.15f}});
        program("FREEZE Organ Hold", {{kMix, 50}, {kDecay, 25}, {kSize, 100}, {kShimmer, 25}, {kHiDamp, 6000}, {kLowCut, 80},
                                      {kModDepth, 15}, {kVoiceMix, 50}});

        // Plain halls: no shimmer.
        program("HALL Concert Hall", {{kMix, 30}, {kDecay, 2.8f}, {kSize, 80}, {kShimmer, 0}, {kPreDelay, 25}, {kDiffusion, 80},
                                      {kHiDamp, 6000}, {kLowCut, 90}, {kModDepth, 20}, {kModRate, 0.3f}});
        program("HALL Large Hall", {{kDecay, 4.5f}, {kSize, 90}, {kShimmer, 0}, {kPreDelay, 35}, {kDiffusion, 85}, {kHiDamp, 5500},
                                    {kLowCut, 100}, {kModDepth, 25}, {kModRate, 0.35f}});
        program("HALL Cathedral", {{kMix, 40}, {kDecay, 9}, {kSize, 100}, {kShimmer, 0}, {kPreDelay, 60}, {kDiffusion, 90},
                                   {kHiDamp, 4500}, {kLowCut, 70}, {kModDepth, 30}, {kModRate, 0.2f}});
        program("HALL Bright Hall", {{kMix, 30}, {kDecay, 3.2f}, {kSize, 75}, {kShimmer, 0}, {kHiDamp, 15000}, {kLowCut, 200},
                                     {kModDepth, 20}, {kModRate, 0.5f}});
        program("HALL Dark Hall", {{kDecay, 5}, {kSize, 85}, {kShimmer, 0}, {kPreDelay, 30}, {kDiffusion, 85}, {kHiDamp, 2200},
                                   {kLowCut, 60}, {kModDepth, 25}, {kModRate, 0.3f}});
        program("HALL Arena", {{kMix, 30}, {kDecay, 6}, {kSize, 100}, {kShimmer, 0}, {kPreDelay, 90}, {kDiffusion, 70},
                               {kHiDamp, 5000}, {kLowCut, 150}, {kModDepth, 15}});
        program("HALL Canyon", {{kMix, 30}, {kDecay, 7}, {kSize, 100}, {kShimmer, 0}, {kPreDelay, 150}, {kDiffusion, 25},
                                {kHiDamp, 4000}, {kModDepth, 10}, {kModRate, 0.3f}});
        program("HALL Tempo Hall", {{kDecay, 3.5f}, {kSize, 85}, {kShimmer, 0}, {kDiffusion, 80}, {kLowCut, 110}, {kModDepth, 20},
                                    {kSync, 1}, {kDivision, kD32}});

        // Plain rooms and plates: no shimmer, short.
        program("ROOM Small Room", {{kMix, 25}, {kDecay, 0.6f}, {kSize, 25}, {kShimmer, 0}, {kPreDelay, 5}, {kDiffusion, 70},
                                    {kHiDamp, 6000}, {kLowCut, 150}, {kWidth, 80}});
        program("ROOM Wood Room", {{kMix, 25}, {kDecay, 0.9f}, {kSize, 35}, {kShimmer, 0}, {kPreDelay, 10}, {kDiffusion, 60},
                                   {kHiDamp, 4000}, {kModDepth, 10}, {kWidth, 90}});
        program("ROOM Bright Plate", {{kMix, 30}, {kDecay, 1.8f}, {kSize, 40}, {kShimmer, 0}, {kPreDelay, 1}, {kDiffusion, 100},
                                      {kHiDamp, 14000}, {kLowCut, 200}, {kModDepth, 20}, {kModRate, 0.8f}});
        program("ROOM Drum Booth", {{kMix, 20}, {kDecay, 0.4f}, {kSize, 15}, {kShimmer, 0}, {kPreDelay, 2}, {kDiffusion, 85},
                                    {kHiDamp, 9000}, {kLowCut, 250}, {kWidth, 70}});
        program("ROOM Studio Live", {{kMix, 25}, {kDecay, 1.2f}, {kSize, 50}, {kShimmer, 0}, {kPreDelay, 12}, {kHiDamp, 8000},
                                     {kLowCut, 100}, {kModDepth, 15}});
        program("ROOM Vocal Plate", {{kMix, 30}, {kDecay, 2.4f}, {kSize, 45}, {kShimmer, 0}, {kPreDelay, 30}, {kDiffusion, 95},
                                     {kHiDamp, 10000}, {kLowCut, 180}, {kModDepth, 25}, {kModRate, 0.6f}});
        program("ROOM Tiled Room", {{kMix, 30}, {kDecay, 1.4f}, {kSize, 30}, {kShimmer, 0}, {kPreDelay, 4}, {kDiffusion, 40},
                                    {kHiDamp, 12000}, {kLowCut, 300}, {kModDepth, 5}});
        program("ROOM Ducked Plate", {{kDecay, 2}, {kSize, 40}, {kShimmer, 0}, {kPreDelay, 15}, {kDiffusion, 95}, {kHiDamp, 11000},
                                      {kLowCut, 200}, {kModDepth, 20}, {kModRate, 0.7f}, {kDucking, 60}});
    }

    // What the Dice may roll and over what range (shared/peacock/dice.h). Sound is the space,
    // the shimmer voices and the pre-delay; Motion the tank's line modulation and Step. Never
    // Output, Mix, Freeze, the Viz value or the dice's own controls. A rest value sits under its
    // range: Nudge wakes a rested knob at most a tenth of the range above its bottom, so a range
    // that rests at 0 starts at 15 % (a wake moves the knob 0.22 of its travel at most).
    void setupDice()
    {
        using namespace peacock;
        Dice& d = dice_;
        d.reserve(kNumParams);
        d.log(kDecay, kDiceSound, 0.8f, 12.0f);
        d.lin(kSize, kDiceSound, 30, 100);
        d.lin(kShimmer, kDiceSound, 15, 80).rest(0, 0.12f);
        d.pick(kVoiceA, kDiceSound, {kOctUp, kOctUp, kOctUp, kOctUp, kFifthUp, kFifthUp, kOctFifthUp, kTwoOctUp, kOctDown,
                                     kOctDown, kDetune, kFourthUp, kFourthDown, kFifthDown});
        d.pick(kVoiceB, kDiceSound, {kOctDown, kOctDown, kOctDown, kOctUp, kOctUp, kFifthUp, kFifthDown, kFourthUp, kFourthDown,
                                     kOctFifthUp, kOctFifthDown, kTwoOctUp, kTwoOctDown, kDetune, kDetune});
        d.lin(kVoiceMix, kDiceSound, 15, 85).rest(0, 0.45f);
        d.log(kPreDelay, kDiceSound, 2, 120);
        d.lin(kDiffusion, kDiceSound, 45, 100);
        d.log(kHiDamp, kDiceSound, 2000, 15000);
        d.log(kLowCut, kDiceSound, 30, 400);
        d.lin(kWidth, kDiceSound, 50, 100);
        d.lin(kDucking, kDiceSound, 15, 70).rest(0, 0.7f);
        d.pick(kSync, kDiceSound, {0, 0, 0, 1});
        d.pick(kDivision, kDiceSound, {2, 4, 4, 5, 7, 7, 9, 10});      // 1/32 .. 1/4, mostly 1/16 and 1/8

        d.lin(kModDepth, kDiceMotion, 5, 60).rest(0, 0.25f);
        d.log(kModRate, kDiceMotion, 0.1f, 1.5f);
        d.pick(kStep, kDiceMotion, {0, 0, 0, 0, 0, 1, 2, 3, 3, 4, 5, 6, 7});   // Off, or 1/16 .. 1/4D
    }

    // A press of Dice (audio thread): roll, then fixRoll().
    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = mpc::clamp(getInt(kDiceMode), 0, (int)peacock::kNumDiceModes - 1);
        float before[kNumParams];
        for (int i = 0; i < kNumParams; ++i) before[i] = get(i);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        fixRoll(mode, before);
    }

    // What no roll may leave behind. Each fix moves only a parameter of the group the mode
    // rolled (Sound: Decay and Shimmer; Motion: Mod Depth). Nudge is a variation of what was
    // there (dice.h steps every knob by a tenth of its rule's range at most), so a fix only
    // stops it going further past a limit than the patch already was: a program's 30 s tail
    // stays 30 s give or take a step, and no fix moves a knob further than the nudge did.
    void fixRoll(int mode, const float* before)
    {
        const bool nudge = mode == peacock::kDiceNudge;
        auto lower = [&](int i, float limit) {
            if (nudge) limit = std::fmax(limit, before[i]);
            if (get(i) > limit)
            {
                set(i, limit);
                dice_.mark(i);
            }
        };
        if (mode != peacock::kDiceMotionOnly)
        {
            // A small tank rings rather than blooms: Decay at most 2.5 s at Size 30 %, 12 s at 100 %.
            const float s = get(kSize) * 0.01f;
            lower(kDecay, kDiceDecayBase + kDiceDecaySpan * s * s);
            // Decay x Shimmer: the longer the tail, the less of it climbs, so the wet never swamps
            // the mix: Shimmer 80 % up to 4 s, falling to 55 % at 12 s.
            const float decay = get(kDecay);
            if (decay > kDiceShimKneeSec)
                lower(kShimmer, kDiceShimMax - kDiceShimFall * std::log(decay / kDiceShimKneeSec) / std::log(3.0f));
        }
        // Line modulation is a slow chorus, not a vibrato: Depth % x Rate Hz at most
        // kDiceModProduct (about 7 cents of pitch movement).
        if (mode != peacock::kDiceSoundOnly && get(kModDepth) * get(kModRate) > kDiceModProduct)
            lower(kModDepth, kDiceModProduct / get(kModRate));
    }

    halo::Tank tank_;
    halo::Diffuser diffuser_;
    halo::PreDelay preDelay_;
    Voice voices_[2];
    halo::Lowpass2 shimPostL_, shimPostR_;
    float fifoL_[kFifoMask + 1] = {}, fifoR_[kFifoMask + 1] = {};
    int fifoPos_ = 0;
    peacock::VizValue viz_;
    peacock::Dice dice_;
    uint32_t frames_ = 0;           // samples processed: varies the Dice seed from press to press

    halo::Ramp outGain_, mix_, width_, duck_, diffG_, early_, shimGain_, tailGain_;

    float fs_ = 44100.0f, fsScale_ = 1.0f, cos1k_ = 1.0f, bpm_ = 120.0f;
    float logDecay_ = 0.0f, logDamp_ = 0.0f, logLow_ = 0.0f, shim01_ = 0.0f;
    float lenEnd_[halo::kLines] = {}, gainEnd_[halo::kLines] = {};
    float coefKey_[3] = {}, coefLen_[halo::kLines] = {};
    float depthEnd_ = 0.0f, apGEnd_ = 0.0f;
    int coefN_ = -1;
    float cFast_ = 1.0f, cSlow_ = 1.0f, cCtl_ = 1.0f, cSize_ = 1.0f, cEnergy_ = 1.0f;
    Memo memoOut_, memoLnDecay_, memoLnDamp_, memoLnLow_, memoDecay_, memoDampCos_, memoLow_;
    Memo memoSize_, memoG2_, memoShim_, memoNorm_, memoCos_, memoSin_;
    float maxStep_ = 0.0f;

    float preTap_ = 1.0f, preNext_ = 1.0f, preFade_ = 0.0f, preFadeStep_ = 0.0f, maxPre_ = 1.0f;
    bool preFading_ = false;

    float freezeTarget_ = 0.0f, freezeMix_ = 0.0f, freezeStep_ = 0.0f;
    bool agcArmed_ = false;
    float freezeLow_ = 0.0f;
    float agcTarget_ = 0.0f, agcI_ = 0.0f, agcRate_ = 0.0f, energyS_ = 0.0f;

    float env_ = 0.0f, duckAtk_ = 0.0f, duckRel_ = 0.0f;
    float limGain_ = 1.0f, limRel_ = 1.0f;
    float killFade_ = 1.0f;
    bool resetPending_ = false, tankDirty_ = false;
};

MPC_PLUGIN_ENTRY(Halo)
