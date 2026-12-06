// sat_bench.cpp - compares anti-aliasing options for Ferro's saturation stage.
//
// Runs a sine through gain -> [oversampling] -> curve -> [downsampling] in several modes and
// writes one mono float32 WAV per mode, plus the time per input sample. analyse_alias.py
// measures the aliasing in the WAVs.
//
//   clang++ -std=c++17 -O2 -I<sdk>/framework -I../src sat_bench.cpp -o sat_bench
//   ./sat_bench <outdir> <hz> <amplitude> <drive dB>

#include "ferro_dsp.h"
#include "dsp/math.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

using namespace ferro;

namespace {

constexpr double kSr = 44100.0;

// Second 2x stage for 4x oversampling (88.2k <-> 176.4k): 4 coefficients, transition 0.25,
// flat to 22 kHz, -116.8 dB from 66.15 kHz (tests/halfband_design.py).
constexpr float kStage2[4] = {0.042454709865f, 0.170739850498f, 0.393319893190f, 0.745713588720f};

struct Stage2
{
    float x[4] = {}, y[4] = {};
    void step(float& s0, float& s1)
    {
        for (int i = 0; i < 4; i += 2)
        {
            const float t0 = x[i], t1 = x[i + 1];
            x[i] = s0; x[i + 1] = s1;
            s0 = (s0 - y[i]) * kStage2[i] + t0;
            s1 = (s1 - y[i + 1]) * kStage2[i + 1] + t1;
            y[i] = s0; y[i + 1] = s1;
        }
    }
    void up(float in, float& o0, float& o1) { float a = in, b = in; step(a, b); o0 = a; o1 = b; }
    float down(float i0, float i1) { float a = i1, b = i0; step(a, b); return 0.5f * (a + b); }
};

void writeWav(const std::string& path, const std::vector<float>& x)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    auto u32 = [f](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [f](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    const uint32_t bytes = (uint32_t)(x.size() * 4);
    std::fwrite("RIFF", 1, 4, f); u32(36 + bytes); std::fwrite("WAVE", 1, 4, f);
    std::fwrite("fmt ", 1, 4, f); u32(16); u16(3); u16(1); u32((uint32_t)kSr); u32((uint32_t)kSr * 4); u16(4); u16(32);
    std::fwrite("data", 1, 4, f); u32(bytes);
    std::fwrite(x.data(), 4, x.size(), f);
    std::fclose(f);
}

template <typename Fn>
double run(const char* name, const std::string& dir, const std::vector<float>& in, Fn&& fn)
{
    // The first pass is the WAV (filter states start at zero). Then time 15 passes of 2 s and
    // keep the fastest and the median: the machine may be busy, the fastest pass is the cost.
    std::vector<float> out(in.size());
    for (size_t i = 0; i < in.size(); ++i) out[i] = fn(in[i]);
    writeWav(dir + "/" + name + ".wav", out);
    std::vector<double> t;
    for (int rep = 0; rep < 15; ++rep)
    {
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i < in.size(); ++i) out[i] = fn(in[i]);
        t.push_back(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / (double)in.size());
    }
    std::sort(t.begin(), t.end());
    volatile float sink = out[out.size() / 2];   // keep the work observable
    (void)sink;
    std::printf("{\"mode\": \"%s\", \"ns_per_sample_min\": %.2f, \"ns_per_sample_median\": %.2f}\n", name, t.front(), t[t.size() / 2]);
    return t.front();
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 5) { std::fprintf(stderr, "usage: sat_bench <outdir> <hz> <amplitude> <drive dB>\n"); return 2; }
    const std::string dir = argv[1];
    const double hz = std::atof(argv[2]);
    const float amp = (float)std::atof(argv[3]);
    const float g = mpc::dsp::dbToGain((float)std::atof(argv[4]));

    std::vector<float> in((size_t)(kSr * 2.0));
    for (size_t i = 0; i < in.size(); ++i) in[i] = amp * (float)std::sin(2.0 * M_PI * hz * (double)i / kSr);

    {   // no oversampling, tanh
        run("tanh_1x", dir, in, [&](float x) { return mpc::dsp::fastTanh(g * x); });
    }
    {   // no oversampling, polynomial with ADAA
        float prev = 0.0f;
        run("adaa_1x", dir, in, [&](float x) { const float v = g * x; const float y = TapeCurve::adaa(v, prev); prev = v; return y; });
    }
    {   // 2x, tanh
        Halfband2x up, down;
        run("tanh_2x", dir, in, [&](float x) {
            float a, b; up.up(g * x, a, b);
            return down.down(mpc::dsp::fastTanh(a), mpc::dsp::fastTanh(b));
        });
    }
    {   // 2x, polynomial without ADAA
        Halfband2x up, down;
        run("poly_2x", dir, in, [&](float x) {
            float a, b; up.up(g * x, a, b);
            return down.down(TapeCurve::f(a), TapeCurve::f(b));
        });
    }
    {   // 2x, polynomial with ADAA
        Halfband2x up, down;
        float prev = 0.0f;
        run("adaa_2x", dir, in, [&](float x) {
            float a, b; up.up(g * x, a, b);
            const float ya = TapeCurve::adaa(a, prev);
            const float yb = TapeCurve::adaa(b, a);
            prev = b;
            return down.down(ya, yb);
        });
    }
    {   // 2x, polynomial with ADAA, then the level-dependent lag as in Ferro (kd at Bias 0)
        Halfband2x up, down;
        float prev = 0.0f, lag = 0.0f, env = 0.0f;
        const float kd = std::exp(-2.0f * 3.14159265f * 18000.0f / 88200.0f);
        run("adaa_lag_2x", dir, in, [&](float x) {
            float s[2]; up.up(g * x, s[0], s[1]);
            for (float& u : s) { const float y = TapeCurve::adaa(u, prev); prev = u; env += 0.02114f * (y * y - env); lag += (1.0f - kd * env) * (y - lag); u = lag; }
            return down.down(s[0], s[1]);
        });
    }
    {   // 4x, tanh
        Halfband2x up1, down1;
        Stage2 up2, down2;   // one filter each, running over the 88.2 kHz stream a, b, a, b ...
        run("tanh_4x", dir, in, [&](float x) {
            float a, b; up1.up(g * x, a, b);
            float a0, a1, b0, b1;
            up2.up(a, a0, a1);
            up2.up(b, b0, b1);
            const float ya = down2.down(mpc::dsp::fastTanh(a0), mpc::dsp::fastTanh(a1));
            const float yb = down2.down(mpc::dsp::fastTanh(b0), mpc::dsp::fastTanh(b1));
            return down1.down(ya, yb);
        });
    }
    {   // 4x, polynomial with ADAA
        Halfband2x up1, down1;
        Stage2 up2, down2;
        float prev = 0.0f;
        run("adaa_4x", dir, in, [&](float x) {
            float a, b; up1.up(g * x, a, b);
            float a0, a1, b0, b1;
            up2.up(a, a0, a1);
            up2.up(b, b0, b1);
            const float y0 = TapeCurve::adaa(a0, prev), y1 = TapeCurve::adaa(a1, a0);
            const float y2 = TapeCurve::adaa(b0, a1), y3 = TapeCurve::adaa(b1, b0);
            prev = b1;
            const float ya = down2.down(y0, y1);
            const float yb = down2.down(y2, y3);
            return down1.down(ya, yb);
        });
    }
    {   // the linear chain alone (up + down), to check the halfbands pass a sine untouched
        Halfband2x up, down;
        run("linear_2x", dir, in, [&](float x) { float a, b; up.up(x, a, b); return down.down(a, b); });
    }
    return 0;
}
