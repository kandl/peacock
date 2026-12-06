// peacock/pitch_shifter.h - cheap delay-line pitch shifter for feedback loops (shimmer, pitched repeats).
//
// SPDX-License-Identifier: MIT
//
// Two read taps sweep through a short window of recent input at the rate that gives
// the wanted pitch ratio. Their delays sit half a window apart and each is faded with
// a Hann window, so one tap is always silent where the other jumps. The two gains sum
// to exactly 1. Cost per sample: two interpolated reads, two table lookups, ~20 flops.
//
//   peacock::PitchShifter ps;
//   prepare():  ps.prepare(sampleRate, 70.0f);   // allocates; window 70 ms suits reverbs
//   reset():    ps.reset();
//   per block:  ps.setRatio(2.0f);               // +12 st; 0.5 = -12 st; 1 = unshifted
//   per sample: y = ps.process(x);               // adds ~window/2 of latency
//
// Longer windows smear transients but sound smoother on pads; 30-50 ms suits delays.
// One instance per channel. setPhase() offsets the sweep so a stereo pair decorrelates.

#ifndef PEACOCK_PITCH_SHIFTER_H
#define PEACOCK_PITCH_SHIFTER_H

#include <cmath>
#include <cstring>
#include <vector>

namespace peacock {

class PitchShifter
{
public:
    void prepare(double sampleRate, float windowMs)
    {
        window_ = windowMs * 0.001f * (float)sampleRate;
        if (window_ < 64.0f) window_ = 64.0f;
        int size = 64;
        while ((float)size < window_ + 8.0f) size <<= 1;
        buffer_.assign((size_t)size, 0.0f);
        mask_ = size - 1;
        write_ = 0;
        setRatio(ratio_);
        (void)hann(0.0f);   // builds the table here: its first use must not take the init guard's lock in process()
    }

    void reset()
    {
        if (!buffer_.empty()) std::memset(buffer_.data(), 0, sizeof(float) * buffer_.size());
        write_ = 0;
        phase_ = phaseOffset_;
    }

    void setRatio(float ratio)
    {
        ratio_ = ratio;
        phaseInc_ = (1.0f - ratio) / window_;
    }

    void setPhase(float phase01) { phaseOffset_ = phase01 - std::floor(phase01); phase_ = phaseOffset_; }

    float process(float x)
    {
        buffer_[(size_t)write_] = x;
        write_ = (write_ + 1) & mask_;

        phase_ += phaseInc_;
        phase_ -= std::floor(phase_);
        if (phase_ >= 1.0f) phase_ = 0.0f;   // -1e-9 - floor() rounds up to 1.0f in float
        float phaseB = phase_ + 0.5f;
        if (phaseB >= 1.0f) phaseB -= 1.0f;

        return read(2.0f + phase_ * window_) * hann(phase_)
             + read(2.0f + phaseB * window_) * hann(phaseB);
    }

    float ratio() const { return ratio_; }
    float latencySamples() const { return 2.0f + 0.5f * window_; }

private:
    float read(float delay) const
    {
        const int d = (int)delay;
        const float f = delay - (float)d;
        const int i0 = (write_ - 1 - d) & mask_;
        const int i1 = (i0 - 1) & mask_;
        const float a = buffer_[(size_t)i0];
        return a + f * (buffer_[(size_t)i1] - a);
    }

    // sin^2(pi * p) for p in [0, 1), from a 256-point table with linear interpolation.
    static float hann(float p)
    {
        static const HannTable table;
        const float x = p * (float)HannTable::kSize;
        const int i = (int)x;
        const float f = x - (float)i;
        return table.v[i] + f * (table.v[i + 1] - table.v[i]);
    }

    struct HannTable
    {
        static const int kSize = 256;
        float v[kSize + 1];
        HannTable()
        {
            for (int i = 0; i <= kSize; ++i)
            {
                const double s = std::sin(3.14159265358979323846 * (double)i / kSize);
                v[i] = (float)(s * s);
            }
        }
    };

    std::vector<float> buffer_;
    int mask_ = 0, write_ = 0;
    float window_ = 2048.0f;
    float ratio_ = 1.0f, phaseInc_ = 0.0f, phase_ = 0.0f, phaseOffset_ = 0.0f;
};

} // namespace peacock

#endif // PEACOCK_PITCH_SHIFTER_H
