// peacock/voices.h - which voice plays a new note, and which one gives way when none is free.
//
// SPDX-License-Identifier: MIT
//
// The SDK's VoiceAllocator always plays the newest note: with every voice busy it takes the
// oldest released voice, then the oldest held one. Recording a chord and overdubbing a line
// over it, the line then cuts the chord. Voices<N> lets the player choose (the Steal
// parameter), and protects held keys by default.
//
// A new note takes, in this order:
//   1. (Poly 2 only) the voice already playing this key, retriggered: a repeated key never
//      stacks voices;
//   2. a free voice, while fewer than `limit` voices sound (limit is a CPU guard's cap, or N);
//   3. a voice that gives way: the quietest released voice (key up, no pedal), then the
//      quietest one the sustain pedal holds, then, among the held keys, the one Steal names:
//        Released   none: the new note does not sound (the default)
//        Oldest     the key pressed first
//        Newest     the key pressed last (a held chord stays, the line replaces its own notes)
//        Quietest   the softest
//        Lowest     the lowest key (the top line stays)
//        Highest    the highest key (the bass stays)
// When the voice that gives way is busy and a free one exists (the cap is below N), the new
// note starts in the free voice and Pick.cut names the one to fade out; otherwise the new
// note takes the voice itself (Pick.stolen).
//
//   peacock::Voices<8> alloc;
//   Pick p = alloc.noteOn(note, steal, poly2, cap, [&](int v) { return voices[v].env.level(); });
//   if (p.cut >= 0) fadeOut(p.cut);                 // call voiceFinished(p.cut) when silent
//   if (p.voice >= 0) start(p.voice, note, p.stolen);
//   int v = alloc.noteOff(note);  if (v >= 0) release(v);
//   alloc.setSustain(down, release);  alloc.allNotesOff(release);  alloc.voiceFinished(v);

#ifndef PEACOCK_VOICES_H
#define PEACOCK_VOICES_H

#include <cstdint>
#include <string>
#include <vector>

namespace peacock {

enum Steal { kStealReleased = 0, kStealOldest, kStealNewest, kStealQuietest, kStealLowest, kStealHighest, kNumSteal };

inline std::vector<std::string> stealLabels()
{
    return {"Released", "Oldest", "Newest", "Quietest", "Lowest", "Highest"};
}

template <int N>
class Voices
{
public:
    static constexpr int kNumVoices = N;

    struct Slot
    {
        int note = -1;
        bool active = false;      // sounding: held, sustained, releasing or fading out
        bool held = false;        // key down
        bool sustained = false;   // key up, the pedal holds it
        bool cut = false;         // fading out after giving way: owns no key
        uint32_t order = 0;       // note-on count, for oldest and newest
    };

    struct Pick
    {
        int voice = -1;           // the voice to start, or -1: the note does not sound
        int cut = -1;             // a voice to fade out quickly, or -1
        bool stolen = false;      // `voice` was still sounding
    };

    void reset()
    {
        for (Slot& s : slots_) s = Slot();
        counter_ = 0;
        sustain_ = false;
    }

    template <typename Level>
    Pick noteOn(int note, int steal, bool poly2, int limit, Level level)
    {
        Pick p;
        if (limit < 1) limit = 1;
        if (limit > N) limit = N;
        if (poly2)
            for (int i = 0; i < N; ++i)
                if (slots_[i].active && !slots_[i].cut && slots_[i].note == note) { p.voice = i; p.stolen = true; break; }
        if (p.voice < 0)
        {
            // count: voices that still own a key or a tail; a voice fading out after giving
            // way is not one of them, and is taken before any of them when no voice is free.
            int free = -1, fading = -1, count = 0;
            for (int i = 0; i < N; ++i)
            {
                if (!slots_[i].active) { if (free < 0) free = i; }
                else if (slots_[i].cut) { if (fading < 0) fading = i; }
                else ++count;
            }
            if (count < limit && free >= 0) p.voice = free;
            else if (count < limit && fading >= 0) { p.voice = fading; p.stolen = true; }
            else
            {
                const int v = victim(steal, -1, level);
                if (v < 0) return p;
                if (free >= 0) { p.voice = free; p.cut = v; markCut(v); }
                else { p.voice = v; p.stolen = true; }
            }
        }
        Slot& s = slots_[p.voice];
        s.note = note;
        s.active = true;
        s.held = true;
        s.sustained = false;
        s.cut = false;
        s.order = ++counter_;
        return p;
    }

    // While more than `limit` voices sound (the cap fell), the next one to fade out, never `keep`;
    // -1 when none may go. The caller fades it and calls voiceFinished() when it is silent.
    template <typename Level>
    int over(int limit, int steal, int keep, Level level)
    {
        int count = 0;
        for (const Slot& s : slots_) count += s.active && !s.cut ? 1 : 0;
        if (count <= limit) return -1;
        const int v = victim(steal, keep, level);
        if (v >= 0) markCut(v);
        return v;
    }

    // The voice to release, or -1 (unknown key, or the pedal is down: it is marked sustained).
    int noteOff(int note)
    {
        int best = -1;
        for (int i = 0; i < N; ++i)
            if (slots_[i].active && slots_[i].held && slots_[i].note == note)
                if (best < 0 || slots_[i].order < slots_[best].order) best = i;
        if (best < 0) return -1;
        slots_[best].held = false;
        if (sustain_) { slots_[best].sustained = true; return -1; }
        return best;
    }

    template <typename F>
    void setSustain(bool down, F onRelease)
    {
        sustain_ = down;
        if (down) return;
        for (int i = 0; i < N; ++i)
            if (slots_[i].active && slots_[i].sustained) { slots_[i].sustained = false; onRelease(i); }
    }
    bool sustain() const { return sustain_; }

    template <typename F>
    void allNotesOff(F onRelease)
    {
        for (int i = 0; i < N; ++i)
            if (slots_[i].active && (slots_[i].held || slots_[i].sustained))
            {
                slots_[i].held = false;
                slots_[i].sustained = false;
                onRelease(i);
            }
    }

    void voiceFinished(int v) { if (v >= 0 && v < N) slots_[v] = Slot(); }

    const Slot& slot(int v) const { return slots_[v]; }
    bool isActive(int v) const { return slots_[v].active; }
    int numActive() const { int n = 0; for (const Slot& s : slots_) n += s.active ? 1 : 0; return n; }

private:
    void markCut(int v)
    {
        slots_[v].cut = true;
        slots_[v].held = false;
        slots_[v].sustained = false;
    }

    // Released voices first (quietest, then oldest), then pedal-held ones, then held keys by Steal.
    template <typename Level>
    int victim(int steal, int keep, Level level) const
    {
        for (int pass = 0; pass < 2; ++pass)
        {
            int best = -1;
            float bestLevel = 0.0f;
            for (int i = 0; i < N; ++i)
            {
                const Slot& s = slots_[i];
                if (!s.active || s.cut || i == keep || s.held) continue;
                if (s.sustained != (pass == 1)) continue;
                const float l = level(i);
                if (best < 0 || l < bestLevel || (l == bestLevel && s.order < slots_[best].order)) { best = i; bestLevel = l; }
            }
            if (best >= 0) return best;
        }
        if (steal <= kStealReleased || steal >= kNumSteal) return -1;
        int best = -1;
        float bestKey = 0.0f;
        for (int i = 0; i < N; ++i)
        {
            const Slot& s = slots_[i];
            if (!s.active || s.cut || i == keep) continue;
            float key = 0.0f;   // smaller gives way first
            switch (steal)
            {
                case kStealOldest:   key = (float)s.order; break;
                case kStealNewest:   key = -(float)s.order; break;
                case kStealQuietest: key = level(i); break;
                case kStealLowest:   key = (float)s.note; break;
                default:             key = -(float)s.note; break;
            }
            if (best < 0 || key < bestKey || (key == bestKey && s.order < slots_[best].order)) { best = i; bestKey = key; }
        }
        return best;
    }

    Slot slots_[N];
    uint32_t counter_ = 0;
    bool sustain_ = false;
};

} // namespace peacock

#endif // PEACOCK_VOICES_H
