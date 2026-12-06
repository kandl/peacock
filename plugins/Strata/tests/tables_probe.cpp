// tables_probe.cpp - builds Strata's wavetable bank outside the plugin and reports on it.
//
//   tables_probe time [runs]          median and range of the build time in ms, and the bytes
//   tables_probe verify               FFT synthesis and analysis against direct sums
//   tables_probe dump <file>          per table: its level 0 length L (int32), then 64 x L float32
//   tables_probe lengths              every table's frame length per level
//
// Built and run by tests/check.py with the same flags build.py uses (-std=c++17 -O2).

#include "../src/strata_tables.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace strata;

static int timeBuild(int runs)
{
    std::vector<double> ms;
    size_t bytes = 0;
    for (int r = 0; r < runs; ++r)
    {
        Bank* bank = new Bank();
        const auto t0 = std::chrono::steady_clock::now();
        buildBank(*bank);
        ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        bytes = bank->bytes();
        // Use the result so the build cannot be optimised away.
        volatile float sink = bank->table[kNumTables - 1].frame(0, kFrames - 1)[7];
        (void)sink;
        delete bank;
    }
    std::sort(ms.begin(), ms.end());
    std::printf("{\"runs\": %d, \"median_ms\": %.2f, \"min_ms\": %.2f, \"max_ms\": %.2f, \"bytes\": %zu}\n",
                runs, ms[ms.size() / 2], ms.front(), ms.back(), bytes);
    return 0;
}

static int verify()
{
    detail::Fft fft;
    double worstSyn = 0.0, worstAna = 0.0;
    float a[kHarmonics + 1], b[kHarmonics + 1], a2[kHarmonics + 1], b2[kHarmonics + 1];
    detail::Rng rng(12345u);
    // Every level at every length a table may give it.
    for (int k = 0; k < kLevels; ++k)
    for (int L = std::max(4 * levelHarmonics(k), kMinLen); L <= kMaxLen; L *= 2)
    {
        const int H = levelHarmonics(k);
        for (int h = 0; h <= kHarmonics; ++h) { a[h] = rng.next() - 0.5f; b[h] = rng.next() - 0.5f; }
        std::vector<float> x((size_t)L);
        fft.synthesise(a, b, H, x.data(), L);
        for (int n = 0; n < L; ++n)
        {
            double s = 0.0;
            for (int h = 1; h <= H; ++h)
                s += a[h] * std::cos(detail::kTwoPi * h * n / L) + b[h] * std::sin(detail::kTwoPi * h * n / L);
            worstSyn = std::max(worstSyn, std::fabs(s - (double)x[(size_t)n]));
        }
    }
    std::vector<float> x(kDrawLen);
    fft.synthesise(a, b, kHarmonics, x.data(), kDrawLen);
    fft.analyse(x.data(), a2, b2, kHarmonics);
    for (int h = 1; h <= kHarmonics; ++h)
        worstAna = std::max(worstAna, (double)std::max(std::fabs(a2[h] - a[h]), std::fabs(b2[h] - b[h])));
    std::printf("{\"synthesis_max_err\": %.3g, \"analysis_max_err\": %.3g}\n", worstSyn, worstAna);
    return (worstSyn < 1e-3 && worstAna < 1e-4) ? 0 : 1;
}

static int dump(const char* path)
{
    Bank* bank = new Bank();
    buildBank(*bank);
    FILE* f = std::fopen(path, "wb");
    if (!f) { std::fprintf(stderr, "cannot write %s\n", path); return 2; }
    // Per table: its level 0 length (int32), then every frame's level 0 samples.
    for (int t = 0; t < kNumTables; ++t)
    {
        const int32_t len = bank->table[t].len[0];
        std::fwrite(&len, sizeof(len), 1, f);
        for (int fr = 0; fr < kFrames; ++fr)
            std::fwrite(bank->table[t].frame(0, fr), sizeof(float), (size_t)len, f);
    }
    std::fclose(f);
    delete bank;
    return 0;
}

static int lengths()
{
    Bank* bank = new Bank();
    buildBank(*bank);
    std::printf("{");
    for (int t = 0; t < kNumTables; ++t)
    {
        std::printf("%s\"%s\": [", t ? ", " : "", tableNames()[t]);
        for (int k = 0; k < kLevels; ++k) std::printf("%s%d", k ? ", " : "", bank->table[t].len[k]);
        std::printf("]");
    }
    std::printf("}\n");
    delete bank;
    return 0;
}

int main(int argc, char** argv)
{
    const std::string cmd = argc > 1 ? argv[1] : "time";
    if (cmd == "time") return timeBuild(argc > 2 ? std::atoi(argv[2]) : 9);
    if (cmd == "verify") return verify();
    if (cmd == "dump" && argc > 2) return dump(argv[2]);
    if (cmd == "lengths") return lengths();
    std::fprintf(stderr, "usage: tables_probe time [runs] | verify | dump <file>\n");
    return 2;
}
