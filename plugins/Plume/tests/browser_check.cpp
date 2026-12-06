// browser_check.cpp - desktop test of Plume's sample browser. Drives the native build the way the
// MPC does (host.h).
//
//   .venv/bin/python -I plugins/Plume/tests/browser_check.py     (builds this, then runs it)
//   browser_check <plume.dylib> <scratch folder>
//
// Builds a tree of test WAVs in the scratch folder, points PLUME_BROWSE_ROOT at it, then
// browses, loads, plays, swaps files under held notes and round-trips the state. One line per
// check; exit code 1 if any check failed.

#include "host.h"

namespace {

void writeText(const std::string& path, const char* text)
{
    FILE* fp = std::fopen(path.c_str(), "wb");
    std::fputs(text, fp);
    std::fclose(fp);
}

const char* kLongFolder = "P\xC5\x99\x65p\xC3\xADna\xC4\x8D_velmi_dlouh\xC3\xBD_n\xC3\xA1zev_slo\xC5\xBEky_Kop\xC3\xA1k_2024";

void makeTree(const std::string& root)
{
    for (const char* d : {"", "/DriveA", "/DriveA/Empty", "/DriveA/Tones", "/DriveB", "/DriveB/Many"}) mkdir((root + d).c_str(), 0755);
    mkdir((root + "/DriveB/" + kLongFolder).c_str(), 0755);
    const std::string t = root + "/DriveA/Tones/";
    writeWav(t + "a440_mono16.wav", 1, 44100, 16, 88200, sine(440, 44100));
    writeWav(t + "b660_stereo24.wav", 2, 48000, 24, 96000, sine(660, 48000));
    writeWav(t + "C550_UPPER.WAV", 1, 44100, 16, 88200, sine(550, 44100));
    writeWav(t + "long_70s.wav", 1, 44100, 16, 70 * 44100, sine(330, 44100));
    // Loud first half, quiet second half: the waveform parameters must show it.
    writeWav(t + "step.wav", 1, 44100, 16, 88200, [](int, size_t i) {
        return (float)((i < 44100 ? 0.8 : 0.1) * std::sin(2.0 * kPi * 440.0 * (double)i / 44100.0));
    });
    writeText(t + "broken.wav", "RIFF\x24\x00\x00\x00WAVEjunkjunkjunkjunk");
    writeText(t + "notes.txt", "not audio");
    writeWav(t + ".hidden.wav", 1, 44100, 16, 4410, sine(440, 44100));
    char name[64];
    for (int i = 0; i < 2100; ++i)
    {
        std::snprintf(name, sizeof(name), "/DriveB/Many/s%04d.wav", i);
        writeText(root + name, "");
    }
}

bool validUtf8(const std::string& s)
{
    for (size_t i = 0; i < s.size();)
    {
        const unsigned char c = (unsigned char)s[i];
        const size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (n == 0 || i + n > s.size()) return false;
        for (size_t k = 1; k < n; ++k)
            if (((unsigned char)s[i + k] & 0xC0) != 0x80) return false;
        i += n;
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: browser_check <plume.dylib> <scratch folder>\n");
        return 2;
    }
    const std::string root = std::string(argv[2]) + "/root";
    makeTree(root);
    setenv("PLUME_BROWSE_ROOT", root.c_str(), 1);
    gLib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (gLib == nullptr) { std::fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }

    Plug p = create();
    start(p);
    oldDefaults(p);
    const int kSource = p.param("Source"), kBrowse = p.param("Browse"), kOpen = p.param("Open"), kBack = p.param("Back");
    const int kFile = p.param("File"), kStatus = p.param("Status"), kRow1 = p.param("Row 1"), kWave1 = p.param("Wave 1");
    auto row = [&](Plug& q, int r) { return q.text(kRow1 + r - 1); };
    auto rows = [&](Plug& q) {
        std::string s;
        for (int r = 1; r <= 7; ++r) s += (r > 1 ? " | " : "") + row(q, r);
        return s;
    };
    auto browseTo = [&](Plug& q, int index, int count) { q.set(kBrowse, count > 1 ? (float)index / (float)(count - 1) : 0.0f); q.block(); };
    auto press = [&](Plug& q, int param) { q.set(param, 1.0f); q.block(); };
    // Opens entry `index` and waits for the Status (and, for a load, the File) it should end on.
    auto openAt = [&](Plug& q, int index, int count, const char* status, const char* file = nullptr) {
        browseTo(q, index, count);
        press(q, kOpen);
        return q.until([&] { return q.text(kStatus) == status && (file == nullptr || q.text(kFile) == file); });
    };

    // -- browsing --------------------------------------------------------------------------------
    std::printf("== browsing (root %s)\n", root.c_str());
    check(p.until([&] { return row(p, 4) == "DriveA/"; }), "top level lists the drives: %s", rows(p).c_str());
    check(rows(p) == " |  |  | DriveA/ | DriveB/ |  | ", "top level has no Up, cursor on the first drive");
    const int kFolder = p.param("Folder");
    check(p.text(kFolder) == "drives", "Folder at the top level: \"%s\"", p.text(kFolder).c_str());
    press(p, kOpen);
    check(p.get(kOpen) == 0.0f, "Open is back at 0 one block after the press (%.2f)", p.get(kOpen));
    check(p.until([&] { return row(p, 4) == "Empty/"; }), "Open enters DriveA, cursor on the first entry after Up: %s", rows(p).c_str());
    check(rows(p) == " |  | ../ | Empty/ | Tones/ |  | ", "DriveA rows");
    int before[7];
    for (int r = 0; r < 7; ++r) before[r] = gReports[kRow1 + r].load();
    browseTo(p, 2, 3);
    check(row(p, 4) == "Tones/" && p.text(kBrowse) == "Tones/", "Browse moves the cursor (Browse text %s)", p.text(kBrowse).c_str());
    bool allReported = p.until([&] {
        for (int r = 0; r < 7; ++r)
            if (gReports[kRow1 + r].load() <= before[r]) return false;
        return true;
    }, 1.0);
    check(allReported, "all 7 rows reported to the host (audioMasterAutomate) after the cursor moved");
    press(p, kOpen);
    check(p.until([&] { return row(p, 4) == "a440_mono16"; }), "Open enters Tones: %s", rows(p).c_str());
    check(rows(p) == " |  | ../ | a440_mono16 | b660_stereo24 | broken | C550_UPPER", "Tones rows: WAVs only, case-insensitive order, .WAV listed");
    check(p.text(kFolder) == "DriveA/Tones", "Folder below the top level: \"%s\"", p.text(kFolder).c_str());
    browseTo(p, 6, 7);
    check(rows(p) == "broken | C550_UPPER | long_70s | step |  |  | ", "end of Tones (no notes.txt, no .hidden.wav): %s", rows(p).c_str());

    // -- loading -----------------------------------------------------------------------------------
    std::printf("== loading\n");
    struct Case { int index; const char* file; const char* status; double hz; };
    const Case cases[] = {{1, "a440_mono16", "loaded 2.0 s", 440}, {2, "b660_stereo24", "loaded 2.0 s", 660},
                          {4, "C550_UPPER", "loaded 2.0 s", 550}, {5, "long_70s", "first 60 s used", 330}};
    // One pitch per grain: no random detune, no octave-shifted grains.
    p.set(p.param("Pitch Rnd"), 0.0f);
    p.set(p.param("Shift Amt"), 0.0f);
    for (const Case& c : cases)
    {
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = openAt(p, c.index, 7, c.status, c.file);
        const double took = secondsSince(t0);
        check(ok && p.text(kFile) == c.file && p.text(kSource) == "File", "%s: Status \"%s\", File \"%s\", Source \"%s\" (%.0f ms from Open)",
              c.file, p.text(kStatus).c_str(), p.text(kFile).c_str(), p.text(kSource).c_str(), took * 1000.0);
        p.note(60, true);
        p.render(1.5);
        double share = 0.0;
        const double hz = dominantHz(p, p.L.size() - 44100, 44100, 100, 2000, &share);
        check(std::fabs(hz - c.hz) < 0.01 * c.hz && share > 0.8, "%s: note 60 plays the file: %.1f Hz (expected %.0f), %.0f %% of the power within 25 Hz",
              c.file, hz, c.hz, share * 100.0);
        p.note(60, false);
        p.render(3.0);
    }
    check(openAt(p, 3, 7, "not a WAV") && p.text(kFile) == "long_70s" && p.text(kSource) == "File",
          "broken.wav: Status \"%s\", the playing file stays (%s)", p.text(kStatus).c_str(), p.text(kFile).c_str());
    check(openAt(p, 6, 7, "loaded 2.0 s", "step"), "step.wav loads");
    p.render(0.2);
    float loud = 0, quiet = 0;
    for (int k = 4; k < 15; ++k) loud += p.get(kWave1 + k) / 11.0f;
    for (int k = 18; k < 31; ++k) quiet += p.get(kWave1 + k) / 13.0f;
    check(loud > 0.8f && quiet < 0.25f, "Wave 5..15 show the loud half (mean %.2f), Wave 19..31 the quiet half (mean %.2f)", loud, quiet);
    int waveReports = 0;
    for (int k = 0; k < 32; ++k) waveReports += gReports[kWave1 + k].load() > 0;
    check(waveReports == 32, "all 32 Wave parameters reported to the host (%d)", waveReports);
    const int sourceBefore = gReports[kWave1].load();
    p.set(kSource, 0.0f);
    p.until([&] { return gReports[kWave1].load() > sourceBefore; }, 1.0);
    check(std::fabs(p.get(kWave1 + 20) - quiet) > 0.2f, "Source Aurora shows Aurora's waveform (Wave 21 %.2f)", p.get(kWave1 + 20));

    // -- swapping under held notes ---------------------------------------------------------------
    std::printf("== swapping files under a held chord\n");
    // Pitch Rnd back to its default 8 ct. Shift Amt stays 0: octave-up grains alone reach a 2nd
    // difference near 0.02 and would hide a click of that size.
    p.set(p.param("Pitch Rnd"), std::pow(8.0f / 1200.0f, 0.35f));
    const char* swapFile[3] = {nullptr, "a440_mono16", "b660_stereo24"};
    auto steady = [&](int index) {
        openAt(p, index, 7, "loaded 2.0 s", swapFile[index]);
        p.set(kSource, 1.0f);
        for (int n : {60, 64, 67}) p.note(n, true);
        p.render(2.0);
        const double m = maxD2(p, p.L.size() - 44100, p.L.size());
        for (int n : {60, 64, 67}) p.note(n, false);
        p.render(3.5);
        return m;
    };
    const double baseA = steady(1), baseB = steady(2);
    for (int n : {60, 64, 67}) p.note(n, true);
    p.render(1.5);
    const size_t swapFrom = p.L.size();
    int swaps = 0;
    for (int s = 0; s < 8; ++s)
    {
        swaps += openAt(p, 1 + s % 2, 7, "loaded 2.0 s", swapFile[1 + s % 2]);
        p.render(0.05 + 0.04 * s);   // sometimes within one grain of the last swap
    }
    p.render(0.5);
    const double swapMax = maxD2(p, swapFrom, p.L.size());
    const double limit = 1.5 * std::fmax(baseA, baseB);
    check(swaps == 8 && nonFinite(p, 0) == 0, "%d swaps under a 3-note chord, no NaN/Inf in %.1f s of output", swaps, (double)p.L.size() / kSr);
    check(swapMax <= limit, "no click: largest 2nd difference while swapping %.4f, steady a440 %.4f, steady b660 %.4f (limit 1.5x = %.4f)",
          swapMax, baseA, baseB, limit);
    // The detector itself: a 0.02 step added to the steady output must exceed the limit.
    {
        Plug q = p;
        const size_t at = swapFrom + 1000;
        for (size_t i = at; i < at + 64; ++i) { q.L[i] += 0.02f; }
        check(maxD2(q, swapFrom, p.L.size()) > limit, "a 0.02 step in the output would be caught (%.4f > %.4f)", maxD2(q, swapFrom, p.L.size()), limit);
    }
    for (int n : {60, 64, 67}) p.note(n, false);
    p.render(3.5);

    // -- Back, Up, edges -----------------------------------------------------------------------------
    std::printf("== back, up and edges\n");
    press(p, kBack);
    check(p.until([&] { return row(p, 4) == "Tones/"; }), "Back goes to DriveA with the cursor on the folder it came from: %s", rows(p).c_str());
    browseTo(p, 0, 3);
    press(p, kOpen);
    check(p.until([&] { return row(p, 4) == "DriveA/"; }), "Open on ../ goes to the top, cursor on DriveA/: %s", rows(p).c_str());
    press(p, kBack);
    p.render(0.2);
    check(row(p, 4) == "DriveA/" && rows(p) == " |  |  | DriveA/ | DriveB/ |  | ", "Back at the top does nothing");
    browseTo(p, 1, 2);
    press(p, kOpen);
    check(p.until([&] { return row(p, 4) == "Many/"; }), "DriveB: %s", rows(p).c_str());
    const std::string longRow = row(p, 5);
    check(longRow.size() <= 31 && validUtf8(longRow) && longRow.back() == '/' && longRow.find("..") != std::string::npos,
          "long UTF-8 folder name fits in %zu bytes, valid UTF-8: %s", longRow.size(), longRow.c_str());
    press(p, kOpen);
    check(p.until([&] { return p.text(kStatus) == "first 2048 shown"; }), "2100 WAVs: Status \"%s\"", p.text(kStatus).c_str());
    p.set(kBrowse, 1.0f);
    p.block();
    check(row(p, 4) == "s2047" && row(p, 5).empty(), "the last of 2048 kept entries is s2047: %s", rows(p).c_str());
    check(openAt(p, 1, 2049, "not a WAV"), "an empty .wav says \"%s\"", p.text(kStatus).c_str());
    press(p, kBack);
    p.until([&] { return row(p, 4) == "Many/"; });
    browseTo(p, 2, 3);
    press(p, kOpen);
    p.until([&] { return p.text(kStatus) == "no WAVs here"; });
    check(p.text(kStatus) == "no WAVs here" && rows(p) == " |  |  | ../ |  |  | ", "an empty folder: %s, Status \"%s\"", rows(p).c_str(), p.text(kStatus).c_str());
    const int programBrowse = (int)std::lround(p.get(kBrowse) * 1000);
    p.disp(effSetProgram, 0, p.program("CLOUD Glass Cloud"));
    p.render(0.1);
    check((int)std::lround(p.get(kBrowse) * 1000) == programBrowse && p.text(kSource) == "Glass", "a program change sets Source (%s) and leaves Browse alone",
          p.text(kSource).c_str());

    // -- state -----------------------------------------------------------------------------------
    std::printf("== state\n");
    press(p, kBack);
    p.until([&] { return row(p, 4).size() > 20; });
    press(p, kBack);
    p.until([&] { return row(p, 4) == "DriveB/"; });
    browseTo(p, 0, 2);
    press(p, kOpen);
    p.until([&] { return row(p, 4) == "Empty/"; });
    browseTo(p, 2, 3);
    press(p, kOpen);
    p.until([&] { return row(p, 4) == "a440_mono16"; });
    check(openAt(p, 4, 7, "loaded 2.0 s", "C550_UPPER"), "C550_UPPER.WAV loaded for the state test");
    const std::vector<uint8_t> saved = p.chunk();
    const std::string savedRows = rows(p);
    {
        Plug q = create();   // like a project load: the state arrives before prepare
        q.disp(effSetChunk, 0, (VstIntPtr)saved.size(), (void*)saved.data());
        start(q);
        const bool ok = q.until([&] { return q.text(kStatus) == "loaded 2.0 s"; });
        check(ok && q.text(kFile) == "C550_UPPER" && q.text(kSource) == "File" && rows(q) == savedRows,
              "restored: File \"%s\", Status \"%s\", Source \"%s\", rows %s", q.text(kFile).c_str(), q.text(kStatus).c_str(),
              q.text(kSource).c_str(), rows(q).c_str());
        q.set(q.param("Pitch Rnd"), 0.0f);
        q.set(q.param("Shift Amt"), 0.0f);
        q.note(60, true);
        q.render(1.5);
        double share = 0.0;
        const double hz = dominantHz(q, q.L.size() - 44100, 44100, 100, 2000, &share);
        check(std::fabs(hz - 550.0) < 5.5, "restored instance plays the file: %.1f Hz", hz);
        destroy(q);
    }
    // A project whose file has gone: Status says so, File is empty and plays Aurora, the path stays.
    const std::string gone = root + "/DriveA/Tones/gone.wav";
    writeWav(gone, 1, 44100, 16, 44100, sine(880, 44100));
    press(p, kBack);
    p.until([&] { return row(p, 4) == "Tones/"; });
    press(p, kOpen);
    p.until([&] { return row(p, 4) == "a440_mono16"; });
    check(openAt(p, 5, 8, "loaded 1.0 s", "gone"), "gone.wav loaded before it is deleted");
    const std::vector<uint8_t> withGone = p.chunk();
    std::remove(gone.c_str());
    {
        Plug q = create();
        q.disp(effSetChunk, 0, (VstIntPtr)withGone.size(), (void*)withGone.data());
        start(q);
        const bool ok = q.until([&] { return q.text(kStatus) == "file missing"; });
        q.note(60, true);
        q.render(1.5);
        const double level = rmsDb(q, q.L.size() - 44100, q.L.size());
        check(ok && q.text(kFile) == "none" && level > -40.0, "missing file: Status \"%s\", File \"%s\", plays the factory source at %.1f dB RMS",
              q.text(kStatus).c_str(), q.text(kFile).c_str(), level);
        const std::vector<uint8_t> again = q.chunk();
        check(std::string(again.end() - 20, again.end()).find("gone.wav") != std::string::npos, "saving it again keeps the missing file's path");
        destroy(q);
    }

    // -- lifecycle -------------------------------------------------------------------------------
    std::printf("== lifecycle\n");
    {
        Plug q = create();
        start(q);
        q.until([&] { return row(q, 4) == "DriveA/"; });
        press(q, kOpen);
        q.until([&] { return row(q, 4) == "Empty/"; });
        browseTo(q, 2, 3);
        press(q, kOpen);
        q.until([&] { return row(q, 4) == "a440_mono16"; });
        browseTo(q, 5, 7);
        press(q, kOpen);
        const bool loading = q.until([&] { return q.text(kStatus) == "loading..."; }, 1.0);
        const auto t0 = std::chrono::steady_clock::now();
        destroy(q);
        const double ms = secondsSince(t0) * 1000.0;
        // Reading and building the first 60 s takes about 60 ms here, and the loader pauses 15 ms
        // between passes; a close cancels the one and cuts the other short.
        check(loading && ms < 10.0, "closing an instance while it loads long_70s.wav (Status \"loading...\": %s) returns in %.2f ms (limit 10)",
              loading ? "yes" : "no", ms);
    }
    destroy(p);

    std::printf("\n%d passed, %d failed\n", gPassed, gFailed);
    return gFailed ? 1 : 0;
}
