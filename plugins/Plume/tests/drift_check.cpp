// drift_check.cpp - Plume's Drift on the native build, against the 1.0.0 build where it matters.
//
//     drift_check <plume.dylib> <plume 1.0.0 .dylib> <scratch folder>   (tests/check.py builds and runs it)
//
// Checks here:
//   Drift jumping 0 -> 100 -> 0 -> 45 -> 100 -> 0 under a held chord does not click;
//   a 1.0.0 state (defaults, a played program, every parameter at a random value) loads into this
//   build with every value as it was and Drift at 0, and plays sample for sample what 1.0.0 plays;
//   program changes leave Drift where it is.
// Writes, for tests/check.py to measure (float32 stereo interleaved, 44.1 kHz, 30 s each), grains
// that never overlap (see frozen()) on one note (C4) or two (C4 and G4):
//   pitch_<d>.f32    a 440 Hz sine (a440.wav) at Drift d = 0, 25, 50, 100; pitch_two.f32 at 100
//   place_<d>.f32    a 440 Hz sine whose level rises along the file (ramp.wav, 0.1 to 0.9 over
//                    4 s), so a grain's level says where it was read: Drift 0 and 100; place_two.f32

#include "host.h"

namespace {

constexpr int kCount = 3;   // ../, a440, ramp in DriveA
constexpr double kSeconds = 30.0;

// Opens DriveA and loads entry `index` (`name`).
bool browseTo(Plug& p, int index, const char* name)
{
    const int row4 = p.param("Row 4");
    if (!p.until([&] { return p.text(row4) == "DriveA/"; })) return false;
    p.set(p.param("Open"), 1.0f);
    p.block();
    if (!p.until([&] { return p.text(row4) == "a440"; })) return false;
    return load(p, index, kCount, name);
}

// Frozen grains that never overlap, so each grain's pitch and level can be read on its own:
// 60 ms grains, 8 a second (125 ms +-30 % apart), no Spray, Pitch Rnd or Spread, held at the
// middle of the file, the envelope flat and velocity ignored.
void frozen(Plug& p)
{
    for (auto [name, value] : std::initializer_list<std::pair<const char*, const char*>>{
             {"Scan", "0"}, {"Position", "50"}, {"Size", "60"}, {"Density", "8"}, {"Spray", "0"}, {"Pitch Rnd", "0"},
             {"Spread", "0"}, {"Attack", "1"}, {"Sustain", "100"}, {"Vel Sens", "0"}, {"Window", "Smooth"}})
        p.setText(name, value);
}

void writeF32(const std::string& path, const Plug& p, size_t from)
{
    std::vector<float> x;
    x.reserve(2 * (p.L.size() - from));
    for (size_t i = from; i < p.L.size(); ++i) { x.push_back(p.L[i]); x.push_back(p.R[i]); }
    FILE* f = std::fopen(path.c_str(), "wb");
    std::fwrite(x.data(), sizeof(float), x.size(), f);
    std::fclose(f);
}

bool measureRender(const std::string& out, int index, const char* file, const char* drift, std::initializer_list<int> notes)
{
    Plug p = create();
    start(p);
    if (!browseTo(p, index, file)) return false;
    frozen(p);
    p.setText("Drift", drift);
    p.render(0.1);
    const size_t from = p.L.size();
    for (int n : notes) p.note(n, true);
    p.render(kSeconds);
    writeF32(out, p, from);
    destroy(p);
    return true;
}

void renders(const std::string& dir)
{
    std::printf("== renders for tests/check.py\n");
    bool ok = true;
    for (const char* d : {"0", "25", "50", "100"}) ok &= measureRender(dir + "/pitch_" + d + ".f32", 1, "a440", d, {60});
    ok &= measureRender(dir + "/pitch_two.f32", 1, "a440", "100", {60, 67});
    for (const char* d : {"0", "100"}) ok &= measureRender(dir + "/place_" + d + ".f32", 2, "ramp", d, {60});
    ok &= measureRender(dir + "/place_two.f32", 2, "ramp", "100", {60, 67});
    check(ok, "frozen one-note and two-note renders on a440.wav and ramp.wav written");
}

// Drift jumping under a held chord (Init on its factory source): the largest second difference
// in the 20 ms after each jump against the steady sound before it.
void clickChecks()
{
    std::printf("== clicks\n");
    Plug p = create();
    start(p);
    p.block();
    for (int k : {48, 55, 60, 64}) p.note(k, true);
    p.render(1.5);
    double worst = 0.0, worstAt = 0.0, worstSteady = 0.0, caught = 0.0;
    int nonfinite = 0;
    for (const char* d : {"100", "0", "45", "100", "0"})
    {
        const size_t at = p.L.size();
        p.setText("Drift", d);
        p.render(0.5);
        const double steady = maxD2(p, at - (size_t)(0.4 * kSr), at);
        const double jump = maxD2(p, at, at + (size_t)(0.02 * kSr));
        if (jump / steady > worst) { worst = jump / steady; worstAt = jump; worstSteady = steady; }
        if (caught == 0.0)   // the same output with a 0.04 step 5 ms after the jump
        {
            Plug q;
            q.L = p.L;
            q.R = p.R;
            for (size_t i = at + 220; i < q.L.size(); ++i) { q.L[i] += 0.04f; q.R[i] += 0.04f; }
            caught = maxD2(q, at, at + (size_t)(0.02 * kSr)) / steady;
        }
    }
    nonfinite = nonFinite(p, 0);
    const double level = rmsDb(p, p.L.size() - (size_t)(0.5 * kSr), p.L.size());
    check(nonfinite == 0 && level > -50.0 && worst <= 1.5,
          "Drift jumping 0 -> 100 -> 0 -> 45 -> 100 -> 0 under a held chord: finite, sounding (%.1f dB), no click (largest 2nd "
          "difference in the 20 ms after a jump %.4f, %.2fx the steady sound before it %.4f, limit 1.5x)",
          level, worstAt, worst, worstSteady);
    check(caught > 1.5, "  a 0.04 step at a jump would be caught (%.2fx)", caught);
    destroy(p);
}

// Program changes keep Drift (it lies outside the programs, like Steal and Dice Mode).
void programChecks()
{
    std::printf("== programs\n");
    Plug p = create();
    start(p);
    p.setText("Drift", "40");
    int moved = 0;
    for (int k = 0; k < p.e->numPrograms; ++k)
    {
        p.disp(effSetProgram, 0, k);
        p.block();
        moved += p.text(p.param("Drift")) != "40%";
    }
    check(moved == 0, "all %d programs leave Drift at 40%% (%d move it)", p.e->numPrograms, moved);
    destroy(p);
}

// ---- 1.0.0 states -------------------------------------------------------------------------------

Plug createFrom(void* lib)
{
    gLib = lib;
    return create();
}

void playChord(Plug& p)
{
    p.block();
    for (int k : {48, 55, 60, 64}) p.note(k, true);
    p.render(2.0);
    for (int k : {48, 55, 60, 64}) p.note(k, false);
    p.render(1.0);
}

void stateChecks(void* now, void* old)
{
    std::printf("== 1.0.0 states\n");
    // Every parameter a 1.0.0 project can carry, except the momentary buttons and the browser's
    // cursor and texts (the browser restores its own state).
    Plug probe = createFrom(old);
    const int oldCount = probe.e->numParams;
    std::vector<int> settable;
    std::vector<std::string> names;
    for (int i = 0; i < oldCount; ++i)
    {
        char buf[64] = {0};
        probe.disp(effGetParamName, i, 0, buf);
        names.push_back(buf);
        const std::string n = buf;
        if (probe.disp(effCanBeAutomated, i) != 0 && n != "Dice" && n != "Open" && n != "Back" && n != "Browse") settable.push_back(i);
    }
    destroy(probe);

    struct Case
    {
        const char* label;
        int program;          // -1: none
        unsigned seed;        // 0: no random values
        std::vector<std::pair<const char*, const char*>> texts;
    };
    const std::vector<Case> cases = {
        {"defaults", -1, 0, {}},
        {"PAD Glass Halo with the region, Steal, Dice Mode and Cutoff moved", 5, 0,
         {{"Start", "12"}, {"Loop End", "70"}, {"Steal", "Quietest"}, {"Dice Mode", "Motion"}, {"Cutoff", "2345"}}},
        {"every parameter random (seed 1)", -1, 1, {{"Source", "Strings"}}},
        {"every parameter random (seed 2)", -1, 2, {{"Source", "Breath"}}},
    };
    int lostTotal = 0, driftNonZero = 0, audioDiffer = 0, moved = 0;
    double worst = 0.0;
    for (const Case& c : cases)
    {
        Plug a = createFrom(old);
        start(a);
        if (c.program >= 0) a.disp(effSetProgram, 0, c.program);
        uint32_t h = c.seed * 2654435761u + 12345u;
        if (c.seed != 0)
            for (int i : settable)
            {
                h ^= h << 13; h ^= h >> 17; h ^= h << 5;
                a.set(i, (float)(h >> 8) / 16777216.0f);
                ++moved;
            }
        for (auto [name, value] : c.texts) a.setText(name, value);
        a.block();
        const std::vector<uint8_t> saved = a.chunk();
        std::vector<float> was;
        for (int i = 0; i < oldCount; ++i) was.push_back(a.get(i));
        destroy(a);

        // The saved state into each build the way the MPC loads a project: open, state, resume.
        Plug b = createFrom(old), n = createFrom(now);
        b.disp(effSetChunk, 0, (VstIntPtr)saved.size(), (void*)saved.data());
        n.disp(effSetChunk, 0, (VstIntPtr)saved.size(), (void*)saved.data());
        start(b);
        start(n);
        int lost = 0;
        for (int i : settable)
            if (n.get(i) != was[(size_t)i])
            {
                if (lost == 0) std::printf("      %s: %s was %g, loads as %g\n", c.label, names[(size_t)i].c_str(), was[(size_t)i], n.get(i));
                ++lost;
            }
        lostTotal += lost;
        driftNonZero += n.get(n.param("Drift")) != 0.0f;
        playChord(b);
        playChord(n);
        double d = b.L.size() == n.L.size() ? 0.0 : 1.0;
        for (size_t i = 0; i < std::min(b.L.size(), n.L.size()); ++i)
            d = std::fmax(d, std::fmax(std::fabs(b.L[i] - n.L[i]), std::fabs(b.R[i] - n.R[i])));
        worst = std::fmax(worst, d);
        audioDiffer += d != 0.0;
        std::printf("      %s: %d values lost, Drift %s, largest sample difference %g\n", c.label, lost,
                    n.text(n.param("Drift")).c_str(), d);
        destroy(b);
        destroy(n);
    }
    check(lostTotal == 0 && driftNonZero == 0,
          "%zu 1.0.0 states (%d random values set) load with all %zu of 1.0.0's settable parameters as they were (%d lost) and Drift at 0 "
          "(%d not)", cases.size(), moved, settable.size(), lostTotal, driftNonZero);
    check(audioDiffer == 0, "and play sample for sample what 1.0.0 plays from them (largest difference %g, %d differ)", worst, audioDiffer);
    gLib = now;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 4)
    {
        std::fprintf(stderr, "usage: drift_check <plume.dylib> <plume 1.0.0 .dylib> <scratch folder>\n");
        return 2;
    }
    const std::string dir = argv[3];
    const std::string root = dir + "/root";
    for (const char* d : {"", "/DriveA"}) mkdir((root + d).c_str(), 0755);
    const std::string drive = root + "/DriveA/";
    writeWav(drive + "a440.wav", 1, 44100, 16, 88200, sine(440, 44100));   // 880 whole cycles: loops seamlessly
    writeWav(drive + "ramp.wav", 1, 44100, 16, 4 * 44100, [](int, size_t i) {
        const double t = (double)i / 44100.0;
        return (float)((0.1 + 0.2 * t) * std::sin(2.0 * kPi * 440.0 * t));
    });
    setenv("PLUME_BROWSE_ROOT", root.c_str(), 1);
    void* now = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    void* old = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
    if (now == nullptr || old == nullptr) { std::fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }
    gLib = now;

    renders(dir);
    clickChecks();
    programChecks();
    stateChecks(now, old);

    std::printf("\n%d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
