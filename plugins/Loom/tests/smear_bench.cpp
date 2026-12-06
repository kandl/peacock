// smear_bench.cpp - how long Loom's Weaver takes to render a smear bank, for tests/check.py.
//
// SPDX-License-Identifier: MIT
//
// Builds a source of `seconds` of noise shaped like a pad (SourceBank.h's build, as a loaded
// file), then runs the Weaver's slices back to back (as the loader thread does when nothing else
// is waiting) and prints one JSON line: frames, render seconds, seconds per second of source.
// The bank does not depend on Stretch (Smear.h), so one figure holds for every stretch; it does
// depend on Blur (the wider the average, the longer), so the bench renders at the given Blur.
//
//   smear_bench <seconds> [repeats] [blur 0..1, default 1]
//   smear_bench fft      Fft.h against a direct DFT (512 points) and a forward + inverse round trip
//                        (16384 points): prints the largest errors relative to the signal
//
// Build: clang++ -std=c++17 -O2 -I<sdk>/framework -I<plugin>/src smear_bench.cpp (check.py does it)

#include "Smear.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

static int fftCheck()
{
    uint32_t s = 777u;
    auto rnd = [&s]() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(s >> 8) / 8388608.0f - 1.0f; };
    double dftErr = 0.0, dftMax = 0.0;
    {
        const int n = 512;
        std::vector<float> x(n), re(n / 2 + 1), im(n / 2 + 1);
        for (float& v : x) v = rnd();
        loom::RealFft f(n);
        f.forward(x.data(), re.data(), im.data());
        for (int k = 0; k <= n / 2; ++k)
        {
            double r = 0.0, i = 0.0;
            for (int t = 0; t < n; ++t)
            {
                r += x[(size_t)t] * std::cos(2.0 * 3.141592653589793 * k * t / n);
                i -= x[(size_t)t] * std::sin(2.0 * 3.141592653589793 * k * t / n);
            }
            dftErr = std::fmax(dftErr, std::hypot(r - re[(size_t)k], i - im[(size_t)k]));
            dftMax = std::fmax(dftMax, std::hypot(r, i));
        }
    }
    double rtErr = 0.0;
    {
        const int n = 16384;
        std::vector<float> x(n), y(n), re(n / 2 + 1), im(n / 2 + 1);
        for (float& v : x) v = rnd();
        loom::RealFft f(n);
        f.forward(x.data(), re.data(), im.data());
        f.inverse(re.data(), im.data(), y.data());
        for (int t = 0; t < n; ++t) rtErr = std::fmax(rtErr, std::fabs((double)x[(size_t)t] - y[(size_t)t]));
    }
    std::printf("{\"dft_rel_err\": %.3g, \"roundtrip_err\": %.3g}\n", dftErr / dftMax, rtErr);
    return 0;
}

int main(int argc, char** argv)
{
    if (argc > 1 && std::string(argv[1]) == "fft") return fftCheck();
    const double seconds = argc > 1 ? std::atof(argv[1]) : 10.0;
    const int repeats = argc > 2 ? std::atoi(argv[2]) : 3;
    const float blur = argc > 3 ? (float)std::atof(argv[3]) : 1.0f;
    const double rate = 44100.0;
    std::vector<float> x((size_t)(seconds * rate));
    uint32_t s = 12345u;
    float lp = 0.0f;
    for (size_t i = 0; i < x.size(); ++i)
    {
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        lp += 0.05f * ((float)(s >> 8) / 8388608.0f - 1.0f - lp);
        x[i] = lp * (0.6f + 0.4f * (float)std::sin(6.2831853 * 0.3 * (double)i / rate));
    }
    loom::Source src;
    if (!loom::detail::build(x, rate, 60, src)) { std::fprintf(stderr, "smear_bench: build failed\n"); return 2; }

    double best = 1.0e9;
    int frames = 0;
    for (int r = 0; r < repeats; ++r)
    {
        loom::Weaver w;
        w.request(&src, 0x100u + (uint32_t)r, 0.0f, 1.0f, blur);
        const auto t0 = std::chrono::steady_clock::now();
        loom::SmearBank* bank = nullptr;
        for (int pass = 0; pass < 100000 && bank == nullptr; ++pass)
        {
            w.beginPass();
            w.work();
            bank = w.banks.take();
        }
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (bank == nullptr) { std::fprintf(stderr, "smear_bench: no bank\n"); return 2; }
        frames = bank->frames;
        delete bank;
        if (t < best) best = t;
    }
    std::printf("{\"source_s\": %.3f, \"frames\": %d, \"render_s\": %.5f, \"per_source_s\": %.5f, \"per_frame_ms\": %.4f}\n",
                seconds, frames, best, best / seconds, 1000.0 * best / frames);
    return 0;
}
