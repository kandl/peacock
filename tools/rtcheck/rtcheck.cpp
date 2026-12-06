// rtcheck.cpp - drives a plugin's native build the way the MPC does and counts, through the
// interposer (interpose.c), every allocation, free, lock, wait, file call, log write and thread
// start the plugin makes on the audio thread.
//
//   rtcheck <lib> [--blocks 32,128,512] [--set Name=value]... [--skip Name]... [--browse n]
//                 [--realtime "Name=value[,Name=value]"]...
//
// --realtime adds a step to a scenario played in real time, for work a plugin's own thread hands
// to the audio thread (Loom's Smear banks): the step's values are written from the screen, then
// blocks play at the audio rate until the Status has shown "Weaving" and stopped, or 8 s.
//
// --set holds a parameter at a value through every program change and state load and leaves it
// out of the sweep; --skip leaves a parameter out of the sweep (and Dice, for "Dice").
//
// Two scopes are counted, both on the one thread this host plays audio on:
//   process   inside processReplacing: the SDK's glue, reset() after a program or state load,
//             and the plugin's process().
//   outside   the audio thread's calls between blocks: setParameter (the MPC delivers screen
//             and knob moves there, docs/host-contract.md "Threads") and effProcessEvents.
// Program changes, state save and load, suspend and resume are UI-thread calls on the MPC and
// are made here with counting off; what they defer to the audio thread (reset()) is counted.
//
// Each block size runs the same scenarios: warmup, every program while notes sound, Dice in every
// Dice Mode, every parameter swept fast (except --skip), a MIDI storm, transport start/stop and
// tempo jumps, state reload while playing, block sizes varying below the announced one, suspend
// and resume. --browse n adds a file load the MPC's way (Browse, Open, Source written between
// blocks, the loader running in real time) over a test folder of n WAVs, which the caller names
// in the plugin's <NAME>_BROWSE_ROOT before this starts.
//
// Prints one JSON object: counts per scenario and scope, and each distinct call site with its
// raw frames (image, load address, address, symbol) for the caller to resolve to file:line.

#include "mpc_vst2_abi.h"
#include "rtcheck.h"

#include <cxxabi.h>
#include <dlfcn.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr double kSr = 44100.0;
constexpr int kMaxEvents = 1024;

struct Clock
{
    double samplePos = 0.0, bpm = 120.0, ppqOffset = 0.0;
    bool playing = true, tempoValid = true;
    int block = 128;
    VstTimeInfo time{};
} g;

VstIntPtr hostCallback(AEffect*, VstInt32 opcode, VstInt32, VstIntPtr, void* ptr, float)
{
    // Runs inside the counted scopes: nothing here may allocate, lock or write.
    switch (opcode)
    {
        case audioMasterVersion: return 2400;
        case audioMasterGetSampleRate: return (VstIntPtr)kSr;
        case audioMasterGetBlockSize: return g.block;
        case audioMasterGetTime:
        {
            VstTimeInfo& t = g.time;
            std::memset(&t, 0, sizeof(t));
            t.samplePos = g.samplePos;
            t.sampleRate = kSr;
            t.tempo = g.bpm;
            t.ppqPos = g.ppqOffset + g.samplePos / kSr * g.bpm / 60.0;
            t.barStartPos = std::floor(t.ppqPos / 4.0) * 4.0;
            t.timeSigNumerator = 4;
            t.timeSigDenominator = 4;
            t.flags = kVstTimeSigValid | kVstPpqPosValid | kVstBarsValid | (g.tempoValid ? kVstTempoValid : 0) |
                      (g.playing ? kVstTransportPlaying : 0);
            return (VstIntPtr)&t;
        }
        case audioMasterCanDo:
        {
            const char* q = static_cast<const char*>(ptr);
            if (q && (!std::strcmp(q, "sendVstTimeInfo") || !std::strcmp(q, "sendVstEvents") ||
                      !std::strcmp(q, "sendVstMidiEvent") || !std::strcmp(q, "receiveVstEvents")))
                return 1;
            return 0;
        }
        default: return 0;
    }
}

struct Rng
{
    uint32_t s = 0x9E3779B9u;
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float uni() { return (float)(next() >> 8) * (1.0f / 16777216.0f); }
    int range(int lo, int hi) { return lo + (int)(next() % (uint32_t)(hi - lo + 1)); }
};

// Scenario names live here for the whole run: the interposer keeps the pointer of the first
// scenario that reached each site.
std::set<std::string> gLabels;
const char* label(const std::string& s) { return gLabels.insert(s).first->c_str(); }

struct Counts { long c[RT_NUM_SCOPES][RT_NUM_KINDS]; };
Counts snapshot()
{
    Counts k;
    for (int s = 0; s < RT_NUM_SCOPES; ++s)
        for (int i = 0; i < RT_NUM_KINDS; ++i) k.c[s][i] = rtcheck_count(s, i);
    return k;
}

struct Options
{
    std::string lib;
    std::vector<int> blocks = {32, 128, 512};
    std::vector<std::pair<std::string, std::string>> sets;
    std::set<std::string> skip;
    int browse = 0;
    std::vector<std::string> realtime;   // steps for scenarioRealtime
};

class Host
{
public:
    AEffect* e = nullptr;
    bool instrument = false;
    int nIn = 0, nOut = 2;
    std::vector<std::vector<float>> bufs;
    std::vector<float*> ins, outs;
    std::vector<uint8_t> evStorage = std::vector<uint8_t>(sizeof(VstEvents) + sizeof(VstEvent*) * kMaxEvents, 0);
    std::vector<VstMidiEvent> midi = std::vector<VstMidiEvent>(kMaxEvents);
    int numMidi = 0;
    Rng rng;
    int scenarioId = RT_MAX_SCENARIOS - 1;   // groups the counts
    const char* scenario = "";               // names the first call at a site: scenario and detail
    std::string at;                          // "@<block size>", appended to labels
    long blocks = 0;
    void tag(const std::string& detail) { scenario = label(detail + at); }
    std::vector<int> chord = {48, 55, 60, 64, 67, 72};
    long nonfinite = 0;
    std::string firstNonfinite;   // the label of the first block that put out a NaN or infinity

    VstIntPtr disp(VstInt32 op, VstInt32 index = 0, VstIntPtr value = 0, void* ptr = nullptr, float opt = 0.0f)
    {
        return e->dispatcher(e, op, index, value, ptr, opt);
    }
    std::string text(VstInt32 op, int index)
    {
        char buf[256] = {0};
        disp(op, index, 0, buf);
        return buf;
    }
    int param(const std::string& name)
    {
        for (int i = 0; i < e->numParams; ++i)
            if (text(effGetParamName, i) == name) return i;
        return -1;
    }
    int steps(int i)   // choices or integer steps; 0 for a continuous parameter
    {
        VstParameterProperties pp{};
        if (!disp(effGetParameterProperties, i, 0, &pp)) return 0;
        if (pp.flags & kVstParameterIsSwitch) return 1;
        if (pp.flags & kVstParameterUsesIntegerMinMax) return pp.maxInteger - pp.minInteger;
        return 0;
    }

    // ---- the audio thread ---------------------------------------------------------------------
    void setParam(int i, float v)   // a screen or knob move: audio thread, between blocks
    {
        rtcheck_enter(RT_SCOPE_OUTSIDE, scenarioId, scenario);
        e->setParameter(e, i, v);
        rtcheck_leave();
    }
    void addMidi(uint8_t st, int d1, int d2, int offset)
    {
        if (numMidi >= kMaxEvents) return;
        VstMidiEvent& m = midi[(size_t)numMidi];
        std::memset(&m, 0, sizeof(m));
        m.type = kVstMidiType;
        m.byteSize = sizeof(VstMidiEvent);
        m.deltaFrames = offset;
        m.midiData[0] = (char)st;
        m.midiData[1] = (char)(d1 & 0x7F);
        m.midiData[2] = (char)(d2 & 0x7F);
        reinterpret_cast<VstEvents*>(evStorage.data())->events[numMidi] = reinterpret_cast<VstEvent*>(&m);
        ++numMidi;
    }
    void chordOn(int vel = 100) { for (int n : chord) addMidi(0x90, n, vel, 0); }
    void chordOff() { for (int n : chord) addMidi(0x80, n, 0, 0); }

    void block(int n)
    {
        for (int c = 0; c < (int)bufs.size(); ++c)
        {
            float* b = bufs[(size_t)c].data();
            for (int i = 0; i < n; ++i)
            {
                if (instrument || c >= 2) { b[i] = 0.0f; continue; }
                // The effects' input: a 110 Hz tone and a noise hit every quarter second.
                const double t = (g.samplePos + i) / kSr;
                const double hit = std::fmod(t, 0.25);
                b[i] = 0.3f * (float)std::sin(2.0 * M_PI * (110.0 + 3.0 * c) * t) + (hit < 0.05 ? 0.5f * (rng.uni() * 2.0f - 1.0f) * (float)(1.0 - hit / 0.05) : 0.0f);
            }
            outs[(size_t)c] = b;
        }
        for (int c = 0; c < nIn; ++c) ins[(size_t)c] = bufs[(size_t)c].data();
        if (numMidi > 0)
        {
            VstEvents* evs = reinterpret_cast<VstEvents*>(evStorage.data());
            evs->numEvents = numMidi;
            for (int k = 0; k < numMidi; ++k) midi[(size_t)k].deltaFrames = std::min(midi[(size_t)k].deltaFrames, n - 1);
            rtcheck_enter(RT_SCOPE_OUTSIDE, scenarioId, scenario);
            disp(effProcessEvents, 0, 0, evs);
            rtcheck_leave();
            numMidi = 0;
        }
        rtcheck_enter(RT_SCOPE_PROCESS, scenarioId, scenario);
        e->processReplacing(e, ins.data(), outs.data(), n);
        rtcheck_leave();
        const long before = nonfinite;
        for (int c = 0; c < nOut; ++c)
            for (int i = 0; i < n; ++i)
                if (!std::isfinite(outs[(size_t)c][i])) ++nonfinite;
        if (nonfinite > before && firstNonfinite.empty()) firstNonfinite = scenario;
        g.samplePos += n;
        ++blocks;
    }
    void play(double seconds, int blockFrames = 0)
    {
        const int b = blockFrames > 0 ? blockFrames : g.block;
        for (double done = 0.0; done < seconds; done += b / kSr) block(b);
    }

    // ---- the UI thread (counting off) ---------------------------------------------------------
    // --set values hold through every program change and state load (UI-thread writes).
    std::vector<std::pair<int, float>> pins;
    void applyPins() { for (const auto& p : pins) e->setParameter(e, p.first, p.second); }
    void setProgram(int p) { disp(effSetProgram, 0, p); applyPins(); }
    void prepare(int blockSize)
    {
        g.block = blockSize;
        disp(effMainsChanged, 0, 0);
        disp(effSetSampleRate, 0, 0, nullptr, (float)kSr);
        disp(effSetBlockSize, 0, blockSize);
        disp(effMainsChanged, 0, 1);
        // The MPC nudges parameter 0 on every prepare. Which thread does it is not documented:
        // counted as an audio-thread write, the stricter reading.
        const float v = e->getParameter(e, 0);
        setParam(0, v < 0.5f ? 1.0f : 0.0f);
        setParam(0, v);
    }
    std::vector<uint8_t> chunk()
    {
        void* data = nullptr;
        const VstIntPtr size = disp(effGetChunk, 0, 0, &data);
        const uint8_t* b = static_cast<const uint8_t*>(data);
        return b ? std::vector<uint8_t>(b, b + size) : std::vector<uint8_t>();
    }
    void loadChunk(std::vector<uint8_t>& c) { if (!c.empty()) disp(effSetChunk, 0, (VstIntPtr)c.size(), c.data()); applyPins(); }
};

// ---- scenarios --------------------------------------------------------------------------------

void scenarioPrograms(Host& h)
{
    h.chordOn();
    for (int p = 0; p < h.e->numPrograms; ++p)
    {
        h.tag("programs:" + std::to_string(p) + " " + h.text(effGetProgramNameIndexed, p));
        h.setProgram(p);
        h.play(0.12);
        h.chordOff();
        h.chordOn(40 + p % 80);
        h.play(0.12);
    }
    h.chordOff();
    h.setProgram(0);
    h.play(0.2);
}

void scenarioDice(Host& h, const Options& o)
{
    const int dice = h.param("Dice"), mode = h.param("Dice Mode");
    if (dice < 0 || o.skip.count("Dice")) return;
    const int modes = mode >= 0 ? std::max(1, h.steps(mode)) : 0;
    h.chordOn();
    for (int m = 0; m <= modes; ++m)
    {
        if (mode >= 0) h.setParam(mode, modes > 0 ? (float)m / (float)modes : 0.0f);
        h.tag("dice:" + (mode >= 0 ? h.text(effGetParamDisplay, mode) : std::string("press")));
        for (int k = 0; k < 8; ++k)
        {
            h.setParam(dice, 1.0f);
            h.play(0.06);
            h.setParam(dice, 0.0f);   // the MPC's button release; most plugins clear it themselves
            h.play(0.06);
            if (k == 4) { h.chordOff(); h.chordOn(); }
        }
    }
    h.chordOff();
    h.setProgram(0);
    h.play(0.2);
}

void scenarioSweep(Host& h, const Options& o)
{
    h.setProgram(0);
    std::vector<float> init((size_t)h.e->numParams);
    for (int i = 0; i < h.e->numParams; ++i) init[(size_t)i] = h.e->getParameter(h.e, i);
    for (int i = 0; i < h.e->numParams; ++i)
    {
        const std::string name = h.text(effGetParamName, i);
        if (o.skip.count(name) || name == "Dice") continue;
        h.tag("sweep:" + name);
        h.chordOff();
        h.chordOn();
        const int n = 24;   // up and down in 48 blocks: a fast knob turn at any block size
        for (int k = 0; k <= 2 * n; ++k)
        {
            h.setParam(i, k <= n ? (float)k / n : (float)(2 * n - k) / n);
            h.block(g.block);
        }
        for (int k = 0; k < 4; ++k) { h.setParam(i, (float)(k & 1)); h.block(g.block); }   // jumps
        h.setParam(i, init[(size_t)i]);
        h.play(0.03);
    }
    h.chordOff();
    h.setProgram(0);
    h.play(0.2);
}

void scenarioStorm(Host& h)
{
    double t = 0.0;
    int k = 0;
    while (t < 1.5)
    {
        const int n = h.rng.range(0, 12);
        for (int j = 0; j < n; ++j)
        {
            const int note = h.rng.range(0, 127), off = h.rng.range(0, g.block - 1);
            if (h.rng.uni() < 0.55f) h.addMidi(0x90, note, h.rng.range(1, 127), off);
            else h.addMidi(0x80, note, h.rng.range(0, 64), off);
        }
        if (k % 8 == 0) h.addMidi(0xB0, 64, (k / 8) % 2 ? 0 : 127, 0);        // sustain
        if (k % 3 == 0) h.addMidi(0xE0, 0, h.rng.range(0, 127), 0);           // pitch bend
        if (k % 5 == 0) h.addMidi(0xB0, 1, h.rng.range(0, 127), 0);           // mod wheel
        if (k % 7 == 0) h.addMidi(0xD0, h.rng.range(0, 127), 0, 0);           // aftertouch
        if (k % 11 == 0) h.addMidi(0x90, 60, 0, 0);                           // velocity-0 note on
        h.block(g.block);
        t += g.block / kSr;
        ++k;
    }
    for (int note = 0; note < 128; ++note) h.addMidi(0x90, note, 100, 0);    // every key at once
    h.play(0.3);
    h.addMidi(0xB0, 64, 0, 0);
    h.addMidi(0xB0, 123, 0, 0);                                              // all notes off
    h.addMidi(0xB0, 120, 0, 0);                                              // all sound off
    for (int note = 0; note < 128; ++note) h.addMidi(0x80, note, 0, 0);
    h.play(0.3);
}

void scenarioTransport(Host& h)
{
    const double tempos[] = {120.0, 60.0, 174.0, 90.0, 200.0, 33.0};
    h.chordOn();
    for (int k = 0; k < 20; ++k)
    {
        g.playing = (k % 2) == 0;
        if (k % 3 == 0) g.bpm = tempos[(k / 3) % 6];
        if (k % 5 == 4) g.ppqOffset -= 7.5;   // a loop jumps back
        g.tempoValid = k != 13;
        h.play(0.1);
    }
    g.playing = true;
    g.tempoValid = true;
    g.bpm = 120.0;
    h.chordOff();
    h.play(0.2);
}

void scenarioState(Host& h)
{
    const int np = h.e->numPrograms;
    h.chordOn();
    for (int k = 0; k < 4 && k < np; ++k)
    {
        h.setProgram((k * 7 + 3) % np);
        h.play(0.05);
        std::vector<uint8_t> c = h.chunk();
        h.setProgram((k * 5 + 1) % np);
        h.play(0.05);
        h.loadChunk(c);   // a project or preset load while the notes sound
        h.play(0.15);
    }
    h.chordOff();
    h.setProgram(0);
    h.play(0.2);
}

void scenarioVarying(Host& h)
{
    h.chordOn();
    double t = 0.0;
    int k = 0;
    while (t < 1.5)
    {
        const int n = h.rng.range(1, g.block);
        if (++k % 40 == 0) { h.chordOff(); h.chordOn(); }
        h.block(n);
        t += n / kSr;
    }
    h.chordOff();
    h.play(0.2);
}

void scenarioSuspend(Host& h)
{
    h.chordOn();
    for (int k = 0; k < 3; ++k)
    {
        h.play(0.1);
        h.prepare(g.block);   // suspend, prepare, resume and the parameter-0 nudge
    }
    h.chordOff();
    h.play(0.2);
}

// A file load the MPC's way: Browse, Open and Source are screen writes on the audio thread between
// blocks; the loader thread reads the WAV; process() takes it. Blocks run in real time while the
// loader works so the hand-over happens mid-playback, as on the device. The browse root holds one
// folder (the top level lists drives, folders only) with `files` WAVs in it: Open enters it, and
// its listing is Up then the WAVs.
std::string gBrowseLog, gRealtimeLog;
void scenarioBrowse(Host& h, int files)
{
    const int kBrowse = h.param("Browse"), kOpen = h.param("Open"), kStatus = h.param("Status");
    const int kBack = h.param("Back"), kFile = h.param("File");
    int kSource = h.param("Source");
    if (kSource < 0) kSource = h.param("Texture");
    if (kBrowse < 0 || kOpen < 0 || kStatus < 0 || files < 1) return;
    // Blocks in real time until done(text of param) or 4 s; logs what the screen shows.
    auto waitUntil = [&](const char* what, int param, const std::function<bool(const std::string&)>& done) {
        const auto t0 = std::chrono::steady_clock::now();
        std::string s;
        bool ok = false;
        while (!ok && std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 4.0)
        {
            h.block(g.block);
            std::this_thread::sleep_for(std::chrono::microseconds((int)(1e6 * g.block / kSr)));
            s = h.text(effGetParamDisplay, param);
            ok = done(s);
        }
        gBrowseLog += std::string(gBrowseLog.empty() ? "" : "; ") + what + h.at + (ok ? " -> " : " -> TIMEOUT ") + "\"" + s + "\"";
    };
    // The test folder's WAVs, in listing order after Up: the File text shows the name without .wav.
    const char* names[] = {"", "a_tone", "b_tone"};
    auto loadedAs = [&](int index) {
        return [&, index](const std::string& status) {
            return (status.find("loaded") != std::string::npos || status.find("used") != std::string::npos) &&
                   (kFile < 0 || index > 2 || h.text(effGetParamDisplay, kFile) == names[index]);
        };
    };
    auto open = [&](int index, const char* what) {   // index 1..files in the folder's listing
        h.tag(std::string("browse:") + what);
        h.setParam(kBrowse, (float)index / (float)files);
        h.play(0.02);
        h.setParam(kOpen, 1.0f);
        waitUntil(what, kStatus, loadedAs(index));
    };
    float fileValue = -1.0f;
    if (kSource >= 0)
    {
        const float before = h.e->getParameter(h.e, kSource);
        char file[] = "File";
        if (h.disp(effString2Parameter, kSource, 0, file)) fileValue = h.e->getParameter(h.e, kSource);
        h.e->setParameter(h.e, kSource, before);
    }
    h.chordOn();
    h.play(0.3);
    const int kFolder = h.param("Folder");
    if (kFolder >= 0)   // into the test folder, from wherever the last block size left the browser
    {
        h.tag("browse:enter folder");
        if (kBack >= 0 && h.text(effGetParamDisplay, kFolder) != "drives")
        {
            h.setParam(kBack, 1.0f);
            waitUntil("back to drives", kFolder, [](const std::string& s) { return s == "drives"; });
        }
        h.setParam(kBrowse, 0.0f);
        h.play(0.02);
        h.setParam(kOpen, 1.0f);
        waitUntil("enter folder", kFolder, [](const std::string& s) { return s != "drives" && !s.empty(); });
    }
    open(1, "open 1");
    h.play(0.3);
    if (kSource >= 0)   // every source while it plays, then back to the file
    {
        h.tag("browse:source change");
        const int n = std::max(1, h.steps(kSource));
        for (int k = 0; k <= n; ++k) { h.setParam(kSource, (float)k / (float)n); h.play(0.1); }
        if (fileValue >= 0.0f) h.setParam(kSource, fileValue);
        h.play(0.1);
    }
    if (files > 1) open(2, "replace with 2");
    h.chordOff();
    h.chordOn();
    open(1, "replace with 1");
    h.tag("browse:state reload");
    std::vector<uint8_t> c = h.chunk();
    h.setProgram(1 % std::max(1, h.e->numPrograms));
    h.play(0.1);
    h.loadChunk(c);   // a project reload: the file is queued again
    waitUntil("state reload", kStatus, loadedAs(1));
    h.chordOff();
    h.play(0.3);
}

// Background work handed over mid-playback: each step writes "Name=value" settings from the screen
// (the audio thread) and plays in real time while the plugin's own thread works, until the Status
// has shown "Weaving" and then stopped (the work was taken at block start), or 8 s.
void scenarioRealtime(Host& h, const std::vector<std::string>& steps)
{
    const int kStatus = h.param("Status");
    h.chordOn();
    for (const std::string& step : steps)
    {
        h.tag("realtime:" + step);
        for (size_t p = 0; p < step.size();)
        {
            size_t q = step.find(',', p);
            if (q == std::string::npos) q = step.size();
            const std::string one = step.substr(p, q - p);
            p = q + 1;
            const size_t eq = one.find('=');
            const int i = eq == std::string::npos ? -1 : h.param(one.substr(0, eq));
            if (i < 0) { gRealtimeLog += "; no parameter in " + one; continue; }
            const float before = h.e->getParameter(h.e, i);   // the plain value's normalised form, then a screen write
            std::vector<char> v(one.begin() + (long)eq + 1, one.end());
            v.push_back('\0');
            h.disp(effString2Parameter, i, 0, v.data());
            const float target = h.e->getParameter(h.e, i);
            h.e->setParameter(h.e, i, before);
            h.setParam(i, target);
        }
        const auto t0 = std::chrono::steady_clock::now();
        bool busy = false, done = false;
        std::string s;
        while (!done && std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 8.0)
        {
            h.block(g.block);
            std::this_thread::sleep_for(std::chrono::microseconds((int)(1e6 * g.block / kSr)));
            s = kStatus >= 0 ? h.text(effGetParamDisplay, kStatus) : std::string();
            const bool weaving = s.find("Weaving") != std::string::npos;
            busy = busy || weaving;
            done = busy && !weaving;
        }
        gRealtimeLog += std::string(gRealtimeLog.empty() ? "" : "; ") + step + h.at + (done ? " -> taken, Status \"" : " -> no hand-over seen, Status \"") + s + "\"";
    }
    h.chordOff();
    h.setProgram(0);
    h.play(0.2);
}

// ---- output -----------------------------------------------------------------------------------

std::string esc(const std::string& s)
{
    std::string o;
    for (char c : s)
    {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char)c < 0x20) o += ' ';
        else o += c;
    }
    return o;
}

std::string countsJson(const Counts& a, const Counts& b, int scope)
{
    std::string s = "{";
    bool first = true;
    for (int k = 0; k < RT_NUM_KINDS; ++k)
    {
        const long d = b.c[scope][k] - a.c[scope][k];
        if (!d) continue;
        s += std::string(first ? "" : ", ") + "\"" + rtcheck_kind_name(k) + "\": " + std::to_string(d);
        first = false;
    }
    return s + "}";
}

void usage()
{
    std::fprintf(stderr, "usage: rtcheck <lib> [--blocks 32,128,512] [--set Name=value]... [--skip Name]... [--browse n]\n"
                         "               [--realtime \"Name=value[,Name=value]\"]...\n");
    std::exit(2);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) usage();
    Options o;
    o.lib = argv[1];
    for (int i = 2; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) usage(); return argv[++i]; };
        if (a == "--blocks")
        {
            o.blocks.clear();
            const std::string s = next();
            for (size_t p = 0; p < s.size();) { o.blocks.push_back(std::atoi(s.c_str() + p)); p = s.find(',', p); if (p == std::string::npos) break; ++p; }
        }
        else if (a == "--set")
        {
            const std::string s = next();
            const size_t eq = s.find('=');
            if (eq == std::string::npos) usage();
            o.sets.push_back({s.substr(0, eq), s.substr(eq + 1)});
        }
        else if (a == "--skip") o.skip.insert(next());
        else if (a == "--browse") o.browse = std::atoi(next().c_str());
        else if (a == "--realtime") o.realtime.push_back(next());
        else usage();
    }

    void* lib = dlopen(o.lib.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib) { std::fprintf(stderr, "rtcheck: dlopen failed: %s\n", dlerror()); return 2; }
    typedef AEffect* (*Entry)(audioMasterCallback);
    Entry entry = (Entry)dlsym(lib, "VSTPluginMain");
    if (!entry) { std::fprintf(stderr, "rtcheck: no VSTPluginMain\n"); return 2; }
    rtcheck_target((const void*)entry);

    Host h;
    h.e = entry(&hostCallback);
    if (!h.e) { std::fprintf(stderr, "rtcheck: VSTPluginMain returned null\n"); return 2; }
    h.instrument = (h.e->flags & effFlagsIsSynth) != 0;
    h.nIn = std::max(h.e->numInputs, 0);
    h.nOut = std::max(h.e->numOutputs, 2);
    const int maxBlock = *std::max_element(o.blocks.begin(), o.blocks.end());
    h.bufs.assign((size_t)std::max(h.nIn, h.nOut), std::vector<float>((size_t)maxBlock, 0.0f));
    h.ins.assign((size_t)std::max(h.nIn, 1), nullptr);
    h.outs.assign((size_t)h.nOut, nullptr);

    h.disp(effOpen);
    h.disp(effSetSampleRate, 0, 0, nullptr, (float)kSr);
    h.disp(effSetBlockSize, 0, o.blocks[0]);
    h.disp(effOpen);   // the MPC opens twice
    h.setProgram(0);
    for (const auto& s : o.sets)
    {
        const int i = h.param(s.first);
        std::vector<char> v(s.second.begin(), s.second.end());
        v.push_back('\0');
        if (i < 0 || !h.disp(effString2Parameter, i, 0, v.data()))
        { std::fprintf(stderr, "rtcheck: cannot set %s=%s\n", s.first.c_str(), s.second.c_str()); return 2; }
        h.pins.push_back({i, h.e->getParameter(h.e, i)});
        o.skip.insert(s.first);
    }

    struct Row { std::string name; double seconds; long blocks, nonfinite; Counts a, b; };
    std::vector<Row> rows;
    auto run = [&](const std::string& name, const std::function<void()>& f) {
        h.scenarioId = std::min((int)rows.size(), RT_MAX_SCENARIOS - 1);
        h.tag(name);
        Row r{name + h.at, 0.0, 0, 0, snapshot(), {}};
        const double t0 = g.samplePos;
        const long b0 = h.blocks, n0 = h.nonfinite;
        f();
        r.b = snapshot();
        r.seconds = (g.samplePos - t0) / kSr;
        r.blocks = h.blocks - b0;
        r.nonfinite = h.nonfinite - n0;
        rows.push_back(r);
    };

    for (int b : o.blocks)
    {
        h.at = "@" + std::to_string(b);
        run("prepare", [&] { h.prepare(b); h.setProgram(0); });
        run("warmup", [&] { h.chordOn(); h.play(1.0); h.chordOff(); h.play(0.2); });
        run("programs", [&] { scenarioPrograms(h); });
        run("dice", [&] { scenarioDice(h, o); });
        run("sweep", [&] { scenarioSweep(h, o); });
        run("storm", [&] { scenarioStorm(h); });
        run("transport", [&] { scenarioTransport(h); });
        run("state", [&] { scenarioState(h); });
        run("varying", [&] { scenarioVarying(h); });
        run("suspend", [&] { scenarioSuspend(h); });
        if (o.browse > 0) run("browse", [&] { scenarioBrowse(h, o.browse); });
        if (!o.realtime.empty()) run("realtime", [&] { scenarioRealtime(h, o.realtime); });
    }

    char name[256] = {0};
    h.disp(effGetEffectName, 0, 0, name);
    std::printf("{\"lib\": \"%s\", \"name\": \"%s\", \"instrument\": %s, \"params\": %d, \"programs\": %d, \"outputs\": %d, "
                "\"nonfinite\": %ld, \"first_nonfinite\": \"%s\", \"browse\": \"%s\", \"realtime\": \"%s\",\n \"scenarios\": [\n",
                esc(o.lib).c_str(), esc(name).c_str(), h.instrument ? "true" : "false", h.e->numParams, h.e->numPrograms,
                h.nOut, h.nonfinite, esc(h.firstNonfinite).c_str(), esc(gBrowseLog).c_str(), esc(gRealtimeLog).c_str());
    for (size_t i = 0; i < rows.size(); ++i)
        std::printf("  {\"name\": \"%s\", \"seconds\": %.2f, \"blocks\": %ld, \"nonfinite\": %ld, \"process\": %s, \"outside\": %s}%s\n", rows[i].name.c_str(),
                    rows[i].seconds, rows[i].blocks, rows[i].nonfinite, countsJson(rows[i].a, rows[i].b, RT_SCOPE_PROCESS).c_str(),
                    countsJson(rows[i].a, rows[i].b, RT_SCOPE_OUTSIDE).c_str(), i + 1 < rows.size() ? "," : "");
    std::printf(" ],\n \"dropped_sites\": %ld,\n \"sites\": [\n", rtcheck_dropped_sites());
    const int ns = rtcheck_num_sites();
    for (int i = 0; i < ns; ++i)
    {
        const RtSite* s = rtcheck_site(i);
        std::printf("  {\"scope\": \"%s\", \"kind\": \"%s\", \"fn\": \"%s\", \"first\": \"%s\", \"count\": %ld, \"per_scenario\": {",
                    rtcheck_scope_name(s->scope), rtcheck_kind_name(s->kind), s->fn, esc(s->scenario).c_str(), s->count);
        bool firstRow = true;
        for (size_t r = 0; r < rows.size() && r < RT_MAX_SCENARIOS; ++r)
            if (s->perScenario[r])
            {
                std::printf("%s\"%s\": %ld", firstRow ? "" : ", ", rows[r].name.c_str(), s->perScenario[r]);
                firstRow = false;
            }
        std::printf("}, \"frames\": [");
        for (int f = 0; f < s->numFrames; ++f)
        {
            Dl_info info{};
            std::string sym = "?", image = "?";
            uintptr_t base = 0;
            if (dladdr(s->frames[f], &info))
            {
                if (info.dli_fname) image = info.dli_fname;
                base = (uintptr_t)info.dli_fbase;
                if (info.dli_sname)
                {
                    int status = 0;
                    char* d = abi::__cxa_demangle(info.dli_sname, nullptr, nullptr, &status);
                    sym = (status == 0 && d) ? d : info.dli_sname;
                    std::free(d);
                }
            }
            std::printf("%s{\"addr\": \"0x%lx\", \"base\": \"0x%lx\", \"image\": \"%s\", \"sym\": \"%s\"}", f ? ", " : "",
                        (unsigned long)(uintptr_t)s->frames[f], (unsigned long)base, esc(image).c_str(), esc(sym).c_str());
        }
        std::printf("]}%s\n", i + 1 < ns ? "," : "");
    }
    std::printf(" ]}\n");
    h.disp(effMainsChanged, 0, 0);
    h.disp(effClose);
    return 0;
}
