// adapter.h - any Peacock plugin as a VST3 SingleComponentEffect (docs/VST3.md, "The adapter").
//
// SPDX-License-Identifier: MIT

#ifndef PEACOCK_VST3_ADAPTER_H
#define PEACOCK_VST3_ADAPTER_H

#include "core.h"

// vstsinglecomponenteffect.h first: with ivsteditcontroller.h ahead of it, SDK 3.8.1 fails to compile
#include "public.sdk/source/vst/vstsinglecomponenteffect.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"

#include <atomic>
#include <memory>
#include <vector>

namespace peacock::vst3 {

using namespace Steinberg;
using namespace Steinberg::Vst;

// Parameter ids beyond the plugin's own (which are its parameter indices, 0..n-1).
constexpr ParamID kProgramParam = 0x50000000;   // also the program list id
constexpr ParamID kBypassParam = 0x50000001;
constexpr ParamID kMidiParamBase = 0x50001000;  // + 0..127 CC, 128 channel pressure, 129 pitch bend
constexpr int kMidiParams = 130;

// What the build tells the adapter about one plugin (desktop/plugins.txt, plugin.json).
struct Config
{
    const char* name;
    const char* vendor;
    const char* uid;            // the four-char code, as in plugin.json
    const char* version;        // "1.0.0"
    const char* subCategories;  // "Fx|Reverb", "Instrument|Synth"
    const char* hidden;         // comma-separated parameter ids the desktop does not show ("" for none)
};
const Config& config();         // defined by entry.cpp from the build's definitions
void classId(TUID out);         // the VST2-compatible class id from uid and name

class Adapter : public SingleComponentEffect, public IMidiMapping, public desktop::Reports
{
public:
    Adapter();
    ~Adapter() override;
    static FUnknown* createInstance(void*) { return static_cast<IAudioProcessor*>(new Adapter()); }

    // IPluginBase
    tresult PLUGIN_API initialize(FUnknown* context) SMTG_OVERRIDE;
    tresult PLUGIN_API terminate() SMTG_OVERRIDE;

    // IComponent
    tresult PLUGIN_API setActive(TBool state) SMTG_OVERRIDE;
    tresult PLUGIN_API setState(IBStream* state) SMTG_OVERRIDE;
    tresult PLUGIN_API getState(IBStream* state) SMTG_OVERRIDE;

    // IAudioProcessor
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* inputs, int32 numIns, SpeakerArrangement* outputs,
                                          int32 numOuts) SMTG_OVERRIDE;
    tresult PLUGIN_API canProcessSampleSize(int32 symbolicSampleSize) SMTG_OVERRIDE;
    uint32 PLUGIN_API getLatencySamples() SMTG_OVERRIDE;
    uint32 PLUGIN_API getTailSamples() SMTG_OVERRIDE;
    tresult PLUGIN_API setupProcessing(ProcessSetup& setup) SMTG_OVERRIDE;
    tresult PLUGIN_API setProcessing(TBool state) SMTG_OVERRIDE;
    tresult PLUGIN_API process(ProcessData& data) SMTG_OVERRIDE;

    // IEditController
    tresult PLUGIN_API setParamNormalized(ParamID tag, ParamValue value) SMTG_OVERRIDE;
    IPlugView* PLUGIN_API createView(FIDString name) SMTG_OVERRIDE;

    // IMidiMapping
    tresult PLUGIN_API getMidiControllerAssignment(int32 busIndex, int16 channel, CtrlNumber midiControllerNumber,
                                                   ParamID& id) SMTG_OVERRIDE;

    // desktop::Reports (audio thread)
    void parameterReported(int index, float normalised) override;

    // ----- for the editor (UI thread) -------------------------------------
    desktop::Core& core() { return *core_; }
    bool isHidden(int index) const { return hidden_[(size_t)index] != 0; }
    // A program chosen in the editor: told to the host like any parameter edit.
    void chooseProgram(int index);
    int programCount() const;
    // Copies into the controller's parameters the values the plugin changed itself since the last
    // call (Dice, a program change on the audio thread). Returns true if any changed.
    bool pullReportedValues();
    // One edit gesture from the editor, for a plugin parameter or the program.
    void editBegin(ParamID id);
    void editPerform(ParamID id, ParamValue value);
    void editEnd(ParamID id);
    // the editor's page, kept while the plugin lives so a reopened window shows the same page
    int editorPage = 0;

    OBJ_METHODS(Adapter, SingleComponentEffect)
    DEFINE_INTERFACES
        DEF_INTERFACE(IMidiMapping)
    END_DEFINE_INTERFACES(SingleComponentEffect)
    REFCOUNT_METHODS(SingleComponentEffect)

private:
    struct Change { int32 offset; ParamID id; ParamValue value; };

    void applyChange(const Change& c);
    void reportAll();
    void syncFromCore();
    void applyProgramHere(int index);
    // True while the host delivers parameter changes to process(): the controller then leaves the
    // plugin's values to the processor, so a late UI-thread copy of automation never overwrites a
    // newer value. When the host stops calling process(), edits go straight into the plugin.
    bool live() const;

    std::unique_ptr<desktop::Core> core_;
    std::vector<char> hidden_;    // hide= in plugins.txt: the MPC's own controls (Plume's browser)
    std::vector<char> display_;   // not automatable: values the plugin writes for the screen

    // reports from the plugin: set on the audio thread, read at the end of process() (host) and by
    // the editor's timer (pullReportedValues)
    std::unique_ptr<std::atomic<uint8_t>[]> hostDirty_;
    std::unique_ptr<std::atomic<uint8_t>[]> uiDirty_;
    std::unique_ptr<int32[]> reportOffset_;
    std::atomic<bool> programHostDirty_ {false}, programUiDirty_ {false};
    int32 subBlockStart_ = 0;

    // per-process scratch, sized in initialize()
    std::vector<Change> changes_;
    std::vector<desktop::Midi> events_;
    std::vector<desktop::Midi> subEvents_;

    // bypass: 0 processed .. 1 bypassed, ramped over 10 ms
    float bypassGain_ = 0.0f, bypassTarget_ = 0.0f;
    std::vector<float> dry_[2];

    // every output channel the plugin has, for one sub-block: the host's buffers, or scratch_ for a
    // pair whose bus is off, which process() then adds into 1-2. hostPair_[p]: the host plays pair p.
    std::vector<float*> outPtrs_;
    std::vector<char> hostPair_;
    std::vector<float> scratch_;

    double sampleRate_ = 44100.0;
    int hostLatency_ = 0;   // the latency the host was last told: the stated one, then each change
    std::atomic<bool> active_ {false};
    std::atomic<int64_t> lastProcessMs_ {0};
    int appliedProgram_ = -1;
};

}  // namespace peacock::vst3

#endif
