// peacock/viz.h - read-only "visualiser" parameters that drive animated skin artwork.
//
// SPDX-License-Identifier: MIT
//
// The MPC has no audio feed from a plugin to its screen. A skin can still animate:
// an Image widget in FilmStrip mode picks its frame from a parameter value. The
// plugin owns a few extra parameters that it writes itself from the audio thread
// (grain activity, playhead position, output level) and the skin binds film
// strips to them.
//
// These parameters are declared last, are not automatable, and only ever carry
// 0..1. The host may also write them (state load, program change); the next
// update() overwrites whatever it wrote.
//
//   addParam(peacock::vizParam("vlvl", "Viz Level"));                  // constructor, after real params
//   level_.prepare(sampleRate);                                         // prepare()
//   level_.update(*this, kVizLevel, peacock::levelToUnit(peak), n);     // once per process() block
//
// The MPC repaints a widget only when the plugin reports the change with
// audioMasterAutomate (notifyHostParameterChanged). setNormalised alone leaves the
// screen on the value it read when the page opened. Measured on an MPC Live II with
// MPC OS 3.10.1: reporting works for non-automatable parameters, from the audio
// thread, and at 30 reports per second the MPC re-read the value 28 to 30 times a
// second with no missed audio blocks.

#ifndef PEACOCK_VIZ_H
#define PEACOCK_VIZ_H

#include "mpc_plugin.h"

#include <cmath>

namespace peacock {

inline mpc::Param vizParam(const char* id, const char* name)
{
    mpc::Param p = mpc::floatParam(id, name, 0.0f, 1.0f, 0.0f, "", 2);
    p.automatable = false;
    return p;
}

// Linear peak (0..1+) to a 0..1 meter position on a dB scale with the given floor.
inline float levelToUnit(float linearPeak, float floorDb = -60.0f)
{
    if (linearPeak <= 1.0e-6f) return 0.0f;
    const float db = 20.0f * std::log10(linearPeak);
    const float u = (db - floorDb) / -floorDb;
    return u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
}

// Publishes a 0..1 value to a viz parameter at most `publishHz` times per second.
// With fallMs > 0 the value rises instantly and falls exponentially, so short peaks
// stay visible on a screen that repaints at ~30 fps. With fallMs <= 0 it follows directly
// (use that for positions and phases).
class VizValue
{
public:
    void prepare(double sampleRate, float fallMs = 250.0f, float publishHz = 30.0f)
    {
        sampleRate_ = (float)sampleRate;
        fallSamples_ = fallMs > 0.0f ? fallMs * 0.001f * sampleRate_ : 0.0f;
        publishEvery_ = (int)(sampleRate_ / (publishHz > 1.0f ? publishHz : 1.0f));
        reset();
    }

    void reset() { held_ = 0.0f; sinceLast_ = 0; published_ = -1.0f; }

    // Call once per process() block, from the audio thread.
    void update(mpc::Plugin& plugin, int paramIndex, float value01, int numFrames)
    {
        if (!(value01 >= 0.0f)) value01 = 0.0f;   // also catches NaN
        if (value01 > 1.0f) value01 = 1.0f;
        if (fallSamples_ > 0.0f)
        {
            const float decayed = held_ * std::exp(-(float)numFrames / fallSamples_);
            held_ = value01 > decayed ? value01 : decayed;
        }
        else
        {
            held_ = value01;
        }
        sinceLast_ += numFrames;
        if (sinceLast_ < publishEvery_) return;
        sinceLast_ = 0;
        if (std::fabs(held_ - published_) < (1.0f / 512.0f)) return;
        published_ = held_;
        plugin.setNormalised(paramIndex, held_);
        plugin.notifyHostParameterChanged(paramIndex);
    }

    float value() const { return held_; }

private:
    float sampleRate_ = 44100.0f;
    float fallSamples_ = 0.0f;
    int publishEvery_ = 1470;
    float held_ = 0.0f;
    int sinceLast_ = 0;
    float published_ = -1.0f;
};

} // namespace peacock

#endif // PEACOCK_VIZ_H
