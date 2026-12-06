// fx_host.cpp - plays an input file through an effect's native build, for tests/check.py.
//
// SPDX-License-Identifier: MIT
//
// tools/render cannot read parameters back, set a normalized value, or see what the plugin
// reports to the host. The bank and Dice checks need all three: a program dumped out of the
// plugin, the same values set by name, the patch a Dice press left behind and the reports that
// carry it to the screen. VST2 hosting follows tools/render/render.cpp; processing is in place,
// as on the MPC.
//
//   fx_host <lib> [options] [events]
//     --in file.f32    input, interleaved stereo float32 (silence past its end; default silence)
//     --seconds s      render length (default 4)
//     --block n        frames per process call (default 128); a timed set or program change
//                      splits the block at its sample, as a host does between calls
//     --bpm x          host tempo (default 120); the transport plays from sample 0
//     --stopped        the transport is stopped (tempo still valid, no playing flag)
//     --start-ppq q    song position at sample 0, in quarter notes (default 0)
//     --program n      select program n before anything else
//     --set Name=value set a parameter by its screen name: plain value or choice label, or
//                      @x for the normalized value x
//     --out file.f32   write the output, interleaved stereo float32
//     --dump           print every parameter (index, name, normalized value, display) as JSON and exit
//     --dump-end       print them after the render, on a line before the stats
//     --reports        print every automation report ([frame, index, value]) on a line before the stats
//   events, each "time_s:kind:args", applied before the block that starts at that sample:
//     T:set:Name=value   T:prog:n
//
// The last line is JSON: peak_db, rms_db, dc_db (the larger channel mean), nonfinite, cpu_pct.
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

struct Report { size_t frame; int index; float value; };

struct Host
{
    VstTimeInfo time{};
    double samplePos = 0.0, bpm = 120.0, startPpq = 0.0;
    bool stopped = false;
    std::vector<Report> reports;
} g;

VstIntPtr hostCallback(AEffect*, VstInt32 opcode, VstInt32 index, VstIntPtr, void* ptr, float opt)
{
    switch (opcode)
    {
        case audioMasterVersion: return 2400;
        case audioMasterAutomate: g.reports.push_back({(size_t)g.samplePos, (int)index, opt}); return 0;
        case audioMasterGetTime:
        {
            VstTimeInfo& t = g.time;
            std::memset(&t, 0, sizeof(t));
            t.samplePos = g.samplePos;
            t.sampleRate = kSampleRate;
            t.tempo = g.bpm;
            t.ppqPos = g.startPpq + g.samplePos / kSampleRate * g.bpm / 60.0;
            t.barStartPos = std::floor(t.ppqPos / 4.0) * 4.0;
            t.timeSigNumerator = 4;
            t.timeSigDenominator = 4;
            t.flags = kVstTempoValid | kVstTimeSigValid | kVstPpqPosValid | kVstBarsValid |
                      (g.stopped ? 0 : kVstTransportPlaying);
            return (VstIntPtr)&t;
        }
        case audioMasterCanDo:
        {
            const char* q = static_cast<const char*>(ptr);
            return (q && !std::strcmp(q, "sendVstTimeInfo")) ? 1 : 0;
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
        // "@x": the normalized value x, as a host's automation sends it.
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

struct Event
{
    size_t at = 0;
    std::string kind, arg;
};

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
    std::fprintf(stderr, "usage: fx_host <lib> [--in file.f32] [--seconds s] [--block n] [--bpm x] [--stopped] [--start-ppq q]\n"
                         "               [--program n]\n"
                         "               [--set Name=value]... [--out file.f32] [--dump] [--dump-end] [--reports]\n"
                         "               [T:set:Name=value | T:prog:n]...\n");
    std::exit(2);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) usage();
    const std::string lib = argv[1];
    double seconds = 4.0;
    int block = 128, program = -1;
    bool dump = false, dumpEnd = false, reports = false;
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
        else if (a == "--bpm") g.bpm = std::atof(next().c_str());
        else if (a == "--stopped") g.stopped = true;
        else if (a == "--start-ppq") g.startPpq = std::atof(next().c_str());
        else if (a == "--program") program = std::atoi(next().c_str());
        else if (a == "--set") sets.push_back(next());
        else if (a == "--out") out = next();
        else if (a == "--dump") dump = true;
        else if (a == "--dump-end") dumpEnd = true;
        else if (a == "--reports") reports = true;
        else if (!a.empty() && a[0] != '-')
        {
            // "T:kind:arg"; a set keeps its value whole (a choice label may hold a colon).
            const size_t c1 = a.find(':'), c2 = c1 == std::string::npos ? c1 : a.find(':', c1 + 1);
            if (c2 == std::string::npos) usage();
            Event ev;
            ev.at = (size_t)std::llround(std::atof(a.substr(0, c1).c_str()) * kSampleRate);
            ev.kind = a.substr(c1 + 1, c2 - c1 - 1);
            ev.arg = a.substr(c2 + 1);
            if (ev.kind != "set" && ev.kind != "prog") usage();
            events.push_back(ev);
        }
        else usage();
    }
    std::stable_sort(events.begin(), events.end(), [](const Event& x, const Event& y) { return x.at < y.at; });

    const size_t frames = (size_t)(seconds * kSampleRate);
    std::vector<float> inL(frames, 0.0f), inR(frames, 0.0f);
    if (!in.empty())
    {
        FILE* f = std::fopen(in.c_str(), "rb");
        if (!f) { std::fprintf(stderr, "fx_host: cannot open %s\n", in.c_str()); return 2; }
        float lr[2];
        for (size_t i = 0; i < frames && std::fread(lr, sizeof(float), 2, f) == 2; ++i) { inL[i] = lr[0]; inR[i] = lr[1]; }
        std::fclose(f);
    }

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
    g.reports.clear();

    std::vector<float> outL(frames, 0.0f), outR(frames, 0.0f);
    std::vector<float> bufL((size_t)block, 0.0f), bufR((size_t)block, 0.0f);
    float* io[2] = {bufL.data(), bufR.data()};

    double processSeconds = 0.0;
    size_t next = 0, pos = 0;
    while (pos < frames)
    {
        while (next < events.size() && events[next].at <= pos)
        {
            const Event& ev = events[next++];
            if (ev.kind == "set") { if (!setByName(e, ev.arg)) return 2; }
            else disp(e, effSetProgram, 0, std::atoi(ev.arg.c_str()));
        }
        size_t end = std::min(frames, pos + (size_t)block);
        if (next < events.size() && events[next].at < end) end = events[next].at;
        const int n = (int)(end - pos);
        g.samplePos = (double)pos;
        for (int i = 0; i < n; ++i) { bufL[(size_t)i] = inL[pos + (size_t)i]; bufR[(size_t)i] = inR[pos + (size_t)i]; }
        const auto t0 = std::chrono::steady_clock::now();
        e->processReplacing(e, io, io, n);
        processSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        for (int i = 0; i < n; ++i) { outL[pos + (size_t)i] = bufL[(size_t)i]; outR[pos + (size_t)i] = bufR[(size_t)i]; }
        pos = end;
    }
    disp(e, effMainsChanged, 0, 0);
    if (dumpEnd) dumpParams(e);
    if (reports)
    {
        std::printf("[");
        for (size_t i = 0; i < g.reports.size(); ++i)
            std::printf("%s[%zu, %d, %.6f]", i ? ", " : "", g.reports[i].frame, g.reports[i].index, (double)g.reports[i].value);
        std::printf("]\n");
    }

    double peak = 0.0, sumSq = 0.0, sumL = 0.0, sumR = 0.0;
    long nonfinite = 0;
    for (size_t i = 0; i < frames; ++i)
    {
        if (!std::isfinite(outL[i]) || !std::isfinite(outR[i])) { ++nonfinite; continue; }
        peak = std::max(peak, (double)std::max(std::fabs(outL[i]), std::fabs(outR[i])));
        sumSq += 0.5 * ((double)outL[i] * outL[i] + (double)outR[i] * outR[i]);
        sumL += outL[i];
        sumR += outR[i];
    }
    auto toDb = [](double v) { return v > 1e-12 ? 20.0 * std::log10(v) : -240.0; };
    const double n = frames > 0 ? (double)frames : 1.0;
    std::printf("{\"peak_db\": %.3f, \"rms_db\": %.2f, \"dc_db\": %.2f, \"nonfinite\": %ld, \"cpu_pct\": %.4f}\n",
                toDb(peak), toDb(std::sqrt(sumSq / n)), toDb(std::max(std::fabs(sumL), std::fabs(sumR)) / n), nonfinite,
                100.0 * processSeconds / seconds);
    if (!out.empty())
    {
        FILE* f = std::fopen(out.c_str(), "wb");
        if (!f) { std::fprintf(stderr, "fx_host: cannot write %s\n", out.c_str()); return 2; }
        std::vector<float> inter(2 * frames);
        for (size_t i = 0; i < frames; ++i) { inter[2 * i] = outL[i]; inter[2 * i + 1] = outR[i]; }
        std::fwrite(inter.data(), sizeof(float), inter.size(), f);
        std::fclose(f);
    }
    disp(e, effClose);
    return nonfinite ? 1 : 0;
}
