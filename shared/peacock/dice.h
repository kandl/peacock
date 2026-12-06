// peacock/dice.h - the Dice button: a random patch drawn from ranges a sound designer chose.
//
// SPDX-License-Identifier: MIT
//
// A plugin lists, in its constructor, which parameters a roll may touch and over what range:
// never everything a knob can reach, only what a patch would plausibly use (a reverb's decay up
// to 12 s, a resonance under self-oscillation, a pitch modulation of a few semitones). Output,
// Mix, Freeze, the voice mode and the dice's own controls are never in the list, so a roll can
// change the sound but not its level or how the plugin is played.
//
// Every rule belongs to a group: Sound (what the patch is) or Motion (what moves it: LFOs,
// envelopes that only modulate, the matrix). Dice Mode picks what a press rolls:
//   All     every rule
//   Sound   the Sound rules; the modulation stays
//   Motion  the Motion rules; the sound stays
//   Nudge   every rule, a small step from where it is (a tenth of its range either way, a choice
//           changes one time in five): a variation, not a new patch
//
//   peacock::Dice dice;                                      // a member
//   ctor:     dice.log(kCutoff, peacock::kDiceSound, 200, 12000);
//             dice.lin(kLfoAmt, peacock::kDiceMotion, -60, 60).rest(0.0f, 0.5f);   // 0 half the time
//             dice.pick(kTable, peacock::kDiceSound, {0, 1, 2, 5});
//   process:  if (getNormalised(kDice) >= 0.5f) { setNormalised(kDice, 0); dice.roll(mode, seed, get, set); }
//             dice.publish(numFrames, sampleRate, notify);   // tells the host, a few values per tick
//
// get(i) and set(i, plain) are the plugin's own parameter accessors; set marks the value for
// the host, and publish() reports at most kPerTick values every 1/30 s, so a roll of a hundred
// parameters reaches the screen within half a second without a burst of automation. Rolling
// happens on the audio thread and allocates nothing.

#ifndef PEACOCK_DICE_H
#define PEACOCK_DICE_H

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace peacock {

enum DiceGroup { kDiceSound = 1, kDiceMotion = 2 };
enum DiceMode { kDiceAll = 0, kDiceSoundOnly, kDiceMotionOnly, kDiceNudge, kNumDiceModes };

inline std::vector<std::string> diceModeLabels() { return {"All", "Sound", "Motion", "Nudge"}; }

class Dice
{
public:
    static constexpr int kMaxPicks = 24;
    static constexpr int kPerTick = 12;

    // A uniform draw in plain units.
    Dice& lin(int param, int group, float lo, float hi) { return add(param, group, kLin, lo, hi); }
    // A draw even in log space (lo, hi > 0): as likely 100..200 Hz as 1..2 kHz.
    Dice& log(int param, int group, float lo, float hi) { return add(param, group, kLog, lo, hi); }
    // One of these plain values (a choice index, a step count, On/Off as 1/0); repeat one to
    // weight it.
    Dice& pick(int param, int group, std::initializer_list<float> values)
    {
        add(param, group, kPick, 0.0f, 0.0f);
        Rule& r = rules_.back();
        for (float v : values)
            if (r.numPicks < kMaxPicks) r.picks[r.numPicks++] = v;
        return *this;
    }
    // The last rule gives `value` instead of a draw with probability `chance` (an amount left
    // at 0, an oscillator left silent).
    Dice& rest(float value, float chance)
    {
        if (!rules_.empty()) { rules_.back().restValue = value; rules_.back().restChance = chance; }
        return *this;
    }

    // Draws the parameters `mode` names. seed varies the roll (the plugin passes something that
    // differs from press to press, such as its running sample count).
    template <typename Get, typename Set>
    void roll(int mode, uint32_t seed, Get get, Set set)
    {
        rng_ ^= seed * 0x9E3779B9u + 0x7F4A7C15u;
        if (rng_ == 0) rng_ = 1u;
        for (const Rule& r : rules_)
        {
            if (mode == kDiceSoundOnly && r.group != kDiceSound) continue;
            if (mode == kDiceMotionOnly && r.group != kDiceMotion) continue;
            const float v = mode == kDiceNudge ? nudge(r, get(r.param)) : draw(r);
            set(r.param, v);
            mark(r.param);
        }
    }

    // Marks a parameter the plugin set itself (a fix-up after a roll, the dice button going back
    // to Off) for the host.
    void mark(int param)
    {
        if (param < 0) return;
        if ((size_t)param >= pending_.size()) pending_.resize((size_t)param + 1, false);   // ctor-time sizes only
        pending_[(size_t)param] = true;
        any_ = true;
    }
    // Call once in the constructor with the parameter count, so mark() never allocates later.
    void reserve(int numParams) { pending_.assign((size_t)numParams, false); }

    template <typename Notify>
    void publish(int numFrames, float sampleRate, Notify notify)
    {
        if (!any_) return;
        tick_ -= numFrames;
        if (tick_ > 0) return;
        tick_ = (int)(sampleRate / 30.0f);
        int budget = kPerTick;
        bool left = false;
        for (size_t i = 0; i < pending_.size(); ++i)
        {
            if (!pending_[i]) continue;
            if (budget == 0) { left = true; break; }
            pending_[i] = false;
            notify((int)i);
            --budget;
        }
        any_ = left;
    }

    float random01()
    {
        rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
        return (float)(rng_ >> 8) * (1.0f / 16777216.0f);
    }

private:
    enum Curve { kLin = 0, kLog, kPick };
    struct Rule
    {
        int param = 0, group = kDiceSound, curve = kLin;
        float lo = 0.0f, hi = 1.0f;
        float picks[kMaxPicks] = {};
        int numPicks = 0;
        float restValue = 0.0f, restChance = 0.0f;
    };

    Dice& add(int param, int group, int curve, float lo, float hi)
    {
        Rule r;
        r.param = param;
        r.group = group;
        r.curve = curve;
        r.lo = lo;
        r.hi = hi;
        rules_.push_back(r);
        return *this;
    }

    float fromUnit(const Rule& r, float u) const
    {
        if (r.curve == kLog) return r.lo * std::pow(r.hi / r.lo, u);
        return r.lo + u * (r.hi - r.lo);
    }
    // Where v sits in the rule's range, 0..1 inside it, below 0 or above 1 outside.
    float unitOf(const Rule& r, float v) const
    {
        return r.curve == kLog ? std::log(std::fmax(v, r.lo * 1.0e-3f) / r.lo) / std::log(r.hi / r.lo)
                               : (v - r.lo) / (r.hi - r.lo);
    }

    float draw(const Rule& r)
    {
        if (r.restChance > 0.0f && random01() < r.restChance) return r.restValue;
        if (r.curve == kPick)
        {
            if (r.numPicks == 0) return 0.0f;
            int k = (int)(random01() * (float)r.numPicks);
            return r.picks[k < r.numPicks ? k : r.numPicks - 1];
        }
        return fromUnit(r, random01());
    }

    // A small step from where the value is. A value at rest wakes next to the rest value (a
    // bipolar amount resting at 0 wakes near 0, not at the range's low end). A value outside the
    // rule's range (a program can go further than a roll would) may step back towards the range
    // but never jumps into it.
    float nudge(const Rule& r, float now)
    {
        if (r.curve == kPick) return random01() < 0.2f ? draw(r) : now;
        if (r.restChance > 0.0f && now == r.restValue)
        {
            if (random01() >= 0.15f) return now;
            const float ur = clamp01(unitOf(r, r.restValue));
            const float step = 0.1f * random01();
            const float u = ur <= 0.05f ? ur + step : (ur >= 0.95f ? ur - step : (random01() < 0.5f ? ur - step : ur + step));
            return fromUnit(r, clamp01(u));
        }
        const float u0 = unitOf(r, now);
        const float u = u0 + 0.2f * (random01() - 0.5f);
        const float lo = u0 < 0.0f ? u0 : 0.0f, hi = u0 > 1.0f ? u0 : 1.0f;
        return fromUnit(r, u < lo ? lo : (u > hi ? hi : u));
    }
    static float clamp01(float u) { return u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u); }

    std::vector<Rule> rules_;
    std::vector<bool> pending_;
    bool any_ = false;
    int tick_ = 0;
    uint32_t rng_ = 0x2545F491u;
};

} // namespace peacock

#endif // PEACOCK_DICE_H
