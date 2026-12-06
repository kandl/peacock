// Control.cpp - rtcheck's positive control: an SDK plugin that makes, on purpose, each call the
// audio thread must never make, so the tool proves it catches every kind and names the line.
//
// Plant picks what process() does every block; its "dice" allocates only on a Dice press in
// the last Dice Mode, which proves the drive reaches every mode. Twist allocates in parameterChanged() when a
// screen write moves it past half (the audio thread outside process()). Reset Alloc makes
// reset() allocate, which the SDK runs inside processReplacing after a program or state load.
// With Plant at None and both others off, the plugin must count zero everywhere: the negative
// control for the host and the SDK glue. Each planted line carries a PLANT:<name> marker that
// rtcheck.py looks up to check the reported file:line.

#include "mpc_plugin.h"

#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

void* volatile gSink;   // keeps every planted allocation observable, so none is optimised away
std::mutex gMutex;
std::condition_variable gCond;
FILE* gNull = std::fopen("/dev/null", "w");   // where the fprintf plant writes, opened at load

enum Plant { kNone, kMalloc, kNew, kVector, kString, kMutex, kFopen, kFprintf, kStrdup, kShared, kNotify, kSleep, kRoll };

class Control : public mpc::Plugin
{
public:
    Control() : mpc::Plugin(makeInfo())
    {
        kGain = addParam(mpc::floatParam("gain", "Gain", 0.0f, 1.0f, 0.5f));
        kPlant = addParam(mpc::choiceParam("plant", "Plant",
            {"None", "malloc", "new", "vector", "string", "mutex", "fopen", "fprintf", "strdup", "shared", "notify", "sleep", "dice"}, 0));
        kTwist = addParam(mpc::floatParam("twist", "Twist", 0.0f, 1.0f, 0.0f));
        kResetAlloc = addParam(mpc::boolParam("ralloc", "Reset Alloc", false));
        kDice = addParam(mpc::boolParam("dice", "Dice", false));
        kDiceMode = addParam(mpc::choiceParam("dicem", "Dice Mode", {"All", "Sound", "Motion", "Nudge"}, 0));
        addProgram("Init", {0.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f});
        addProgram("Other", {0.8f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f});
    }

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "RtControl";
        i.vendor = "Peacock";
        i.uniqueId = MPC_FOURCC('R', 't', 'C', 't');
        return i;
    }

    void parameterChanged(int index, float plain) override
    {
        if (index == kTwist && plain > 0.5f)
        {
            void* p = std::malloc(48);   // PLANT:param
            gSink = p;
            std::free(p);
        }
    }

    void reset() override
    {
        if (getBool(kResetAlloc))
        {
            void* p = std::malloc(96);   // PLANT:reset
            gSink = p;
            std::free(p);
        }
    }

    void process(mpc::ProcessContext& ctx) override
    {
        if (getNormalised(kDice) >= 0.5f)   // a roll, the house way: on the audio thread, in process()
        {
            setNormalised(kDice, 0.0f);
            if (getInt(kPlant) == kRoll && getInt(kDiceMode) == 3)
            {
                void* p = std::malloc(32);   // PLANT:dice
                gSink = p;
                std::free(p);
            }
        }
        switch (getInt(kPlant))
        {
            case kMalloc: { void* p = std::malloc(64); gSink = p; std::free(p); break; }   // PLANT:malloc
            case kNew: { int* p = new int[16]; gSink = p; delete[] p; break; }   // PLANT:new
            case kVector: { std::vector<float> v; v.push_back(1.0f); gSink = v.data(); break; }   // PLANT:vector
            case kString: { std::string s(80, 'x'); gSink = &s[0]; break; }   // PLANT:string
            case kMutex: { std::lock_guard<std::mutex> lock(gMutex); gSink = &lock; break; }   // PLANT:mutex
            case kFopen: { FILE* f = std::fopen("/dev/null", "rb"); gSink = f; if (f) std::fclose(f); break; }   // PLANT:fopen
            case kFprintf: { std::fprintf(gNull, "block %d\n", ctx.numFrames); break; }   // PLANT:fprintf
            case kStrdup: { char* s = strdup("control"); gSink = s; std::free(s); break; }   // PLANT:strdup
            case kShared: { auto p = std::make_shared<std::vector<int>>(); gSink = p.get(); break; }   // PLANT:shared
            case kNotify: { gCond.notify_one(); break; }   // PLANT:notify
            case kSleep: { usleep(1); break; }   // PLANT:sleep
            default: break;
        }
        const float g = get(kGain);
        for (int c = 0; c < ctx.numOutputs; ++c)
            for (int i = 0; i < ctx.numFrames; ++i) ctx.outputs[c][i] = ctx.inputs[c][i] * g;
    }

private:
    int kGain = 0, kPlant = 0, kTwist = 0, kResetAlloc = 0, kDice = 0, kDiceMode = 0;
};

} // namespace

MPC_PLUGIN_ENTRY(Control)
