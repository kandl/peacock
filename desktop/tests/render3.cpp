// render3.cpp - offline VST3 host for the parity and robustness checks (desktop/tests/parity.py).
//
// SPDX-License-Identifier: MIT
//
// Plays a Peacock .vst3 the way tools/render plays the VST2 build: the same input WAV or the same
// held notes, the same transport (playing from sample 0, 4/4), the same program, and writes a
// 32-bit float stereo WAV. With --blocks random the host block size changes every call (1..4096
// frames) and parameters move inside blocks, which the MPC never does but a DAW does.
//
//   render3 <Name.vst3> [--in file.wav] [--notes a,b,c] [--note-len s] [--velocity v] [--phrase f]
//           [--seconds s] [--program n] [--set "Name=typed"]... [--at "s:Name=typed"]...
//           [--block n | --blocks random] [--sr hz] [--bpm x] [--automate id] [--pair k] [--latency]
//           [--state-in f] [--state-out f] [--params] [--resr hz,hz,...] --out file.wav
//   render3 <Name.vst3> --programs
//
// --phrase plays a score instead of the held notes, in tools/render's format ("t note velocity
// duration" a line, # comments), each event at its own frame: a chord struck again after each
// program change (--at "t:Factory=<name>", the program list parameter) is a host browsing programs.
// --set types a value into a parameter (as --text below) after the program, before rendering.
// --at "1.5:Tone=-50" is the same typed value delivered at 1.5 s into the render as a DAW delivers
// automation: a point in that block's inputParameterChanges at its own frame offset, so the adapter
// splits the block at it. Several make a knob turn (tools/render --at takes the same words), which
// is how a click on a knob move is measured through the VST3. The values are read in the order
// given, each one in the unit the parameter shows once the one before it has landed.
// --pair k writes output pair k (0 is 1-2, the main bus; 1 is 3-4, ...) with every output bus on;
// without it only the main bus is on, as a DAW starts.
// --latency prints the latency the plugin reports at --sr once active (setupProcessing, setActive),
// and renders nothing; if it changed on activation, the value before and whether the plugin told
// the host (restartComponent kLatencyChanged), as a host that asked early relies on.
// --state-in loads a state a host saved (setState) after the program and --set; --params then prints
// every parameter as id, name, normalised value and text; --state-out saves the state (getState)
// after the render, as a project is saved after playing, or at once with no --out. Together: a
// project saved with one build opened in another.
// --resr renders at --sr, then stops, changes the sample rate to each rate in turn (setActive off,
// setupProcessing, setActive on) and prints the heap in use after each, and renders again at the
// last rate in the same instance; --out gets that second render.
// --programs prints the program list a host's program menu reads (IUnitInfo): the count, then each
// number and name, and renders nothing.
//
// With --text or --round-trip it renders nothing and checks the parameter text instead, through the
// host's calls (getParamValueByString, getParamStringByValue):
//   --text "Name=typed"  sets parameter Name from the typed text and prints what it then shows;
//                        several run in order, so a bare number can follow a value with a unit
//   --round-trip         reads back every parameter's text at 11 values; exit 1 on a mismatch

#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/ivstunits.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#ifdef __APPLE__
#include <malloc/malloc.h>
#endif

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

constexpr ParamID kProgramParam = 0x50000000;
constexpr ParamID kMidiParamBase = 0x50001000;   // the adapter's hidden MIDI proxies, from here up

struct Options
{
    std::string plugin, in, out, phrase;
    std::vector<int> notes = {48, 55, 60, 64};
    double noteLen = -1.0, seconds = 8.0, sr = 44100.0, bpm = 120.0;
    int velocity = 100, program = -1, block = 128, automate = -1, pair = -1;
    bool randomBlocks = false, roundTrip = false, latency = false, params = false, programs = false;
    std::vector<std::string> texts, sets, ats;
    std::string stateIn, stateOut;
    std::vector<double> resr;
};

[[noreturn]] void usage()
{
    std::fprintf(stderr, "usage: render3 <Name.vst3> [--in file.wav] [--notes a,b] [--note-len s] [--velocity v] [--phrase f]\n"
                         "       [--seconds s] [--program n] [--block n | --blocks random] [--sr hz] [--bpm x]\n"
                         "       [--automate param-index] [--set Name=typed]... [--at s:Name=typed]...\n"
                         "       [--pair k] [--latency]\n"
                         "       [--state-in f] [--state-out f] [--params] [--resr hz,hz,...] --out file.wav\n"
                         "       render3 <Name.vst3> [--text \"Name=typed\"]... [--round-trip]\n"
                         "       render3 <Name.vst3> --programs\n");
    std::exit(1);
}

bool readWav(const std::string& path, std::vector<float>& L, std::vector<float>& R)
{
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    size_t got;
    while ((got = std::fread(buf, 1, sizeof(buf), f)) > 0) d.insert(d.end(), buf, buf + got);
    std::fclose(f);
    auto u16 = [&](size_t p) { return (uint32_t)d[p] | ((uint32_t)d[p + 1] << 8); };
    auto u32 = [&](size_t p) { return u16(p) | (u16(p + 2) << 16); };
    if (d.size() < 12 || std::memcmp(d.data(), "RIFF", 4) || std::memcmp(d.data() + 8, "WAVE", 4)) return false;
    size_t p = 12, dataPos = 0, dataLen = 0;
    int fmt = 0, ch = 0, bits = 0;
    while (p + 8 <= d.size())
    {
        const size_t len = u32(p + 4);
        if (!std::memcmp(d.data() + p, "fmt ", 4)) { fmt = (int)u16(p + 8); ch = (int)u16(p + 10); bits = (int)u16(p + 22); }
        if (!std::memcmp(d.data() + p, "data", 4)) { dataPos = p + 8; dataLen = std::min(len, d.size() - dataPos); }
        p += 8 + len + (len & 1);
    }
    if (!dataPos || fmt != 3 || bits != 32 || ch < 1) return false;
    const size_t frames = dataLen / (4 * (size_t)ch);
    L.resize(frames); R.resize(frames);
    for (size_t i = 0; i < frames; ++i)
    {
        std::memcpy(&L[i], d.data() + dataPos + i * 4 * (size_t)ch, 4);
        std::memcpy(&R[i], d.data() + dataPos + (i * (size_t)ch + (ch > 1 ? 1 : 0)) * 4, 4);
    }
    return true;
}

void writeWav(const std::string& path, const std::vector<float>& L, const std::vector<float>& R, double sr)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::fprintf(stderr, "render3: cannot write %s\n", path.c_str()); std::exit(2); }
    const uint32_t frames = (uint32_t)L.size(), dataBytes = frames * 8, rate = (uint32_t)std::lround(sr);
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + dataBytes); std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(3); u16(2); u32(rate); u32(rate * 8); u16(8); u16(32);
    std::fwrite("data", 1, 4, f); u32(dataBytes);
    for (uint32_t i = 0; i < frames; ++i) { std::fwrite(&L[i], 4, 1, f); std::fwrite(&R[i], 4, 1, f); }
    std::fclose(f);
}

// A --phrase score, tools/render's format: "t note velocity duration" a line, # comments, any order.
// Each line is a note on at t and its note off at t + duration, sorted by time; a note off and a note
// on at the same time keep the order of their lines.
struct NoteEv { double t; bool on; int note, velocity; };

std::vector<NoteEv> readPhrase(const std::string& path)
{
    std::vector<NoteEv> ev;
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) { std::fprintf(stderr, "render3: cannot open phrase %s\n", path.c_str()); std::exit(2); }
    char line[256];
    while (std::fgets(line, sizeof line, f))
    {
        double t, dur;
        int note, vel;
        if (line[0] == '#') continue;
        if (std::sscanf(line, "%lf %d %d %lf", &t, &note, &vel, &dur) == 4)
        {
            ev.push_back({t, true, note, vel});
            ev.push_back({t + dur, false, note, 0});
        }
    }
    std::fclose(f);
    std::stable_sort(ev.begin(), ev.end(), [](const NoteEv& a, const NoteEv& b) { return a.t < b.t; });
    return ev;
}

Options parse(int argc, char** argv)
{
    Options o;
    if (argc < 2) usage();
    o.plugin = argv[1];
    for (int i = 2; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) usage(); return argv[++i]; };
        if (a == "--in") o.in = next();
        else if (a == "--notes")
        {
            o.notes.clear();
            const std::string s = next();
            size_t p = 0;
            while (p < s.size()) { size_t c = s.find(',', p); if (c == std::string::npos) c = s.size(); o.notes.push_back(std::atoi(s.substr(p, c - p).c_str())); p = c + 1; }
        }
        else if (a == "--note-len") o.noteLen = std::atof(next().c_str());
        else if (a == "--velocity") o.velocity = std::atoi(next().c_str());
        else if (a == "--phrase") o.phrase = next();
        else if (a == "--seconds") o.seconds = std::atof(next().c_str());
        else if (a == "--program") o.program = std::atoi(next().c_str());
        else if (a == "--block") o.block = std::max(1, std::atoi(next().c_str()));
        else if (a == "--blocks") { if (next() != "random") usage(); o.randomBlocks = true; }
        else if (a == "--sr") o.sr = std::atof(next().c_str());
        else if (a == "--bpm") o.bpm = std::atof(next().c_str());
        else if (a == "--automate") o.automate = std::atoi(next().c_str());
        else if (a == "--out") o.out = next();
        else if (a == "--text") o.texts.push_back(next());
        else if (a == "--round-trip") o.roundTrip = true;
        else if (a == "--set") o.sets.push_back(next());
        else if (a == "--at") o.ats.push_back(next());
        else if (a == "--pair") o.pair = std::max(0, std::atoi(next().c_str()));
        else if (a == "--latency") o.latency = true;
        else if (a == "--state-in") o.stateIn = next();
        else if (a == "--state-out") o.stateOut = next();
        else if (a == "--params") o.params = true;
        else if (a == "--programs") o.programs = true;
        else if (a == "--resr")
        {
            const std::string s = next();
            size_t p = 0;
            while (p < s.size()) { size_t c = s.find(',', p); if (c == std::string::npos) c = s.size(); o.resr.push_back(std::atof(s.substr(p, c - p).c_str())); p = c + 1; }
        }
        else usage();
    }
    if (o.out.empty() && o.texts.empty() && !o.roundTrip && !o.latency && !o.params && !o.programs && o.stateOut.empty()) usage();
    if (o.noteLen < 0) o.noteLen = std::max(0.5, o.seconds - 2.0);
    return o;
}

// The host's side of the controller: only restartComponent is recorded (--latency).
struct Handler : IComponentHandler
{
    int32 restarts = 0;
    tresult PLUGIN_API beginEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID, ParamValue) override { return kResultOk; }
    tresult PLUGIN_API endEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API restartComponent(int32 flags) override { restarts |= flags; return kResultOk; }
    tresult PLUGIN_API queryInterface(const TUID, void**) override { return kNoInterface; }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
};

size_t heapInUse()
{
#ifdef __APPLE__
    malloc_statistics_t st {};
    malloc_zone_statistics(nullptr, &st);
    return st.size_in_use;
#else
    return 0;
#endif
}

std::string utf8(const String128 s)
{
    std::string r;
    for (int i = 0; i < 128 && s[i]; ++i) r += s[i] < 0x80 ? (char)s[i] : '?';
    return r;
}

// --text and --round-trip: the parameter text as a host reads and writes it. 0 if all is well.
int checkText(IEditController& ctrl, const Options& o)
{
    std::vector<ParameterInfo> params;
    for (int32 i = 0; i < ctrl.getParameterCount(); ++i)
    {
        ParameterInfo pi {};
        if (ctrl.getParameterInfo(i, pi) == kResultOk) params.push_back(pi);
    }
    auto shows = [&](ParamID id, ParamValue v) {
        String128 s {};
        ctrl.getParamStringByValue(id, v, s);
        return utf8(s);
    };
    auto reads = [&](ParamID id, const std::string& text, ParamValue& v) {
        String128 s {};
        for (size_t i = 0; i < text.size() && i < 127; ++i) s[i] = (char16)(unsigned char)text[i];
        return ctrl.getParamValueByString(id, s, v) == kResultOk;
    };
    int failures = 0;
    for (const std::string& t : o.texts)
    {
        const size_t eq = t.find('=');
        const std::string name = t.substr(0, eq), typed = eq == std::string::npos ? "" : t.substr(eq + 1);
        const ParameterInfo* found = nullptr;
        for (const ParameterInfo& pi : params)
            if (utf8(pi.title) == name) found = &pi;
        ParamValue v = 0.0;
        if (!found || !reads(found->id, typed, v))
        {
            std::printf("%s\t%s\t-\n", name.c_str(), typed.c_str());
            ++failures;
            continue;
        }
        ctrl.setParamNormalized(found->id, v);
        std::printf("%s\t%s\t%s\n", name.c_str(), typed.c_str(), shows(found->id, v).c_str());
    }
    if (o.roundTrip)
    {
        int checked = 0;
        for (const ParameterInfo& pi : params)
        {
            if (pi.flags & (ParameterInfo::kIsReadOnly | ParameterInfo::kIsHidden)) continue;   // hosts show neither
            ++checked;
            for (int k = 0; k <= 10; ++k)
            {
                const ParamValue v = k / 10.0;
                const std::string text = shows(pi.id, v);
                ParamValue back = -1.0;
                const bool ok = reads(pi.id, text, back);
                const std::string again = ok ? shows(pi.id, back) : "(unread)";
                if (again != text)
                {
                    std::printf("round trip\t%s\t%.2f\t'%s' -> '%s'\n", utf8(pi.title).c_str(), v, text.c_str(), again.c_str());
                    ++failures;
                }
            }
        }
        std::printf("round trip: %d parameters at 11 values, %d mismatches\n", checked, failures);
    }
    return failures == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv)
{
    const Options o = parse(argc, argv);
    std::string error;
    auto module = VST3::Hosting::Module::create(o.plugin, error);
    if (!module) { std::fprintf(stderr, "render3: %s\n", error.c_str()); return 2; }
    HostApplication host;
    PluginContextFactory::instance().setPluginContext(&host);
    VST3::Hosting::PluginFactory factory = module->getFactory();
    factory.setHostContext(&host);
    IPtr<IComponent> component;
    for (const auto& ci : factory.classInfos())
        if (ci.category() == kVstAudioEffectClass) { component = factory.createInstance<IComponent>(ci.ID()); break; }
    if (!component) { std::fprintf(stderr, "render3: no audio class\n"); return 2; }
    if (component->initialize(&host) != kResultOk) { std::fprintf(stderr, "render3: initialize failed\n"); return 2; }
    FUnknownPtr<IAudioProcessor> proc(component);
    FUnknownPtr<IEditController> ctrl(component);
    if (!proc || !ctrl) { std::fprintf(stderr, "render3: not a single-component effect\n"); return 2; }
    if (o.programs)
    {
        FUnknownPtr<IUnitInfo> units(component);
        ProgramListInfo list {};
        if (!units || units->getProgramListCount() < 1 || units->getProgramListInfo(0, list) != kResultOk)
        {
            std::printf("programs: none\n");
            component->terminate();
            return 1;
        }
        std::printf("programs: %d\n", (int)list.programCount);
        for (int32 i = 0; i < list.programCount; ++i)
        {
            String128 name {};
            units->getProgramName(list.id, i, name);
            std::printf("%d\t%s\n", (int)i, utf8(name).c_str());
        }
        component->terminate();
        return 0;
    }
    if (!o.texts.empty() || o.roundTrip)
    {
        const int result = checkText(*ctrl, o);
        component->terminate();
        return result;
    }

    const bool instrument = component->getBusCount(kAudio, kInput) == 0;
    if (!instrument) component->activateBus(kAudio, kInput, 0, true);
    const int32 numOutBuses = component->getBusCount(kAudio, kOutput);
    if (o.pair >= numOutBuses) { std::fprintf(stderr, "render3: no output pair %d\n", o.pair); return 2; }
    for (int32 b = 0; b < (o.pair >= 0 ? numOutBuses : 1); ++b) component->activateBus(kAudio, kOutput, b, true);
    const int pair = std::max(0, o.pair);
    if (instrument) component->activateBus(kEvent, kInput, 0, true);

    const int maxBlock = o.randomBlocks ? 4096 : o.block;
    ProcessSetup setup {kOffline, kSample32, maxBlock, o.sr};
    if (proc->setupProcessing(setup) != kResultOk) { std::fprintf(stderr, "render3: setupProcessing failed\n"); return 2; }
    if (o.latency)
    {
        Handler handler;
        ctrl->setComponentHandler(&handler);
        const uint32 before = proc->getLatencySamples();
        component->setActive(true);
        const uint32 after = proc->getLatencySamples();
        std::printf("latency: %u samples at %.0f Hz", (unsigned)after, o.sr);
        if (after != before)
            std::printf(" (%u before setActive; %s)", (unsigned)before,
                        (handler.restarts & kLatencyChanged) ? "kLatencyChanged sent" : "the host was not told");
        std::printf("\n");
        component->setActive(false);
        ctrl->setComponentHandler(nullptr);
        component->terminate();
        return 0;
    }
    if (o.program >= 0)
    {
        ParameterInfo pi {};
        int32 numPrograms = 0;
        for (int32 i = 0; i < ctrl->getParameterCount(); ++i)
            if (ctrl->getParameterInfo(i, pi) == kResultOk && pi.id == kProgramParam) numPrograms = pi.stepCount + 1;
        if (numPrograms > 1) ctrl->setParamNormalized(kProgramParam, (double)o.program / (numPrograms - 1));
    }
    for (const std::string& s : o.sets)
    {
        const size_t eq = s.find('=');
        const std::string name = s.substr(0, eq), typed = eq == std::string::npos ? "" : s.substr(eq + 1);
        bool done = false;
        for (int32 i = 0; i < ctrl->getParameterCount() && !done; ++i)
        {
            ParameterInfo pi {};
            if (ctrl->getParameterInfo(i, pi) != kResultOk || utf8(pi.title) != name) continue;
            String128 text {};
            for (size_t k = 0; k < typed.size() && k < 127; ++k) text[k] = (char16)(unsigned char)typed[k];
            ParamValue v = 0.0;
            done = ctrl->getParamValueByString(pi.id, text, v) == kResultOk && ctrl->setParamNormalized(pi.id, v) == kResultOk;
        }
        if (!done) { std::fprintf(stderr, "render3: cannot set %s\n", s.c_str()); return 2; }
    }
    if (!o.stateIn.empty())
    {
        std::vector<char> bytes;
        if (FILE* f = std::fopen(o.stateIn.c_str(), "rb"))
        {
            char buf[65536];
            size_t got;
            while ((got = std::fread(buf, 1, sizeof(buf), f)) > 0) bytes.insert(bytes.end(), buf, buf + got);
            std::fclose(f);
        }
        MemoryStream stream(bytes.data(), (TSize)bytes.size());
        if (bytes.empty() || component->setState(&stream) != kResultOk)
        {
            std::fprintf(stderr, "render3: cannot load the state %s\n", o.stateIn.c_str());
            return 2;
        }
    }
    // --at: the knob turns, as points a host puts in a block's parameter changes. A typed value is
    // read in the unit the parameter shows at the value it holds, so the list is read in order with
    // each value set as a host would have set it, and the parameters are then put back where the
    // program, --set and --state-in left them, for the render to start there.
    struct Point { size_t frame; ParamID id; ParamValue value; };
    std::vector<Point> points;
    if (!o.ats.empty())
    {
        std::vector<std::pair<ParamID, ParamValue>> before;
        for (int32 i = 0; i < ctrl->getParameterCount(); ++i)
        {
            ParameterInfo pi {};
            if (ctrl->getParameterInfo(i, pi) == kResultOk)
                before.push_back({pi.id, ctrl->getParamNormalized(pi.id)});
        }
        for (const std::string& s : o.ats)
        {
            const size_t colon = s.find(':');
            const size_t eq = colon == std::string::npos ? std::string::npos : s.find('=', colon);
            if (eq == std::string::npos) usage();
            const double when = std::atof(s.substr(0, colon).c_str());
            const std::string name = s.substr(colon + 1, eq - colon - 1), typed = s.substr(eq + 1);
            bool done = false;
            for (int32 i = 0; i < ctrl->getParameterCount() && !done; ++i)
            {
                ParameterInfo pi {};
                if (ctrl->getParameterInfo(i, pi) != kResultOk || utf8(pi.title) != name) continue;
                String128 text {};
                for (size_t k = 0; k < typed.size() && k < 127; ++k) text[k] = (char16)(unsigned char)typed[k];
                ParamValue v = 0.0;
                if (ctrl->getParamValueByString(pi.id, text, v) != kResultOk) break;
                if (ctrl->setParamNormalized(pi.id, v) != kResultOk) break;
                points.push_back({(size_t)std::llround(when * o.sr), pi.id, v});
                done = true;
            }
            if (!done) { std::fprintf(stderr, "render3: cannot set %s at %g s\n", name.c_str(), when); return 2; }
        }
        for (const std::pair<ParamID, ParamValue>& p : before) ctrl->setParamNormalized(p.first, p.second);
        std::stable_sort(points.begin(), points.end(),
                         [](const Point& a, const Point& b) { return a.frame < b.frame; });
    }
    if (o.params)
        for (int32 i = 0; i < ctrl->getParameterCount(); ++i)
        {
            ParameterInfo pi {};
            if (ctrl->getParameterInfo(i, pi) != kResultOk || pi.id >= kMidiParamBase) continue;
            const ParamValue v = ctrl->getParamNormalized(pi.id);
            String128 text {};
            ctrl->getParamStringByValue(pi.id, v, text);
            std::printf("%u\t%s\t%.9g\t%s\n", (unsigned)pi.id, utf8(pi.title).c_str(), v, utf8(text).c_str());
        }
    auto saveState = [&]() -> bool {
        if (o.stateOut.empty()) return true;
        MemoryStream stream;
        FILE* f = std::fopen(o.stateOut.c_str(), "wb");
        const bool ok = f && component->getState(&stream) == kResultOk
                        && std::fwrite(stream.getData(), 1, (size_t)stream.getSize(), f) == (size_t)stream.getSize();
        if (f) std::fclose(f);
        if (!ok) std::fprintf(stderr, "render3: cannot save the state to %s\n", o.stateOut.c_str());
        return ok;
    };
    if (o.out.empty())
    {
        const bool ok = saveState();
        component->terminate();
        return ok ? 0 : 2;
    }
    component->setActive(true);
    proc->setProcessing(true);

    std::vector<float> wavL, wavR, inL, inR, outL, outR;
    if (!instrument && !o.in.empty() && !readWav(o.in, wavL, wavR))
    {
        std::fprintf(stderr, "render3: cannot read %s (32-bit float WAV)\n", o.in.c_str());
        return 2;
    }

    HostProcessData data;
    data.prepare(*component, maxBlock, kSample32);
    EventList events;
    ParameterChanges inChanges, outChanges;
    ProcessContext ctx {};

    const std::vector<NoteEv> score = o.phrase.empty() ? std::vector<NoteEv>() : readPhrase(o.phrase);
    // One pass over the input (or the held notes, or the score) at sample rate sr, into outL and outR.
    auto render = [&](double sr) -> bool {
        const size_t frames = (size_t)(o.seconds * sr);
        inL.assign(frames, 0.0f); inR.assign(frames, 0.0f); outL.assign(frames, 0.0f); outR.assign(frames, 0.0f);
        for (size_t i = 0; i < frames && i < wavL.size(); ++i) { inL[i] = wavL[i]; inR[i] = wavR[i]; }
        std::mt19937 rng(1234);
        std::uniform_int_distribution<int> blockDist(1, 4096);

        const size_t noteOffAt = (size_t)(o.noteLen * sr);
        bool notesOn = false, notesOff = false;
        size_t pos = 0, nextEv = 0;
        while (pos < frames)
        {
            int n = o.randomBlocks ? blockDist(rng) : o.block;
            // every so often a run of tiny blocks, as some hosts do around loop points
            if (o.randomBlocks && (pos / 4096) % 17 == 3) n = std::min(n, 7);
            n = (int)std::min<size_t>((size_t)n, frames - pos);

            data.numSamples = n;
            if (!instrument)
            {
                std::memcpy(data.inputs[0].channelBuffers32[0], inL.data() + pos, sizeof(float) * (size_t)n);
                std::memcpy(data.inputs[0].channelBuffers32[1], inR.data() + pos, sizeof(float) * (size_t)n);
            }
            events.clear();
            if (instrument && !score.empty())
                for (; nextEv < score.size() && (size_t)(score[nextEv].t * sr) < pos + (size_t)n; ++nextEv)
                {
                    const NoteEv& s = score[nextEv];
                    const size_t at = (size_t)(s.t * sr);
                    Event e {};
                    e.sampleOffset = at > pos ? (int32)(at - pos) : 0;
                    if (s.on)
                    {
                        e.type = Event::kNoteOnEvent;
                        e.noteOn.pitch = (int16)s.note;
                        e.noteOn.velocity = (float)s.velocity / 127.0f;
                        e.noteOn.noteId = -1;
                    }
                    else
                    {
                        e.type = Event::kNoteOffEvent;
                        e.noteOff.pitch = (int16)s.note;
                        e.noteOff.noteId = -1;
                    }
                    events.addEvent(e);
                }
            else if (instrument)
            {
                if (!notesOn)
                {
                    for (int note : o.notes)
                    {
                        Event e {};
                        e.type = Event::kNoteOnEvent;
                        e.sampleOffset = 0;
                        e.noteOn.pitch = (int16)note;
                        e.noteOn.velocity = (float)o.velocity / 127.0f;
                        e.noteOn.noteId = -1;
                        events.addEvent(e);
                    }
                    notesOn = true;
                }
                if (!notesOff && noteOffAt >= pos && noteOffAt < pos + (size_t)n)
                {
                    for (int note : o.notes)
                    {
                        Event e {};
                        e.type = Event::kNoteOffEvent;
                        e.sampleOffset = (int32)(noteOffAt - pos);
                        e.noteOff.pitch = (int16)note;
                        e.noteOff.noteId = -1;
                        events.addEvent(e);
                    }
                    notesOff = true;
                }
            }
            inChanges.clearQueue();
            outChanges.clearQueue();
            for (const Point& p : points)                  // sorted, so each queue's offsets rise
                if (p.frame >= pos && p.frame < pos + (size_t)n)
                {
                    int32 qi = 0;
                    if (IParamValueQueue* q = inChanges.addParameterData(p.id, qi))
                    {
                        int32 pi = 0;
                        q->addPoint((int32)(p.frame - pos), p.value, pi);
                    }
                }
            if (o.automate >= 0)
            {
                // a slow sine sweep of one parameter, with a point every 64 frames inside the block
                int32 qi = 0;
                if (IParamValueQueue* q = inChanges.addParameterData((ParamID)o.automate, qi))
                    for (int k = 0; k < n; k += 64)
                    {
                        int32 pi = 0;
                        const double t = (double)(pos + (size_t)k) / sr;
                        q->addPoint(k, 0.5 + 0.45 * std::sin(2.0 * 3.14159265358979 * 0.25 * t), pi);
                    }
            }

            const double ppq = (double)pos / sr * o.bpm / 60.0;
            ctx = ProcessContext {};
            ctx.state = ProcessContext::kPlaying | ProcessContext::kTempoValid | ProcessContext::kTimeSigValid
                      | ProcessContext::kProjectTimeMusicValid | ProcessContext::kBarPositionValid;
            ctx.sampleRate = sr;
            ctx.projectTimeSamples = (TSamples)pos;
            ctx.tempo = o.bpm;
            ctx.projectTimeMusic = ppq;
            ctx.barPositionMusic = std::floor(ppq / 4.0) * 4.0;
            ctx.timeSigNumerator = 4;
            ctx.timeSigDenominator = 4;
            data.processContext = &ctx;
            data.inputEvents = &events;
            data.inputParameterChanges = &inChanges;
            data.outputParameterChanges = &outChanges;

            if (proc->process(data) != kResultOk) { std::fprintf(stderr, "render3: process failed\n"); return false; }
            std::memcpy(outL.data() + pos, data.outputs[pair].channelBuffers32[0], sizeof(float) * (size_t)n);
            std::memcpy(outR.data() + pos, data.outputs[pair].channelBuffers32[1], sizeof(float) * (size_t)n);
            pos += (size_t)n;
        }
        return true;
    };

    if (!o.resr.empty()) std::printf("%.0f Hz: %.1f MB in use\n", o.sr, (double)heapInUse() / 1048576.0);
    if (!render(o.sr)) return 2;
    for (double sr : o.resr)
    {
        proc->setProcessing(false);
        component->setActive(false);
        ProcessSetup again {kOffline, kSample32, maxBlock, sr};
        if (proc->setupProcessing(again) != kResultOk) { std::fprintf(stderr, "render3: setupProcessing failed\n"); return 2; }
        component->setActive(true);
        proc->setProcessing(true);
        std::printf("%.0f Hz: %.1f MB in use\n", sr, (double)heapInUse() / 1048576.0);
    }
    const double lastSr = o.resr.empty() ? o.sr : o.resr.back();
    if (!o.resr.empty() && !render(lastSr)) return 2;

    proc->setProcessing(false);
    component->setActive(false);
    if (!saveState()) return 2;
    data.unprepare();
    component->terminate();
    writeWav(o.out, outL, outR, lastSr);
    return 0;
}
