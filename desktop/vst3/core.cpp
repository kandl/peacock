// core.cpp - Core over an mpc::Plugin: the one file of the desktop targets that sees the VST2 ABI.
//
// SPDX-License-Identifier: MIT

#include "core.h"

#include <mpc_plugin.h>
#include <mpc_resources.h>

#include "../../shared/peacock/desktop.h"
#include "../../shared/peacock/fs.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

// The plugin's MPC_PLUGIN_ENTRY, renamed by the build (-DVSTPluginMain=peacock_mpc_entry) so the
// desktop bundle exports only its own entry points.
extern "C" AEffect* peacock_mpc_entry(audioMasterCallback host);

namespace peacock::desktop {

namespace {

constexpr int kMaxMidi = 1024;

ParamDesc describe(const mpc::Param& p)
{
    ParamDesc d;
    d.id = p.id;
    d.name = p.name;
    d.unit = p.unit;
    d.min = p.min;
    d.max = p.max;
    d.def = p.def;
    d.defNormalised = p.toNormalised(p.def);
    d.automatable = p.automatable;
    d.choices = p.choices;
    switch (p.kind)
    {
        case mpc::Param::Kind::Bool: d.kind = Kind::Bool; d.steps = 1; break;
        case mpc::Param::Kind::Int: d.kind = Kind::Int; d.steps = (int)std::lround(p.max - p.min); break;
        case mpc::Param::Kind::Choice: d.kind = Kind::Choice; d.steps = p.choices.size() > 1 ? (int)p.choices.size() - 1 : 0; break;
        case mpc::Param::Kind::Float:
        default: d.kind = Kind::Float; d.steps = 0; break;
    }
    return d;
}

bool sameText(const std::string& a, const std::string& b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
    return true;
}

std::string trimmed(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

// A number and the factor its unit puts on it, seconds and hertz being 1: "1.2 s", "350ms", "2k",
// "-6 dB" (a unit not in the table counts as 1). A decimal comma reads as a point. False if the
// text does not start with a finite number.
bool measure(const std::string& text, double& number, double& factor, bool& unit)
{
    std::string t = trimmed(text);
    for (char& c : t)
        if (c == ',') c = '.';
    char* end = nullptr;
    number = std::strtod(t.c_str(), &end);
    if (end == t.c_str() || !std::isfinite(number)) return false;
    std::string u = trimmed(end);
    for (char& c : u) c = (char)std::tolower((unsigned char)c);
    unit = !u.empty();
    factor = u == "ms" ? 1e-3 : (u == "k" || u == "khz") ? 1e3 : 1.0;
    return true;
}

}  // namespace

struct Core::Impl
{
    AEffect* effect = nullptr;
    mpc::Plugin* plugin = nullptr;
    Reports* reports = nullptr;
    std::vector<ParamDesc> params;
    VstTimeInfo time {};
    bool timeValid = false;
    VstMidiEvent midi[kMaxMidi];
    VstEvent* midiPtrs[kMaxMidi];
    alignas(VstEvents) char eventsStorage[sizeof(VstEvents) + sizeof(VstEvent*) * kMaxMidi];

    static VstIntPtr host(AEffect* e, VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt)
    {
        (void)value; (void)ptr;
        if (opcode == audioMasterVersion) return kVstVersion;
        Impl* self = e != nullptr ? static_cast<Impl*>(e->user) : nullptr;
        if (self == nullptr) return 0;
        switch (opcode)
        {
            case audioMasterAutomate:
                if (self->reports != nullptr) self->reports->parameterReported(index, opt);
                return 0;
            case audioMasterGetTime:
                return self->timeValid ? reinterpret_cast<VstIntPtr>(&self->time) : 0;
            case audioMasterGetSampleRate:
                return (VstIntPtr)self->plugin->sampleRate();
            case audioMasterGetBlockSize:
                return self->plugin->maxBlockSize();
            default:
                return 0;
        }
    }
};

std::unique_ptr<Core> Core::create(Reports* reports)
{
    std::unique_ptr<Core> core(new Core());
    core->impl_ = std::make_unique<Impl>();
    Impl& m = *core->impl_;
    m.reports = reports;
    m.effect = peacock_mpc_entry(&Impl::host);
    if (m.effect == nullptr || m.effect->object == nullptr) return nullptr;
    m.effect->user = &m;
    m.plugin = static_cast<mpc::Plugin*>(m.effect->object);
    m.params.reserve((size_t)m.plugin->numParams());
    for (int i = 0; i < m.plugin->numParams(); ++i) m.params.push_back(describe(m.plugin->param(i)));
    return core;
}

Core::~Core()
{
    if (impl_ && impl_->effect != nullptr)
        impl_->effect->dispatcher(impl_->effect, effClose, 0, 0, nullptr, 0.0f);   // deletes the plugin
}

const char* Core::name() const { return impl_->plugin->info().name; }
const char* Core::vendor() const { return impl_->plugin->info().vendor; }
uint32_t Core::uniqueId() const { return impl_->plugin->info().uniqueId; }
bool Core::isInstrument() const { return impl_->plugin->info().isInstrument; }
int Core::numInputs() const { return impl_->plugin->info().numInputs; }
int Core::numOutputs() const { return impl_->plugin->info().numOutputs; }
int Core::latencySamples() const { return impl_->plugin->info().latencySamples; }
int Core::tailSamples() const { return impl_->plugin->info().tailSamples; }

int Core::numParams() const { return (int)impl_->params.size(); }
const ParamDesc& Core::param(int i) const { return impl_->params[(size_t)i]; }
float Core::getNormalised(int i) const { return impl_->plugin->getNormalised(i); }
void Core::setNormalised(int i, float normalised) { impl_->plugin->setNormalised(i, normalised); }

std::string Core::text(int i, float normalised) const
{
    const mpc::Param& p = impl_->plugin->param(i);
    const float plain = p.toPlain(normalised);
    std::string s;
    if (!impl_->plugin->formatValue(i, plain, s)) s = p.display(plain);
    return s;
}

bool Core::parse(int i, const std::string& text, float& normalised) const
{
    const mpc::Param& p = impl_->plugin->param(i);
    const std::string t = trimmed(text);
    if (t.empty()) return false;
    if (findText(i, t, normalised)) return true;
    float plain = 0.0f;
    switch (p.kind)
    {
        case mpc::Param::Kind::Bool:
            if (sameText(t, "on") || t == "1") plain = 1.0f;
            else if (sameText(t, "off") || t == "0") plain = 0.0f;
            else return false;
            break;
        case mpc::Param::Kind::Choice:
        {
            int found = -1;
            for (size_t k = 0; k < p.choices.size() && found < 0; ++k)
                if (sameText(t, p.choices[k])) found = (int)k;
            if (found < 0) return false;
            plain = (float)found;
            break;
        }
        case mpc::Param::Kind::Int:
        {
            double v = 0.0, factor = 1.0;
            bool unit = false;
            if (!measure(t, v, factor, unit)) return false;
            plain = (float)v;
            break;
        }
        case mpc::Param::Kind::Float:
        default:
        {
            // The plain value whose own text comes closest to what was typed, so units work however
            // the plugin keeps the value: Plume keeps times in ms and shows "1.20 s" past a second.
            // A bare number is in the unit shown now: "250" while it shows "400 ms" is 250 ms.
            double v = 0.0, factor = 1.0, m = 0.0, f = 1.0;
            bool unit = false, u = false;
            if (!measure(t, v, factor, unit)) return false;
            if (!unit && measure(Core::text(i, getNormalised(i)), m, f, u)) factor = f;
            const double target = v * factor;
            plain = (float)v;
            double best = HUGE_VAL;
            for (double scale : {1.0, 1e3, 1e-3, 1e2, 1e-2})
            {
                const float candidate = std::clamp((float)(v * scale), std::min(p.min, p.max), std::max(p.min, p.max));
                if (!measure(Core::text(i, p.toNormalised(candidate)), m, f, u)) continue;
                const double error = std::abs(m * f - target);
                if (error < best)
                {
                    best = error;
                    plain = candidate;
                }
            }
            break;
        }
    }
    normalised = p.toNormalised(plain);
    return true;
}

// The plugin's own text for a value ("A", "1/4 D", "-inf") is not always a number: find the value
// that shows it. Stepped parameters try every step; continuous ones a fine grid.
bool Core::findText(int i, const std::string& text, float& normalised) const
{
    const ParamDesc& d = impl_->params[(size_t)i];
    const std::string t = trimmed(text);
    const int n = d.steps > 0 ? d.steps : 4096;
    for (int k = 0; k <= n; ++k)
    {
        const float v = (float)k / (float)n;
        if (sameText(trimmed(Core::text(i, v)), t)) { normalised = v; return true; }
    }
    return false;
}

float Core::toPlain(int i, float normalised) const { return impl_->plugin->param(i).toPlain(normalised); }
float Core::toNormalised(int i, float plain) const { return impl_->plugin->param(i).toNormalised(plain); }

int Core::numPrograms() const { return impl_->plugin->numPrograms(); }
std::string Core::programName(int i) const { return impl_->plugin->programName(i); }
int Core::currentProgram() const { return impl_->plugin->currentProgram(); }
void Core::setProgram(int i) { impl_->plugin->setProgram(i); }

std::vector<uint8_t> Core::saveState() { return impl_->plugin->internalSaveState(); }
bool Core::loadState(const uint8_t* data, size_t size) { return impl_->plugin->internalLoadState(data, size); }

void Core::setSampleRate(double sampleRate) { impl_->plugin->internalSetSampleRate(sampleRate); }
void Core::setBlockSize(int frames) { impl_->plugin->internalSetBlockSize(frames); }
void Core::resume() { impl_->plugin->internalResume(); }

void Core::process(float* const* inputs, float* const* outputs, int frames, const Midi* midi, int numMidi,
                   const TimeInfo& t)
{
    Impl& m = *impl_;
    m.timeValid = t.valid;
    if (t.valid)
    {
        VstTimeInfo& v = m.time;
        v = VstTimeInfo {};
        v.samplePos = t.samplePos;
        v.sampleRate = t.sampleRate;
        v.ppqPos = t.ppq;
        v.tempo = t.tempo;
        v.barStartPos = t.barStart;
        v.cycleStartPos = t.cycleStart;
        v.cycleEndPos = t.cycleEnd;
        v.timeSigNumerator = t.sigNum;
        v.timeSigDenominator = t.sigDen;
        v.flags = (t.playing ? kVstTransportPlaying : 0) | (t.recording ? kVstTransportRecording : 0)
                | (t.cycling ? kVstTransportCycleActive : 0) | (t.tempoValid ? kVstTempoValid : 0)
                | (t.ppqValid ? kVstPpqPosValid : 0) | (t.barValid ? kVstBarsValid : 0)
                | (t.cycleValid ? kVstCyclePosValid : 0) | (t.sigValid ? kVstTimeSigValid : 0);
    }
    if (numMidi > 0)
    {
        if (numMidi > kMaxMidi) numMidi = kMaxMidi;
        VstEvents* evs = reinterpret_cast<VstEvents*>(m.eventsStorage);
        evs->numEvents = numMidi;
        evs->reserved = 0;
        for (int i = 0; i < numMidi; ++i)
        {
            VstMidiEvent& e = m.midi[i];
            e = VstMidiEvent {};
            e.type = kVstMidiType;
            e.byteSize = sizeof(VstMidiEvent);
            e.deltaFrames = midi[i].offset;
            e.midiData[0] = (char)midi[i].data[0];
            e.midiData[1] = (char)midi[i].data[1];
            e.midiData[2] = (char)midi[i].data[2];
            m.midiPtrs[i] = reinterpret_cast<VstEvent*>(&e);
        }
        // VstEvents declares room for 2 pointers; the storage behind it holds kMaxMidi.
        std::memcpy(reinterpret_cast<char*>(evs) + offsetof(VstEvents, events), m.midiPtrs, sizeof(VstEvent*) * (size_t)numMidi);
        m.plugin->internalAddMidi(evs);
    }
    m.plugin->internalProcess(const_cast<float**>(inputs), const_cast<float**>(outputs), frames);
}

peacock::DesktopHooks* Core::hooks() const { return dynamic_cast<peacock::DesktopHooks*>(impl_->plugin); }

#if defined(__APPLE__)
std::string Core::resourceFolder() { return mpc::pluginFolder(); }   // Contents/Resources (mpc_resources.h)
#else
namespace {
void resourceAnchor() {}

// The module's own path in UTF-8 (the SDK's libraryPath is in the ANSI code page on Windows).
std::string modulePath()
{
  #if defined(_WIN32)
    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&resourceAnchor), &mod))
        return std::string();
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(mod, buf.data(), (DWORD)buf.size());
    if (n == 0 || n >= buf.size()) return std::string();
    buf.resize(n);
    return peacock::fs::normalise(peacock::fs::narrow(buf));
  #else
    return mpc::detail::normaliseSlashes(mpc::detail::libraryPath());
  #endif
}
}  // namespace

// Windows and Linux bundles: Name.vst3/Contents/<arch>/Name.vst3 (or .so), files in Contents/Resources.
std::string Core::resourceFolder()
{
    const std::string contents = mpc::detail::parentOf(mpc::detail::parentOf(modulePath()));
    if (mpc::detail::baseNameOf(contents) == "Contents") return contents + "/Resources";
    return mpc::pluginFolder();
}
#endif

}  // namespace peacock::desktop
