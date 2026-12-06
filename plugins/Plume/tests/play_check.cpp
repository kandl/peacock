// play_check.cpp - render test of Plume's sample region, loop and voice stealing on the native
// build (host.h), measured from the audio and the Viz Pos playhead the skin draws.
//
//   .venv/bin/python -I plugins/Plume/tests/play_check.py     (builds this, then runs it)
//   play_check <plume.dylib> <scratch folder>
//
// Writes test WAVs, loads them with the browser, then checks:
//   region  grains read only between Start and End, with End below Start too
//   loop    the playhead runs from Start into the loop and stays in it, forwards and backwards,
//           with Loop End below Loop Start, a loop of zero length and a loop outside the region
//   moves   turning all five region knobs every block under a chord: no click, no NaN
//   lengths a 0.1 s, a 4 s and a 60 s file and a factory source keep the playhead in the loop
//   steal   a held 4-note chord plus 8 held notes in every Steal mode: which notes are cut
// One line per check; exit code 1 if any check failed.

#include "host.h"

#include <algorithm>
#include <random>

namespace {

// tones.wav: four 1 s quarters, then 0.25 s that the loader crossfades into the start.
const double kTone[4] = {330.0, 440.0, 550.0, 660.0};
// Viz Pos is republished only when it moves 1/512 or more (peacock::VizValue).
constexpr float kVizTol = 0.003f;

double noteHz(int note) { return 440.0 * std::pow(2.0, (note - 60) / 12.0); }   // a440.wav, root 60

// Power within 12 Hz of each frequency over seconds [a, b) after sample t0 (L + R, Hann window).
std::vector<double> bands(const Plug& p, size_t t0, double a, double b, const std::vector<double>& hz)
{
    const size_t from = t0 + (size_t)(a * kSr), n = (size_t)((b - a) * kSr);
    std::vector<double> x(n);
    for (size_t i = 0; i < n; ++i)
        x[i] = (p.L[from + i] + p.R[from + i]) * (0.5 - 0.5 * std::cos(2.0 * kPi * (double)i / (double)n));
    std::vector<double> out;
    for (double centre : hz)
    {
        double sum = 0.0;
        for (double f = centre - 12.0; f <= centre + 12.0; f += 1.0)
        {
            const double c = 2.0 * std::cos(2.0 * kPi * f / kSr);
            double s1 = 0.0, s2 = 0.0;
            for (double v : x) { const double s = v + c * s1 - s2; s2 = s1; s1 = s; }
            sum += s1 * s1 + s2 * s2 - c * s1 * s2;
        }
        out.push_back(sum);
    }
    return out;
}

// Each tone's share of the four tone bands' power.
std::vector<double> toneShares(const Plug& p, size_t t0, double a, double b)
{
    std::vector<double> s = bands(p, t0, a, b, {kTone[0], kTone[1], kTone[2], kTone[3]});
    double all = 0.0;
    for (double v : s) all += v;
    for (double& v : s) v /= all + 1e-30;
    return s;
}

std::string sharesText(const std::vector<double>& s)
{
    char buf[96];
    std::snprintf(buf, sizeof(buf), "330 %.3f  440 %.3f  550 %.3f  660 %.3f", s[0], s[1], s[2], s[3]);
    return buf;
}

// Normalised value for a plain one, per parameter range (DESIGN.md).
float norm(const char* name, float v)
{
    const std::string n = name;
    if (n == "Scan") return (v + 200.0f) / 400.0f;
    if (n == "LFO>Pos") return (v + 100.0f) / 200.0f;
    if (n == "Spray") return std::pow(v / 2000.0f, 0.4f);
    if (n == "Pitch Rnd") return std::pow(v / 1200.0f, 0.35f);
    if (n == "Size") return std::log(v / 10.0f) / std::log(100.0f);
    if (n == "Density") return std::log(v) / std::log(120.0f);
    if (n == "Attack") return std::log(v) / std::log(10000.0f);
    if (n == "Release") return std::log(v / 5.0f) / std::log(4000.0f);
    if (n == "LFO Rate") return std::log(v / 0.02f) / std::log(1000.0f);
    if (n == "Steal") return v / 5.0f;
    return v / 100.0f;   // the 0..100 % parameters
}

struct Session
{
    Plug& p;
    void set(const char* name, float plain) { p.set(p.param(name), norm(name, plain)); }
    float viz() { return p.get(p.param("Viz Pos")); }

    // Clean measuring conditions: one pitch per grain, no scatter, full region, Released.
    void baseline()
    {
        for (auto [n, v] : std::initializer_list<std::pair<const char*, float>>{
                 {"Position", 0}, {"Scan", 0}, {"Spray", 0}, {"Size", 120}, {"Density", 40}, {"Pitch Rnd", 0},
                 {"Shift Amt", 0}, {"Reverse", 0}, {"Vel Sens", 0}, {"Attack", 1}, {"Sustain", 100}, {"Release", 5},
                 {"LFO>Pos", 0}, {"Start", 0}, {"End", 100}, {"Loop Start", 0}, {"Loop End", 100}, {"Steal", 0}})
            set(n, v);
        settle();
    }
    void settle() { p.render(0.3); }   // the region knobs glide 30 ms
    // Note 60 on for `seconds`, tracking Viz Pos from `trackFrom` s: returns the note's first sample.
    size_t play(double seconds, double trackFrom, float* vizLo, float* vizHi)
    {
        const size_t t0 = p.L.size();
        p.note(60, true);
        *vizLo = 1.0f;
        *vizHi = 0.0f;
        for (int b = (int)(seconds * kSr / kBlock); b > 0; --b)
        {
            p.block();
            if ((double)(p.L.size() - t0) / kSr >= trackFrom)
            {
                *vizLo = std::min(*vizLo, viz());
                *vizHi = std::max(*vizHi, viz());
            }
        }
        return t0;
    }
    void stop()
    {
        p.note(60, false);
        p.render(0.3);
    }
};

void regionChecks(Session& s)
{
    std::printf("== region: grains read only between Start and End\n");
    float lo, hi;
    // Everything that scatters grains, at its widest: scan, spray, long reversed grains, LFO>Pos.
    auto wild = [&](float start, float end) {
        s.baseline();
        s.set("Start", start);
        s.set("End", end);
        s.set("Position", 50);
        s.set("Scan", 200);
        s.set("Spray", 2000);
        s.set("Size", 1000);
        s.set("Reverse", 50);
        s.set("LFO>Pos", 100);
        s.set("LFO Rate", 3);
        s.settle();
        const size_t t0 = s.play(3.0, 0.1, &lo, &hi);
        s.stop();
        return toneShares(s.p, t0, 1.0, 3.0);
    };
    const std::vector<double> whole = wild(0, 100);
    check(whole[1] < 0.6, "control, Start 0 End 100: the scatter reaches every quarter (%s)", sharesText(whole).c_str());
    const std::vector<double> second = wild(25, 50);
    check(second[1] > 0.99, "Start 25 End 50, Scan 200, Spray 2 s, 1 s grains half reversed, LFO>Pos 100: only 440 Hz (%s)",
          sharesText(second).c_str());
    check(lo >= 0.25f - kVizTol && hi <= 0.50f + kVizTol, "  and Viz Pos stays in 0.25..0.50 (%.3f..%.3f)", lo, hi);
    const std::vector<double> swapped = wild(50, 25);
    check(swapped[1] > 0.99, "Start 50 End 25 is the same region: only 440 Hz (%s)", sharesText(swapped).c_str());
    check(lo >= 0.25f - kVizTol && hi <= 0.50f + kVizTol, "  and Viz Pos stays in 0.25..0.50 (%.3f..%.3f)", lo, hi);

    // A region far shorter than a grain: grains are shortened to fit, the note still sounds.
    s.baseline();
    s.set("Start", 40);
    s.set("End", 40);
    s.set("Size", 1000);
    s.set("Scan", 100);
    s.settle();
    const size_t t0 = s.play(1.5, 0.1, &lo, &hi);
    s.stop();
    const double db = rmsDb(s.p, t0 + (size_t)(0.5 * kSr), t0 + (size_t)(1.5 * kSr));
    check(db > -40.0 && nonFinite(s.p, t0) == 0, "Start = End = 40 %% (256 samples) with 1 s grains: %.1f dB RMS, finite", db);
    check(lo >= 0.40f - kVizTol && hi <= 0.4015f + kVizTol, "  and Viz Pos stays at 0.40 (%.4f..%.4f)", lo, hi);
}

void loopChecks(Session& s)
{
    std::printf("== loop: the playhead runs from Start into the loop and stays there\n");
    float lo, hi;
    struct Case
    {
        const char* what;
        float start, end, loopStart, loopEnd, position, scan;
        int firstTone, lastTone;     // the quarter heard in the first 0.35 s and from 4.5 s on
        float vizLo, vizHi;          // Viz Pos from 4.5 s on
    };
    const Case cases[] = {
        {"forward, loop 75..100 from Start 0", 0, 100, 75, 100, 0, 100, 0, 3, 0.75f, 1.0f},
        {"backward, loop 0..25 from Position 99", 0, 100, 0, 25, 99, -100, 3, 0, 0.0f, 0.25f},
        {"Loop End below Loop Start (100, 75) swaps them", 0, 100, 100, 75, 0, 100, 0, 3, 0.75f, 1.0f},
        {"a loop of zero length at 60 holds the playhead there", 0, 100, 60, 60, 0, 100, 0, 2, 0.6f, 0.6f},
        {"loop 70..90 outside region 25..50 holds it at End", 25, 50, 70, 90, 0, 100, 1, 1, 0.5f, 0.5f},
        {"loop 10..20, region 0..50, from 40 runs on to End, then loops", 0, 50, 10, 20, 80, 100, 1, 0, 0.1f, 0.2f},
    };
    for (const Case& c : cases)
    {
        s.baseline();
        s.set("Start", c.start);
        s.set("End", c.end);
        s.set("Loop Start", c.loopStart);
        s.set("Loop End", c.loopEnd);
        s.set("Position", c.position);
        s.set("Scan", c.scan);
        s.set("Size", 40);   // grains started near Loop End read on past it: keep that short
        s.settle();
        const size_t t0 = s.play(6.5, 4.5, &lo, &hi);
        s.stop();
        const std::vector<double> first = toneShares(s.p, t0, 0.05, 0.35), last = toneShares(s.p, t0, 4.5, 6.5);
        check(first[(size_t)c.firstTone] > 0.9 && last[(size_t)c.lastTone] > 0.95 && lo >= c.vizLo - kVizTol && hi <= c.vizHi + kVizTol,
              "%s: first 0.35 s %.0f Hz (%.3f), from 4.5 s %.0f Hz (%.3f), Viz Pos %.3f..%.3f", c.what, kTone[c.firstTone],
              first[(size_t)c.firstTone], kTone[c.lastTone], last[(size_t)c.lastTone], lo, hi);
    }
}

void moveChecks(Session& s)
{
    std::printf("== moves: turning the region knobs under a chord\n");
    Plug& p = s.p;
    const int chord[3] = {55, 60, 64};
    // Steady reference: the same chord scanning every quarter with the region left alone.
    s.baseline();
    s.set("Scan", 100);
    s.set("Spray", 80);
    s.set("Release", 300);
    for (int n : chord) p.note(n, true);
    p.render(0.5);
    const size_t steadyFrom = p.L.size();
    p.render(4.0);
    const double steady = maxD2(p, steadyFrom, p.L.size());
    // Every block a new random Start, End, Loop Start, Loop End and Position: swapped ends, loops
    // outside the region and zero-length ones all come up.
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    const char* knobs[5] = {"Start", "End", "Loop Start", "Loop End", "Position"};
    const size_t movesFrom = p.L.size();
    for (int b = 0; b < (int)(4.0 * kSr / kBlock); ++b)
    {
        for (const char* k : knobs) p.set(p.param(k), u(rng));
        p.block();
    }
    const double moving = maxD2(p, movesFrom, p.L.size());
    const double limit = 1.5 * steady;
    check(nonFinite(p, steadyFrom) == 0 && rmsDb(p, movesFrom, p.L.size()) > -40.0, "4 s of random region knobs every block: finite, sounding (%.1f dB RMS)",
          rmsDb(p, movesFrom, p.L.size()));
    check(moving <= limit, "no click: largest 2nd difference while turning %.4f, steady %.4f (limit 1.5x = %.4f)", moving, steady, limit);
    {
        Plug q = p;
        for (size_t i = movesFrom + 5000; i < movesFrom + 5064; ++i) q.L[i] += 0.02f;
        check(maxD2(q, movesFrom, q.L.size()) > limit, "a 0.02 step in that output would be caught (%.4f > %.4f)", maxD2(q, movesFrom, q.L.size()), limit);
    }
    for (int n : chord) p.note(n, false);
    p.render(1.0);
}

void lengthChecks(Session& s, int folderCount)
{
    std::printf("== lengths: Start 30 End 60, loop 40..50, Scan 200, Spray 500 ms\n");
    struct Case { const char* label; int index; const char* file; };
    // Entries: ../, a440, long, short, tones; then the factory Aurora through Source.
    const Case cases[] = {{"0.1 s file", 3, "short"}, {"4.25 s file", 4, "tones"}, {"60 s file", 2, "long"}, {"factory Aurora", -1, nullptr}};
    for (const Case& c : cases)
    {
        if (c.index >= 0) check(load(s.p, c.index, folderCount, c.file), "%s loads", c.label);
        else s.p.set(s.p.param("Source"), 0.0f);
        s.baseline();
        s.set("Start", 30);
        s.set("End", 60);
        s.set("Loop Start", 40);
        s.set("Loop End", 50);
        s.set("Position", 34);   // 30 + 0.34 x 30 = 40.2 %: inside the loop from the start
        s.set("Scan", 200);
        s.set("Spray", 500);
        s.settle();
        float lo, hi;
        // Longer than one trip round the loop at every length (60 s: 6 s of loop at 2x = 3 s).
        const size_t t0 = s.play(4.0, 0.05, &lo, &hi);
        s.stop();
        const double db = rmsDb(s.p, t0 + (size_t)(0.5 * kSr), t0 + (size_t)(4.0 * kSr));
        check(lo >= 0.40f - kVizTol && hi <= 0.50f + kVizTol && db > -40.0 && nonFinite(s.p, t0) == 0,
              "%s: Viz Pos %.3f..%.3f (loop 0.40..0.50), %.1f dB RMS, finite", c.label, lo, hi, db);
    }
    s.p.set(s.p.param("Source"), 1.0f);
}

void stealChecks(Session& s)
{
    std::printf("== steal: chord 36 40 43 47 held, then 60 62 64 65 67 69 71 72 held one by one\n");
    Plug& p = s.p;
    const int chord[4] = {36, 40, 43, 47};
    const int line[8] = {60, 62, 64, 65, 67, 69, 71, 72};
    std::vector<double> chordHz, lineHz;
    for (int n : chord) chordHz.push_back(noteHz(n));
    for (int n : line) lineHz.push_back(noteHz(n));
    // Chord on at 0 s, line note k at 1.0 + 0.25 k s, held; everything off at 4.0 s.
    // staccato: each line note lasts 0.25 s instead.
    auto perform = [&](int steal, bool staccato, const int* line) {
        s.baseline();
        s.set("Steal", (float)steal);
        s.set("Release", 2500);   // released voices keep sounding, so they are the ones taken first
        s.settle();
        const size_t t0 = p.L.size();
        auto until = [&](double t) { while ((double)(p.L.size() - t0) / kSr < t - 1e-9) p.block(); };
        for (int n : chord) p.note(n, true);
        for (int k = 0; k < 8; ++k)
        {
            until(1.0 + 0.25 * k);
            if (staccato && k > 0) p.note(line[k - 1], false);   // released voices left to take
            p.note(line[k], true);
        }
        until(4.0);
        for (int n : chord) p.note(n, false);
        for (int k = 0; k < 8; ++k) p.note(line[k], false);
        p.render(0.2);
        // Stop the 2.5 s releases before the next case.
        VstMidiEvent m{};
        m.type = kVstMidiType;
        m.byteSize = sizeof(m);
        m.midiData[0] = (char)0xB0;
        m.midiData[1] = 120;
        p.midi.push_back(m);
        p.render(0.3);
        return t0;
    };
    // A chord note counts as kept at 1/4 (-6 dB) of its power before the line, as cut below 1/100.
    auto chordState = [&](size_t t0, int* kept, int* cut, std::string& detail) {
        const std::vector<double> before = bands(p, t0, 0.2, 1.0, chordHz), after = bands(p, t0, 3.0, 4.0, chordHz);
        *kept = *cut = 0;
        detail.clear();
        char buf[48];
        for (size_t i = 0; i < 4; ++i)
        {
            const double r = after[i] / (before[i] + 1e-30);
            *kept += r > 0.25;
            *cut += r < 0.01;
            std::snprintf(buf, sizeof(buf), "%s%d %+.0f dB", i ? ", " : "", chord[i], 10.0 * std::log10(r + 1e-30));
            detail += buf;
        }
    };
    auto linesSounding = [&](size_t t0, std::string& which) {
        const std::vector<double> after = bands(p, t0, 3.0, 4.0, lineHz);
        const double ref = *std::max_element(after.begin(), after.end());
        int n = 0;
        which.clear();
        for (size_t i = 0; i < 8; ++i)
            if (after[i] > 0.01 * ref) { ++n; which += (which.empty() ? "" : " ") + std::to_string(line[i]); }
        return n;
    };

    int kept, cut;
    std::string detail, which;
    size_t t0 = perform(0, false, line);
    chordState(t0, &kept, &cut, detail);
    const int heard = linesSounding(t0, which);
    check(kept == 4, "Released, line held: no chord note cut (%s)", detail.c_str());
    check(heard == 4 && which == "60 62 64 65", "  the line notes that found every voice held do not sound (sounding: %s)", which.c_str());

    t0 = perform(0, true, line);
    chordState(t0, &kept, &cut, detail);
    std::vector<double> lineAt(8);
    int lineHeard = 0;
    for (int k = 0; k < 8; ++k)
    {
        const double a = 1.0 + 0.25 * k + 0.05;
        const std::vector<double> b = bands(p, t0, a, a + 0.15, {lineHz[(size_t)k]});
        const std::vector<double> c = bands(p, t0, a, a + 0.15, chordHz);
        lineHeard += b[0] > 0.05 * *std::max_element(c.begin(), c.end());
    }
    check(kept == 4, "Released, line staccato (2.5 s release): no chord note cut (%s)", detail.c_str());
    check(lineHeard == 8, "  every line note sounds, in the voices released line notes left (%d of 8)", lineHeard);

    struct Mode { int steal; const char* name; bool chordKept; };
    const Mode modes[] = {{1, "Oldest", false}, {2, "Newest", true}, {4, "Lowest", false}, {5, "Highest", true}};
    for (const Mode& m : modes)
    {
        t0 = perform(m.steal, false, line);
        chordState(t0, &kept, &cut, detail);
        linesSounding(t0, which);
        check(m.chordKept ? kept == 4 : cut == 4, "%s, line held: chord %s (%s); sounding line notes: %s", m.name,
              m.chordKept ? "kept" : "cut", detail.c_str(), which.c_str());
    }

    // Clicks: a line below 440 Hz keeps the steady 2nd difference low enough to see a 0.02 step.
    // The steals (2.0..2.75 s) must stay within the steady sound before them (Released: chord
    // and the first four line notes) and after them (Oldest: the eight line notes).
    const int low[8] = {48, 50, 52, 53, 55, 57, 59, 60};
    t0 = perform(0, false, low);
    const double before = maxD2(p, t0 + (size_t)(3.0 * kSr), t0 + (size_t)(4.0 * kSr));
    t0 = perform(1, false, low);
    const size_t stealFrom = t0 + (size_t)(1.9 * kSr), stealTo = t0 + (size_t)(3.4 * kSr);
    const double stealing = maxD2(p, stealFrom, stealTo), after = maxD2(p, t0 + (size_t)(3.4 * kSr), t0 + (size_t)(4.0 * kSr));
    const double limit = 1.5 * std::max(before, after);
    check(stealing <= limit, "no click when Oldest steals the chord for a low line: largest 2nd difference %.4f, steady before %.4f, after %.4f (limit %.4f)",
          stealing, before, after, limit);
    // A voice cut dead: a step of about one voice's level, 1/8 of the peak of eight.
    float peak = 0.0f;
    for (size_t i = stealFrom; i < stealTo; ++i) peak = std::max(peak, std::fabs(p.L[i]));
    Plug q = p;
    for (size_t i = stealFrom + 30000; i < stealFrom + 30064; ++i) q.L[i] += peak / 8.0f;
    check(maxD2(q, stealFrom, stealTo) > limit, "  a voice cut dead there (a %.3f step, 1/8 of the peak) would be caught (%.4f > %.4f)",
          peak / 8.0f, maxD2(q, stealFrom, stealTo), limit);
}

void programChecks(Session& s)
{
    std::printf("== programs\n");
    Plug& p = s.p;
    s.set("Start", 20);
    s.set("Loop End", 70);
    s.set("Steal", 3);
    const std::string before = p.text(p.param("Start")) + " " + p.text(p.param("Loop End")) + " " + p.text(p.param("Steal"));
    p.disp(effSetProgram, 0, p.program("PAD Frozen Strings"));
    p.render(0.1);
    const std::string after = p.text(p.param("Start")) + " " + p.text(p.param("Loop End")) + " " + p.text(p.param("Steal"));
    check(p.text(p.param("Source")) == "Strings" && std::fabs(p.get(p.param("Scan")) - 0.5f) < 1e-6f && p.text(p.param("Size")) == "260 ms",
          "Frozen Strings sets its parameters (Source %s, Scan %s, Size %s)", p.text(p.param("Source")).c_str(),
          p.text(p.param("Scan")).c_str(), p.text(p.param("Size")).c_str());
    check(after == before, "and leaves the region and Steal alone (%s -> %s)", before.c_str(), after.c_str());
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: play_check <plume.dylib> <scratch folder>\n");
        return 2;
    }
    const std::string root = std::string(argv[2]) + "/root";
    for (const char* d : {"", "/DriveA"}) mkdir((root + d).c_str(), 0755);
    const std::string drive = root + "/DriveA/";
    writeWav(drive + "tones.wav", 1, 44100, 16, 187425, [](int, size_t i) {
        const double t = (double)i / 44100.0;
        const double hz = t < 4.0 ? kTone[(int)t] : kTone[0];   // the last 0.25 s fades into the start
        return (float)(0.5 * std::sin(2.0 * kPi * hz * t));
    });
    writeWav(drive + "a440.wav", 1, 44100, 16, 88200, sine(440, 44100));
    writeWav(drive + "short.wav", 1, 44100, 16, 4410, sine(440, 44100));
    writeWav(drive + "long.wav", 1, 44100, 16, 60 * 44100, sine(220, 44100));
    setenv("PLUME_BROWSE_ROOT", root.c_str(), 1);
    gLib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (gLib == nullptr) { std::fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }

    Plug p = create();
    start(p);
    oldDefaults(p);
    Session s{p};
    const int row4 = p.param("Row 4");
    check(p.until([&] { return p.text(row4) == "DriveA/"; }), "the test drive is listed");
    p.set(p.param("Open"), 1.0f);
    p.block();
    check(p.until([&] { return p.text(row4) == "a440"; }), "DriveA opened");
    const int count = 5;   // ../, a440, long, short, tones
    check(load(p, 4, count, "tones"), "tones.wav loads (330, 440, 550, 660 Hz quarters)");

    regionChecks(s);
    loopChecks(s);
    moveChecks(s);
    lengthChecks(s, count);
    check(load(p, 1, count, "a440"), "a440.wav loads");
    stealChecks(s);
    programChecks(s);

    destroy(p);
    std::printf("\n%d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
