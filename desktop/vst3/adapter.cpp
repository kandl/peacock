// adapter.cpp - see adapter.h and docs/VST3.md.
//
// SPDX-License-Identifier: MIT

#include "adapter.h"

#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ustring.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "public.sdk/source/vst/utility/stringconvert.h"
#include "public.sdk/source/vst/vstparameters.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>

namespace peacock::vst3 {

IPlugView* createEditor(Adapter* adapter);   // editor/editor.cpp, or the headless stub

namespace {

constexpr int kSubBlock = desktop::Core::kMaxFrames;   // the MPC's largest block
constexpr int kMinSubBlock = 32;                       // automation lands within this many frames
constexpr int kMaxChanges = 4096;
constexpr int kMaxEvents = 1024;

int64_t nowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void toString128(const std::string& s, String128 out)
{
    if (!Steinberg::Vst::StringConvert::convert(s, out)) out[0] = 0;
}

// A plugin parameter as the controller shows it. Its value is the controller's copy; the plugin's
// own value lives in Core and reaches this copy through the host or pullReportedValues().
class PluginParameter : public Parameter
{
public:
    PluginParameter(const ParameterInfo& info, desktop::Core& core, int index)
    : Parameter(info), core_(core), index_(index)
    {
        valueNormalized = core.getNormalised(index);
    }

    void toString(ParamValue v, String128 out) const SMTG_OVERRIDE
    {
        toString128(core_.text(index_, (float)v), out);
    }
    bool fromString(const TChar* text, ParamValue& v) const SMTG_OVERRIDE
    {
        float n = 0.0f;
        if (!core_.parse(index_, Steinberg::Vst::StringConvert::convert(text, 128), n)) return false;
        v = n;
        return true;
    }
    ParamValue toPlain(ParamValue v) const SMTG_OVERRIDE { return core_.toPlain(index_, (float)v); }
    ParamValue toNormalized(ParamValue plain) const SMTG_OVERRIDE { return core_.toNormalised(index_, (float)plain); }

private:
    desktop::Core& core_;
    int index_;
};

std::vector<std::string> splitIds(const char* list)
{
    std::vector<std::string> out;
    std::string cur;
    for (const char* p = list; p != nullptr && *p != '\0'; ++p)
    {
        if (*p == ',') { if (!cur.empty()) out.push_back(cur); cur.clear(); }
        else if (*p != ' ') cur.push_back(*p);
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

uint32_t fourcc(const char* s)
{
    return ((uint32_t)(uint8_t)s[0] << 24) | ((uint32_t)(uint8_t)s[1] << 16) | ((uint32_t)(uint8_t)s[2] << 8)
         | (uint32_t)(uint8_t)s[3];
}

}  // namespace

// ----- class id ---------------------------------------------------------------
// "VST" + 'T' (the processor; this object is also its controller), the VST2 unique id, and the
// first nine characters of the lower-case name: the id a host derives for the VST2 build, so a
// project saved with it opens with this one.
void classId(TUID out)
{
    const Config& c = config();
    uint8_t bytes[16];
    bytes[0] = 'V'; bytes[1] = 'S'; bytes[2] = 'T';
    const uint32_t id = fourcc(c.uid);
    bytes[3] = (uint8_t)(id >> 24); bytes[4] = (uint8_t)(id >> 16); bytes[5] = (uint8_t)(id >> 8); bytes[6] = (uint8_t)id;
    const size_t len = std::strlen(c.name);
    for (size_t i = 0; i < 9; ++i)
    {
        uint8_t ch = i < len ? (uint8_t)c.name[i] : 0;
        if (ch >= 'A' && ch <= 'Z') ch = (uint8_t)(ch + ('a' - 'A'));
        bytes[7 + i] = ch;
    }
    // FUID::fromString order: the 32 hex digits are the 16 bytes in this order.
    char hex[33];
    for (int i = 0; i < 16; ++i) std::snprintf(hex + 2 * i, 3, "%02X", bytes[i]);
    FUID f;
    f.fromString(hex);
    f.toTUID(out);
}

// ----- life cycle -------------------------------------------------------------
Adapter::Adapter() = default;
Adapter::~Adapter() = default;

bool Adapter::live() const
{
    return active_.load(std::memory_order_relaxed) && nowMs() - lastProcessMs_.load(std::memory_order_relaxed) < 250;
}

tresult PLUGIN_API Adapter::initialize(FUnknown* context)
{
    const tresult r = SingleComponentEffect::initialize(context);
    if (r != kResultOk) return r;

    core_ = desktop::Core::create(this);
    if (!core_) return kResultFalse;
    if (core_->uniqueId() != fourcc(config().uid)) return kResultFalse;   // plugin.json and the code disagree
    hostLatency_ = core_->latencySamples();

    const int n = core_->numParams();
    hidden_.assign((size_t)n, 0);
    display_.assign((size_t)n, 0);
    const std::vector<std::string> hide = splitIds(config().hidden);
    hostDirty_.reset(new std::atomic<uint8_t>[(size_t)n]);
    uiDirty_.reset(new std::atomic<uint8_t>[(size_t)n]);
    reportOffset_.reset(new int32[(size_t)n]);
    for (int i = 0; i < n; ++i)
    {
        hostDirty_[(size_t)i].store(0);
        uiDirty_[(size_t)i].store(0);
        reportOffset_[(size_t)i] = 0;
    }

    // buses
    if (core_->isInstrument())
        addEventInput(STR16("MIDI In"), 16);
    else
        addAudioInput(STR16("Stereo In"), SpeakerArr::kStereo);
    addAudioOutput(STR16("Stereo Out"), SpeakerArr::kStereo);
    // A plugin with more outputs (Flint's eight): each further pair an auxiliary bus, off until the
    // host turns it on. The plugin always gets all its channels; a pair whose bus is off plays into
    // scratch and process() adds it into 1-2, as an MPC with fewer outputs hears it.
    const int numChannels = std::max(2, core_->numOutputs());
    for (int pair = 1; pair < numChannels / 2; ++pair)
    {
        String128 name;
        toString128("Out " + std::to_string(2 * pair + 1) + "-" + std::to_string(2 * pair + 2), name);
        addAudioOutput(name, SpeakerArr::kStereo, kAux, 0);
    }
    outPtrs_.assign((size_t)numChannels, nullptr);
    hostPair_.assign((size_t)numChannels / 2, 1);
    scratch_.assign((size_t)numChannels * kSubBlock, 0.0f);

    // parameters
    for (int i = 0; i < n; ++i)
    {
        const desktop::ParamDesc& d = core_->param(i);
        const bool mpcOnly = std::find(hide.begin(), hide.end(), d.id) != hide.end();
        hidden_[(size_t)i] = (char)mpcOnly;
        display_[(size_t)i] = (char)!d.automatable;
        ParameterInfo info {};
        info.id = (ParamID)i;
        toString128(d.name, info.title);
        toString128(d.name, info.shortTitle);
        toString128(d.unit, info.units);
        info.stepCount = d.steps;
        info.defaultNormalizedValue = d.defNormalised;
        info.unitId = kRootUnitId;
        if (!d.automatable) info.flags = ParameterInfo::kIsReadOnly | ParameterInfo::kIsHidden;
        else if (mpcOnly) info.flags = ParameterInfo::kIsHidden;
        else info.flags = ParameterInfo::kCanAutomate;
        if (d.kind == desktop::Kind::Choice) info.flags |= ParameterInfo::kIsList;
        parameters.addParameter(new PluginParameter(info, *core_, i));
    }

    // programs: one list on the root unit, chosen through its parameter
    if (core_->numPrograms() > 1)
    {
        auto* list = new ProgramList(STR16("Factory"), (ProgramListID)kProgramParam, kRootUnitId);
        for (int i = 0; i < core_->numPrograms(); ++i)
        {
            String128 name;
            toString128(core_->programName(i), name);
            list->addProgram(name);
        }
        addProgramList(list);
        addUnit(new Unit(STR16("Root"), kRootUnitId, kNoParentUnitId, (ProgramListID)kProgramParam));
        Parameter* p = list->getParameter();
        parameters.addParameter(p);
        p->setNormalized(core_->numPrograms() > 1 ? (double)core_->currentProgram() / (core_->numPrograms() - 1) : 0.0);
        appliedProgram_ = core_->currentProgram();
    }

    // A list, so the text a host shows ("Off", "On") also reads back.
    auto* bypass = new StringListParameter(STR16("Bypass"), kBypassParam, nullptr,
                                           ParameterInfo::kCanAutomate | ParameterInfo::kIsBypass | ParameterInfo::kIsList);
    bypass->appendString(STR16("Off"));
    bypass->appendString(STR16("On"));
    parameters.addParameter(bypass);

    if (core_->isInstrument())
    {
        for (int k = 0; k < kMidiParams; ++k)
        {
            std::string title = k < 128 ? "MIDI CC " + std::to_string(k) : (k == 128 ? "Channel Pressure" : "Pitch Bend");
            String128 t;
            toString128(title, t);
            parameters.addParameter(t, nullptr, 0, k == ControllerNumbers::kPitchBend ? 0.5 : 0.0,
                                    ParameterInfo::kCanAutomate | ParameterInfo::kIsHidden, kMidiParamBase + (ParamID)k);
        }
    }

    processContextRequirements.flags = IProcessContextRequirements::kNeedProjectTimeMusic
                                     | IProcessContextRequirements::kNeedBarPositionMusic
                                     | IProcessContextRequirements::kNeedCycleMusic
                                     | IProcessContextRequirements::kNeedTempo
                                     | IProcessContextRequirements::kNeedTimeSignature
                                     | IProcessContextRequirements::kNeedTransportState;

    changes_.resize(kMaxChanges);
    events_.resize(kMaxEvents);
    subEvents_.resize(kMaxEvents);
    for (auto& d : dry_) d.assign((size_t)kSubBlock, 0.0f);
    return kResultOk;
}

tresult PLUGIN_API Adapter::terminate()
{
    core_.reset();
    return SingleComponentEffect::terminate();
}

tresult PLUGIN_API Adapter::setActive(TBool state)
{
    if (state)
    {
        core_->resume();
        bypassGain_ = bypassTarget_;
    }
    active_.store(state != 0);
    // The plugin prepares for the sample rate in resume() and may then state another latency
    // (setLatency: Comet's head delay is a time, so more samples at 96 kHz). Tell the host.
    if (state && core_->latencySamples() != hostLatency_)
    {
        hostLatency_ = core_->latencySamples();
        if (componentHandler != nullptr) componentHandler->restartComponent(kLatencyChanged);
    }
    return kResultOk;
}

tresult PLUGIN_API Adapter::setupProcessing(ProcessSetup& setup)
{
    sampleRate_ = setup.sampleRate;
    core_->setSampleRate(setup.sampleRate);
    core_->setBlockSize(std::clamp((int)setup.maxSamplesPerBlock, 1, kSubBlock));
    return SingleComponentEffect::setupProcessing(setup);
}

tresult PLUGIN_API Adapter::setProcessing(TBool state)
{
    (void)state;
    return kResultOk;
}

tresult PLUGIN_API Adapter::setBusArrangements(SpeakerArrangement* inputs, int32 numIns, SpeakerArrangement* outputs,
                                               int32 numOuts)
{
    const int32 wantIns = core_->isInstrument() ? 0 : 1;
    if (numIns != wantIns || numOuts != (int32)audioOutputs.size()) return kResultFalse;
    if (wantIns == 1 && inputs[0] != SpeakerArr::kStereo) return kResultFalse;
    for (int32 b = 0; b < numOuts; ++b)
        if (outputs[b] != SpeakerArr::kStereo) return kResultFalse;
    return SingleComponentEffect::setBusArrangements(inputs, numIns, outputs, numOuts);
}

tresult PLUGIN_API Adapter::canProcessSampleSize(int32 symbolicSampleSize)
{
    return symbolicSampleSize == kSample32 ? kResultTrue : kResultFalse;
}

uint32 PLUGIN_API Adapter::getLatencySamples() { return (uint32)std::max(0, core_->latencySamples()); }

uint32 PLUGIN_API Adapter::getTailSamples()
{
    const int t = core_->tailSamples();
    if (t == 0) return kInfiniteTail;   // "unknown": a freeze or a feedback loop can ring as long as it likes
    if (t == 1) return kNoTail;
    return (uint32)std::lround((double)t * sampleRate_ / 44100.0);   // the plugins state tails at the MPC's rate
}

// ----- state ------------------------------------------------------------------
// The state is the plugin's own chunk, byte for byte as on the MPC, then an 8-byte trailer the
// chunk reader ignores: "PKBP" and the bypass as a float, which VST3 keeps with the state.
namespace {
constexpr char kTrailer[4] = {'P', 'K', 'B', 'P'};
}

tresult PLUGIN_API Adapter::getState(IBStream* state)
{
    if (state == nullptr) return kInvalidArgument;
    std::vector<uint8_t> bytes = core_->saveState();
    const float bypass = bypassTarget_;
    bytes.insert(bytes.end(), kTrailer, kTrailer + 4);
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&bypass);
    bytes.insert(bytes.end(), b, b + 4);
    int32 written = 0;
    if (state->write(const_cast<uint8_t*>(bytes.data()), (int32)bytes.size(), &written) != kResultOk
        || written != (int32)bytes.size())
        return kResultFalse;
    return kResultOk;
}

tresult PLUGIN_API Adapter::setState(IBStream* state)
{
    if (state == nullptr) return kInvalidArgument;
    std::vector<uint8_t> bytes;
    uint8_t buf[16384];
    for (;;)
    {
        int32 got = 0;
        if (state->read(buf, (int32)sizeof(buf), &got) != kResultOk || got <= 0) break;
        bytes.insert(bytes.end(), buf, buf + got);
        if (bytes.size() > (64u << 20)) return kResultFalse;
    }
    size_t size = bytes.size();
    if (size >= 8 && std::memcmp(bytes.data() + size - 8, kTrailer, 4) == 0)
    {
        float bypass = 0.0f;
        std::memcpy(&bypass, bytes.data() + size - 4, 4);
        bypassTarget_ = bypass >= 0.5f ? 1.0f : 0.0f;
        if (!active_.load()) bypassGain_ = bypassTarget_;
        if (Parameter* p = parameters.getParameter(kBypassParam)) p->setNormalized(bypassTarget_);
        size -= 8;
    }
    if (!core_->loadState(bytes.data(), size)) return kResultFalse;
    syncFromCore();
    return kResultOk;
}

void Adapter::syncFromCore()
{
    for (int i = 0; i < core_->numParams(); ++i)
        if (Parameter* p = parameters.getParameter((ParamID)i)) p->setNormalized(core_->getNormalised(i));
    if (Parameter* p = parameters.getParameter(kProgramParam))
    {
        const int n = core_->numPrograms();
        p->setNormalized(n > 1 ? (double)core_->currentProgram() / (n - 1) : 0.0);
    }
}

// ----- controller -------------------------------------------------------------
tresult PLUGIN_API Adapter::setParamNormalized(ParamID tag, ParamValue value)
{
    const tresult r = SingleComponentEffect::setParamNormalized(tag, value);
    if (tag < (ParamID)core_->numParams())
    {
        if (!live()) core_->setNormalised((int)tag, (float)value);
    }
    else if (tag == kProgramParam && !live())
    {
        const int n = core_->numPrograms();
        applyProgramHere(n > 1 ? (int)std::lround(value * (n - 1)) : 0);
    }
    return r;
}

void Adapter::applyProgramHere(int index)
{
    if (index == core_->currentProgram() && index == appliedProgram_) return;
    core_->setProgram(index);
    appliedProgram_ = index;
    syncFromCore();
    if (componentHandler != nullptr) componentHandler->restartComponent(kParamValuesChanged);
}

int Adapter::programCount() const { return core_->numPrograms(); }

void Adapter::chooseProgram(int index)
{
    const int n = core_->numPrograms();
    if (n < 2) return;
    index = std::clamp(index, 0, n - 1);
    const ParamValue v = (double)index / (n - 1);
    editBegin(kProgramParam);
    editPerform(kProgramParam, v);
    editEnd(kProgramParam);
    if (!live()) applyProgramHere(index);
}

void Adapter::editBegin(ParamID id) { beginEdit(id); }

void Adapter::editPerform(ParamID id, ParamValue value)
{
    if (Parameter* p = parameters.getParameter(id)) p->setNormalized(value);
    performEdit(id, value);
    if (id < (ParamID)core_->numParams() && !live()) core_->setNormalised((int)id, (float)value);
}

void Adapter::editEnd(ParamID id) { endEdit(id); }

bool Adapter::pullReportedValues()
{
    bool any = false;
    if (programUiDirty_.exchange(false))
    {
        if (Parameter* p = parameters.getParameter(kProgramParam))
        {
            const int n = core_->numPrograms();
            p->setNormalized(n > 1 ? (double)core_->currentProgram() / (n - 1) : 0.0);
        }
        any = true;
    }
    for (int i = 0; i < core_->numParams(); ++i)
    {
        if (uiDirty_[(size_t)i].exchange(0) == 0) continue;
        if (Parameter* p = parameters.getParameter((ParamID)i)) p->setNormalized(core_->getNormalised(i));
        any = true;
    }
    return any;
}

IPlugView* PLUGIN_API Adapter::createView(FIDString name)
{
    if (name != nullptr && std::strcmp(name, ViewType::kEditor) == 0) return createEditor(this);
    return nullptr;
}

tresult PLUGIN_API Adapter::getMidiControllerAssignment(int32 busIndex, int16 channel, CtrlNumber cc, ParamID& id)
{
    (void)channel;
    if (!core_->isInstrument() || busIndex != 0 || cc < 0 || cc >= kMidiParams) return kResultFalse;
    id = kMidiParamBase + (ParamID)cc;
    return kResultTrue;
}

// ----- reports from the plugin ------------------------------------------------
void Adapter::parameterReported(int index, float normalised)
{
    (void)normalised;   // the plugin's value is read when the report is delivered
    if (index < 0 || index >= core_->numParams() || hidden_[(size_t)index]) return;
    // a display value (the viz, Plume's file and waveform) is for the editor; the host records nothing of it
    if (!display_[(size_t)index])
    {
        reportOffset_[(size_t)index] = subBlockStart_;
        hostDirty_[(size_t)index].store(1, std::memory_order_release);
    }
    uiDirty_[(size_t)index].store(1, std::memory_order_release);
}

void Adapter::reportAll()
{
    for (int i = 0; i < core_->numParams(); ++i) parameterReported(i, core_->getNormalised(i));
    programHostDirty_.store(true);
    programUiDirty_.store(true);
}

// ----- processing -------------------------------------------------------------
void Adapter::applyChange(const Change& c)
{
    if (c.id < (ParamID)core_->numParams())
    {
        core_->setNormalised((int)c.id, (float)c.value);
    }
    else if (c.id == kProgramParam)
    {
        const int n = core_->numPrograms();
        const int index = n > 1 ? (int)std::lround(c.value * (n - 1)) : 0;
        if (index != core_->currentProgram() || index != appliedProgram_)
        {
            core_->setProgram(index);
            appliedProgram_ = index;
            reportAll();
        }
    }
    else if (c.id == kBypassParam)
    {
        bypassTarget_ = c.value >= 0.5 ? 1.0f : 0.0f;
    }
}

tresult PLUGIN_API Adapter::process(ProcessData& data)
{
    lastProcessMs_.store(nowMs(), std::memory_order_relaxed);

    // parameter changes; the MIDI proxies become events at their offset
    int numChanges = 0, numEvents = 0;
    auto addEvent = [&](int offset, uint8_t s, uint8_t d1, uint8_t d2, uint8_t size) {
        if (numEvents >= kMaxEvents) return;
        desktop::Midi& m = events_[(size_t)numEvents++];
        m.offset = offset; m.data[0] = s; m.data[1] = d1; m.data[2] = d2; m.size = size;
    };
    if (IParameterChanges* in = data.inputParameterChanges)
    {
        const int32 nq = in->getParameterCount();
        for (int32 q = 0; q < nq; ++q)
        {
            IParamValueQueue* queue = in->getParameterData(q);
            if (queue == nullptr) continue;
            const ParamID id = queue->getParameterId();
            const int32 np = queue->getPointCount();
            for (int32 k = 0; k < np; ++k)
            {
                int32 offset = 0;
                ParamValue v = 0.0;
                if (queue->getPoint(k, offset, v) != kResultTrue) continue;
                offset = std::max(0, offset);
                if (id >= kMidiParamBase && id < kMidiParamBase + kMidiParams)
                {
                    const int cc = (int)(id - kMidiParamBase);
                    if (cc < 128)
                        addEvent(offset, 0xB0, (uint8_t)cc, (uint8_t)std::lround(std::clamp(v, 0.0, 1.0) * 127.0), 3);
                    else if (cc == ControllerNumbers::kAfterTouch)
                        addEvent(offset, 0xD0, (uint8_t)std::lround(std::clamp(v, 0.0, 1.0) * 127.0), 0, 2);
                    else
                    {
                        const int bend = (int)std::lround(std::clamp(v, 0.0, 1.0) * 16383.0);
                        addEvent(offset, 0xE0, (uint8_t)(bend & 0x7F), (uint8_t)(bend >> 7), 3);
                    }
                }
                else if (numChanges < kMaxChanges)
                {
                    changes_[(size_t)numChanges++] = Change {offset, id, v};
                }
            }
        }
    }
    std::stable_sort(changes_.begin(), changes_.begin() + numChanges,
                     [](const Change& a, const Change& b) { return a.offset < b.offset; });

    if (IEventList* ev = data.inputEvents)
    {
        const int32 n = ev->getEventCount();
        for (int32 i = 0; i < n; ++i)
        {
            Event e {};
            if (ev->getEvent(i, e) != kResultOk) continue;
            const int offset = std::max(0, (int)e.sampleOffset);
            switch (e.type)
            {
                case Event::kNoteOnEvent:
                {
                    const int vel = std::clamp((int)std::lround(e.noteOn.velocity * 127.0f), 1, 127);
                    addEvent(offset, (uint8_t)(0x90 | (e.noteOn.channel & 15)), (uint8_t)(e.noteOn.pitch & 127), (uint8_t)vel, 3);
                    break;
                }
                case Event::kNoteOffEvent:
                    addEvent(offset, (uint8_t)(0x80 | (e.noteOff.channel & 15)), (uint8_t)(e.noteOff.pitch & 127), 0, 3);
                    break;
                case Event::kPolyPressureEvent:
                    addEvent(offset, (uint8_t)(0xA0 | (e.polyPressure.channel & 15)), (uint8_t)(e.polyPressure.pitch & 127),
                             (uint8_t)std::lround(std::clamp(e.polyPressure.pressure, 0.0f, 1.0f) * 127.0f), 3);
                    break;
                default:
                    break;
            }
        }
    }
    std::stable_sort(events_.begin(), events_.begin() + numEvents,
                     [](const desktop::Midi& a, const desktop::Midi& b) { return a.offset < b.offset; });

    // the transport at the block start
    desktop::TimeInfo base;
    if (const ProcessContext* pc = data.processContext)
    {
        base.valid = true;
        base.sampleRate = pc->sampleRate > 0 ? pc->sampleRate : sampleRate_;
        base.playing = (pc->state & ProcessContext::kPlaying) != 0;
        base.recording = (pc->state & ProcessContext::kRecording) != 0;
        base.cycling = (pc->state & ProcessContext::kCycleActive) != 0;
        base.samplePos = (double)pc->projectTimeSamples;
        base.tempoValid = (pc->state & ProcessContext::kTempoValid) != 0;
        if (base.tempoValid) base.tempo = pc->tempo;
        base.ppqValid = (pc->state & ProcessContext::kProjectTimeMusicValid) != 0;
        if (base.ppqValid) base.ppq = pc->projectTimeMusic;
        base.barValid = (pc->state & ProcessContext::kBarPositionValid) != 0;
        if (base.barValid) base.barStart = pc->barPositionMusic;
        base.cycleValid = (pc->state & ProcessContext::kCycleValid) != 0;
        if (base.cycleValid) { base.cycleStart = pc->cycleStartMusic; base.cycleEnd = pc->cycleEndMusic; }
        base.sigValid = (pc->state & ProcessContext::kTimeSigValid) != 0;
        if (base.sigValid) { base.sigNum = pc->timeSigNumerator; base.sigDen = pc->timeSigDenominator; }
    }

    const int frames = data.numSamples;
    const bool haveOut = data.numOutputs > 0 && data.outputs[0].numChannels >= 2 && data.outputs[0].channelBuffers32 != nullptr;
    const bool haveIn = data.numInputs > 0 && data.inputs[0].numChannels >= 1 && data.inputs[0].channelBuffers32 != nullptr;

    int c = 0, e = 0;
    if (frames <= 0 || !haveOut)
    {
        // a parameter flush, or no buffers: apply what came, play nothing
        for (; c < numChanges; ++c) applyChange(changes_[(size_t)c]);
    }
    else
    {
        float* const* outs = data.outputs[0].channelBuffers32;
        float* in[2] = {nullptr, nullptr};
        if (haveIn)
        {
            in[0] = data.inputs[0].channelBuffers32[0];
            in[1] = data.inputs[0].numChannels > 1 ? data.inputs[0].channelBuffers32[1] : in[0];
        }
        const double samplesPerBeat = base.tempo > 0 ? base.sampleRate * 60.0 / base.tempo : 0.0;
        const float bypassStep = (float)(1.0 / std::max(1.0, 0.010 * sampleRate_));
        // the pairs past 1-2 the host plays: their bus on and their buffers given
        for (size_t p = 1; p < hostPair_.size(); ++p)
        {
            const AudioBusBuffers* b = (int32)p < data.numOutputs ? &data.outputs[p] : nullptr;
            hostPair_[p] = b != nullptr && audioOutputs[p]->isActive() && b->numChannels >= 2 && b->channelBuffers32 != nullptr
                        && b->channelBuffers32[0] != nullptr && b->channelBuffers32[1] != nullptr;
        }

        int pos = 0;
        while (pos < frames)
        {
            while (c < numChanges && changes_[(size_t)c].offset <= pos) applyChange(changes_[(size_t)c++]);
            int end = std::min(frames, pos + kSubBlock);
            if (c < numChanges && changes_[(size_t)c].offset < end)
                end = std::min(end, std::max(changes_[(size_t)c].offset, pos + kMinSubBlock));
            const int n = end - pos;

            int numSub = 0;
            while (e < numEvents && events_[(size_t)e].offset < end)
            {
                desktop::Midi m = events_[(size_t)e++];
                m.offset = std::max(0, m.offset - pos);
                subEvents_[(size_t)numSub++] = m;
            }

            desktop::TimeInfo t = base;
            t.samplePos = base.samplePos + pos;
            if (base.ppqValid && samplesPerBeat > 0) t.ppq = base.ppq + pos / samplesPerBeat;

            float* subIn[2] = {haveIn ? in[0] + pos : nullptr, haveIn ? in[1] + pos : nullptr};
            float** subOut = outPtrs_.data();
            subOut[0] = outs[0] + pos;
            subOut[1] = outs[1] + pos;
            for (size_t ch = 2; ch < outPtrs_.size(); ++ch)
                subOut[ch] = hostPair_[ch / 2] ? data.outputs[ch / 2].channelBuffers32[ch % 2] + pos : scratch_.data() + ch * kSubBlock;
            const bool crossfading = bypassGain_ > 0.0f || bypassTarget_ > 0.0f;
            if (crossfading)
                for (int ch = 0; ch < 2; ++ch)
                {
                    if (subIn[ch] != nullptr) std::memcpy(dry_[ch].data(), subIn[ch], sizeof(float) * (size_t)n);
                    else std::memset(dry_[ch].data(), 0, sizeof(float) * (size_t)n);
                }

            subBlockStart_ = pos;
            core_->process(core_->isInstrument() ? nullptr : subIn, subOut, n, subEvents_.data(), numSub, t);
            for (size_t ch = 2; ch < outPtrs_.size(); ++ch)   // a pair the host does not play joins 1-2
                if (!hostPair_[ch / 2])
                    for (int i = 0; i < n; ++i) subOut[ch % 2][i] += subOut[ch][i];

            if (crossfading)
            {
                for (int i = 0; i < n; ++i)
                {
                    if (bypassGain_ < bypassTarget_) bypassGain_ = std::min(bypassTarget_, bypassGain_ + bypassStep);
                    else if (bypassGain_ > bypassTarget_) bypassGain_ = std::max(bypassTarget_, bypassGain_ - bypassStep);
                    const float g = bypassGain_;
                    subOut[0][i] = subOut[0][i] * (1.0f - g) + dry_[0][(size_t)i] * g;
                    subOut[1][i] = subOut[1][i] * (1.0f - g) + dry_[1][(size_t)i] * g;
                    for (size_t ch = 2; ch < outPtrs_.size(); ++ch) subOut[ch][i] *= 1.0f - g;   // the dry signal has two channels
                }
            }
            pos = end;
        }
        for (; c < numChanges; ++c) applyChange(changes_[(size_t)c]);
        for (int32 b = 0; b < data.numOutputs; ++b) data.outputs[b].silenceFlags = 0;
    }

    // what the plugin changed itself goes to the host, at the sub-block that changed it
    if (IParameterChanges* out = data.outputParameterChanges)
    {
        for (int i = 0; i < core_->numParams(); ++i)
        {
            if (hostDirty_[(size_t)i].exchange(0, std::memory_order_acq_rel) == 0) continue;
            int32 qi = 0;
            if (IParamValueQueue* q = out->addParameterData((ParamID)i, qi))
            {
                int32 pi = 0;
                q->addPoint(std::clamp(reportOffset_[(size_t)i], 0, std::max(0, frames - 1)), core_->getNormalised(i), pi);
            }
        }
        if (programHostDirty_.exchange(false))
        {
            int32 qi = 0;
            if (IParamValueQueue* q = out->addParameterData(kProgramParam, qi))
            {
                const int np = core_->numPrograms();
                int32 pi = 0;
                q->addPoint(0, np > 1 ? (double)core_->currentProgram() / (np - 1) : 0.0, pi);
            }
        }
    }
    return kResultOk;
}

}  // namespace peacock::vst3
