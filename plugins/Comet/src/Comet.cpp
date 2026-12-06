// Comet - a sound that moves around you, for the MPC, by Peacock.
//
// SPDX-License-Identifier: MIT
//
// Comet takes the input and flies it round the listener's head on a path: circling, weaving a
// figure of eight over the head, swinging past the front like a pendulum, flying past from far
// away, wandering. On headphones it is binaural (a computed spherical head: interaural delay,
// head shadow, a pinna notch for height, a darker colour behind); on speakers it pans. On both,
// distance is level, air and room, and movement towards or away from the listener bends the
// pitch exactly as a passing car does.
//
// Signal flow (per sample). The stereo input is two sources, left and right, Spread degrees
// apart on the path (at Spread 0 they are one source, the input's mono sum):
//
//   x_s      = input channel s x g(Spread)
//   ring_s  <- back(pinna(air(x_s)))            per source: air absorption (distance), the pinna
//                                               notch (elevation), the back shelf (behind)
//   ear_e    = ring_s.read(delay_s + ear_e)     Doppler and distance delay plus, on headphones,
//                                               the ear's extra path round the head (ITD)
//   ear_e    = ear_e + k_e x highpass(ear_e)    the head-shadow shelf of that ear
//   direct   = sum over sources and ears of ear_e x gain_e
//   room     = Room(sum of the sources' direct sound x send)
//   wet      = tone(direct + Room x room)
//   out      = dry' + (knee(wet x Output) - dry') x Mix,  dry' = dry late by the latency x Output
//
// Per control tick (32 samples) each source's position is evaluated at the time its sound left
// it (the emission time), from which come the delay, the ear delays, the gains and the filter
// settings, ramped across the next 32 samples. That emission time is why the Doppler is exact:
// a delay of d(t_e) / c read at t gives the received frequency f c / (c + v_r) of a moving source.
//
// Parameters (order and ids are permanent):
//    0 out      Output      -24..12 dB      master level (the host nudges it on load: harmless)
//    1 mix      Mix         0..100 %        dry/wet
//    2 mode     Mode        Headphones, Speakers
//    3 path     Path        Circle, Figure 8, Swing, Fly-by, Wander, Manual
//    4 sync     Sync        Off/On          one path cycle per Division (On) or at Rate (Off)
//    5 rate     Rate        0.02..8 Hz      cycles per second when Sync is off
//    6 div      Division    1/16..16/1      one cycle per division, locked to the bar while playing
//    7 phase    Phase       0..360 deg      where on the path the cycle starts
//    8 dist     Distance    0.5..30 m       the path's distance: radius, closest approach
//    9 width    Width       0..100 %        the path's extent: swing arc, fly-by length, lobes
//   10 tilt     Tilt        -90..90 deg     tips the path's plane: the front rises, the back falls
//   11 azim     Azimuth     -180..180 deg   turns the whole path round the head (Manual: where)
//   12 elev     Elevation   -90..90 deg     lifts the whole path (Manual: how high)
//   13 spread   Spread      0..180 deg      the angle between the input's left and right sources
//   14 drift    Drift       0..100 %        a slow random wander added to any path
//   15 doppler  Doppler     0..200 %        how much movement bends the pitch (100 % is physics)
//   16 room     Room        0..100 %        early reflections and a short tail; off at 0
//   17 size     Size        0..100 %        the room's size: reflection spacing and decay
//   18 tone     Tone        -100..100 %     a tilt on the wet: darker (-) or brighter (+)
//   19-22       Viz A FR, Viz A BR, Viz A BL, Viz A FL: source A (the left input) on the radar,
//               one quadrant each, clockwise from front right (0 while it is elsewhere). The
//               frame codes its direction, distance and Doppler colour: see publishViz()
//   23-26       Viz B FR .. Viz B FL: source B (the right input), the same; 0 at Spread 0,
//               where the two are one source
//   27 vdop     Viz Doppler 0..1            the pitch shift heard: 0.5 none, above higher
//   28 velev    Viz Elev    0..1            the sources' elevation, -90..90 deg
//   29 dice     Dice        Off/On          momentary: roll a patch
//   30 dmode    Dice Mode   All..Nudge      what a roll touches

#include "mpc_plugin.h"

#include "dsp/math.h"
#include "dsp/smoother.h"

#include "../../../shared/peacock/dice.h"
#include "../../../shared/peacock/units.h"
#include "../../../shared/peacock/viz.h"

#include "comet_dsp.h"

#include <atomic>
#include <cmath>
#include <initializer_list>
#include <utility>

using namespace mpc::dsp;
using comet::V3;

namespace {

enum ParamIndex
{
    kOut = 0, kMix, kMode, kPath, kSync, kRate, kDiv, kPhase, kDist, kWidth, kTilt, kAzim, kElev, kSpread,
    kDrift, kDoppler, kRoom, kSize, kTone,
    kVizA, kVizB = kVizA + 4, kVizDop = kVizB + 4, kVizElev,
    kDice, kDiceMode,
    kNumParams,
    kNumSoundParams = kVizA    // what a program carries
};
static_assert(kTone == 18 && kVizA == 19 && kDice == 29 && kNumParams == 31, "DESIGN.md order");

enum { kHeadphones = 0, kSpeakers = 1 };
enum { kCircle = 0, kFigure8, kSwing, kFlyby, kWander, kManual, kNumPaths };

struct Div { const char* name; float beats; bool bars; };
const Div kDivs[] = {
    {"1/16", 0.25f, false}, {"1/8T", 1.0f / 3.0f, false}, {"1/8", 0.5f, false}, {"1/4T", 2.0f / 3.0f, false},
    {"1/8D", 0.75f, false}, {"1/4", 1.0f, false}, {"1/2T", 4.0f / 3.0f, false}, {"1/4D", 1.5f, false},
    {"1/2", 2.0f, false}, {"1/2D", 3.0f, false}, {"1/1", 1.0f, true}, {"2/1", 2.0f, true},
    {"4/1", 4.0f, true}, {"8/1", 8.0f, true}, {"16/1", 16.0f, true}};
constexpr int kNumDivs = (int)(sizeof(kDivs) / sizeof(kDivs[0]));
enum
{
    kDiv16 = 0, kDiv8T, kDiv8, kDiv4T, kDiv8D, kDiv4, kDiv2T, kDiv4D, kDiv2, kDiv2D, kDivBar, kDiv2Bars,
    kDiv4Bars, kDiv8Bars, kDiv16Bars
};

std::vector<std::string> divNames()
{
    std::vector<std::string> v;
    for (const Div& d : kDivs) v.push_back(d.name);
    return v;
}

constexpr int kCtrl = 32;                  // samples per control tick
constexpr float kDistMin = 0.5f, kDistMax = 30.0f;
constexpr float kRefDistance = 2.0f;       // m: a source this far plays at unity (Init's distance)
constexpr float kNearField = 0.5f;         // m: the distance law's near-field limit
constexpr float kMaxSlope = 0.25f;         // |d delay / dt|: at most +5 / -3.9 semitones of Doppler
constexpr float kGlideSeconds = 0.35f;     // a jump of position (path change, relocation) glides
constexpr float kDriftHz = 0.13f;          // the speed of Drift's wander, knots per second
constexpr float kFlybyEdge = 0.1f;         // the share of a fly-by cycle spent fading in and out

constexpr uint32_t kSeedWanderAz = 11, kSeedWanderAz2 = 12, kSeedWanderEl = 13, kSeedWanderD = 14;
constexpr uint32_t kSeedDriftAz = 21, kSeedDriftEl = 22, kSeedDriftD = 23;

inline float deg(float d) { return d * (comet::kPi / 180.0f); }
inline float safeBpm(double bpm) { return (bpm > 20.0 && bpm < 999.0) ? (float)bpm : 120.0f; }
inline int clampIndex(int i, int n) { return i < 0 ? 0 : (i >= n ? n - 1 : i); }

// The radar on the skin: distance on a log scale in four rings, 0.25-1, 1-4, 4-16 and 16-64 m
// (Init's 2 m in the middle of the second), azimuth in four quadrants of six 15 degree steps,
// and the tail's colour in three classes (white: no pitch shift; blue: approaching, pitch up;
// red: receding, pitch down). ui/art_comet.py draws the same grid; frame = 1 + angle +
// 6 x (ring + 4 x colour), 0 empty.
constexpr int kVizAngles = 6, kVizRings = 4, kVizColours = 3;
constexpr int kVizFrames = 1 + kVizAngles * kVizRings * kVizColours;
constexpr float kVizNear = 0.25f, kVizFar = 64.0f;
constexpr float kVizBlueIn = 10.0f, kVizBlueOut = 5.0f;     // cents: the colour's hysteresis

// The path's controls after smoothing (per control tick).
struct Shape
{
    float logDist = 1.0f, width = 0.5f, tilt = 0.0f, azim = 0.0f, elev = 0.0f, spread = 0.0f, drift = 0.0f;
    float flyX = 10.0f;      // the fly-by's half length, m
    float refF = 1.0f;       // the path's nearest distance over Distance: its on-time distance
    float dist() const { return std::exp2(logDist); }
};

} // namespace

class Comet : public mpc::Plugin
{
public:
    Comet() : mpc::Plugin(makeInfo())
    {
        using mpc::boolParam;
        using mpc::choiceParam;
        using mpc::floatParam;
        using mpc::logParam;
        addParam(floatParam("out", "Output", -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(floatParam("mix", "Mix", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(choiceParam("mode", "Mode", {"Headphones", "Speakers"}, kHeadphones));
        addParam(choiceParam("path", "Path", {"Circle", "Figure 8", "Swing", "Fly-by", "Wander", "Manual"}, kCircle));
        addParam(boolParam("sync", "Sync", true));
        addParam(logParam("rate", "Rate", 0.02f, 8.0f, 0.25f, "Hz", 2));
        addParam(choiceParam("div", "Division", divNames(), kDivBar));
        addParam(floatParam("phase", "Phase", 0.0f, 360.0f, 0.0f, "deg", 0));
        addParam(logParam("dist", "Distance", kDistMin, kDistMax, 2.0f, "m", 1));
        addParam(floatParam("width", "Width", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("tilt", "Tilt", -90.0f, 90.0f, 0.0f, "deg", 0));
        addParam(floatParam("azim", "Azimuth", -180.0f, 180.0f, 0.0f, "deg", 0));
        addParam(floatParam("elev", "Elevation", -90.0f, 90.0f, 0.0f, "deg", 0));
        addParam(floatParam("spread", "Spread", 0.0f, 180.0f, 0.0f, "deg", 0));
        addParam(floatParam("drift", "Drift", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("doppler", "Doppler", 0.0f, 200.0f, 100.0f, "%", 0));
        addParam(floatParam("room", "Room", 0.0f, 100.0f, 20.0f, "%", 0));
        addParam(floatParam("size", "Size", 0.0f, 100.0f, 40.0f, "%", 0));
        addParam(floatParam("tone", "Tone", -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(peacock::vizParam("vafr", "Viz A FR"));
        addParam(peacock::vizParam("vabr", "Viz A BR"));
        addParam(peacock::vizParam("vabl", "Viz A BL"));
        addParam(peacock::vizParam("vafl", "Viz A FL"));
        addParam(peacock::vizParam("vbfr", "Viz B FR"));
        addParam(peacock::vizParam("vbbr", "Viz B BR"));
        addParam(peacock::vizParam("vbbl", "Viz B BL"));
        addParam(peacock::vizParam("vbfl", "Viz B FL"));
        addParam(peacock::vizParam("vdop", "Viz Doppler"));
        addParam(peacock::vizParam("velev", "Viz Elev"));
        addParam(boolParam("dice", "Dice", false));
        addParam(choiceParam("dmode", "Dice Mode", peacock::diceModeLabels(), peacock::kDiceAll));
        if (numParams() != kNumParams) mpc::log("Comet: parameter count mismatch");

        addPrograms();
        setupDice();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = sampleRate;
        head_.prepare(sampleRate);
        sinc_.build();
        t0_ = (float)(comet::kHeadRadius / comet::kSoundSpeed * sampleRate);   // the ear delay straight ahead
        latency_ = (int)std::ceil(4.0f + t0_);
        base_ = (float)latency_ - t0_;                                          // >= 4: the sinc's reach
        if (latency_ != info().latencySamples) setLatency(latency_);   // 17 at 48 kHz, 29 at 96 kHz
        maxDelay_ = base_ + (float)(2.0 * comet::kFarthest / comet::kSoundSpeed * sampleRate);
        int cap = 1 << 12;
        while ((float)cap < maxDelay_ + t0_ * 3.0f + 8.0f) cap <<= 1;
        for (Source& s : src_)
        {
            s.ring.prepare(cap);
            s.bell.reset();
        }
        room_.prepare(sampleRate);
        dry_[0].prepare(64);
        dry_[1].prepare(64);

        // Loudness tables for the cues both ears share: the back shelf by its gain, the pinna cut
        // by elevation (at full depth).
        for (int k = 0; k < kBackN; ++k)
        {
            const double g = std::pow(10.0, -kBackDb * (double)k / (kBackN - 1) / 20.0);
            backPower_[k] = (float)comet::HeadModel::shelfPower(g, kBackHz, sampleRate);
        }
        for (int k = 0; k < kElevN; ++k)
        {
            const float el = -0.5f * comet::kPi + comet::kPi * (float)k / (float)(kElevN - 1);
            float hz, depthDb;
            pinna(el, hz, depthDb);
            notchPower_[k] = (float)comet::Bell::cutPower(std::pow(10.0, -depthDb / 20.0), hz, kNotchQ);
        }
        backA_ = 1.0f - std::exp(-2.0f * comet::kPi * (float)kBackHz / (float)sampleRate);
        toneA_ = 1.0f - std::exp(-2.0f * comet::kPi * 900.0f / (float)sampleRate);

        mix_.setTime(10.0f, sampleRate);  mix_.snap(get(kMix) * 0.01f);
        gain_.setTime(10.0f, sampleRate); gain_.snap(dbToGain(get(kOut)));
        mix2_.setTime(10.0f, sampleRate);  mix2_.snap(get(kMix) * 0.01f);
        gain2_.setTime(10.0f, sampleRate); gain2_.snap(dbToGain(get(kOut)));
        snapAll();
        for (peacock::VizValue& v : vizQ_) v.prepare(sampleRate, 0.0f);
        vizDop_.prepare(sampleRate, 0.0f);
        vizElev_.prepare(sampleRate, 0.0f);
    }

    // Called on resume and after a program change or state load. Nothing is cleared: the path
    // glides to its new place and the delays slew, so a program change is a movement, not a cut.
    void reset() override
    {
        for (peacock::VizValue& v : vizQ_) v.reset();
        vizDop_.reset();
        vizElev_.reset();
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

        // ----- per block: parameters and the clock ------------------------------------------------
        mix_.setTarget(get(kMix) * 0.01f);
        gain_.setTarget(dbToGain(get(kOut)));
        readTargets();

        const bool sync = getBool(kSync);
        const Div& dv = kDivs[clampIndex(getInt(kDiv), kNumDivs)];
        const float barBeats = barLengthBeats(ctx.transport);
        const double beats = (double)dv.beats * (dv.bars ? (double)barBeats : 1.0);
        const double bpm = safeBpm(ctx.transport.bpm);
        inc_ = sync ? bpm / (60.0 * beats * sr_) : (double)get(kRate) / sr_;
        const bool locked = sync && ctx.transport.playing && ctx.transport.ppqValid;
        const double blockClock = locked ? ctx.transport.ppqPos / beats : 0.0;

        const int path = clampIndex(getInt(kPath), kNumPaths);
        if (path != path_) switchPath(path);

        // ----- per sample, in control segments ------------------------------------------------------
        int i = 0;
        while (i < n)
        {
            if (ctrlLeft_ == 0)
            {
                controlTick(locked, locked ? blockClock + (double)(i + kCtrl) * inc_ : 0.0);
                ctrlLeft_ = kCtrl;
            }
            const int end = i + (ctrlLeft_ < n - i ? ctrlLeft_ : n - i);
            ctrlLeft_ -= end - i;
            for (; i < end; ++i)
            {
                const float x[2] = {inL[i], inR[i]};   // read before writing (in place)
                float dl = 0.0f, dr = 0.0f, send = 0.0f;
                for (int s = 0; s < 2; ++s)
                {
                    Source& S = src_[s];
                    // Before the delay: air, pinna, back. These belong to the source's position.
                    S.air += S.airA.cur * (x[s] - S.air);
                    float y = S.air + S.notchCut.cur * S.bell.band(S.air);
                    S.backLp += backA_ * (y - S.backLp);
                    y += S.backK.cur * (y - S.backLp);
                    S.airA.step();
                    S.notchCut.step();
                    S.backK.step();
                    S.ring.push(y);

                    // The ears: Doppler, distance and the ITD in the read, then the head shadow.
                    const float a = S.ring.read(S.delay[0].cur, sinc_), b = S.ring.read(S.delay[1].cur, sinc_);
                    S.shLp[0] += head_.shadowHpCoeff() * (a - S.shLp[0]);
                    S.shLp[1] += head_.shadowHpCoeff() * (b - S.shLp[1]);
                    dl += (a + S.shade[0].cur * (a - S.shLp[0])) * S.gain[0].cur;
                    dr += (b + S.shade[1].cur * (b - S.shLp[1])) * S.gain[1].cur;
                    send += (a + b) * S.send.cur;
                    for (int e = 0; e < 2; ++e)
                    {
                        S.delay[e].step();
                        S.shade[e].step();
                        S.gain[e].step();
                    }
                    S.send.step();
                }

                float rl, rr;
                room_.process(send, rl, rr);
                float wl = dl + roomGain_.cur * rl, wr = dr + roomGain_.cur * rr;
                roomGain_.step();

                // Tone: a tilt round 900 Hz.
                toneLp_[0] += toneA_ * (wl - toneLp_[0]);
                toneLp_[1] += toneA_ * (wr - toneLp_[1]);
                wl = toneLp_[0] * toneLow_.cur + (wl - toneLp_[0]) * toneHigh_.cur;
                wr = toneLp_[1] * toneLow_.cur + (wr - toneLp_[1]) * toneHigh_.cur;
                toneLow_.step();
                toneHigh_.step();

                // The dry signal, as late as the wet's straight-ahead sound.
                dry_[0].push(x[0]);
                dry_[1].push(x[1]);
                const float d0 = dry_[0].readInt(latency_), d1 = dry_[1].readInt(latency_);
                // Two one-poles in a row: a 12 dB move of Output or Mix starts and ends without the
                // corner a single one-pole has, which a pad's top end showed as a tick.
                mix2_.setTarget(mix_.process());
                gain2_.setTarget(gain_.process());
                const float mix = mix2_.process(), gain = gain2_.process();
                // The knee is on the wet alone, before the sum: the dry is never bent, so Mix 0
                // is the input x Output, sample for sample, late by the reported latency. The
                // set's -1 dBFS rule for the sum is met by the programs' levels.
                const float g0 = d0 * gain, g1 = d1 * gain;
                const float w0 = comet::kneeClip(wl * gain), w1 = comet::kneeClip(wr * gain);
                outL[i] = g0 + (w0 - g0) * mix;
                outR[i] = g1 + (w1 - g1) * mix;
            }
        }

        // ----- per block: visualiser ----------------------------------------------------------------
        publishViz(n);
        dice_.publish(n, (float)sr_, [this](int k) { notifyHostParameterChanged(k); });
    }

private:
    // A value ramped in a straight line across one control tick.
    struct Ramp
    {
        float cur = 0.0f, inc = 0.0f;
        void to(float target, int nSamples) { inc = (target - cur) / (float)nSamples; }
        void snap(float v) { cur = v; inc = 0.0f; }
        inline void step() { cur += inc; }
    };

    // Integer-delay ring for the dry path.
    struct DryRing
    {
        float buf[64] = {};
        int w = 0;
        void prepare(int) { for (float& v : buf) v = 0.0f; w = 0; }
        inline void push(float v) { w = (w + 1) & 63; buf[w] = v; }
        inline float readInt(int d) const { return buf[(w - d) & 63]; }
    };

    struct Source
    {
        comet::Ring ring;
        comet::Bell bell;
        float air = 0.0f, backLp = 0.0f;
        Ramp airA, notchCut, backK;    // air's low pass, the pinna cut and the back shelf, ramped
        float shLp[2] = {0.0f, 0.0f};
        Ramp delay[2], shade[2], gain[2], send;
        float tau = 2.0f;          // the source's delay (Doppler and distance), samples
        float presence = 1.0f;     // the fly-by's fade, smoothed
        float cents = 0.0f;        // the Doppler shift this tick, and smoothed for the skin
        float centsViz = 0.0f;
        int colour = 0;            // the skin's tail colour: 0 white, 1 blue, 2 red
        V3 glideFrom;              // a jump's offset (azimuth, elevation, log2 distance) to glide off
        V3 pos;                    // where it was at the last tick (emission time)
    };

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Comet";
        info.vendor = "Peacock";
        info.uniqueId = MPC_FOURCC('P', 'c', 'M', 't');   // == "uid" in plugin.json
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.latencySamples = 16;   // ceil(4 + a / c x 44.1 kHz); prepare() sets it at other rates
        info.tailSamples = 0;
        return info;
    }

    // ----- the cues shared by both ears ---------------------------------------------------------
    static constexpr int kBackN = 33, kElevN = 65;
    // Behind: a high shelf, 7 dB down above 3 kHz, the darker colour the pinna gives a sound
    // from the back. It is what tells 30 degrees from 150 (the same ITD and ILD): about 4.5 dB
    // of 5..10 kHz against 300..800 Hz (tests/check.py head_behind_is_darker).
    static constexpr double kBackHz = 3000.0, kBackDb = 7.0;
    static constexpr double kNotchQ = 1.6;

    // The pinna notch for an elevation (radians): it climbs from 5.3 kHz below the ear to
    // 10.5 kHz above it, as the first pinna notch of measured heads does, and fades out towards
    // the poles, where the notch has no meaning.
    static void pinna(float el, float& hz, float& depthDb)
    {
        hz = 7500.0f * std::exp2(0.5f * el / (0.25f * comet::kPi));
        hz = comet::clampf(hz, 4000.0f, 15000.0f);
        depthDb = 10.0f * (1.0f - comet::smooth((std::fabs(el) - 1.05f) / 0.45f));
    }

    static float table(const float* t, int n, float u)
    {
        u = comet::clampf(u, 0.0f, 1.0f) * (float)(n - 1);
        int i = (int)u;
        if (i > n - 2) i = n - 2;
        return t[i] + (t[i + 1] - t[i]) * (u - (float)i);
    }

    float barLengthBeats(const mpc::Transport& t) const
    {
        if (t.timeSigNumerator > 0 && t.timeSigDenominator > 0)
            return 4.0f * (float)t.timeSigNumerator / (float)t.timeSigDenominator;
        return 4.0f;
    }

    // ----- smoothing targets, read once per block -----------------------------------------------
    struct Targets
    {
        float logDist, width, tilt, azim, elev, spread, drift, doppler, room, size, tone, phase, bin;
    } tg_{};

    void readTargets()
    {
        tg_.logDist = std::log2(comet::clampf(get(kDist), kDistMin, kDistMax));
        tg_.width = get(kWidth) * 0.01f;
        tg_.tilt = deg(get(kTilt));
        tg_.azim = deg(get(kAzim));
        tg_.elev = deg(get(kElev));
        tg_.spread = deg(get(kSpread));
        tg_.drift = get(kDrift) * 0.01f;
        tg_.doppler = get(kDoppler) * 0.01f;
        tg_.room = get(kRoom) * 0.01f;
        tg_.size = get(kSize) * 0.01f;
        tg_.tone = get(kTone) * 0.01f;
        tg_.phase = get(kPhase) / 360.0f;
        tg_.bin = getInt(kMode) == kHeadphones ? 1.0f : 0.0f;
    }

    // The one-pole coefficient for a time constant, per control tick.
    float tickCoeff(float seconds) const { return 1.0f - std::exp(-(float)kCtrl / (seconds * (float)sr_)); }

    float flybyHalfLength(float dist, float width, float doppler) const
    {
        // Far one side to far the other, but never so fast that the Doppler leaves the bound:
        // the speed 2X / cycle stays under 0.2 c / Doppler.
        const float want = dist * (1.5f + 8.5f * width);
        const float cycle = (float)(1.0 / ((inc_ > 1.0e-9 ? inc_ : 1.0e-9) * sr_));
        const float cap = 0.2f * comet::kSoundSpeed / (doppler > 0.25f ? doppler : 0.25f) * cycle * 0.5f;
        float x = want < cap ? want : cap;
        return x < 60.0f ? x : 60.0f;
    }

    float refFactor(int path, float width, float drift) const
    {
        float f = 1.0f;
        if (path == kFigure8) f = kFig8Height;
        if (path == kWander) f = std::exp2(-(0.2f + 0.8f * width) * 1.1f);
        return f * std::exp2(-0.55f * drift);
    }
    static constexpr float kFig8Height = 0.45f;   // the figure of eight crosses over the head this high

    void snapAll()
    {
        readTargets();
        sh_.logDist = tg_.logDist; sh_.width = tg_.width; sh_.tilt = tg_.tilt; sh_.azim = tg_.azim;
        sh_.elev = tg_.elev; sh_.spread = tg_.spread; sh_.drift = tg_.drift;
        doppler_ = tg_.doppler; roomAmt_ = tg_.room; size_ = tg_.size; tone_ = tg_.tone; phase_ = tg_.phase;
        bin_ = tg_.bin;
        path_ = clampIndex(getInt(kPath), kNumPaths);
        inc_ = getBool(kSync) ? 120.0 / (60.0 * 4.0 * sr_) : (double)get(kRate) / sr_;
        sh_.flyX = flybyHalfLength(sh_.dist(), sh_.width, doppler_);
        sh_.refF = refFactor(path_, sh_.width, sh_.drift);
        clock_ = 0.0;
        driftClock_ = 0.0;
        firstTick_ = true;
        ctrlLeft_ = 0;
        glideLeft_ = 0;
        for (Source& s : src_)
        {
            s.cents = s.centsViz = 0.0f;
            s.colour = 0;
            s.glideFrom = V3{};
            s.tau = base_;
            s.presence = path_ == kFlyby ? 0.0f : 1.0f;
            s.air = s.backLp = s.shLp[0] = s.shLp[1] = 0.0f;
            s.delay[0].snap(base_ + t0_);
            s.delay[1].snap(base_ + t0_);
            for (int e = 0; e < 2; ++e) { s.shade[e].snap(0.0f); s.gain[e].snap(0.0f); }
            s.send.snap(0.0f);
            s.airA.snap(1.0f);
            s.notchCut.snap(0.0f);
            s.backK.snap(0.0f);
        }
        roomGain_.snap(roomLevel(roomAmt_));
        room_.setSize(size_, kCtrl);
        toneLow_.snap(1.0f);
        toneHigh_.snap(1.0f);
        toneLp_[0] = toneLp_[1] = 0.0f;
        // One silent tick puts every ramp where the parameters say, from where the sound starts.
        snapping_ = true;
        controlTick(false, 0.0);
        snapping_ = false;
        clock_ = 0.0;
        driftClock_ = 0.0;
        firstTick_ = true;
        for (Source& s : src_)
        {
            for (int e = 0; e < 2; ++e)
            {
                s.delay[e].snap(s.delay[e].cur + s.delay[e].inc * (float)kCtrl);
                s.shade[e].snap(s.shade[e].cur + s.shade[e].inc * (float)kCtrl);
                s.gain[e].snap(s.gain[e].cur + s.gain[e].inc * (float)kCtrl);
            }
            s.send.snap(s.send.cur + s.send.inc * (float)kCtrl);
            for (Ramp* r : {&s.airA, &s.notchCut, &s.backK}) r->snap(r->cur + r->inc * (float)kCtrl);
        }
        toneLow_.snap(toneLow_.cur + toneLow_.inc * (float)kCtrl);
        toneHigh_.snap(toneHigh_.cur + toneHigh_.inc * (float)kCtrl);
        roomGain_.snap(roomGain_.cur + roomGain_.inc * (float)kCtrl);
        ctrlLeft_ = 0;
    }

    static float roomLevel(float amount) { return 0.9f * amount * std::sqrt(amount); }

    // ----- the path ------------------------------------------------------------------------------

    // Where source s is at path phase phi (cycles) and drift time td, before any glide. s is 0
    // (the input's left), 1 (its right) or -1 (the pair's centre, for the screen).
    V3 point(int path, double phi, double td, int s) const
    {
        const float D = sh_.dist(), w = sh_.width;
        V3 p;
        switch (path)
        {
            case kCircle:
            {
                const float th = comet::kTwoPi * (float)(phi - std::floor(phi));
                p = {D * std::sin(th), D * std::cos(th), 0.0f};
                break;
            }
            case kFigure8:
            {
                // A lemniscate lying left to right, crossing over the head kFig8Height x D up:
                // round the right ear, over the head, round the left ear, over the head.
                const float t = comet::kTwoPi * (float)(phi - std::floor(phi));
                const float sn = std::sin(t), cs = std::cos(t), den = 1.0f / (1.0f + sn * sn);
                const float x = D * cs * den, y = D * sn * cs * den * (0.6f + 1.4f * w);
                const float h = kFig8Height * D;
                p = {x, y, h * std::exp(-(x * x + y * y) / (h * h))};
                break;
            }
            case kSwing:
            {
                // A pendulum in front: nearest and lowest as it passes the centre, farther and
                // higher at the ends of its arc.
                const float amp = deg(20.0f + 100.0f * w);
                const float u = std::sin(comet::kTwoPi * (float)(phi - std::floor(phi)));
                p = comet::toCartesian(amp * u, deg(30.0f) * w * u * u, D * (1.0f + 0.6f * w * u * u));
                break;
            }
            case kFlyby:
            {
                const float f = (float)(phi - std::floor(phi));
                p = {sh_.flyX * (2.0f * f - 1.0f), D, 0.0f};
                break;
            }
            case kWander:
            {
                const float az = comet::kPi * (0.6f + 0.8f * w) *
                                 (comet::noise(phi, kSeedWanderAz) + 0.35f * comet::noise(2.3 * phi + 17.0, kSeedWanderAz2));
                const float el = deg(10.0f + 35.0f * w) * comet::noise(0.7 * phi + 5.0, kSeedWanderEl);
                const float d = D * std::exp2((0.2f + 0.8f * w) * comet::noise(0.8 * phi + 9.0, kSeedWanderD));
                p = comet::toCartesian(az, el, d);
                break;
            }
            default:   // Manual
                p = {0.0f, D, 0.0f};
                break;
        }

        // Tilt: rotate the path's plane about the left-right axis, front up.
        const float ct = std::cos(sh_.tilt), st = std::sin(sh_.tilt);
        p = {p.x, p.y * ct - p.z * st, p.y * st + p.z * ct};

        // Elevation, Drift, Azimuth and Spread, all as angles round the head. Azimuth is a turn
        // about the vertical, continuous everywhere. A lift in elevation is not: straight
        // overhead every azimuth is the same point, and a lift added there as an angle (the
        // Figure 8 crosses the top) would throw the source from one side of the pole to the
        // other. So the lift fades as cos(elevation): in full on the horizon (Manual at
        // Elevation 60 is at 60), nothing at the pole.
        const comet::Polar pol = comet::toPolar(p);
        const float dr = sh_.drift;
        float az = pol.az + sh_.azim + (s < 0 ? 0.0f : (s == 0 ? -0.5f : 0.5f) * sh_.spread);
        float lift = sh_.elev;
        float d = pol.d;
        if (dr > 0.0f)
        {
            az += deg(60.0f) * dr * comet::noise(td, kSeedDriftAz);
            lift += deg(20.0f) * dr * comet::noise(1.3 * td + 3.0, kSeedDriftEl);
            d *= std::exp2(0.5f * dr * comet::noise(0.9 * td + 7.0, kSeedDriftD));
        }
        const float el = comet::clampf(pol.el + lift * std::cos(pol.el), -0.5f * comet::kPi, 0.5f * comet::kPi);
        return comet::toCartesian(az, el, d);
    }

    static V3 clampDistance(V3 p)
    {
        const float d = comet::length(p);
        if (d < comet::kNearest)
        {
            if (d < 1.0e-6f) return {0.0f, comet::kNearest, 0.0f};
            return p * (comet::kNearest / d);
        }
        if (d > comet::kFarthest) return p * (comet::kFarthest / d);
        return p;
    }

    // A jump of position (a path switch, a relocation of the clock) glides in azimuth,
    // elevation and log distance, the short way round: the source swings round the head to its
    // new place rather than through it. glideFrom holds the offset still to go.
    static V3 polarOf(V3 p)
    {
        const comet::Polar q = comet::toPolar(clampDistance(p));
        return {q.az, q.el, std::log2(q.d)};
    }
    static float wrapPi(float a)
    {
        a = std::fmod(a + comet::kPi, comet::kTwoPi);
        return (a < 0.0f ? a + comet::kTwoPi : a) - comet::kPi;
    }
    V3 glided(V3 p, const Source& S) const
    {
        if (glideLeft_ <= 0) return clampDistance(p);
        const float t = 1.0f - (float)glideLeft_ / (float)glideLen_;
        const V3 off = S.glideFrom * (1.0f - comet::smooth(t));
        const V3 q = polarOf(p);
        return clampDistance(comet::toCartesian(q.x + off.x, comet::clampf(q.y + off.y, -0.5f * comet::kPi,
                                                                           0.5f * comet::kPi),
                                                std::exp2(q.z + off.z)));
    }
    V3 glideLeftOf(const Source& S) const
    {
        if (glideLeft_ <= 0) return V3{};
        const float t = 1.0f - (float)glideLeft_ / (float)glideLen_;
        return S.glideFrom * (1.0f - comet::smooth(t));
    }

    // Start a glide: wherever each source was, it moves from there to its new place.
    void startGlide(const V3 before[2], const V3 after[2])
    {
        for (int s = 0; s < 2; ++s)
        {
            const V3 a = polarOf(before[s]), b = polarOf(after[s]);
            V3 off = glideLeftOf(src_[s]) + (a - b);
            off.x = wrapPi(off.x);
            src_[s].glideFrom = off;
        }
        glideLen_ = (int)(kGlideSeconds * (float)sr_ / (float)kCtrl);
        glideLeft_ = glideLen_;
    }

    void switchPath(int path)
    {
        if (firstTick_)
        {
            path_ = path;
            return;
        }
        V3 before[2], after[2];
        for (int s = 0; s < 2; ++s)
        {
            const double phiE = clock_ + (double)phase_ - (double)src_[s].tau * inc_;
            const double tdE = driftClock_ - (double)src_[s].tau / sr_ * kDriftHz;
            before[s] = point(path_, phiE, tdE, s);
            after[s] = point(path, phiE, tdE, s);
        }
        path_ = path;
        startGlide(before, after);
    }

    // ----- one control tick ----------------------------------------------------------------------
    void controlTick(bool locked, double lockedClock)
    {
        // Smooth the controls.
        const float kFast = tickCoeff(0.08f), kMid = tickCoeff(0.12f), kSlow = tickCoeff(0.3f);
        sh_.logDist += kMid * (tg_.logDist - sh_.logDist);
        sh_.width += kMid * (tg_.width - sh_.width);
        sh_.tilt += kFast * (tg_.tilt - sh_.tilt);
        sh_.azim += kFast * (tg_.azim - sh_.azim);
        sh_.elev += kFast * (tg_.elev - sh_.elev);
        sh_.spread += kFast * (tg_.spread - sh_.spread);
        sh_.drift += kSlow * (tg_.drift - sh_.drift);
        doppler_ += kSlow * (tg_.doppler - doppler_);
        roomAmt_ += tickCoeff(0.05f) * (tg_.room - roomAmt_);
        size_ += kSlow * (tg_.size - size_);
        tone_ += tickCoeff(0.05f) * (tg_.tone - tone_);
        phase_ += tickCoeff(0.06f) * (tg_.phase - phase_);
        bin_ += tickCoeff(0.15f) * (tg_.bin - bin_);
        sh_.flyX += kMid * (flybyHalfLength(sh_.dist(), sh_.width, doppler_) - sh_.flyX);
        sh_.refF += kSlow * (refFactor(path_, sh_.width, sh_.drift) - sh_.refF);

        // The clock. Free or stopped, it runs on; locked, it is the song position over the
        // division. Any other jump (a relocation, Sync, Division) glides the sources over.
        const double expected = clock_ + (double)kCtrl * inc_;
        const double clock = locked ? lockedClock : expected;
        if (!firstTick_ && std::fabs(clock - expected) > 1.0e-4)
        {
            V3 before[2], after[2];
            for (int s = 0; s < 2; ++s)
            {
                const double tdE = driftClock_ - (double)src_[s].tau / sr_ * kDriftHz;
                before[s] = point(path_, expected + (double)phase_ - (double)src_[s].tau * inc_, tdE, s);
                after[s] = point(path_, clock + (double)phase_ - (double)src_[s].tau * inc_, tdE, s);
            }
            startGlide(before, after);
        }
        clock_ = clock;
        driftClock_ += (double)kCtrl / sr_ * kDriftHz;
        if (glideLeft_ > 0) --glideLeft_;
        firstTick_ = false;

        const float D = sh_.dist();
        const float dRef = D * sh_.refF;
        const float k = doppler_;
        const float b = bin_;
        // Each source carries half the input at Spread 0, where the two add as one. Once apart
        // (by about 40 degrees their ear delays differ enough) a correlated input's two copies
        // add in power, 3 dB less than in amplitude, while an uncorrelated input's always did:
        // the gain meets the two half way, +1.5 dB from 50 degrees on, so neither moves more
        // than 1.5 dB as Spread opens (tests/check.py spread_keeps_level).
        const float gSrc = 0.5f * std::exp2(0.25f * comet::smooth(sh_.spread / deg(50.0f)));
        const float maxStep = kMaxSlope * (float)kCtrl;
        const float samplesPerMetre = (float)sr_ / comet::kSoundSpeed;
        const float presA = tickCoeff(0.005f);

        for (int s = 0; s < 2; ++s)
        {
            Source& S = src_[s];

            // Where the source was when the sound now arriving left it. One fixed-point step from
            // last tick's delay is enough: the delay moves a few samples per tick at most.
            const double phiE = clock_ + (double)phase_ - (double)S.tau * inc_;
            const double tdE = driftClock_ - (double)S.tau / sr_ * kDriftHz;
            const V3 p = glided(point(path_, phiE, tdE, s), S);
            S.pos = p;
            const float d = comet::length(p);

            // Doppler and distance: the delay is d / c past the path's nearest point, so the
            // loudest moment is on time and only the movement costs latency.
            float tau = base_ + k * (d - dRef) * samplesPerMetre;
            tau = comet::clampf(tau, base_, maxDelay_);
            if (!snapping_) tau = comet::clampf(tau, S.tau - maxStep, S.tau + maxStep);
            S.cents = 1200.0f * std::log2(comet::clampf(1.0f - (tau - S.tau) / (float)kCtrl, 0.25f, 4.0f));
            S.tau = tau;

            // The fly-by fades in at its far start and out at its far end, where it jumps back.
            float pres = 1.0f;
            if (path_ == kFlyby)
            {
                const float f = (float)(phiE - std::floor(phiE));
                // Silent for the last and first 2 % of the cycle, so the jump back happens in
                // silence even with the smoothing's lag.
                pres = comet::smooth((f - 0.02f) / kFlybyEdge) * comet::smooth((0.98f - f) / kFlybyEdge);
            }
            S.presence = snapping_ ? pres : S.presence + presA * (pres - S.presence);

            // The head: the angle from each ear's axis, its delay, shelf and proximity.
            const float inv = 1.0f / d;
            const float lat = p.x * inv;                  // +1 on the right ear's axis
            const float cL = -lat, cR = lat;
            const float a = comet::kHeadRadius;
            const float rL = std::sqrt((p.x + a) * (p.x + a) + p.y * p.y + p.z * p.z);
            const float rR = std::sqrt((p.x - a) * (p.x - a) + p.y * p.y + p.z * p.z);
            const float proxL = comet::clampf(d / rL, 0.5f, 2.0f), proxR = comet::clampf(d / rR, 0.5f, 2.0f);

            // Height and behind: the pinna notch and the back shelf, shared by both ears.
            const float el = std::asin(comet::clampf(p.z * inv, -1.0f, 1.0f));
            float notchHz, notchDb;
            pinna(el, notchHz, notchDb);
            const float behind = comet::smooth((0.25f - p.y * inv) / 0.9f);
            const float backGain = std::pow(10.0f, -(float)kBackDb * behind / 20.0f);
            const float backPow = table(backPower_, kBackN, behind);
            const float notchPow = std::pow(table(notchPower_, kElevN, (el + 0.5f * comet::kPi) / comet::kPi), b);
            S.bell.set(notchHz, (float)kNotchQ, sr_);
            S.notchCut.to(std::pow(10.0f, -b * notchDb / 20.0f) - 1.0f, kCtrl);
            S.backK.to(backGain - 1.0f, kCtrl);

            // Air: a low pass that closes with distance.
            const float airHz = 24000.0f / (1.0f + std::pow(d / 8.0f, 1.6f));
            S.airA.to(1.0f - std::exp(-comet::kTwoPi * airHz / (float)sr_), kCtrl);

            // Distance law with a near-field limit; unity at kRefDistance.
            const float gd = std::sqrt(kRefDistance * kRefDistance + kNearField * kNearField) /
                             std::sqrt(d * d + kNearField * kNearField);

            // Gains per ear: binaural (proximity, power-normalised so a circle stays even) and
            // speakers (equal-power pan), crossfaded by Mode.
            const float powBin = proxL * proxL * head_.power(cL) + proxR * proxR * head_.power(cR);
            const float compBin = std::sqrt(2.0f / (powBin * backPow * notchPow));
            const float compSpk = 1.0f / std::sqrt(backPow);
            const float common = gSrc * gd * S.presence;
            const float gL = common * (b * proxL * compBin + (1.0f - b) * head_.panLeft(lat) * compSpk);
            const float gR = common * (b * proxR * compBin + (1.0f - b) * head_.panRight(lat) * compSpk);

            S.delay[0].to(tau + b * head_.delaySamples(cL) + (1.0f - b) * t0_, kCtrl);
            S.delay[1].to(tau + b * head_.delaySamples(cR) + (1.0f - b) * t0_, kCtrl);
            S.shade[0].to(b * (head_.alpha(cL) - 1.0f), kCtrl);
            S.shade[1].to(b * (head_.alpha(cR) - 1.0f), kCtrl);
            S.gain[0].to(gL, kCtrl);
            S.gain[1].to(gR, kCtrl);
            // The room hears the source's direct sound, falling with distance far more slowly
            // than the direct path does, so the direct-to-room ratio follows distance.
            S.send.to(0.5f * gSrc * S.presence * std::pow(gd, 0.35f), kCtrl);
        }

        roomGain_.to(roomLevel(roomAmt_), kCtrl);
        room_.setSize(size_, kCtrl);
        const float tilt = tone_ * 0.5f;                       // +-6 dB at the ends, round 900 Hz
        toneLow_.to(std::exp2(-tilt), kCtrl);
        toneHigh_.to(std::exp2(tilt), kCtrl);
    }

    // ----- the screen ----------------------------------------------------------------------------
    // Each source's place now (not at its emission time: where the path is), as a frame of its
    // quadrant's strip; the other three quadrants show nothing.
    void publishViz(int n)
    {
        const float k = 1.0f - std::exp(-(float)n / (0.08f * (float)sr_));
        float el = 0.0f, cents = 0.0f;
        for (int s = 0; s < 2; ++s)
        {
            Source& S = src_[s];
            const V3 c = glided(point(path_, clock_ + (double)phase_, driftClock_, s), S);
            const comet::Polar pol = comet::toPolar(c);
            el += 0.5f * pol.el;
            S.centsViz += k * (S.cents - S.centsViz);
            const float m = std::fabs(S.centsViz);
            if (m > kVizBlueIn) S.colour = S.centsViz > 0.0f ? 1 : 2;
            else if (m < kVizBlueOut) S.colour = 0;
            if (m > std::fabs(cents)) cents = S.centsViz;

            float az = pol.az / comet::kTwoPi;
            az -= std::floor(az);                                   // 0..1 clockwise from the front
            const int q = clampIndex((int)(az * 4.0f), 4);
            const int a = clampIndex((int)((az * 4.0f - (float)q) * (float)kVizAngles), kVizAngles);
            const float u = std::log(pol.d / kVizNear) / std::log(kVizFar / kVizNear);
            const int r = clampIndex((int)(u * (float)kVizRings), kVizRings);
            const int frame = 1 + a + kVizAngles * (r + kVizRings * S.colour);
            // At Spread 0 the two sources are one: B stays dark.
            const bool shown = s == 0 || sh_.spread > deg(2.0f);
            for (int j = 0; j < 4; ++j)
                vizQ_[4 * s + j].update(*this, (s == 0 ? kVizA : kVizB) + j,
                                        shown && j == q ? (float)frame / (float)(kVizFrames - 1) : 0.0f, n);
        }
        vizDop_.update(*this, kVizDop, comet::clampf(0.5f + cents / 400.0f, 0.0f, 1.0f), n);
        vizElev_.update(*this, kVizElev, comet::clampf(0.5f + el / comet::kPi, 0.0f, 1.0f), n);
    }

    // The factory bank and the Dice ranges (below the class).
    void program(const char* name, std::initializer_list<std::pair<int, float>> overrides)
    {
        std::vector<float> v((size_t)kNumSoundParams);
        for (int i = 0; i < kNumSoundParams; ++i) v[(size_t)i] = param(i).def;
        for (const auto& o : overrides)
            if (o.first >= 0 && o.first < kNumSoundParams) v[(size_t)o.first] = o.second;
        addProgram(name, std::move(v));
    }
    void addPrograms();
    void setupDice();

    void takeDice()
    {
        if (getNormalised(kDice) < 0.5f) return;
        setNormalised(kDice, 0.0f);
        dice_.mark(kDice);
        const int mode = clampIndex(getInt(kDiceMode), peacock::kNumDiceModes);
        dice_.roll(mode, frames_, [this](int i) { return get(i); }, [this](int i, float v) { set(i, v); });
        if (mode != peacock::kDiceMotionOnly) fixRoll();
    }
    void fixRoll();

    double sr_ = 44100.0, clock_ = 0.0, driftClock_ = 0.0, inc_ = 0.0;
    float t0_ = 11.25f, base_ = 4.75f, maxDelay_ = 1000.0f;
    int latency_ = 16;

    comet::HeadModel head_;
    comet::Sinc sinc_;
    Source src_[2];
    comet::Room room_;
    DryRing dry_[2];
    Shape sh_;
    float doppler_ = 1.0f, roomAmt_ = 0.2f, size_ = 0.4f, tone_ = 0.0f, phase_ = 0.0f, bin_ = 1.0f;
    float backPower_[kBackN] = {}, notchPower_[kElevN] = {};
    float backA_ = 0.3f, toneA_ = 0.1f, toneLp_[2] = {0.0f, 0.0f};
    Ramp roomGain_, toneLow_, toneHigh_;
    int path_ = kCircle, ctrlLeft_ = 0, glideLeft_ = 0, glideLen_ = 1;
    bool firstTick_ = true, snapping_ = false;

    Smoother mix_, gain_, mix2_, gain2_;
    peacock::Dice dice_;
    uint32_t frames_ = 0;
    peacock::VizValue vizQ_[8], vizDop_, vizElev_;
};

// What the Dice may roll and over what range (shared/peacock/dice.h).
void Comet::setupDice()
{
    using namespace peacock;
    Dice& d = dice_;
    d.reserve(kNumParams);
    d.pick(kPath, kDiceSound, {kCircle, kCircle, kCircle, kFigure8, kFigure8, kSwing, kSwing, kFlyby, kFlyby,
                               kWander, kWander});
    d.log(kDist, kDiceSound, 1.0f, 6.0f);
    d.lin(kWidth, kDiceSound, 20, 90);
    d.lin(kTilt, kDiceSound, -35, 35).rest(0, 0.4f);
    d.lin(kElev, kDiceSound, -10, 35).rest(0, 0.5f);
    d.pick(kAzim, kDiceSound, {0, 0, 0, 0, 45, -45, 90, -90, 180});
    d.lin(kSpread, kDiceSound, 20, 120).rest(0, 0.35f);
    d.lin(kRoom, kDiceSound, 5, 60);
    d.lin(kSize, kDiceSound, 10, 90);
    d.lin(kTone, kDiceSound, -40, 20).rest(0, 0.4f);
    d.lin(kDoppler, kDiceSound, 60, 160).rest(100, 0.5f);

    d.pick(kSync, kDiceMotion, {1, 1, 0});
    d.pick(kDiv, kDiceMotion, {kDiv4, kDiv2, kDivBar, kDivBar, kDivBar, kDiv2Bars, kDiv2Bars, kDiv2Bars, kDiv4Bars,
                               kDiv4Bars, kDiv8Bars});
    d.log(kRate, kDiceMotion, 0.05f, 1.2f);
    d.pick(kPhase, kDiceMotion, {0, 0, 90, 180, 270});
    d.lin(kDrift, kDiceMotion, 0, 60).rest(0, 0.4f);
}

// After a Sound or All roll: a fly-by spends most of its cycle far away, so keep it close enough
// to be heard; the level of every roll stays near Init's (tests/check.py measures it).
void Comet::fixRoll()
{
    if (getInt(kPath) == kFlyby && get(kDist) > 3.0f)
    {
        set(kDist, 1.0f + 2.0f * (get(kDist) - 1.0f) / 5.0f);
        dice_.mark(kDist);
    }
}

// The factory bank. Init first (the host selects program 0 on load), then one block per
// category; each row names only what differs from Init (Headphones, Circle, 1 bar synced, 2 m,
// Width 50, Room 20, Size 40, Doppler 100, Mix 100).
void Comet::addPrograms()
{
    program("Init", {});

    // ORBIT: circles round the head, at every height, size and speed.
    program("ORBIT Slow Halo",      {{kDiv, kDiv4Bars}, {kRoom, 25}, {kOut, 1.0f}});
    program("ORBIT Tight Ring",     {{kDiv, kDiv2}, {kDist, 1.0f}, {kRoom, 10}, {kOut, -4.5f}});
    program("ORBIT Tilted Ring",    {{kDiv, kDiv2Bars}, {kTilt, 35}, {kDist, 2.5f}, {kOut, 3.0f}});
    program("ORBIT Overhead",       {{kDiv, kDiv2Bars}, {kElev, 50}, {kDist, 1.5f}, {kOut, -2.0f}});
    program("ORBIT Twin Moons",     {{kDiv, kDiv2Bars}, {kSpread, 180}, {kOut, -1.0f}});
    program("ORBIT Wide Lap",       {{kDiv, kDiv8Bars}, {kDist, 6.0f}, {kRoom, 35}, {kSize, 60}, {kOut, 10.0f}});
    program("ORBIT Spin Cycle",     {{kDiv, kDiv8}, {kDist, 1.2f}, {kRoom, 12}, {kOut, -3.0f}});
    program("ORBIT Free Float",     {{kSync, 0}, {kRate, 0.13f}, {kDrift, 30}, {kDist, 3.0f}, {kOut, 4.0f}});

    // FLYBY: from far one side to far the other, every cycle, the pitch bending as it passes.
    program("FLYBY Passing Car",    {{kPath, kFlyby}, {kDiv, kDiv2Bars}, {kDist, 3.0f}, {kWidth, 70}, {kRoom, 15}, {kOut, 8.0f}});
    program("FLYBY Hat Jet",        {{kPath, kFlyby}, {kDist, 1.5f}, {kWidth, 60}, {kDoppler, 140}, {kOut, 0.5f}});
    program("FLYBY Low Overhead",   {{kPath, kFlyby}, {kDiv, kDiv4Bars}, {kElev, 40}, {kWidth, 80}, {kOut, 5.0f}});
    program("FLYBY Far Train",      {{kPath, kFlyby}, {kDiv, kDiv8Bars}, {kDist, 4.0f}, {kWidth, 50}, {kRoom, 40},
                                     {kSize, 70}, {kMode, kSpeakers}, {kOut, 9.0f}});
    program("FLYBY Pair Pass",      {{kPath, kFlyby}, {kDiv, kDiv2Bars}, {kSpread, 90}, {kOut, 3.0f}});
    program("FLYBY Back Pass",      {{kPath, kFlyby}, {kDiv, kDiv2Bars}, {kAzim, 180}, {kDist, 2.5f}, {kOut, 4.5f}});
    program("FLYBY Strafe",         {{kPath, kFlyby}, {kDiv, kDiv2}, {kDist, 1.0f}, {kWidth, 40}, {kDoppler, 200}, {kOut, -0.5f}});
    program("FLYBY Drift Past",     {{kPath, kFlyby}, {kSync, 0}, {kRate, 0.07f}, {kDrift, 40}, {kDist, 4.0f}, {kOut, 8.5f}});

    // SWING: a pendulum past the front (or the back, or the side).
    program("SWING Pendulum",       {{kPath, kSwing}, {kOut, 1.5f}});
    program("SWING Wide Arc",       {{kPath, kSwing}, {kDiv, kDiv2Bars}, {kWidth, 90}, {kDist, 2.5f}, {kOut, 4.5f}});
    program("SWING Metronome",      {{kPath, kSwing}, {kDiv, kDiv4}, {kWidth, 25}, {kDist, 1.5f}, {kOut, -1.5f}});
    program("SWING Behind You",     {{kPath, kSwing}, {kDiv, kDiv2Bars}, {kAzim, 180}, {kOut, 1.5f}});
    program("SWING Side Sway",      {{kPath, kSwing}, {kAzim, 90}, {kWidth, 40}, {kOut, 2.0f}});
    program("SWING Rising Arc",     {{kPath, kSwing}, {kDiv, kDiv2Bars}, {kTilt, 40}, {kElev, 20}, {kWidth, 70}, {kOut, 2.5f}});
    program("SWING Stereo Fan",     {{kPath, kSwing}, {kDiv, kDiv2Bars}, {kSpread, 120}, {kOut, 1.0f}});
    program("SWING Hammock",        {{kPath, kSwing}, {kSync, 0}, {kRate, 0.1f}, {kDrift, 25}, {kWidth, 60}, {kOut, 2.5f}});

    // WANDER: a slow random flight in three dimensions, never the same twice round.
    program("WANDER Firefly",       {{kPath, kWander}, {kDiv, kDiv4Bars}, {kWidth, 60}, {kOut, -2.0f}});
    program("WANDER Moth Lamp",     {{kPath, kWander}, {kWidth, 40}, {kDist, 1.0f}, {kOut, -6.0f}});
    program("WANDER Lost Signal",   {{kPath, kWander}, {kDiv, kDiv8Bars}, {kWidth, 90}, {kDist, 5.0f}, {kRoom, 40},
                                     {kDrift, 30}, {kOut, 4.0f}});
    program("WANDER Ghost Room",    {{kPath, kWander}, {kDiv, kDiv2Bars}, {kRoom, 55}, {kSize, 70}, {kDist, 3.0f}, {kOut, 1.0f}});
    program("WANDER Pollen",        {{kPath, kWander}, {kDiv, kDiv4Bars}, {kSpread, 140}, {kWidth, 70}, {kOut, -3.5f}});
    program("WANDER Unsteady",      {{kPath, kWander}, {kSync, 0}, {kRate, 0.3f}, {kDrift, 60}, {kOut, -3.5f}});
    program("WANDER High Drift",    {{kPath, kWander}, {kDiv, kDiv4Bars}, {kElev, 45}, {kOut, -2.0f}});
    program("WANDER Slow Tide",     {{kPath, kWander}, {kDiv, kDiv16Bars}, {kWidth, 100}, {kDist, 2.5f}, {kOut, 0.5f}});

    // NEAR: inside arm's reach, where the head's shadow is strongest.
    program("NEAR Whisper Left",    {{kPath, kManual}, {kAzim, -80}, {kDist, 0.5f}, {kRoom, 5}, {kOut, -6.5f}});
    program("NEAR Ear Circle",      {{kDiv, kDiv2Bars}, {kDist, 0.6f}, {kRoom, 5}, {kOut, -7.5f}});
    program("NEAR Over Shoulder",   {{kPath, kManual}, {kAzim, 135}, {kElev, 15}, {kDist, 0.7f}, {kOut, -7.0f}});
    program("NEAR Fly in Ear",      {{kPath, kWander}, {kDist, 0.5f}, {kWidth, 30}, {kOut, -9.0f}});
    program("NEAR Headband",        {{kPath, kFigure8}, {kDist, 0.8f}, {kOut, -7.0f}});
    program("NEAR Close Swing",     {{kPath, kSwing}, {kDiv, kDiv2}, {kDist, 0.6f}, {kWidth, 60}, {kOut, -6.5f}});
    program("NEAR Breath Front",    {{kPath, kManual}, {kDist, 0.5f}, {kDrift, 20}, {kRoom, 0}, {kOut, -9.5f}});
    program("NEAR Crown Hum",       {{kDiv, kDiv4Bars}, {kElev, 60}, {kDist, 0.6f}, {kOut, -8.5f}});

    // FAR: across the field, in the air and the room.
    program("FAR Distant Orbit",    {{kDiv, kDiv8Bars}, {kDist, 8.0f}, {kRoom, 45}, {kSize, 70}, {kOut, 12.0f}});
    program("FAR Over the Hill",    {{kPath, kManual}, {kAzim, 30}, {kDist, 10.0f}, {kRoom, 50}, {kSize, 80}, {kOut, 12.0f}});
    program("FAR Thunderhead",      {{kPath, kWander}, {kDiv, kDiv16Bars}, {kDist, 10.0f}, {kWidth, 80}, {kRoom, 60},
                                     {kSize, 90}, {kOut, 9.0f}});
    program("FAR Night Train",      {{kPath, kFlyby}, {kDiv, kDiv8Bars}, {kDist, 4.0f}, {kWidth, 40}, {kRoom, 45}, {kOut, 9.0f}});
    program("FAR Behind the Hill",  {{kPath, kManual}, {kAzim, 180}, {kDist, 10.0f}, {kRoom, 50}, {kOut, 11.0f}});
    program("FAR Radio Tower",      {{kPath, kManual}, {kAzim, -60}, {kElev, 20}, {kDist, 10.0f}, {kTone, -40},
                                     {kRoom, 45}, {kOut, 12.0f}});
    program("FAR Wide Figure",      {{kPath, kFigure8}, {kDiv, kDiv8Bars}, {kDist, 8.0f}, {kWidth, 80}, {kRoom, 40}, {kOut, 7.5f}});
    program("FAR Echo Valley",      {{kDiv, kDiv16Bars}, {kDist, 10.0f}, {kRoom, 70}, {kSize, 100}, {kOut, 11.0f}});

    // ROOM: the same flights in rooms from a booth to a cathedral.
    program("ROOM Small Studio",    {{kRoom, 45}, {kSize, 20}});
    program("ROOM Hall Orbit",      {{kDiv, kDiv4Bars}, {kRoom, 60}, {kSize, 75}, {kDist, 4.0f}, {kMode, kSpeakers}, {kOut, 5.0f}});
    program("ROOM Tiled Bath",      {{kPath, kSwing}, {kRoom, 55}, {kSize, 30}, {kTone, 20}, {kOut, 1.5f}});
    program("ROOM Cathedral",       {{kPath, kWander}, {kDiv, kDiv8Bars}, {kRoom, 85}, {kSize, 100}, {kDist, 6.0f}, {kOut, 4.0f}});
    program("ROOM Dead Booth",      {{kPath, kManual}, {kRoom, 0}, {kDist, 1.0f}, {kAzim, 30}, {kOut, -4.5f}});
    program("ROOM Warehouse",       {{kPath, kFlyby}, {kDiv, kDiv4Bars}, {kRoom, 70}, {kSize, 85}, {kDist, 4.0f}, {kOut, 6.5f}});
    program("ROOM Car Park",        {{kPath, kFigure8}, {kRoom, 60}, {kSize, 60}, {kTone, -20}, {kOut, -3.0f}});
    program("ROOM Dark Chamber",    {{kDiv, kDiv8Bars}, {kRoom, 65}, {kSize, 80}, {kTone, -50}, {kOut, -1.0f}});

    // FX: movement as an instrument: wobbles, sirens, a rotary, unsteady flight.
    program("FX Pitch Wobble",      {{kPath, kSwing}, {kDiv, kDiv8}, {kWidth, 100}, {kDist, 1.0f}, {kDoppler, 200}, {kOut, -2.5f}});
    program("FX Doppler Siren",     {{kPath, kFlyby}, {kDiv, kDiv4}, {kDist, 1.0f}, {kWidth, 100}, {kDoppler, 200}, {kOut, 0.5f}});
    program("FX Rotary",            {{kPath, kFigure8}, {kSync, 0}, {kRate, 5.5f}, {kDist, 1.0f}, {kWidth, 30},
                                     {kDoppler, 120}, {kMode, kSpeakers}, {kRoom, 10}, {kOut, -8.5f}});
    program("FX Drunk Bee",         {{kPath, kWander}, {kDiv, kDiv4}, {kDrift, 80}, {kDist, 0.7f}, {kDoppler, 150}, {kOut, -7.5f}});
    program("FX Glitch Swarm",      {{kPath, kWander}, {kDiv, kDiv8}, {kSpread, 180}, {kDrift, 100}, {kWidth, 100}, {kOut, -1.5f}});
    program("FX Seasick",           {{kPath, kSwing}, {kSync, 0}, {kRate, 0.6f}, {kTilt, 60}, {kDrift, 70},
                                     {kDoppler, 180}, {kWidth, 80}, {kOut, 2.0f}});
    program("FX Haunted Half",      {{kPath, kWander}, {kMix, 50}, {kRoom, 50}, {kDist, 3.0f}, {kDrift, 50}, {kOut, 1.5f}});
    program("FX Speaker Spin",      {{kDiv, kDiv4}, {kSpread, 180}, {kMode, kSpeakers}, {kOut, -0.5f}});
}

MPC_PLUGIN_ENTRY(Comet)
