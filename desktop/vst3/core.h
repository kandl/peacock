// core.h - the desktop targets' view of one Peacock plugin, with no plugin-format headers.
//
// SPDX-License-Identifier: MIT
//
// A plugin is an mpc::Plugin subclass compiled unchanged. Core reaches it through the plugin's own
// VST2 entry point (renamed at compile time to peacock_mpc_entry) and stands in as its host, so
// the plugin's calls to the host keep working: parameter reports (Dice, the browser, the viz
// values) come out through Reports, and the transport it asks for comes from the TimeInfo passed
// to process(). core.cpp is the only file that sees the VST2 ABI; the VST3 adapter and the editor
// see only this header, so the two plugin formats never meet in one translation unit.

#ifndef PEACOCK_DESKTOP_CORE_H
#define PEACOCK_DESKTOP_CORE_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace peacock {
class DesktopHooks;
}

namespace peacock::desktop {

enum class Kind { Float, Int, Bool, Choice };

struct ParamDesc
{
    std::string id, name, unit;
    Kind kind = Kind::Float;
    float min = 0.0f, max = 1.0f, def = 0.0f;
    float defNormalised = 0.0f;
    int steps = 0;                     // 0 continuous, otherwise the number of steps (values - 1)
    bool automatable = true;           // false: a display parameter the plugin writes (viz, Plume's rows)
    std::vector<std::string> choices;
};

struct TimeInfo
{
    bool valid = false, playing = false, recording = false, cycling = false;
    bool tempoValid = false, ppqValid = false, barValid = false, cycleValid = false, sigValid = false;
    double sampleRate = 44100.0, samplePos = 0.0, ppq = 0.0, tempo = 120.0;
    double barStart = 0.0, cycleStart = 0.0, cycleEnd = 0.0;
    int sigNum = 4, sigDen = 4;
};

struct Midi
{
    int offset = 0;
    uint8_t data[3] = {0, 0, 0};
    uint8_t size = 3;
};

// The plugin reports a parameter it changed itself. Called on the thread that changed it, which is
// the audio thread inside process() for every Peacock plugin.
struct Reports
{
    virtual ~Reports() = default;
    virtual void parameterReported(int index, float normalised) = 0;
};

class Core
{
public:
    static std::unique_ptr<Core> create(Reports* reports);   // nullptr if the plugin refused to start
    ~Core();
    Core(const Core&) = delete;
    Core& operator=(const Core&) = delete;

    // description
    const char* name() const;
    const char* vendor() const;
    uint32_t uniqueId() const;
    bool isInstrument() const;
    int numInputs() const;
    int numOutputs() const;
    int latencySamples() const;
    int tailSamples() const;           // 0 unknown, 1 none, n samples

    // parameters (any thread, like the MPC host)
    int numParams() const;
    const ParamDesc& param(int i) const;
    float getNormalised(int i) const;
    void setNormalised(int i, float normalised);
    std::string text(int i, float normalised) const;           // display text, no unit
    bool parse(int i, const std::string& text, float& normalised) const;
    float toPlain(int i, float normalised) const;
    float toNormalised(int i, float plain) const;

    // programs
    int numPrograms() const;
    std::string programName(int i) const;
    int currentProgram() const;
    void setProgram(int i);

    // state: the plugin's own chunk ("MPCP" v2), the same bytes the MPC saves
    std::vector<uint8_t> saveState();
    bool loadState(const uint8_t* data, size_t size);

    // processing: setSampleRate/setBlockSize, then resume() before the first process() and after
    // each change. process() takes at most 512 frames; inputs may be nullptr for instruments.
    void setSampleRate(double sampleRate);
    void setBlockSize(int frames);
    void resume();
    void process(float* const* inputs, float* const* outputs, int frames, const Midi* midi, int numMidi,
                 const TimeInfo& time);

    // the plugin's optional desktop interface (shared/peacock/desktop.h), or nullptr
    peacock::DesktopHooks* hooks() const;
    // the folder of the plugin's own files: Contents/Resources of the .vst3 bundle ("" if unknown)
    static std::string resourceFolder();

    static constexpr int kMaxFrames = 512;    // the MPC's largest block; the adapter splits bigger ones

private:
    Core() = default;
    bool findText(int i, const std::string& text, float& normalised) const;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace peacock::desktop

#endif
