// loom_host.cpp - plays a timed MIDI score through Loom's native build, for tests/check.py.
//
// SPDX-License-Identifier: MIT
//
// tools/render plays one chord. The checks need notes at given times, the sustain pedal, pitch
// bend, the mod wheel, channel and poly pressure, parameter moves and program changes at exact
// sample positions. VST2 hosting follows tools/render/render.cpp.
//
//   loom_host <lib> [options] [events]
//     --seconds s      render length (default 4)
//     --block n        frames per process call (default 128); a parameter move or program
//                      change splits the block at its sample, as a host does between calls
//     --bpm x          host tempo (default 120); the transport plays from sample 0
//     --program n      select program n before anything else
//     --set Name=value set a parameter by its screen name: plain value or choice label, or
//                      @x for the normalized value x
//     --out file       write the output as raw float32, interleaved stereo
//     --dump           print every parameter (index, normalized value, display) as JSON and exit
//     --dump-end       print them after the render, on the line before the stats
//     --settle s       before the render, play silent blocks (and wait between them) until
//                      Status no longer says "Weaving" (the smear bank is ready), at most s
//                      seconds of wall time; then restart the plugin (effMainsChanged off and
//                      on), so the render starts from the same state however long that took
//   events, each "time_s:kind:args", sent at that sample:
//     T:on:note:vel   T:off:note   T:cc:num:val   T:bend:v (-8192..8191)   T:cp:val
//     T:pp:note:val   T:set:Name=value   T:prog:n
//
// Prints one JSON line: peak_db, nonfinite, cpu_pct (process time over audio time).
//
// Build: clang++ -std=c++17 -O2 -I<sdk>/framework loom_host.cpp -o loom_host (check.py does it)

#include "mpc_vst2_abi.h"

#include <dlfcn.h>

#include <algorithm>
#include <chrono>
#include <thread>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr double kSampleRate = 44100.0;

struct Host
{
    VstTimeInfo time{};
    double samplePos = 0.0, bpm = 120.0;
} g;

VstIntPtr hostCallback(AEffect*, VstInt32 opcode, VstInt32, VstIntPtr, void* ptr, float)
{
    switch (opcode)
    {
        case audioMasterVersion: return 2400;
        case audioMasterGetTime:
        {
            VstTimeInfo& t = g.time;
            std::memset(&t, 0, sizeof(t));
            t.samplePos = g.samplePos;
            t.sampleRate = kSampleRate;
            t.tempo = g.bpm;
            t.ppqPos = g.samplePos / kSampleRate * g.bpm / 60.0;
            t.barStartPos = std::floor(t.ppqPos / 4.0) * 4.0;
            t.timeSigNumerator = 4;
            t.timeSigDenominator = 4;
            t.flags = kVstTempoValid | kVstTimeSigValid | kVstPpqPosValid | kVstBarsValid | kVstTransportPlaying;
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

VstIntPtr disp(AEffect* e, VstInt32 op, VstInt32 index = 0, VstIntPtr value = 0, void* ptr = nullptr, float opt = 0.0f)
{
    return e->dispatcher(e, op, index, value, ptr, opt);
}

std::string paramString(AEffect* e, VstInt32 op, int index)
{
    char buf[256] = {0};
    disp(e, op, index, 0, buf);
    return buf;
}

int findParam(AEffect* e, const std::string& name)
{
    for (int i = 0; i < e->numParams; ++i)
        if (paramString(e, effGetParamName, i) == name) return i;
    return -1;
}

bool setByName(AEffect* e, const std::string& assign)
{
    const size_t eq = assign.find('=');
    if (eq == std::string::npos) { std::fprintf(stderr, "loom_host: expected Name=value, got %s\n", assign.c_str()); return false; }
    const std::string name = assign.substr(0, eq), value = assign.substr(eq + 1);
    const int i = findParam(e, name);
    if (i < 0) { std::fprintf(stderr, "loom_host: no parameter named \"%s\"\n", name.c_str()); return false; }
    if (!value.empty() && value[0] == '@')
    {
        // "@x": the normalized value x, as a host's automation sends it.
        e->setParameter(e, i, (float)std::atof(value.c_str() + 1));
        return true;
    }
    std::vector<char> v(value.begin(), value.end());
    v.push_back('\0');
    if (disp(e, effString2Parameter, i, 0, v.data()) == 0)
    {
        std::fprintf(stderr, "loom_host: parameter \"%s\" did not accept \"%s\"\n", name.c_str(), value.c_str());
        return false;
    }
    return true;
}

struct Event
{
    size_t at = 0;
    std::string kind;
    std::vector<std::string> args;
    int order = 0;
};

std::vector<std::string> split(const std::string& s, char c, int maxParts)
{
    std::vector<std::string> out;
    size_t from = 0;
    while ((int)out.size() + 1 < maxParts)
    {
        const size_t p = s.find(c, from);
        if (p == std::string::npos) break;
        out.push_back(s.substr(from, p - from));
        from = p + 1;
    }
    out.push_back(s.substr(from));
    return out;
}

// Every parameter (index, name, normalized value, display) as one line of JSON.
void dumpParams(AEffect* e)
{
    std::printf("[");
    for (int i = 0; i < e->numParams; ++i)
    {
        std::string d = paramString(e, effGetParamDisplay, i), n = paramString(e, effGetParamName, i);
        for (std::string* s : {&d, &n})
            for (char& c : *s) if (c == '"' || c == '\\') c = '\'';
        std::printf("%s{\"index\": %d, \"name\": \"%s\", \"value\": %.9g, \"display\": \"%s\"}", i ? ", " : "", i,
                    n.c_str(), (double)e->getParameter(e, i), d.c_str());
    }
    std::printf("]\n");
}

[[noreturn]] void usage()
{
    std::fprintf(stderr, "usage: loom_host <lib> [--seconds s] [--block n] [--bpm x] [--program n] [--set Name=value]...\n"
                         "                   [--out file.f32] [--dump] [--dump-end] [T:on:note:vel | T:off:note | T:cc:n:v | T:bend:v |\n"
                         "                   T:cp:v | T:pp:note:v | T:set:Name=value | T:prog:n]...\n");
    std::exit(2);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) usage();
    const std::string lib = argv[1];
    double seconds = 4.0;
    int block = 128, program = -1;
    bool dump = false, dumpEnd = false;
    double settle = 0.0;
    std::string out;
    std::vector<std::string> sets;
    std::vector<Event> events;
    for (int i = 2; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) usage(); return argv[++i]; };
        if (a == "--seconds") seconds = std::atof(next().c_str());
        else if (a == "--block") block = std::max(1, std::atoi(next().c_str()));
        else if (a == "--bpm") g.bpm = std::atof(next().c_str());
        else if (a == "--program") program = std::atoi(next().c_str());
        else if (a == "--set") sets.push_back(next());
        else if (a == "--out") out = next();
        else if (a == "--dump") dump = true;
        else if (a == "--dump-end") dumpEnd = true;
        else if (a == "--settle") settle = std::atof(next().c_str());
        else if (!a.empty() && a[0] != '-')
        {
            // "T:kind:rest"; a set keeps its value whole (a choice label may hold a colon).
            std::vector<std::string> p = split(a, ':', 3);
            if (p.size() < 3) usage();
            Event ev;
            ev.at = (size_t)std::llround(std::atof(p[0].c_str()) * kSampleRate);
            ev.kind = p[1];
            ev.args = ev.kind == "set" ? std::vector<std::string>{p[2]} : split(p[2], ':', 8);
            ev.order = (int)events.size();
            events.push_back(ev);
        }
        else usage();
    }
    // In time order; at the same sample a parameter move or program change comes before MIDI.
    auto isMove = [](const Event& x) { return x.kind == "set" || x.kind == "prog"; };
    std::stable_sort(events.begin(), events.end(), [&](const Event& x, const Event& y) {
        return x.at != y.at ? x.at < y.at : (isMove(x) && !isMove(y));
    });

    void* h = dlopen(lib.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) { std::fprintf(stderr, "loom_host: dlopen failed: %s\n", dlerror()); return 2; }
    typedef AEffect* (*Entry)(audioMasterCallback);
    Entry entry = (Entry)dlsym(h, "VSTPluginMain");
    if (!entry) { std::fprintf(stderr, "loom_host: no VSTPluginMain\n"); return 2; }
    AEffect* e = entry(&hostCallback);
    if (!e) { std::fprintf(stderr, "loom_host: VSTPluginMain returned null\n"); return 2; }

    disp(e, effOpen);
    disp(e, effSetSampleRate, 0, 0, nullptr, (float)kSampleRate);
    disp(e, effSetBlockSize, 0, block);
    if (program >= 0) disp(e, effSetProgram, 0, program);
    for (const std::string& s : sets) if (!setByName(e, s)) return 2;

    if (dump)
    {
        dumpParams(e);
        disp(e, effClose);
        return 0;
    }
    disp(e, effMainsChanged, 0, 1);

    int statusIndex = -1;
    for (int i = 0; i < e->numParams; ++i)
        if (paramString(e, effGetParamName, i) == "Status") statusIndex = i;
    if (settle > 0.0 && statusIndex >= 0)
    {
        std::vector<float> l((size_t)block), r((size_t)block);
        float* o[2] = {l.data(), r.data()};
        float* in[1] = {nullptr};
        const auto t0 = std::chrono::steady_clock::now();
        bool ready = false;
        while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < settle)
        {
            e->processReplacing(e, in, o, block);
            if (paramString(e, effGetParamDisplay, statusIndex).rfind("Weaving", 0) != 0) { ready = true; break; }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (!ready) std::fprintf(stderr, "loom_host: still weaving after %.1f s\n", settle);
        std::fprintf(stderr, "loom_host: settled in %.3f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        disp(e, effMainsChanged, 0, 0);
        disp(e, effMainsChanged, 0, 1);
    }

    const size_t frames = (size_t)(seconds * kSampleRate);
    std::vector<float> outL(frames, 0.0f), outR(frames, 0.0f);
    std::vector<float> bufL((size_t)block, 0.0f), bufR((size_t)block, 0.0f);
    float* outs[2] = {bufL.data(), bufR.data()};
    float* ins[1] = {nullptr};
    std::vector<uint8_t> evStorage(sizeof(VstEvents) + sizeof(VstEvent*) * 256, 0);
    std::vector<VstMidiEvent> midi(256);

    double processSeconds = 0.0;
    size_t next = 0;
    size_t pos = 0;
    while (pos < frames)
    {
        // Parameter moves and program changes due now happen between process calls.
        while (next < events.size() && events[next].at <= pos &&
               (events[next].kind == "set" || events[next].kind == "prog"))
        {
            const Event& ev = events[next++];
            if (ev.kind == "set") { if (!setByName(e, ev.args[0])) return 2; }
            else disp(e, effSetProgram, 0, std::atoi(ev.args[0].c_str()));
        }
        // This call runs to the block end or the next parameter move, whichever comes first.
        size_t end = std::min(frames, pos + (size_t)block);
        for (size_t k = next; k < events.size(); ++k)
            if ((events[k].kind == "set" || events[k].kind == "prog") && events[k].at > pos && events[k].at < end)
            { end = events[k].at; break; }
        const int n = (int)(end - pos);
        g.samplePos = (double)pos;

        int count = 0;
        while (next < events.size() && events[next].at < end && events[next].kind != "set" && events[next].kind != "prog")
        {
            const Event& ev = events[next++];
            if (count >= 256) continue;
            auto arg = [&](size_t k) { return k < ev.args.size() ? std::atoi(ev.args[k].c_str()) : 0; };
            uint8_t st = 0;
            int d1 = 0, d2 = 0;
            if (ev.kind == "on") { st = 0x90; d1 = arg(0); d2 = arg(1); }
            else if (ev.kind == "off") { st = 0x80; d1 = arg(0); }
            else if (ev.kind == "cc") { st = 0xB0; d1 = arg(0); d2 = arg(1); }
            else if (ev.kind == "bend") { const int v = std::min(std::max(arg(0), -8192), 8191) + 8192; st = 0xE0; d1 = v & 127; d2 = v >> 7; }
            else if (ev.kind == "cp") { st = 0xD0; d1 = arg(0); }
            else if (ev.kind == "pp") { st = 0xA0; d1 = arg(0); d2 = arg(1); }
            else { std::fprintf(stderr, "loom_host: unknown event kind %s\n", ev.kind.c_str()); return 2; }
            VstMidiEvent& m = midi[(size_t)count];
            std::memset(&m, 0, sizeof(m));
            m.type = kVstMidiType;
            m.byteSize = sizeof(VstMidiEvent);
            m.deltaFrames = (VstInt32)(ev.at > pos ? ev.at - pos : 0);
            m.midiData[0] = (char)st;
            m.midiData[1] = (char)d1;
            m.midiData[2] = (char)d2;
            reinterpret_cast<VstEvents*>(evStorage.data())->events[count] = reinterpret_cast<VstEvent*>(&m);
            ++count;
        }
        VstEvents* evs = reinterpret_cast<VstEvents*>(evStorage.data());
        evs->numEvents = count;
        disp(e, effProcessEvents, 0, 0, evs);

        std::fill(bufL.begin(), bufL.end(), 0.0f);
        std::fill(bufR.begin(), bufR.end(), 0.0f);
        const auto t0 = std::chrono::steady_clock::now();
        e->processReplacing(e, ins, outs, n);
        processSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        for (int i = 0; i < n; ++i) { outL[pos + (size_t)i] = bufL[(size_t)i]; outR[pos + (size_t)i] = bufR[(size_t)i]; }
        pos = end;
    }
    disp(e, effMainsChanged, 0, 0);
    if (dumpEnd) dumpParams(e);

    double peak = 0.0;
    long nonfinite = 0;
    for (size_t i = 0; i < frames; ++i)
        for (float v : {outL[i], outR[i]})
        {
            if (!std::isfinite(v)) { ++nonfinite; continue; }
            peak = std::max(peak, (double)std::fabs(v));
        }
    std::printf("{\"peak_db\": %.2f, \"nonfinite\": %ld, \"cpu_pct\": %.4f}\n",
                peak > 1e-12 ? 20.0 * std::log10(peak) : -240.0, nonfinite, 100.0 * processSeconds / seconds);
    if (!out.empty())
    {
        FILE* f = std::fopen(out.c_str(), "wb");
        if (!f) { std::fprintf(stderr, "loom_host: cannot write %s\n", out.c_str()); return 2; }
        std::vector<float> inter(2 * frames);
        for (size_t i = 0; i < frames; ++i) { inter[2 * i] = outL[i]; inter[2 * i + 1] = outR[i]; }
        std::fwrite(inter.data(), sizeof(float), inter.size(), f);
        std::fclose(f);
    }
    disp(e, effClose);
    return nonfinite ? 1 : 0;
}
