// bank_check.cpp - Plume's factory bank and Dice, measured on the native build.
//
// Program 0 is Init and equals the defaults; every program recalls the same sound whether it is
// selected or its values are set by name; every program sounds, finite, under 0 dBFS, without DC
// and within the bank's loudness window, at every block size the MPC uses; no two programs are
// near twins; the costliest stays within the CPU budget. Dice, in each mode, moves only its group,
// springs back, keeps the filter sweep and the grain overlap inside their bounds, keeps the
// level, does not click under a held chord and keeps a loaded file playing.
//
//     bank_check <plume.dylib> <scratch folder>      (tests/bank_check.py builds and runs it)

#include "host.h"

#include <algorithm>
#include <map>
#include <set>

namespace {

constexpr int kChord[4] = {48, 55, 60, 64};   // the chord tools/verify_all.py renders
constexpr double kCpuTypical = 0.30, kCpuWorst = 0.60;   // % of real time on the desktop (docs/DESIGN.md)
// dB around the bank median. Output levels the bank to about +-5 dB (a pluck's loudest 400 ms
// sits a few dB under a pad's that sounds as loud), so 9 leaves room for a program made later
// while a near-silent or blaring one still fails.
constexpr double kLoudWindow = 9.0;
constexpr double kDiceLevel = 10.0;   // dB a roll may move the level from what it rolled from

struct Meta
{
    int count = 0, browse = 0, programs = 0;
    std::vector<std::string> names;
    std::vector<bool> automatable, continuous;
};
Meta gMeta;

void readMeta()
{
    Plug p = create();
    gMeta.count = p.e->numParams;
    gMeta.programs = p.e->numPrograms;
    for (int i = 0; i < gMeta.count; ++i)
    {
        char buf[64] = {0};
        p.disp(effGetParamName, i, 0, buf);
        gMeta.names.push_back(buf);
        gMeta.automatable.push_back(p.disp(effCanBeAutomated, i) != 0);
        VstParameterProperties pp{};
        p.disp(effGetParameterProperties, i, 0, &pp);
        gMeta.continuous.push_back((pp.flags & (kVstParameterIsSwitch | kVstParameterUsesIntStep)) == 0);
    }
    gMeta.browse = p.param("Browse");
    destroy(p);
}

std::vector<float> values(Plug& p)
{
    std::vector<float> v;
    for (int i = 0; i < gMeta.count; ++i) v.push_back(p.get(i));
    return v;
}

// Plain values by id, as the state chunk carries them ("MPCP", version, count, then per
// parameter: id length, id, plain f32, normalized f32).
std::map<std::string, float> plain(Plug& p)
{
    const std::vector<uint8_t> c = p.chunk();
    std::map<std::string, float> m;
    size_t at = 12;
    for (int i = 0; i < gMeta.count && at < c.size(); ++i)
    {
        const size_t n = c[at++];
        const std::string id(c.begin() + (long)at, c.begin() + (long)(at + n));
        at += n;
        float v;
        std::memcpy(&v, &c[at], 4);
        m[id] = v;
        at += 8;
    }
    return m;
}

// Holds the chord for `held` seconds of `total`, in blocks of n.
void play(Plug& p, double held, double total, int n = kBlock)
{
    for (int k : kChord) p.note(k, true);
    const size_t from = p.L.size(), off = from + (size_t)(held * kSr), end = from + (size_t)(total * kSr);
    bool on = true;
    while (p.L.size() < end)
    {
        if (on && p.L.size() >= off)
        {
            for (int k : kChord) p.note(k, false);
            on = false;
        }
        p.block(n);
    }
}

struct Sound
{
    double peak = 0.0, dc = 0.0, loud = -300.0;
    int nonfinite = 0;
};

// Peak, DC, and the loudest 400 ms RMS (hop 100 ms) from `from` to the end.
Sound measure(const Plug& p, size_t from)
{
    Sound s;
    double sum = 0.0;
    for (size_t i = from; i < p.L.size(); ++i)
    {
        s.peak = std::fmax(s.peak, std::fmax(std::fabs(p.L[i]), std::fabs(p.R[i])));
        sum += 0.5 * (p.L[i] + p.R[i]);
    }
    s.dc = sum / (double)(p.L.size() - from);
    s.nonfinite = nonFinite(p, from);
    const size_t w = (size_t)(0.4 * kSr), hop = (size_t)(0.1 * kSr);
    for (size_t a = from; a + w <= p.L.size(); a += hop) s.loud = std::fmax(s.loud, rmsDb(p, a, a + w));
    return s;
}

double dbfs(double x) { return 20.0 * std::log10(x + 1e-30); }

// A fresh instance on program k (the host's order: open, resume, select).
Plug onProgram(int k, int maxBlock = kBlock)
{
    Plug p = create(maxBlock);
    start(p);
    p.disp(effSetProgram, 0, k);
    return p;
}

std::vector<std::string> gNames;   // program names

// ---- Init and the names -------------------------------------------------------------------------

void initChecks()
{
    std::printf("== Init\n");
    Plug d = create();
    start(d);
    d.block();
    const std::vector<float> defaults = values(d);
    Plug p = onProgram(0);
    p.block();
    const std::vector<float> init = values(p);
    std::vector<std::string> differ;
    for (int i = 0; i < gMeta.browse; ++i)
        if (gMeta.automatable[i] && init[i] != defaults[i]) differ.push_back(gMeta.names[i]);
    check(gNames[0] == "Init" && differ.empty(), "program 0 is \"%s\" and equals the defaults (%zu of %d sound parameters differ)",
          gNames[0].c_str(), differ.size(), gMeta.browse);

    // The plainest start: one grain stream as recorded, nothing modulated, filter open, a short
    // attack, full sustain, a release of 150..250 ms.
    std::map<std::string, float> v = plain(p);
    std::string extras;
    for (const char* id : {"jit", "shamt", "rev", "spread", "res", "fenv", "l2pos", "l2cut", "l2size", "trans", "out"})
        if (std::fabs(v[id]) > 1.0e-4f) extras += std::string(" ") + id;
    check(extras.empty() && v["atk"] <= 10.0f && v["sus"] == 100.0f && v["rel"] >= 150.0f && v["rel"] <= 250.0f && v["cut"] >= 16000.0f &&
              v["fmode"] == 0.0f && v["scan"] == 100.0f,
          "Init: Source %s, Position %s, Scan %s, Size %s, Density %s, Spray %s, Attack %s, Sustain %s, Release %s, Cutoff %s %s; "
          "Pitch Rnd, Shift Amt, Reverse, Spread, Resonance, Env Amt, the LFO depths, Transpose and Output at 0%s%s",
          p.text(p.param("Source")).c_str(), p.text(p.param("Position")).c_str(), p.text(p.param("Scan")).c_str(),
          p.text(p.param("Size")).c_str(), p.text(p.param("Density")).c_str(), p.text(p.param("Spray")).c_str(),
          p.text(p.param("Attack")).c_str(), p.text(p.param("Sustain")).c_str(), p.text(p.param("Release")).c_str(),
          p.text(p.param("Cutoff")).c_str(), p.text(p.param("Filter")).c_str(), extras.empty() ? "" : "; not:", extras.c_str());
    destroy(p);
    destroy(d);

    std::printf("== names\n");
    std::vector<std::string> order, bad;
    std::map<std::string, int> counts;
    std::set<std::string> unique;
    for (int k = 1; k < gMeta.programs; ++k)
    {
        const std::string& n = gNames[k];
        const size_t sp = n.find(' ');
        const std::string tag = sp == std::string::npos ? "" : n.substr(0, sp);
        bool caps = !tag.empty();
        for (char c : tag) caps = caps && c >= 'A' && c <= 'Z';
        if (!caps || n.size() > 24 || sp + 1 >= n.size()) bad.push_back(n);
        if (order.empty() || order.back() != tag) order.push_back(tag);
        ++counts[tag];
        unique.insert(n);
    }
    std::string list;
    for (const std::string& t : order) list += " " + t + " " + std::to_string(counts[t]);
    size_t longest = 0;
    for (const std::string& n : gNames) longest = std::max(longest, n.size());
    check(gMeta.programs >= 96 && bad.empty() && unique.size() == (size_t)gMeta.programs - 1 && order.size() == counts.size() &&
              counts.size() >= 5 && counts.size() <= 9,
          "%d programs, \"TAG Name\" within 24 characters (longest %zu), unique, in %zu category blocks:%s%s%s",
          gMeta.programs, longest, order.size(), list.c_str(), bad.empty() ? "" : "; bad: ", bad.empty() ? "" : bad[0].c_str());
}

// ---- recall --------------------------------------------------------------------------------------

std::vector<std::vector<float>> gBank;   // every program's values, traced out of the plugin

void recallChecks()
{
    std::printf("== recall\n");
    const int n = gMeta.programs;
    std::vector<int> overBad, setBad, keptBad;
    double worst = 0.0;
    for (int k = 0; k < n; ++k)
    {
        // Selected on a fresh instance.
        Plug a = onProgram(k);
        a.block();
        const std::vector<float> want = values(a);
        gBank.push_back(want);
        play(a, 1.0, 1.5);

        // Selected over another program, with the region, Steal, Dice Mode and Drift moved first:
        // the same values land and those stay.
        Plug b = create();
        start(b);
        b.setText("Start", "20");
        b.setText("Steal", "Quietest");
        b.setText("Dice Mode", "Nudge");
        b.setText("Drift", "40");
        b.disp(effSetProgram, 0, (k + 1) % n);
        b.block();
        b.disp(effSetProgram, 0, k);
        b.block();
        const std::vector<float> got = values(b);
        for (int i = 0; i < gMeta.browse; ++i)
            if (gMeta.automatable[i] && got[i] != want[i]) { overBad.push_back(k); break; }
        if (b.text(b.param("Start")) != "20.0%" || b.text(b.param("Steal")) != "Quietest" || b.text(b.param("Dice Mode")) != "Nudge" ||
            b.text(b.param("Drift")) != "40%")
            keptBad.push_back(k);
        destroy(b);

        // The traced values set by name before the instance starts, as a project load does.
        Plug c = create();
        for (int i = 0; i < gMeta.browse; ++i)
            if (gMeta.automatable[i]) c.set(c.param(gMeta.names[i].c_str()), want[i]);
        start(c);
        c.block();
        play(c, 1.0, 1.5);
        double diff = a.L.size() == c.L.size() ? 0.0 : 1.0;
        size_t first = 0;
        for (size_t i = 0; i < std::min(a.L.size(), c.L.size()); ++i)
        {
            const double d = std::fmax(std::fabs(a.L[i] - c.L[i]), std::fabs(a.R[i] - c.R[i]));
            if (d > 0.0 && diff == 0.0) first = i;
            diff = std::fmax(diff, d);
        }
        worst = std::fmax(worst, diff);
        if (diff != 0.0)
        {
            setBad.push_back(k);
            std::printf("      %s: set by name parts from selected at sample %zu, by up to %.3g\n", gNames[k].c_str(), first, diff);
        }
        destroy(a);
        destroy(c);
    }
    check(overBad.empty(), "all %d programs land the same values over another program (%zu differ%s%s)", n, overBad.size(),
          overBad.empty() ? "" : ", first ", overBad.empty() ? "" : gNames[overBad[0]].c_str());
    check(keptBad.empty(), "and leave Start, Steal, Dice Mode and Drift as they were (%zu programs move one%s%s)", keptBad.size(),
          keptBad.empty() ? "" : ", first ", keptBad.empty() ? "" : gNames[keptBad[0]].c_str());
    check(setBad.empty(), "every program set by name plays sample for sample what selecting it plays (largest difference %.3g, %zu differ)",
          worst, setBad.size());
}

// ---- programs, CPU, distinct ---------------------------------------------------------------------

std::vector<Sound> gSound;
std::vector<double> gCpu;

double cpuOf(int k, int runs)
{
    double best = 1e9;
    for (int r = 0; r < runs; ++r)
    {
        Plug p = onProgram(k);
        p.block();
        p.busy = 0.0;
        play(p, 5.0, 8.0);
        best = std::fmin(best, 100.0 * p.busy / 8.0);
        destroy(p);
    }
    return best;
}

void programChecks()
{
    std::printf("== programs (chord 48 55 60 64 held 5 s of 8 s, 128-frame blocks)\n");
    const int n = gMeta.programs;
    std::vector<std::string> bad;
    for (int k = 0; k < n; ++k)
    {
        Plug p = onProgram(k);
        p.block();
        p.busy = 0.0;
        const size_t from = p.L.size();
        play(p, 5.0, 8.0);
        gCpu.push_back(100.0 * p.busy / 8.0);
        const Sound s = measure(p, from);
        gSound.push_back(s);
        if (s.nonfinite || s.peak >= 1.0 || std::fabs(s.dc) >= 0.01 || s.loud < -50.0) bad.push_back(gNames[k]);
        destroy(p);
    }
    std::vector<double> loud;
    double peak = 0.0, dc = 0.0;
    int nonfinite = 0;
    for (const Sound& s : gSound)
    {
        loud.push_back(s.loud);
        peak = std::fmax(peak, s.peak);
        dc = std::fmax(dc, std::fabs(s.dc));
        nonfinite += s.nonfinite;
    }
    check(bad.empty(), "every program finite, under 0 dBFS, without DC and sounding (%d non-finite, loudest peak %.1f dBFS, largest DC %.4f%s%s)",
          nonfinite, dbfs(peak), dc, bad.empty() ? "" : "; first bad: ", bad.empty() ? "" : bad[0].c_str());

    std::vector<double> sorted = loud;
    std::sort(sorted.begin(), sorted.end());
    const double median = sorted[sorted.size() / 2];
    int lo = 0, hi = 0;
    for (int k = 0; k < n; ++k)
    {
        if (loud[k] < loud[lo]) lo = k;
        if (loud[k] > loud[hi]) hi = k;
    }
    std::string outside;
    for (int k = 0; k < n; ++k)
        if (std::fabs(loud[k] - median) > kLoudWindow)
            outside += " " + gNames[k] + " (" + std::to_string((int)std::lround(loud[k] - median)) + " dB)";
    check(outside.empty(),
          "loudness (loudest 400 ms RMS): median %.1f dB, spread %.1f dB from %s (%.1f) to %s (%.1f), all within %.0f dB of the median%s",
          median, loud[hi] - loud[lo], gNames[lo].c_str(), loud[lo], gNames[hi].c_str(), loud[hi], kLoudWindow,
          outside.empty() ? "" : (" except" + outside).c_str());
    std::printf("      loudness by program, dB from the median:");
    for (int k = 0; k < n; ++k) std::printf("%s%s %+.1f", k % 6 ? "," : "\n       ", gNames[k].c_str(), loud[k] - median);
    std::printf("\n");

    // Block sizes: Init and a handful of differing builds at 32, 128 and 512 frames.
    std::vector<int> some = {0};
    for (const char* name : {"CLOUD Swarm", "PULSE Trance Gate", "FX Glass Shatter", "DRONE Choir Drone", "BASS Wobble", "VOX Choir Aah"})
        for (int k = 0; k < n; ++k)
            if (gNames[k] == name) some.push_back(k);
    std::string rows;
    bool ok = some.size() == 7;
    for (int k : some)
    {
        rows += " " + gNames[k];
        double ref = 0.0;
        for (int size : {128, 32, 512})
        {
            Plug p = onProgram(k, kMaxBlock);
            p.block(size);
            const size_t from = p.L.size();
            play(p, 5.0, 8.0, size);
            const Sound s = measure(p, from);
            if (size == 128) ref = s.loud;
            const bool good = !s.nonfinite && s.peak < 1.0 && std::fabs(s.dc) < 0.01 && std::fabs(s.loud - ref) <= 1.5;
            ok = ok && good;
            char buf[64];
            std::snprintf(buf, sizeof buf, " %d:%+.1f", size, s.loud - ref);
            rows += buf;
            destroy(p);
        }
        rows += ";";
    }
    check(ok, "at 32, 128 and 512-frame blocks each sounds the same within 1.5 dB, finite, under 0 dBFS:%s", rows.c_str());

    // Distinct: every pair differs in at least two parameters by 2 % of their travel or more
    // (or in a choice).
    int fewest = 1000, fa = 0, fb = 0;
    for (int a = 0; a < n; ++a)
        for (int b = a + 1; b < n; ++b)
        {
            int d = 0;
            for (int i = 0; i < gMeta.browse; ++i)
                if (gMeta.automatable[i] && std::fabs(gBank[a][i] - gBank[b][i]) >= (gMeta.continuous[i] ? 0.02f : 1.0e-6f)) ++d;
            if (d < fewest) { fewest = d; fa = a; fb = b; }
        }
    check(fewest >= 2, "distinct: every pair of programs differs in at least 2 parameters by 2 %% of travel (closest: %s and %s, %d)",
          gNames[fa].c_str(), gNames[fb].c_str(), fewest);

    // CPU: the scan above, then the four costliest and Init again, best of three.
    std::vector<int> byCost(n);
    for (int k = 0; k < n; ++k) byCost[k] = k;
    std::sort(byCost.begin(), byCost.end(), [](int a, int b) { return gCpu[a] > gCpu[b]; });
    double worst = 0.0;
    int worstK = 0;
    std::string top;
    for (int j = 0; j < 4; ++j)
    {
        const double c = cpuOf(byCost[j], 3);
        char buf[96];
        std::snprintf(buf, sizeof buf, "%s %s %.3f %%", j ? "," : "", gNames[byCost[j]].c_str(), c);
        top += buf;
        if (c > worst) { worst = c; worstK = byCost[j]; }
    }
    const double init = cpuOf(0, 3);
    check(init <= kCpuTypical, "CPU: Init %.3f %% of real time (budget %.2f %%)", init, kCpuTypical);
    check(worst <= kCpuWorst, "CPU: costliest %s %.3f %% (budget %.2f %%); the four costliest:%s", gNames[worstK].c_str(), worst, kCpuWorst,
          top.c_str());
}

// ---- Dice ------------------------------------------------------------------------------------------

const std::set<std::string> kSoundGroup = {"Position", "Size", "Density", "Shift Int", "Shift Amt", "Reverse", "Window", "Spread",
                                           "Attack", "Decay", "Sustain", "Release", "Cutoff", "Resonance", "Filter", "Env Amt",
                                           "Vel Sens", "Transpose"};
const std::set<std::string> kMotionGroup = {"Scan", "Spray", "Pitch Rnd", "LFO Sync", "LFO Rate", "LFO Div", "LFO Shape",
                                            "LFO>Pos", "LFO>Cutoff", "LFO>Size", "Drift"};

// The bounds the roll keeps (src/Plume.cpp kDiceBand, kDiceMinOverlap, kDiceMinOverlapPerc,
// kDiceMaxOverlap): the lowest and highest cutoff the envelope and LFO reach, per filter mode,
// and grains per voice, at least 1.5 on average (3 with the Perc window, 2), at most 10 at the
// longest LFO>Size.
constexpr double kBand[3][2] = {{1200.0, 1.0e6}, {400.0, 1200.0}, {40.0, 300.0}};

struct Bounds
{
    double lowest, highest, mean, most;
    int mode, window;
};
Bounds bounds(Plug& p)
{
    std::map<std::string, float> v = plain(p);
    const double env = v["fenv"] * 0.01, lfo = v["l2cut"] * 0.01, cut = v["cut"];
    Bounds b;
    b.mode = (int)std::lround(v["fmode"]);
    b.window = (int)std::lround(v["win"]);
    b.lowest = cut * std::exp2(4.0 * std::fmin(env, 0.0) - 3.0 * std::fabs(lfo));
    b.highest = cut * std::exp2(4.0 * std::fmax(env, 0.0) + 3.0 * std::fabs(lfo));
    b.mean = v["dens"] * v["size"] * 0.001;
    b.most = b.mean * std::exp2(2.0 * std::fabs(v["l2size"] * 0.01));
    return b;
}
bool inBounds(const Bounds& b, const Bounds& before)
{
    double lo = kBand[b.mode][0], hi = kBand[b.mode][1];
    if (b.mode == before.mode) { lo = std::fmin(lo, before.lowest); hi = std::fmax(hi, before.highest); }
    return b.lowest >= lo * 0.999 && b.highest <= hi * 1.001 && b.mean >= std::fmin(b.window == 2 ? 3.0 : 1.5, before.mean) * 0.999 &&
           b.most <= std::fmax(10.0, before.most) * 1.001;
}

// The level a patch plays the chord at: the bank's loudness measure (loudest 400 ms) with the
// chord held 4 s of 5.
double level(Plug& p)
{
    const size_t from = p.L.size();
    play(p, 4.0, 5.0);
    return measure(p, from).loud;
}

struct Roll
{
    std::vector<float> before, after;
    bool sprang, inside, reported;
    Sound sound;
    double level;
    std::map<std::string, float> plain;
};

// Dice pressed after `wait` blocks of silence on a fresh instance (program k, Dice Mode `mode`,
// Source `source` if given), then the chord.
Roll roll(int k, const char* mode, int wait, const char* source = nullptr)
{
    Plug p = onProgram(k);
    if (source) p.setText("Source", source);
    p.setText("Dice Mode", mode);
    for (int b = 0; b < wait; ++b) p.block();
    Roll r;
    r.before = values(p);
    const Bounds before = bounds(p);
    int reports[128];
    for (int i = 0; i < 128; ++i) reports[i] = gReports[i].load();
    const int dice = p.param("Dice");
    p.set(dice, 1.0f);
    p.block();
    r.after = values(p);
    r.sprang = p.get(dice) == 0.0f;
    r.inside = inBounds(bounds(p), before);
    const size_t from = p.L.size();
    r.level = level(p);
    r.sound = measure(p, from);
    r.plain = plain(p);
    r.reported = true;
    for (int i = 0; i < gMeta.count; ++i)
        if (gMeta.automatable[i] && r.after[i] != r.before[i] && gReports[i].load() == reports[i]) r.reported = false;
    destroy(p);
    return r;
}

double levelOf(int k, const char* source = nullptr, const char* position = nullptr)
{
    Plug p = onProgram(k);
    if (source) p.setText("Source", source);
    if (position) p.setText("Position", position);
    p.block();
    const double l = level(p);
    destroy(p);
    return l;
}

void diceChecks()
{
    std::printf("== Dice (from Init, 8 rolls per mode at different sample positions, then the chord)\n");
    const double initLevel = levelOf(0);
    const int dice = std::find(gMeta.names.begin(), gMeta.names.end(), "Dice") - gMeta.names.begin();
    for (const char* mode : {"All", "Sound", "Motion", "Nudge"})
    {
        const std::string m = mode;
        std::vector<std::string> never, outside;
        std::set<std::vector<float>> patches;
        int fewest = 1000, most = 0, spring = 0, nonfinite = 0, bounded = 0, reported = 0;
        double peak = 0.0, lo = 1e9, hi = -1e9, step = 0.0;
        std::string stepName;
        for (int j = 0; j < 8; ++j)
        {
            const Roll r = roll(0, mode, 3 + 5 * j);
            int moved = 0;
            for (int i = 0; i < gMeta.count; ++i)
            {
                if (i == dice || !gMeta.automatable[i] || r.after[i] == r.before[i]) continue;
                const std::string& name = gMeta.names[i];
                ++moved;
                const bool sound = kSoundGroup.count(name), motion = kMotionGroup.count(name);
                if (!sound && !motion) never.push_back(name);
                else if ((m == "Sound" && !sound) || (m == "Motion" && !motion)) outside.push_back(name);
                if (m == "Nudge" && gMeta.continuous[i] && std::fabs(r.after[i] - r.before[i]) > step)
                {
                    step = std::fabs(r.after[i] - r.before[i]);
                    stepName = name;
                }
            }
            fewest = std::min(fewest, moved);
            most = std::max(most, moved);
            spring += r.sprang;
            bounded += r.inside;
            reported += r.reported;
            nonfinite += r.sound.nonfinite;
            peak = std::fmax(peak, r.sound.peak);
            lo = std::fmin(lo, r.level - initLevel);
            hi = std::fmax(hi, r.level - initLevel);
            patches.insert(r.after);
        }
        const int least = m == "All" ? 10 : m == "Sound" ? 8 : 3;
        check(never.empty() && outside.empty() && fewest >= least,
              "%s: moves %d..%d parameters (at least %d), only its group%s%s, none of the never-rolled%s%s", mode, fewest, most, least,
              outside.empty() ? "" : "; outside it: ", outside.empty() ? "" : outside[0].c_str(), never.empty() ? "" : "; moved: ",
              never.empty() ? "" : never[0].c_str());
        check(spring == 8 && reported == 8 && patches.size() == 8,
              "%s: Dice back to Off after the press (%d of 8), every moved value reported to the host (%d of 8), %zu distinct patches",
              mode, spring, reported, patches.size());
        check(nonfinite == 0 && peak < 1.0 && lo >= -kDiceLevel && hi <= kDiceLevel && bounded == 8,
              "%s: finite, peak %.1f dBFS, level %+.1f..%+.1f dB from Init (limit %.0f), filter sweep and grain overlap in bounds (%d of 8)",
              mode, dbfs(peak), lo, hi, kDiceLevel, bounded);
        if (m == "Nudge")
            check(step <= 0.25, "Nudge: largest knob step %.3f of its travel (%s, limit 0.25)", step, stepName.c_str());
    }

    // Nudge from programs far from Init, values outside the rules' ranges included.
    {
        double step = 0.0, lo = 1e9, hi = -1e9;
        std::string stepName, progs;
        int bounded = 0, bad = 0, j = 0;
        for (const char* name : {"FX Static Choir", "FX Noise Riser", "BASS Wobble", "CLOUD Swarm", "PULSE Glitch Arp", "FX Alien Radio",
                                 "DRONE Abyss", "KEYS Music Box"})
        {
            const int k = (int)(std::find(gNames.begin(), gNames.end(), name) - gNames.begin());
            if (k >= gMeta.programs) { ++bad; continue; }
            const double base = levelOf(k);
            const Roll r = roll(k, "Nudge", 4 + 7 * j++);
            for (int i = 0; i < gMeta.count; ++i)
                if (i != dice && gMeta.continuous[i] && std::fabs(r.after[i] - r.before[i]) > step)
                {
                    step = std::fabs(r.after[i] - r.before[i]);
                    stepName = gMeta.names[i] + " in " + name;
                }
            bounded += r.inside;
            bad += r.sound.nonfinite > 0 || r.sound.peak >= 1.0;
            lo = std::fmin(lo, r.level - base);
            hi = std::fmax(hi, r.level - base);
        }
        check(bad == 0 && step <= 0.25 && bounded == 8 && lo >= -kDiceLevel && hi <= kDiceLevel,
              "Nudge from 8 factory programs: largest knob step %.3f (%s), level %+.1f..%+.1f dB from the program, bounds kept (%d of 8)",
              step, stepName.c_str(), lo, hi, bounded);
    }

    // All from Init on each factory source, four rolls each. A source is louder in some places
    // than others (Strings by 18 dB between its opening and its middle) and Position is rolled, so
    // a roll is held against Init on that source at the rolled Position: what the roll did apart
    // from where in the source it landed. Against Init as it was is reported beside it.
    {
        std::string rows;
        bool ok = true;
        double rawLo = 1e9, rawHi = -1e9;
        int j = 0;
        for (const char* source : {"Aurora", "Glass", "Strings", "Drone", "Mallets", "Pulse", "Breath", "Metal"})
        {
            const double base = levelOf(0, source);
            double lo = 1e9, hi = -1e9;
            for (int r = 0; r < 4; ++r)
            {
                const Roll x = roll(0, "All", 5 + 11 * j++, source);
                char position[32];
                std::snprintf(position, sizeof position, "%.9g", x.plain.at("pos"));
                const double there = levelOf(0, source, position);
                lo = std::fmin(lo, x.level - there);
                hi = std::fmax(hi, x.level - there);
                rawLo = std::fmin(rawLo, x.level - base);
                rawHi = std::fmax(rawHi, x.level - base);
                ok = ok && x.sound.nonfinite == 0 && x.sound.peak < 1.0 && x.inside;
            }
            ok = ok && lo >= -kDiceLevel && hi <= kDiceLevel;
            char buf[64];
            std::snprintf(buf, sizeof buf, " %s %+.1f..%+.1f;", source, lo, hi);
            rows += buf;
        }
        check(ok, "All on every factory source: level within %.0f dB of Init at the rolled Position:%s against Init as it was %+.1f..%+.1f dB",
              kDiceLevel, rows.c_str(), rawLo, rawHi);
    }

    // A roll under a held chord: it keeps sounding and does not click.
    {
        int nonfinite = 0, quiet = 0;
        double worstRatio = 0.0, worstAt = 0.0, worstSteady = 0.0, caught = 0.0;
        for (int j = 0; j < 8; ++j)
        {
            Plug p = onProgram(0);
            p.setText("Dice Mode", j % 2 ? "Sound" : "All");
            p.block();
            for (int k : kChord) p.note(k, true);
            for (int b = 0; b < (int)(1.5 * kSr / kBlock) + 7 * j; ++b) p.block();
            const size_t at = p.L.size();
            p.set(p.param("Dice"), 1.0f);
            p.render(1.5);
            nonfinite += nonFinite(p, 0);
            quiet += rmsDb(p, at + (size_t)(0.5 * kSr), p.L.size()) < -50.0;
            const double steady = std::fmax(maxD2(p, at - (size_t)(0.3 * kSr), at), maxD2(p, at + (size_t)(0.5 * kSr), p.L.size()));
            const double press = maxD2(p, at, at + (size_t)(0.02 * kSr));
            if (press / steady > worstRatio) { worstRatio = press / steady; worstAt = press; worstSteady = steady; }
            if (j == 7)   // the same output with a 0.04 step 5 ms after the press
            {
                Plug q;
                q.L = p.L;
                q.R = p.R;
                for (size_t i = at + 220; i < q.L.size(); ++i) { q.L[i] += 0.04f; q.R[i] += 0.04f; }
                caught = maxD2(q, at, at + (size_t)(0.02 * kSr)) / steady;
            }
            destroy(p);
        }
        check(nonfinite == 0 && quiet == 0 && worstRatio <= 1.5,
              "8 rolls under a held chord: finite, still sounding (%d quiet), no click (largest 2nd difference in the 20 ms after the press "
              "%.4f, %.2fx the steady sound around it %.4f, limit 1.5x)",
              quiet, worstAt, worstRatio, worstSteady);
        check(caught > 1.5, "  a 0.04 step at a press would be caught (%.2fx)", caught);
    }

    // A Dice On that arrives with a saved state is not a press, before or after resume.
    {
        Plug a = create();
        start(a);
        a.set(a.param("Dice"), 1.0f);
        const std::vector<uint8_t> saved = a.chunk();
        destroy(a);
        bool ok = true;
        for (int when = 0; when < 2; ++when)
        {
            Plug p = create();
            if (when == 0) p.disp(effSetChunk, 0, (VstIntPtr)saved.size(), (void*)saved.data());
            start(p);
            if (when == 1) p.disp(effSetChunk, 0, (VstIntPtr)saved.size(), (void*)saved.data());
            p.block();
            const std::vector<float> v = values(p);
            for (int i = 0; i < gMeta.browse; ++i)
                if (gMeta.automatable[i] && v[i] != gBank[0][i]) ok = false;
            ok = ok && p.get(p.param("Dice")) == 0.0f;
            destroy(p);
        }
        check(ok, "a state saved with Dice On restores Init unrolled and Dice Off (loaded before and after resume)");
    }
}

// A loaded file stays the source through rolls; what plays is the file at one of the pitches a
// roll can reach (Shift Int with Transpose), never a factory source. Within 30 cents: Pitch Rnd
// spreads grains by up to 40 and a sparse cloud averages few of them, while every factory source
// sits 50 cents from the file's pitches.
void fileChecks()
{
    std::printf("== Dice with a loaded file\n");
    constexpr double kHz = 452.89;   // a quarter tone off the 12-tone grid every factory source is tuned to
    const int steps[] = {-24, -12, -7, -5, 0, 5, 7, 12, 17, 19, 24, 31, 36};
    auto pitched = [&](Plug& p, double* hz, double* cents) {
        const size_t from = p.L.size();
        p.note(60, true);
        p.render(1.5);
        p.note(60, false);
        p.render(0.1);
        double share = 0.0;
        *hz = dominantHz(p, from + (size_t)(0.5 * kSr), (size_t)(1.0 * kSr), 90, 4000, &share);
        *cents = 1e9;
        for (int s : steps) *cents = std::fmin(*cents, std::fabs(1200.0 * std::log2(*hz / (kHz * std::exp2(s / 12.0)))));
        return *cents <= 30.0;
    };

    Plug p = create();
    start(p);
    const int row4 = p.param("Row 4");
    check(p.until([&] { return p.text(row4) == "DriveA/"; }), "the test drive is listed");
    p.set(p.param("Open"), 1.0f);
    p.block();
    p.until([&] { return p.text(row4) == "q"; });
    check(load(p, 1, 2, "q"), "q.wav loads (a %.2f Hz sine)", kHz);
    const int source = p.param("Source"), file = p.param("File");
    double hz, cents;
    bool ok = pitched(p, &hz, &cents);
    std::string rows;
    char buf[96];
    std::snprintf(buf, sizeof buf, " before %.1f Hz;", hz);
    rows += buf;
    for (int j = 0; j < 4; ++j)
    {
        for (int b = 0; b < 3 + 9 * j; ++b) p.block();
        p.set(p.param("Dice"), 1.0f);
        p.block();
        const bool kept = p.text(source) == "File" && p.text(file) == "q";
        const bool heard = pitched(p, &hz, &cents);
        ok = ok && kept && heard;
        std::snprintf(buf, sizeof buf, " %s %s %.1f Hz (%.0f ct);", p.text(source).c_str(), p.text(file).c_str(), hz, cents);

        rows += buf;
    }
    check(ok, "4 rolls keep Source File and q, and the file plays at a reachable pitch within 30 cents:%s", rows.c_str());

    // The measure can fail: a factory source is tuned a quarter tone away.
    p.setText("Source", "Aurora");
    p.block();
    const bool aurora = pitched(p, &hz, &cents);
    check(!aurora, "the pitch test fails on Aurora (%.1f Hz, %.0f cents from the nearest reachable file pitch)", hz, cents);
    destroy(p);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: bank_check <plume.dylib> <scratch folder>\n");
        return 2;
    }
    const std::string root = std::string(argv[2]) + "/root";
    for (const char* d : {"", "/DriveA"}) mkdir((root + d).c_str(), 0755);
    writeWav(root + "/DriveA/q.wav", 1, 44100, 16, 88200, sine(452.89, 44100));
    setenv("PLUME_BROWSE_ROOT", root.c_str(), 1);
    gLib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (gLib == nullptr) { std::fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }

    readMeta();
    {
        Plug p = create();
        for (int k = 0; k < gMeta.programs; ++k) gNames.push_back(p.programName(k));
        destroy(p);
    }
    const auto t0 = std::chrono::steady_clock::now();
    initChecks();
    recallChecks();
    programChecks();
    diceChecks();
    fileChecks();
    std::printf("\n%d passed, %d failed (%.0f s)\n", gPassed, gFailed, secondsSince(t0));
    return gFailed == 0 ? 0 : 1;
}
