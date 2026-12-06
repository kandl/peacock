// write_probe - presses Pulse's Write and records what the plugin tells the host.
//
// SPDX-License-Identifier: MIT
//
// The render harness ignores audioMasterAutomate, so it cannot see the reports that make the
// MPC redraw the 32 steps. This host does nothing else: it loads the plugin, presses Write
// after a few blocks of silence, and prints one JSON line with every automation report (frame
// position and parameter index), the value Write ends on and the 32 step values afterwards.
//
//   write_probe <plugin.dylib> <pattern choice index> [--block n] [--presses n]
//               [--stopped s] [--stop-at t]
//
// With --presses n it taps Write n times, half a second apart, and prints the 32 steps after
// each tap in "patterns" (Random draws a new pattern on every tap).
//
// With --stopped s it instead runs s seconds and presses nothing, reporting the transport as
// stopped from --stop-at t onwards (t defaults to 0, so the whole run is stopped). The Viz Step
// reports in "reports" then show the free-running step clock, which the render harness cannot
// show because it always reports the transport as playing.
//
// Build: clang++ -std=c++17 -O2 -I<sdk>/framework write_probe.cpp -o write_probe
// plugins/Pulse/tests/check.py builds and runs it; check_write() does the measuring.

#include "mpc_vst2_abi.h"

#include <dlfcn.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr double kSampleRate = 44100.0;
constexpr int kNumParams = 50, kWriteIndex = 12, kStep1Index = 13, kNumSteps = 32, kPatternIndex = 11;

struct Report { double pos; int index; float value; };

double gPos = 0.0;
bool gPlaying = true;
std::vector<Report> gReports;
VstTimeInfo gTime{};

VstIntPtr hostCallback(AEffect*, VstInt32 opcode, VstInt32 index, VstIntPtr, void* ptr, float opt)
{
    switch (opcode)
    {
        case audioMasterVersion: return 2400;
        case audioMasterAutomate: gReports.push_back({gPos, (int)index, opt}); return 0;
        case audioMasterGetTime:
        {
            std::memset(&gTime, 0, sizeof(gTime));
            gTime.samplePos = gPos;
            gTime.sampleRate = kSampleRate;
            gTime.tempo = 120.0;
            gTime.ppqPos = gPos / kSampleRate * 2.0;
            gTime.timeSigNumerator = 4;
            gTime.timeSigDenominator = 4;
            gTime.flags = kVstTempoValid | kVstTimeSigValid | kVstPpqPosValid;
            if (gPlaying) gTime.flags |= kVstTransportPlaying;
            return (VstIntPtr)&gTime;
        }
        case audioMasterCanDo:
        {
            const char* q = static_cast<const char*>(ptr);
            return (q && !std::strcmp(q, "sendVstTimeInfo")) ? 1 : 0;
        }
        default: return 0;
    }
}

VstIntPtr disp(AEffect* e, VstInt32 op, VstInt32 index = 0, VstIntPtr value = 0, void* ptr = nullptr, float f = 0.0f)
{
    return e->dispatcher(e, op, index, value, ptr, f);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: write_probe <plugin> <pattern index> [--block n] [--seconds s]\n");
        return 2;
    }
    const std::string lib = argv[1];
    const int pattern = std::atoi(argv[2]);
    int block = 128, presses = 1;
    double stopped = 0.0, stopAt = 0.0;
    for (int i = 3; i + 1 < argc; i += 2)
    {
        if (!std::strcmp(argv[i], "--block")) block = std::atoi(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--presses")) presses = std::atoi(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--stopped")) stopped = std::atof(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--stop-at")) stopAt = std::atof(argv[i + 1]);
    }
    if (presses < 1) presses = 1;
    if (stopped > 0.0) presses = 0;
    const double seconds = stopped > 0.0 ? stopped : 0.25 + 0.5 * (double)presses;

    void* h = dlopen(lib.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) { std::fprintf(stderr, "write_probe: dlopen failed: %s\n", dlerror()); return 2; }
    typedef AEffect* (*Entry)(audioMasterCallback);
    Entry entry = (Entry)dlsym(h, "VSTPluginMain");
    if (!entry) { std::fprintf(stderr, "write_probe: no VSTPluginMain\n"); return 2; }
    AEffect* e = entry(&hostCallback);
    if (!e || e->numParams != kNumParams)
    {
        std::fprintf(stderr, "write_probe: expected %d parameters, got %d\n", kNumParams, e ? e->numParams : -1);
        return 2;
    }

    disp(e, effOpen);
    disp(e, effSetSampleRate, 0, 0, nullptr, (float)kSampleRate);
    disp(e, effSetBlockSize, 0, block);
    disp(e, effMainsChanged, 0, 1);

    const size_t frames = (size_t)(seconds * kSampleRate);
    const size_t pressAt = (size_t)(0.25 * kSampleRate);
    std::vector<std::vector<float>> bufs(2, std::vector<float>((size_t)block, 0.0f));
    std::vector<float*> io{bufs[0].data(), bufs[1].data()};
    std::vector<std::vector<float>> snapshots;
    int done = 0;

    // The pattern is picked before the press, the way a user turns Pattern and then taps Write.
    e->setParameter(e, kPatternIndex, (float)pattern / 12.0f);
    gReports.clear();

    for (size_t pos = 0; pos < frames; pos += (size_t)block)
    {
        gPos = (double)pos;
        if (stopped > 0.0) gPlaying = (double)pos < stopAt * kSampleRate;
        if (done < presses && (double)pos >= (0.25 + 0.5 * (double)done) * kSampleRate)
        {
            if (done > 0)   // the steps the previous tap wrote, before this one replaces them
            {
                std::vector<float> s;
                for (int k = 0; k < kNumSteps; ++k) s.push_back(e->getParameter(e, kStep1Index + k));
                snapshots.push_back(s);
            }
            e->setParameter(e, kWriteIndex, 1.0f);
            ++done;
        }
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < block; ++i) bufs[(size_t)c][(size_t)i] = 0.0f;
        e->processReplacing(e, io.data(), io.data(), block);
    }
    disp(e, effMainsChanged, 0, 0);
    {
        std::vector<float> s;
        for (int k = 0; k < kNumSteps; ++k) s.push_back(e->getParameter(e, kStep1Index + k));
        snapshots.push_back(s);
    }

    std::printf("{\"press_at\": %.0f, \"stop_at\": %.0f, \"write_after\": %.3f, \"reports\": [",
                (double)pressAt, stopAt * kSampleRate, (double)e->getParameter(e, kWriteIndex));
    for (size_t i = 0; i < gReports.size(); ++i)
        std::printf("%s[%.0f, %d, %.4f]", i ? ", " : "", gReports[i].pos, gReports[i].index,
                    (double)gReports[i].value);
    std::printf("], \"patterns\": [");
    for (size_t p = 0; p < snapshots.size(); ++p)
    {
        std::printf("%s[", p ? ", " : "");
        for (int k = 0; k < kNumSteps; ++k)
            std::printf("%s%.4f", k ? ", " : "", (double)snapshots[p][(size_t)k]);
        std::printf("]");
    }
    std::printf("], \"steps\": [");
    for (int k = 0; k < kNumSteps; ++k)
        std::printf("%s%.4f", k ? ", " : "", (double)e->getParameter(e, kStep1Index + k));
    std::printf("]}\n");

    disp(e, effClose);
    return 0;
}
