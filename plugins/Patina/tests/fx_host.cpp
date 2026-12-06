// fx_host.cpp - plays a fixed input through an effect's native build, for tests/check.py.
// Iris's (plugins/Iris/tests) with two additions for Patina's file loader: a `wait` event and the
// state chunk in and out.
//
// SPDX-License-Identifier: MIT
//
// tools/render sets parameters by plain value and traces them to three decimals. The bank and
// Dice checks need exact normalized values in and out, parameter moves and program changes at
// exact sample positions, and every parameter read back after the render. VST2 hosting follows
// tools/render/render.cpp; buffers are processed in place, as on the MPC.
//
//   fx_host <lib> [options] [events]
//     --in file        input: raw float32, interleaved stereo; silence after its end
//     --seconds s      render length (default 4)
//     --block n        frames per process call (default 128); a parameter move or program
//                      change splits the block at its sample, as a host does between calls
//     --bpm x          host tempo (default 120); the transport plays from sample 0
//     --program n      select program n before anything else
//     --set Name=value set a parameter by its screen name: plain value or choice label, or
//                      @x for the normalized value x
//     --out file       write the output as raw float32, interleaved stereo
//     --dump           print every parameter (index, name, normalized value, display) as JSON and exit
//     --dump-end       print them after the render, on the line before the stats
//     --state-in file  load this state chunk (effSetChunk) before the render
//     --state-out file save the state chunk (effGetChunk) after the render
//   events, each "time_s:kind:args", applied at that sample:
//     T:set:Name=value   T:prog:n   T:wait:ms (sleep, so a loader thread can finish)
//
// Prints one JSON line: peak_db, nonfinite, cpu_pct (process time over audio time).
//
// Build: clang++ -std=c++17 -O2 -I<sdk>/framework fx_host.cpp -o fx_host (check.py does it)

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
    if (eq == std::string::npos) { std::fprintf(stderr, "fx_host: expected Name=value, got %s\n", assign.c_str()); return false; }
    const std::string name = assign.substr(0, eq), value = assign.substr(eq + 1);
    const int i = findParam(e, name);
    if (i < 0) { std::fprintf(stderr, "fx_host: no parameter named \"%s\"\n", name.c_str()); return false; }
    if (!value.empty() && value[0] == '@')
    {
        e->setParameter(e, i, (float)std::atof(value.c_str() + 1));   // as a host's automation sends it
        return true;
    }
    std::vector<char> v(value.begin(), value.end());
    v.push_back('\0');
    if (disp(e, effString2Parameter, i, 0, v.data()) == 0)
    {
        std::fprintf(stderr, "fx_host: parameter \"%s\" did not accept \"%s\"\n", name.c_str(), value.c_str());
        return false;
    }
    return true;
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

struct Event
{
    size_t at = 0;
    bool program = false, wait = false;
    std::string arg;   // Name=value, or the program number
};

[[noreturn]] void usage()
{
    std::fprintf(stderr, "usage: fx_host <lib> [--in file.f32] [--seconds s] [--block n] [--bpm x] [--program n]\n"
                         "               [--set Name=value]... [--out file.f32] [--dump] [--dump-end]\n"
                         "               [--state-in file] [--state-out file]\n"
                         "               [T:set:Name=value | T:prog:n | T:wait:ms]...\n");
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
    std::string in, out, stateIn, stateOut;
    std::vector<std::string> sets;
    std::vector<Event> events;
    for (int i = 2; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) usage(); return argv[++i]; };
        if (a == "--in") in = next();
        else if (a == "--seconds") seconds = std::atof(next().c_str());
        else if (a == "--block") block = std::max(1, std::atoi(next().c_str()));
        else if (a == "--bpm") g.bpm = std::atof(next().c_str());
        else if (a == "--program") program = std::atoi(next().c_str());
        else if (a == "--set") sets.push_back(next());
        else if (a == "--out") out = next();
        else if (a == "--dump") dump = true;
        else if (a == "--dump-end") dumpEnd = true;
        else if (a == "--state-in") stateIn = next();
        else if (a == "--state-out") stateOut = next();
        else if (!a.empty() && a[0] != '-')
        {
            // "T:kind:rest"; a set keeps its value whole (a choice label may hold a colon).
            const size_t c1 = a.find(':'), c2 = c1 == std::string::npos ? c1 : a.find(':', c1 + 1);
            if (c2 == std::string::npos) usage();
            Event ev;
            ev.at = (size_t)std::llround(std::atof(a.substr(0, c1).c_str()) * kSampleRate);
            const std::string kind = a.substr(c1 + 1, c2 - c1 - 1);
            if (kind != "set" && kind != "prog" && kind != "wait") usage();
            ev.program = kind == "prog";
            ev.wait = kind == "wait";
            ev.arg = a.substr(c2 + 1);
            events.push_back(ev);
        }
        else usage();
    }
    std::stable_sort(events.begin(), events.end(), [](const Event& x, const Event& y) { return x.at < y.at; });

    void* h = dlopen(lib.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) { std::fprintf(stderr, "fx_host: dlopen failed: %s\n", dlerror()); return 2; }
    typedef AEffect* (*Entry)(audioMasterCallback);
    Entry entry = (Entry)dlsym(h, "VSTPluginMain");
    if (!entry) { std::fprintf(stderr, "fx_host: no VSTPluginMain\n"); return 2; }
    AEffect* e = entry(&hostCallback);
    if (!e) { std::fprintf(stderr, "fx_host: VSTPluginMain returned null\n"); return 2; }

    disp(e, effOpen);
    disp(e, effSetSampleRate, 0, 0, nullptr, (float)kSampleRate);
    disp(e, effSetBlockSize, 0, block);
    if (program >= 0) disp(e, effSetProgram, 0, program);
    for (const std::string& s : sets) if (!setByName(e, s)) return 2;
    if (!stateIn.empty())
    {
        FILE* f = std::fopen(stateIn.c_str(), "rb");
        if (!f) { std::fprintf(stderr, "fx_host: cannot open %s\n", stateIn.c_str()); return 2; }
        std::vector<char> chunk;
        char buf[4096];
        size_t got;
        while ((got = std::fread(buf, 1, sizeof(buf), f)) > 0) chunk.insert(chunk.end(), buf, buf + got);
        std::fclose(f);
        disp(e, effSetChunk, 0, (VstIntPtr)chunk.size(), chunk.data());
    }

    if (dump)
    {
        dumpParams(e);
        disp(e, effClose);
        return 0;
    }

    const size_t frames = (size_t)(seconds * kSampleRate);
    for (const Event& ev : events)
        if (ev.at >= frames)
        {
            std::fprintf(stderr, "fx_host: event %s at sample %zu is past the end (%zu)\n", ev.arg.c_str(), ev.at, frames);
            return 2;
        }
    std::vector<float> input;
    if (!in.empty())
    {
        FILE* f = std::fopen(in.c_str(), "rb");
        if (!f) { std::fprintf(stderr, "fx_host: cannot open %s\n", in.c_str()); return 2; }
        float buf[4096];
        size_t n;
        while ((n = std::fread(buf, sizeof(float), 4096, f)) > 0) input.insert(input.end(), buf, buf + n);
        std::fclose(f);
    }
    input.resize(2 * frames, 0.0f);

    disp(e, effMainsChanged, 0, 1);
    std::vector<float> output(2 * frames, 0.0f);
    std::vector<float> bufL((size_t)block, 0.0f), bufR((size_t)block, 0.0f);
    float* io[2] = {bufL.data(), bufR.data()};

    double processSeconds = 0.0;
    size_t next = 0, pos = 0;
    while (pos < frames)
    {
        // Parameter moves and program changes due now happen between process calls.
        while (next < events.size() && events[next].at <= pos)
        {
            const Event& ev = events[next++];
            if (ev.program) disp(e, effSetProgram, 0, std::atoi(ev.arg.c_str()));
            else if (ev.wait) std::this_thread::sleep_for(std::chrono::milliseconds(std::atoi(ev.arg.c_str())));
            else if (!setByName(e, ev.arg)) return 2;
        }
        size_t end = std::min(frames, pos + (size_t)block);
        if (next < events.size() && events[next].at < end) end = events[next].at;
        const int n = (int)(end - pos);
        g.samplePos = (double)pos;

        for (int i = 0; i < n; ++i)
        {
            bufL[(size_t)i] = input[2 * (pos + (size_t)i)];
            bufR[(size_t)i] = input[2 * (pos + (size_t)i) + 1];
        }
        const auto t0 = std::chrono::steady_clock::now();
        e->processReplacing(e, io, io, n);
        processSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        for (int i = 0; i < n; ++i)
        {
            output[2 * (pos + (size_t)i)] = bufL[(size_t)i];
            output[2 * (pos + (size_t)i) + 1] = bufR[(size_t)i];
        }
        pos = end;
    }
    disp(e, effMainsChanged, 0, 0);
    if (dumpEnd) dumpParams(e);
    if (!stateOut.empty())
    {
        void* chunk = nullptr;
        const VstIntPtr size = disp(e, effGetChunk, 0, 0, &chunk);
        FILE* f = std::fopen(stateOut.c_str(), "wb");
        if (!f || size <= 0 || !chunk) { std::fprintf(stderr, "fx_host: cannot save the state to %s\n", stateOut.c_str()); return 2; }
        std::fwrite(chunk, 1, (size_t)size, f);
        std::fclose(f);
    }

    double peak = 0.0;
    long nonfinite = 0;
    for (float v : output)
    {
        if (!std::isfinite(v)) { ++nonfinite; continue; }
        peak = std::max(peak, (double)std::fabs(v));
    }
    std::printf("{\"peak_db\": %.3f, \"nonfinite\": %ld, \"cpu_pct\": %.4f}\n",
                peak > 1e-12 ? 20.0 * std::log10(peak) : -240.0, nonfinite, 100.0 * processSeconds / seconds);
    if (!out.empty())
    {
        FILE* f = std::fopen(out.c_str(), "wb");
        if (!f) { std::fprintf(stderr, "fx_host: cannot write %s\n", out.c_str()); return 2; }
        std::fwrite(output.data(), sizeof(float), output.size(), f);
        std::fclose(f);
    }
    disp(e, effClose);
    return nonfinite ? 1 : 0;
}
