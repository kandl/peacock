// score.cpp - plays a timed MIDI score through Orbit's native build, for tests/check.py.
//
// SPDX-License-Identifier: MIT
//
// tools/render plays one chord. Orbit's checks need more: notes at given times, the sustain
// pedal, pitch bend, the mod wheel, channel and poly pressure, parameter moves and program
// changes at exact sample positions, and a stopped or playing transport. Everything else
// (VST2 hosting, the WAV writer, the JSON line) follows tools/render/render.cpp.
//
//   score <lib> [options] [events]
//     --seconds s  --block n  --bpm x  --stopped  --program n  --set Name=value  --out file.wav
//                            a value is a plain value, a choice label, or @x for the normalized x
//     --trace Name           print that parameter's 0..1 value after every block (stderr, CSV)
//     --dump                 print every parameter (index, name, 0..1 value, display) as JSON, exit
//     --dump-end             print them after the render, on the line before the stats
//     --dump-programs        print every program, one JSON line each ({"name", "params"}), exit
//     --load-state file      set the plugin's state chunk from the file before anything else
//     --save-state file      write its state chunk to the file after --program and --set
//   events, each "time_s:kind:args", sent at that sample inside its block:
//     T:on:note:vel   T:off:note   T:cc:num:val   T:bend:v (-8192..8191)   T:cp:val
//     T:pp:note:val   T:set:Name=value   T:prog:n
//
// Build: clang++ -std=c++17 -O2 -I<sdk>/framework score.cpp -o score (tests/check.py does it)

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
    double samplePos = 0.0, bpm = 120.0;
    bool playing = true;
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
            t.flags = kVstTempoValid | kVstTimeSigValid | kVstPpqPosValid | kVstBarsValid | (g.playing ? kVstTransportPlaying : 0);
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

int findParam(AEffect* e, const std::string& name)
{
    for (int i = 0; i < e->numParams; ++i)
    {
        char buf[256] = {0};
        disp(e, effGetParamName, i, 0, buf);
        if (name == buf) return i;
    }
    return -1;
}

bool setByName(AEffect* e, const std::string& assign)
{
    const size_t eq = assign.find('=');
    if (eq == std::string::npos) return false;
    const std::string name = assign.substr(0, eq), value = assign.substr(eq + 1);
    const int i = findParam(e, name);
    if (i < 0) { std::fprintf(stderr, "score: no parameter named \"%s\"\n", name.c_str()); return false; }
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
        std::fprintf(stderr, "score: parameter \"%s\" did not accept \"%s\"\n", name.c_str(), value.c_str());
        return false;
    }
    return true;
}

std::string quoted(std::string s)
{
    for (char& c : s) if (c == '"' || c == '\\') c = '\'';
    return "\"" + s + "\"";
}

// Every parameter (index, name, normalized value, display) as a JSON array, no newline.
void dumpParams(AEffect* e)
{
    std::printf("[");
    for (int i = 0; i < e->numParams; ++i)
    {
        char name[256] = {0}, display[256] = {0};
        disp(e, effGetParamName, i, 0, name);
        disp(e, effGetParamDisplay, i, 0, display);
        std::printf("%s{\"index\": %d, \"name\": %s, \"value\": %.9g, \"display\": %s}", i ? ", " : "", i,
                    quoted(name).c_str(), (double)e->getParameter(e, i), quoted(display).c_str());
    }
    std::printf("]");
}

struct Event
{
    size_t at = 0;
    std::string kind;
    std::vector<std::string> args;
};

std::vector<std::string> split(const std::string& s, char c, int maxParts)
{
    std::vector<std::string> out;
    size_t p = 0;
    while ((int)out.size() < maxParts - 1)
    {
        const size_t q = s.find(c, p);
        if (q == std::string::npos) break;
        out.push_back(s.substr(p, q - p));
        p = q + 1;
    }
    out.push_back(s.substr(p));
    return out;
}

void writeWav(const std::string& path, const std::vector<float>& L, const std::vector<float>& R)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::fprintf(stderr, "score: cannot write %s\n", path.c_str()); return; }
    const uint32_t frames = (uint32_t)L.size(), dataBytes = frames * 8;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + dataBytes); std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(3); u16(2); u32(44100); u32(44100 * 8); u16(8); u16(32);
    std::fwrite("data", 1, 4, f); u32(dataBytes);
    for (uint32_t i = 0; i < frames; ++i) { std::fwrite(&L[i], 4, 1, f); std::fwrite(&R[i], 4, 1, f); }
    std::fclose(f);
}

[[noreturn]] void usage()
{
    std::fprintf(stderr, "usage: score <lib> [--seconds s] [--block n] [--bpm x] [--stopped] [--program n]\n"
                         "       [--set Name=value]... [--trace Name]... [--dump] [--dump-end] [--dump-programs]\n"
                         "       [--load-state file] [--save-state file]\n"
                         "       [--out file.wav] [T:kind:args]...\n");
    std::exit(2);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) usage();
    const std::string lib = argv[1];
    double seconds = 4.0;
    int block = 128, program = -1;
    std::string out, loadState, saveState;
    std::vector<std::string> sets, traces;
    std::vector<Event> events;
    bool dump = false, dumpEnd = false, dumpPrograms = false;
    for (int i = 2; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) usage(); return argv[++i]; };
        if (a == "--seconds") seconds = std::atof(next().c_str());
        else if (a == "--block") block = std::max(1, std::atoi(next().c_str()));
        else if (a == "--bpm") g.bpm = std::atof(next().c_str());
        else if (a == "--stopped") g.playing = false;
        else if (a == "--program") program = std::atoi(next().c_str());
        else if (a == "--set") sets.push_back(next());
        else if (a == "--trace") traces.push_back(next());
        else if (a == "--out") out = next();
        else if (a == "--dump") dump = true;
        else if (a == "--dump-end") dumpEnd = true;
        else if (a == "--dump-programs") dumpPrograms = true;
        else if (a == "--load-state") loadState = next();
        else if (a == "--save-state") saveState = next();
        else
        {
            const std::vector<std::string> head = split(a, ':', 3);
            if (head.size() < 2) usage();
            Event ev;
            ev.at = (size_t)std::llround(std::atof(head[0].c_str()) * kSampleRate);
            ev.kind = head[1];
            if (head.size() > 2) ev.args = ev.kind == "set" ? std::vector<std::string>{head[2]} : split(head[2], ':', 8);
            events.push_back(ev);
        }
    }
    std::stable_sort(events.begin(), events.end(), [](const Event& x, const Event& y) { return x.at < y.at; });

    void* h = dlopen(lib.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) { std::fprintf(stderr, "score: dlopen failed: %s\n", dlerror()); return 2; }
    typedef AEffect* (*Entry)(audioMasterCallback);
    Entry entry = (Entry)dlsym(h, "VSTPluginMain");
    AEffect* e = entry ? entry(&hostCallback) : nullptr;
    if (!e) { std::fprintf(stderr, "score: no plugin\n"); return 2; }

    disp(e, effOpen);
    disp(e, effSetSampleRate, 0, 0, nullptr, (float)kSampleRate);
    disp(e, effSetBlockSize, 0, block);
    if (dumpPrograms)
    {
        for (int p = 0; p < e->numPrograms; ++p)
        {
            char name[256] = {0};
            disp(e, effGetProgramNameIndexed, p, 0, name);
            disp(e, effSetProgram, 0, p);
            std::printf("{\"name\": %s, \"params\": ", quoted(name).c_str());
            dumpParams(e);
            std::printf("}\n");
        }
        disp(e, effClose);
        return 0;
    }
    if (!loadState.empty())
    {
        FILE* f = std::fopen(loadState.c_str(), "rb");
        if (!f) { std::fprintf(stderr, "score: cannot read %s\n", loadState.c_str()); return 2; }
        std::vector<uint8_t> chunk;
        uint8_t buf[4096];
        for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) chunk.insert(chunk.end(), buf, buf + n);
        std::fclose(f);
        if (disp(e, effSetChunk, 0, (VstIntPtr)chunk.size(), chunk.data()) != 1)
        {
            std::fprintf(stderr, "score: the plugin refused the state in %s\n", loadState.c_str());
            return 2;
        }
    }
    if (program >= 0) disp(e, effSetProgram, 0, program);
    for (const std::string& s : sets) if (!setByName(e, s)) return 2;
    if (!saveState.empty())
    {
        void* data = nullptr;
        const VstIntPtr n = disp(e, effGetChunk, 0, 0, &data);
        FILE* f = std::fopen(saveState.c_str(), "wb");
        if (!f || n <= 0 || std::fwrite(data, 1, (size_t)n, f) != (size_t)n)
        {
            std::fprintf(stderr, "score: cannot write the state to %s\n", saveState.c_str());
            return 2;
        }
        std::fclose(f);
    }
    if (dump)
    {
        dumpParams(e);
        std::printf("\n");
        disp(e, effClose);
        return 0;
    }
    std::vector<int> traceIdx;
    for (const std::string& t : traces)
    {
        const int i = findParam(e, t);
        if (i < 0) { std::fprintf(stderr, "score: no parameter named \"%s\" to trace\n", t.c_str()); return 2; }
        traceIdx.push_back(i);
    }
    disp(e, effMainsChanged, 0, 1);

    const size_t frames = (size_t)(seconds * kSampleRate);
    std::vector<float> outL(frames, 0.0f), outR(frames, 0.0f), bufL((size_t)block), bufR((size_t)block);
    float* outs[2] = {bufL.data(), bufR.data()};
    float* ins[1] = {nullptr};
    std::vector<uint8_t> evStorage(sizeof(VstEvents) + sizeof(VstEvent*) * 256, 0);
    std::vector<VstMidiEvent> midi(256);

    if (!traces.empty())
    {
        std::fprintf(stderr, "t");
        for (const std::string& t : traces) std::fprintf(stderr, ",%s", t.c_str());
        std::fprintf(stderr, "\n");
    }

    double processSeconds = 0.0, worstBlock = 0.0;
    size_t ev = 0;
    for (size_t pos = 0; pos < frames; pos += (size_t)block)
    {
        const int n = (int)std::min<size_t>((size_t)block, frames - pos);
        g.samplePos = (double)pos;
        int count = 0;
        // Parameter sets and program changes land between blocks (as from a host); MIDI lands
        // on its sample inside the block.
        for (; ev < events.size() && events[ev].at < pos + (size_t)n; ++ev)
        {
            const Event& x = events[ev];
            if (x.kind == "set") { if (!setByName(e, x.args[0])) return 2; continue; }
            if (x.kind == "prog") { disp(e, effSetProgram, 0, std::atoi(x.args[0].c_str())); continue; }
            auto arg = [&](size_t k) { return k < x.args.size() ? std::atoi(x.args[k].c_str()) : 0; };
            uint8_t st = 0;
            int d1 = 0, d2 = 0;
            if (x.kind == "on") { st = 0x90; d1 = arg(0); d2 = arg(1); }
            else if (x.kind == "off") { st = 0x80; d1 = arg(0); }
            else if (x.kind == "cc") { st = 0xB0; d1 = arg(0); d2 = arg(1); }
            else if (x.kind == "bend") { const int v = std::clamp(arg(0), -8192, 8191) + 8192; st = 0xE0; d1 = v & 0x7F; d2 = (v >> 7) & 0x7F; }
            else if (x.kind == "cp") { st = 0xD0; d1 = arg(0); }
            else if (x.kind == "pp") { st = 0xA0; d1 = arg(0); d2 = arg(1); }
            else { std::fprintf(stderr, "score: unknown event kind \"%s\"\n", x.kind.c_str()); return 2; }
            VstMidiEvent& m = midi[(size_t)count];
            std::memset(&m, 0, sizeof(m));
            m.type = kVstMidiType;
            m.byteSize = sizeof(VstMidiEvent);
            m.deltaFrames = (VstInt32)(x.at > pos ? x.at - pos : 0);
            m.midiData[0] = (char)st; m.midiData[1] = (char)d1; m.midiData[2] = (char)d2;
            reinterpret_cast<VstEvents*>(evStorage.data())->events[count] = reinterpret_cast<VstEvent*>(&m);
            if (++count == 256) break;
        }
        VstEvents* evs = reinterpret_cast<VstEvents*>(evStorage.data());
        evs->numEvents = count;
        disp(e, effProcessEvents, 0, 0, evs);

        std::fill(bufL.begin(), bufL.end(), 0.0f);
        std::fill(bufR.begin(), bufR.end(), 0.0f);
        const auto t0 = std::chrono::steady_clock::now();
        e->processReplacing(e, ins, outs, n);
        const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        processSeconds += dt;
        worstBlock = std::max(worstBlock, dt / ((double)n / kSampleRate));
        for (int i = 0; i < n; ++i) { outL[pos + (size_t)i] = bufL[(size_t)i]; outR[pos + (size_t)i] = bufR[(size_t)i]; }

        if (!traceIdx.empty())
        {
            std::fprintf(stderr, "%.6f", (double)(pos + (size_t)n) / kSampleRate);
            for (int i : traceIdx) std::fprintf(stderr, ",%.5f", (double)e->getParameter(e, i));
            std::fprintf(stderr, "\n");
        }
    }
    disp(e, effMainsChanged, 0, 0);
    if (dumpEnd) { dumpParams(e); std::printf("\n"); }

    double peak = 0.0, sumSq = 0.0;
    long nonfinite = 0;
    for (size_t i = 0; i < frames; ++i)
        for (float v : {outL[i], outR[i]})
        {
            if (!std::isfinite(v)) { ++nonfinite; continue; }
            peak = std::max(peak, (double)std::fabs(v));
            sumSq += (double)v * v;
        }
    auto db = [](double x) { return x > 1e-12 ? 20.0 * std::log10(x) : -240.0; };
    std::printf("{\"peak_db\": %.3f, \"rms_db\": %.3f, \"nonfinite\": %ld, \"cpu_pct\": %.4f, \"max_block_pct\": %.3f}\n",
                db(peak), db(std::sqrt(sumSq / (2.0 * (double)std::max<size_t>(frames, 1)))), nonfinite,
                100.0 * processSeconds / seconds, 100.0 * worstBlock);
    if (!out.empty()) writeWav(out, outL, outR);
    disp(e, effClose);
    return nonfinite ? 1 : 0;
}
