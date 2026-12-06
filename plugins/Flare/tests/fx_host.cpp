// fx_host.cpp - plays a fixed input through an effect's native build, for tests/check.py.
//
// SPDX-License-Identifier: MIT
//
// tools/render plays its own test signals and cannot read the parameters back. The program and
// Dice checks need one input file for every render, a parameter set to a normalized value (the
// Dice pressed, as a host's automation presses it) at an exact sample, and every parameter
// read back after the render. VST2 hosting follows tools/render/render.cpp.
//
//   fx_host <lib> [options] [events]
//     --in file        input: raw float32, interleaved stereo; silence after it ends
//     --seconds s      render length (default 4)
//     --block n        frames per process call (default 128); an event splits the block at
//                      its sample, as a host does between calls
//     --program n      select program n before anything else
//     --set Name=value set a parameter by its screen name: plain value or choice label, or
//                      @x for the normalized value x
//     --out file       write the output as raw float32, interleaved stereo
//     --dump           print every parameter (index, name, normalized value, display) as JSON and exit
//     --dump-end       print them after the render, on the line before the stats
//   events, each at T seconds:  T:set:Name=value   T:prog:n
//
// Prints one JSON line: peak_db, rms_db, dc, nonfinite, cpu_pct (process time over audio time),
// latency (the samples the plugin reports, initialDelay).
//
// Build: clang++ -std=c++17 -O2 -I<sdk>/framework fx_host.cpp -o fx_host (check.py does it)

#include "mpc_vst2_abi.h"

#include <dlfcn.h>

#include <algorithm>
#include <chrono>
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
    double samplePos = 0.0;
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
            t.tempo = 120.0;
            t.ppqPos = g.samplePos / kSampleRate * 2.0;
            t.barStartPos = std::floor(t.ppqPos / 4.0) * 4.0;
            t.timeSigNumerator = 4;
            t.timeSigDenominator = 4;
            t.flags = kVstTempoValid | kVstTimeSigValid | kVstPpqPosValid | kVstBarsValid | kVstTransportPlaying;
            return (VstIntPtr)&t;
        }
        case audioMasterCanDo:
        {
            const char* q = static_cast<const char*>(ptr);
            return q && (!std::strcmp(q, "sendVstTimeInfo") || !std::strcmp(q, "sendVstEvents")) ? 1 : 0;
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

bool setByName(AEffect* e, const std::string& assign)
{
    const size_t eq = assign.find('=');
    if (eq == std::string::npos) { std::fprintf(stderr, "fx_host: expected Name=value, got %s\n", assign.c_str()); return false; }
    const std::string name = assign.substr(0, eq), value = assign.substr(eq + 1);
    int i = 0;
    while (i < e->numParams && paramString(e, effGetParamName, i) != name) ++i;
    if (i == e->numParams) { std::fprintf(stderr, "fx_host: no parameter named \"%s\"\n", name.c_str()); return false; }
    if (!value.empty() && value[0] == '@')
    {
        e->setParameter(e, i, (float)std::atof(value.c_str() + 1));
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
    bool prog = false;
    std::string arg;
};

[[noreturn]] void usage()
{
    std::fprintf(stderr, "usage: fx_host <lib> [--in file.f32] [--seconds s] [--block n] [--program n] [--set Name=value]...\n"
                         "               [--out file.f32] [--dump] [--dump-end] [T:set:Name=value | T:prog:n]...\n");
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
    std::string in, out;
    std::vector<std::string> sets;
    std::vector<Event> events;
    for (int i = 2; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) usage(); return argv[++i]; };
        if (a == "--in") in = next();
        else if (a == "--seconds") seconds = std::atof(next().c_str());
        else if (a == "--block") block = std::max(1, std::atoi(next().c_str()));
        else if (a == "--program") program = std::atoi(next().c_str());
        else if (a == "--set") sets.push_back(next());
        else if (a == "--out") out = next();
        else if (a == "--dump") dump = true;
        else if (a == "--dump-end") dumpEnd = true;
        else if (!a.empty() && a[0] != '-')
        {
            const size_t c1 = a.find(':'), c2 = c1 == std::string::npos ? c1 : a.find(':', c1 + 1);
            if (c2 == std::string::npos) usage();
            const std::string kind = a.substr(c1 + 1, c2 - c1 - 1);
            if (kind != "set" && kind != "prog") usage();
            Event ev;
            ev.at = (size_t)std::llround(std::atof(a.substr(0, c1).c_str()) * kSampleRate);
            ev.prog = kind == "prog";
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
    if (dump)
    {
        dumpParams(e);
        disp(e, effClose);
        return 0;
    }
    disp(e, effMainsChanged, 0, 1);

    const size_t frames = (size_t)(seconds * kSampleRate);
    std::vector<float> input(2 * frames, 0.0f), output(2 * frames, 0.0f);
    if (!in.empty())
    {
        FILE* f = std::fopen(in.c_str(), "rb");
        if (!f) { std::fprintf(stderr, "fx_host: cannot read %s\n", in.c_str()); return 2; }
        const size_t got = std::fread(input.data(), sizeof(float), input.size(), f);
        std::fclose(f);
        std::fill(input.begin() + (long)got, input.end(), 0.0f);
    }
    // In place, like the MPC: an effect's inputs and outputs share memory.
    std::vector<float> bufL((size_t)block), bufR((size_t)block);
    float* io[2] = {bufL.data(), bufR.data()};

    double processSeconds = 0.0;
    size_t next = 0, pos = 0;
    while (pos < frames)
    {
        while (next < events.size() && events[next].at <= pos)
        {
            const Event& ev = events[next++];
            if (ev.prog) disp(e, effSetProgram, 0, std::atoi(ev.arg.c_str()));
            else if (!setByName(e, ev.arg)) return 2;
        }
        size_t end = std::min(frames, pos + (size_t)block);
        if (next < events.size() && events[next].at > pos && events[next].at < end) end = events[next].at;
        const int n = (int)(end - pos);
        g.samplePos = (double)pos;
        for (int i = 0; i < n; ++i) { bufL[(size_t)i] = input[2 * (pos + (size_t)i)]; bufR[(size_t)i] = input[2 * (pos + (size_t)i) + 1]; }
        const auto t0 = std::chrono::steady_clock::now();
        e->processReplacing(e, io, io, n);
        processSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        for (int i = 0; i < n; ++i) { output[2 * (pos + (size_t)i)] = bufL[(size_t)i]; output[2 * (pos + (size_t)i) + 1] = bufR[(size_t)i]; }
        pos = end;
    }
    disp(e, effMainsChanged, 0, 0);
    if (dumpEnd) dumpParams(e);

    double peak = 0.0, sumSq = 0.0, sum = 0.0;
    long nonfinite = 0;
    for (float v : output)
    {
        if (!std::isfinite(v)) { ++nonfinite; continue; }
        peak = std::max(peak, (double)std::fabs(v));
        sumSq += (double)v * v;
        sum += v;
    }
    auto db = [](double x) { return x > 1e-12 ? 20.0 * std::log10(x) : -240.0; };
    const double count = (double)std::max<size_t>(output.size(), 1);
    std::printf("{\"peak_db\": %.3f, \"rms_db\": %.3f, \"dc\": %.7f, \"nonfinite\": %ld, \"cpu_pct\": %.4f, \"latency\": %d}\n",
                db(peak), db(std::sqrt(sumSq / count)), sum / count, nonfinite, 100.0 * processSeconds / seconds,
                (int)e->initialDelay);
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
