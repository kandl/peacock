// host.h - the desktop VST2 host Plume's tests drive the native build with: parameters are
// written between process() calls on the calling thread, display texts are read back, the host
// counts every audioMasterAutomate per parameter, and everything rendered is kept for measuring.
// Included by exactly one source file per test program (bank_check.cpp, browser_check.cpp,
// play_check.cpp, drift_check.cpp).

#ifndef PLUME_TEST_HOST_H
#define PLUME_TEST_HOST_H

#include "mpc_vst2_abi.h"

#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr double kSr = 44100.0;
constexpr int kBlock = 128;
constexpr int kMaxBlock = 512;
constexpr double kPi = 3.14159265358979323846;

std::atomic<int> gReports[128];
int gFailed = 0, gPassed = 0;

void check(bool ok, const char* fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    std::printf("%s  ", ok ? "PASS" : "FAIL");
    std::vprintf(fmt, a);
    std::printf("\n");
    va_end(a);
    ++(ok ? gPassed : gFailed);
}

VstIntPtr hostCallback(AEffect*, VstInt32 opcode, VstInt32 index, VstIntPtr, void*, float)
{
    if (opcode == audioMasterVersion) return 2400;
    if (opcode == audioMasterAutomate && index >= 0 && index < 128) gReports[index].fetch_add(1);
    return 0;
}

double secondsSince(std::chrono::steady_clock::time_point t0)
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

// ---- test files ------------------------------------------------------------------------------

void writeWav(const std::string& path, int channels, int rate, int bits, size_t frames, const std::function<float(int, size_t)>& f)
{
    std::vector<uint8_t> d;
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) d.push_back((uint8_t)(v >> (8 * i))); };
    auto u16 = [&](uint32_t v) { d.push_back((uint8_t)v); d.push_back((uint8_t)(v >> 8)); };
    const uint32_t bytes = (uint32_t)(frames * channels * (bits / 8));
    d.insert(d.end(), {'R', 'I', 'F', 'F'}); u32(36 + bytes); d.insert(d.end(), {'W', 'A', 'V', 'E'});
    d.insert(d.end(), {'f', 'm', 't', ' '}); u32(16); u16(1); u16((uint32_t)channels); u32((uint32_t)rate);
    u32((uint32_t)(rate * channels * bits / 8)); u16((uint32_t)(channels * bits / 8)); u16((uint32_t)bits);
    d.insert(d.end(), {'d', 'a', 't', 'a'}); u32(bytes);
    for (size_t i = 0; i < frames; ++i)
        for (int c = 0; c < channels; ++c)
        {
            const double x = std::fmax(-1.0, std::fmin(1.0, (double)f(c, i)));
            const int32_t q = (int32_t)std::lround(x * (bits == 16 ? 32767.0 : 8388607.0));
            for (int b = 0; b < bits / 8; ++b) d.push_back((uint8_t)(q >> (8 * b)));
        }
    FILE* fp = std::fopen(path.c_str(), "wb");
    std::fwrite(d.data(), 1, d.size(), fp);
    std::fclose(fp);
}

std::function<float(int, size_t)> sine(double hz, double rate, double amp = 0.5)
{
    return [=](int, size_t i) { return (float)(amp * std::sin(2.0 * kPi * hz * (double)i / rate)); };
}

// ---- the plugin ------------------------------------------------------------------------------

struct Plug
{
    AEffect* e = nullptr;
    std::vector<float> L, R;   // everything rendered
    std::vector<VstMidiEvent> midi;
    double busy = 0.0;         // seconds spent in processReplacing

    VstIntPtr disp(VstInt32 op, VstInt32 index = 0, VstIntPtr value = 0, void* ptr = nullptr, float opt = 0.0f)
    {
        return e->dispatcher(e, op, index, value, ptr, opt);
    }
    int param(const char* name)
    {
        for (int i = 0; i < e->numParams; ++i)
        {
            char buf[64] = {0};
            disp(effGetParamName, i, 0, buf);
            if (std::strcmp(buf, name) == 0) return i;
        }
        std::printf("no parameter named %s\n", name);
        std::exit(1);
    }
    std::string text(int i)
    {
        char buf[256] = {0};
        disp(effGetParamDisplay, i, 0, buf);
        return buf;
    }
    float get(int i) { return e->getParameter(e, i); }
    void set(int i, float v) { e->setParameter(e, i, v); }
    // A plain value or a choice label, as on screen ("260", "Strings", "1/1").
    void setText(const char* name, const char* value)
    {
        if (disp(effString2Parameter, param(name), 0, (void*)value) == 0)
        {
            std::printf("%s does not take %s\n", name, value);
            std::exit(1);
        }
    }
    std::string programName(int k)
    {
        char buf[64] = {0};
        disp(effGetProgramNameIndexed, k, 0, buf);
        return buf;
    }
    int program(const char* name)
    {
        for (int k = 0; k < e->numPrograms; ++k)
            if (programName(k) == name) return k;
        std::printf("no program named %s\n", name);
        std::exit(1);
    }
    void note(int n, bool on)
    {
        VstMidiEvent m{};
        m.type = kVstMidiType;
        m.byteSize = sizeof(m);
        m.midiData[0] = (char)(on ? 0x90 : 0x80);
        m.midiData[1] = (char)n;
        m.midiData[2] = (char)(on ? 100 : 0);
        midi.push_back(m);
    }
    // One process call of n frames (at most the block size create() announced). `busy` adds up
    // the time spent in it, for CPU load as process time over audio time.
    void block(int n = kBlock)
    {
        if (!midi.empty())
        {
            std::vector<uint8_t> storage(sizeof(VstEvents) + sizeof(VstEvent*) * midi.size());
            VstEvents* ev = reinterpret_cast<VstEvents*>(storage.data());
            ev->numEvents = (VstInt32)midi.size();
            for (size_t i = 0; i < midi.size(); ++i) ev->events[i] = reinterpret_cast<VstEvent*>(&midi[i]);
            disp(effProcessEvents, 0, 0, ev);
        }
        float l[kMaxBlock] = {0}, r[kMaxBlock] = {0};
        float* outs[2] = {l, r};
        const auto t0 = std::chrono::steady_clock::now();
        e->processReplacing(e, nullptr, outs, n);
        busy += secondsSince(t0);
        midi.clear();
        L.insert(L.end(), l, l + n);
        R.insert(R.end(), r, r + n);
    }
    void render(double seconds)
    {
        for (int n = (int)(seconds * kSr / kBlock); n > 0; --n) block();
    }
    // Blocks at about 3x real time (the loader thread needs wall time) until cond() holds.
    bool until(const std::function<bool()>& cond, double seconds = 10.0)
    {
        const auto t0 = std::chrono::steady_clock::now();
        while (secondsSince(t0) < seconds)
        {
            block();
            if (cond()) return true;
            std::this_thread::sleep_for(std::chrono::microseconds(1000));
        }
        return false;
    }
    std::vector<uint8_t> chunk()
    {
        void* p = nullptr;
        const VstIntPtr n = disp(effGetChunk, 0, 0, &p);
        return std::vector<uint8_t>((uint8_t*)p, (uint8_t*)p + n);
    }
};

void* gLib = nullptr;

// Load and open, the MPC's order: sample rate, block size, open (state may be set here), then
// resume (prepare) with start().
Plug create(int maxBlock = kBlock)
{
    using Main = AEffect* (*)(audioMasterCallback);
    Main main = (Main)dlsym(gLib, "VSTPluginMain");
    Plug p;
    p.e = main(hostCallback);
    p.disp(effSetSampleRate, 0, 0, nullptr, (float)kSr);
    p.disp(effSetBlockSize, 0, maxBlock);
    p.disp(effOpen);
    return p;
}
void start(Plug& p) { p.disp(effMainsChanged, 0, 1); }
void destroy(Plug& p)
{
    p.disp(effMainsChanged, 0, 0);
    p.disp(effClose);
}

// The sound parameters' defaults before program 0 became Init. Checks written against those
// defaults set them first, so they go on measuring what they measured.
[[maybe_unused]] void oldDefaults(Plug& p)
{
    for (auto [name, value] : std::initializer_list<std::pair<const char*, const char*>>{
             {"Position", "30"}, {"Scan", "10"}, {"Size", "120"}, {"Density", "24"}, {"Spray", "80"}, {"Pitch Rnd", "8"},
             {"Spread", "60"}, {"Attack", "400"}, {"Decay", "1500"}, {"Sustain", "80"}, {"Release", "2500"},
             {"Cutoff", "9000"}, {"Resonance", "15"}, {"LFO Rate", "0.25"}, {"LFO Div", "1/1"}})
        p.setText(name, value);
}

// Opens entry `index` of `count` in the folder the browser shows and waits until `file` plays.
[[maybe_unused]] bool load(Plug& p, int index, int count, const char* file)
{
    const int browse = p.param("Browse"), open = p.param("Open");
    p.set(browse, (float)index / (float)(count - 1));
    p.block();
    p.set(open, 1.0f);
    p.block();
    return p.until([&] {
        return p.text(p.param("File")) == file && p.text(p.param("Status")).rfind("loaded", 0) == 0;
    }, 20.0);
}

// ---- measurements ----------------------------------------------------------------------------

// Largest second difference |x[i] - 2x[i-1] + x[i-2]| of either channel: a step of size d in the
// output shows up as d here, while a 660 Hz sine of amplitude A stays under A * 0.009.
double maxD2(const Plug& p, size_t from, size_t to)
{
    double m = 0.0;
    for (size_t i = std::max<size_t>(from, 2); i < to; ++i)
    {
        m = std::fmax(m, std::fabs(p.L[i] - 2.0 * p.L[i - 1] + p.L[i - 2]));
        m = std::fmax(m, std::fabs(p.R[i] - 2.0 * p.R[i - 1] + p.R[i - 2]));
    }
    return m;
}

int nonFinite(const Plug& p, size_t from)
{
    int n = 0;
    for (size_t i = from; i < p.L.size(); ++i) n += !std::isfinite(p.L[i]) + !std::isfinite(p.R[i]);
    return n;
}

double rmsDb(const Plug& p, size_t from, size_t to)
{
    double s = 0.0;
    for (size_t i = from; i < to; ++i) s += 0.5 * (p.L[i] * p.L[i] + p.R[i] * p.R[i]);
    return 10.0 * std::log10(s / (double)(to - from) + 1e-30);
}

// The pitch in [lo, hi] Hz over n samples from `from` (L + R, Hann window): Goertzel at 1 Hz
// steps, then the power-weighted mean frequency within 25 Hz of the strongest step. (Grains start
// at random phases, so a sine comes out as a lobe a few Hz wide whose top wanders; its centre
// does not.) Also the share of the scanned power that lies within those 25 Hz.
[[maybe_unused]] double dominantHz(const Plug& p, size_t from, size_t n, double lo, double hi, double* share)
{
    std::vector<double> x(n);
    for (size_t i = 0; i < n; ++i) x[i] = (p.L[from + i] + p.R[from + i]) * (0.5 - 0.5 * std::cos(2.0 * kPi * (double)i / (double)n));
    std::vector<double> pw;
    for (double f = lo; f <= hi; f += 1.0)
    {
        const double w = 2.0 * kPi * f / kSr, c = 2.0 * std::cos(w);
        double s1 = 0.0, s2 = 0.0;
        for (double v : x) { const double s = v + c * s1 - s2; s2 = s1; s1 = s; }
        pw.push_back(s1 * s1 + s2 * s2 - c * s1 * s2);
    }
    size_t k = 1;
    for (size_t i = 1; i + 1 < pw.size(); ++i)
        if (pw[i] > pw[k]) k = i;
    double near = 0.0, moment = 0.0, all = 0.0;
    for (size_t i = 0; i < pw.size(); ++i)
    {
        all += pw[i];
        if (std::fabs((double)i - (double)k) <= 25.0) { near += pw[i]; moment += pw[i] * (lo + (double)i); }
    }
    if (share) *share = near / all;
    return moment / near;
}

} // namespace

#endif // PLUME_TEST_HOST_H
