// SourceBank.h - Loom's source samples: loading, looping, band-limited copies, int16 storage,
// and the analysis Mosaic chooses fragments by. Adapted from Plume's (plugins/Plume/src).
//
// SPDX-License-Identifier: MIT
//
// Never runs on the audio thread (file I/O, allocation). The factory bank is built in the
// constructor, immutable once built and shared by every Loom instance in the process
// (acquireSourceBank), so eight Loom tracks cost the memory of one. A file opened with the
// browser is built the same way on the instance's loader thread (Browser.h).
//
// Per source, in order:
//   1. mono float, DC removed (channels averaged; at most 60 s and 2.88 M frames are read)
//   2. made circular: the last 250 ms (at most a quarter of the file) is crossfaded into the
//      start with equal-power curves and dropped, so the playhead and any grain can wrap
//      through the end of the file without a click
//   3. three levels: the file itself, then 1/2 and 1/4 sample rate copies made with a
//      95-tap half-band filter (circular, so they loop too). A grain picks the level that
//      keeps its read step at or below 1.3, which stops pitched-up grains from aliasing.
//   4. int16 with one guard sample before and three after (copies across the loop point), so
//      4-point interpolation never needs a wrap test.
//
//   5. 32 peaks (one per 1/32 of the loop) for the waveform the skin draws.
//   6. Mosaic's analysis (analyse): every 512 samples, from a 512-point spectrum of the 1/2
//      level, the energy, the brightness (spectral centroid, octaves from 1 kHz), the
//      tonality (1 - spectral flatness, 86 Hz..5 kHz) and the spectral flux; prefix sums of
//      the first three (energy-weighted) so any fragment's features cost O(1), and the onsets
//      (flux peaks over a running median).
//
// Factory files live in Content/Sources/<name>.wav. A missing or unreadable file gets the
// generated fallback (a soft saw chord on C3) so Loom always makes sound.

#ifndef LOOM_SOURCE_BANK_H
#define LOOM_SOURCE_BANK_H

#include "mpc_plugin.h"
#include "dsp/oscillator.h"
#include "Fft.h"
#if defined(_WIN32)
  #include "../../../shared/peacock/fs.h"   // UTF-8 paths through the wide calls
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace loom {

constexpr int kNumFactory = 8;
constexpr int kFileSlot = kNumFactory;  // Source index of the file opened with the browser
constexpr int kNumLevels = 3;
constexpr float kLevelStepMax = 1.3f;   // highest read step before a grain moves to the next level
constexpr int kWavePoints = 32;
// Every file is read up to 60 s, and never past 2.88 M frames (60 s at 48 kHz, 30 s at 96 kHz):
// a built source then holds at most 2.88 M x 2 bytes x 1.75 (three levels) = 10.1 MB.
constexpr double kMaxSeconds = 60.0;
constexpr size_t kMaxFrames = 2880000;
// Factory files are pitched at C at 130.81 Hz = MIDI 48 (the MPC calls MIDI 60 "C3", but
// MIDI 60 sounds at 261.63 Hz). Opened files follow the sampler habit of root MIDI 60. The
// fallback chord is built on 261.63 Hz, so it uses 60 as well.
constexpr int kFactoryRoot = 48;
constexpr int kFileRoot = 60;

inline const char* const* factoryNames()
{
    static const char* const names[kNumFactory] = {"Aurora", "Glass", "Strings", "Mallets", "Breath", "Drone", "Pulse", "Metal"};
    return names;
}

// Mosaic's view of a source: per hop of kHop samples (level 0), energy-weighted prefix sums of
// brightness and tonality, and the onsets. Fragment features (feature()) are means over the
// hops a fragment covers, normalised by the spread across the whole source.
struct Analysis
{
    static constexpr int kHop = 512;
    int hops = 0;
    std::vector<double> cumE, cumEB, cumET;   // hops + 1 prefix sums: energy, energy x brightness, energy x tonality
    std::vector<int> onsets;                  // hop indices, ascending
    float sdLoud = 6.0f, sdBright = 0.5f, sdTonal = 0.15f;   // spreads (dB, octaves, 0..1) across the source

    bool ready() const { return hops > 0; }

    struct Feature { float loud, bright, tonal; };
    // Mean features of the hops [h0, h1) (wrapping round the source), each in units of its spread.
    Feature feature(int h0, int h1) const
    {
        Feature f = {0.0f, 0.0f, 0.0f};
        if (hops <= 0) return f;
        double e = 0.0, eb = 0.0, et = 0.0;
        auto add = [&](int a, int b) {
            e += cumE[(size_t)b] - cumE[(size_t)a];
            eb += cumEB[(size_t)b] - cumEB[(size_t)a];
            et += cumET[(size_t)b] - cumET[(size_t)a];
        };
        const int n = std::max(1, std::min(h1 - h0, hops));
        h0 = ((h0 % hops) + hops) % hops;
        if (h0 + n <= hops) add(h0, h0 + n);
        else { add(h0, hops); add(0, h0 + n - hops); }
        const double mean = e / (double)n;
        f.loud = (float)(10.0 * std::log10(mean + 1.0e-12)) / sdLoud;
        f.bright = e > 1.0e-15 ? (float)(eb / e) / sdBright : 0.0f;
        f.tonal = e > 1.0e-15 ? (float)(et / e) / sdTonal : 0.0f;
        return f;
    }
    // The onset nearest to hop h within +-radius hops, or -1.
    int nearestOnset(int h, int radius) const
    {
        if (onsets.empty()) return -1;
        const auto it = std::lower_bound(onsets.begin(), onsets.end(), h);
        int best = -1, bestD = radius + 1;
        if (it != onsets.end() && *it - h < bestD) { best = *it; bestD = *it - h; }
        if (it != onsets.begin() && h - *(it - 1) < bestD) { best = *(it - 1); }
        return best;
    }
};

struct Source
{
    struct Level
    {
        std::vector<int16_t> store;   // [guard][length samples][3 guards]
        int length = 0;
        const int16_t* data() const { return store.data() + 1; }
    };

    Level level[kNumLevels];
    double rate = 44100.0;          // sample rate of level 0
    float scale = 1.0f / 32768.0f;  // int16 -> float, including the loudness trim
    int rootNote = 60;              // MIDI note that plays the source at its own pitch
    float peaks[kWavePoints] = {};  // 0..1, the loudest sample of each 1/32 of level 0
    Analysis mosaic;                // Mosaic's fragment features

    bool loaded() const { return level[0].length > 0; }
};

struct SourceBank
{
    static constexpr int kFallback = kNumFactory;   // slot[kFallback] holds the generated chord
    Source slot[kNumFactory + 1];
    int plays[kNumFactory] = {0};   // which slot actually plays: a missing factory file plays the fallback

    // Out of range (the File index with no file loaded) plays what Aurora plays.
    const Source& get(int index) const { return slot[plays[index >= 0 && index < kNumFactory ? index : 0]]; }
};

enum class WavStatus { Ok, Missing, CannotRead, NotWav, Unsupported };

struct MonoWav
{
    std::vector<float> samples;   // channels averaged
    double rate = 44100.0;
    bool truncated = false;       // the file goes on past the cap
};

inline uint32_t le16(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
inline uint32_t le32(const uint8_t* p) { return le16(p) | (le16(p + 2) << 16); }

// fseek takes a long, which is 32 bits on ARM32: large skips go in steps.
inline bool skipBytes(std::FILE* f, uint64_t n)
{
    while (n > 0)
    {
        const uint64_t step = n < (1u << 30) ? n : (1u << 30);
        if (std::fseek(f, (long)step, SEEK_CUR) != 0) return false;
        n -= step;
    }
    return true;
}

inline float pcmSample(const uint8_t* s, uint32_t bits, bool isFloat)
{
    if (isFloat)
    {
        const uint32_t u = le32(s);
        float v;
        std::memcpy(&v, &u, 4);
        return std::isfinite(v) ? v : 0.0f;
    }
    switch (bits)
    {
        case 8:  return (float)((int)s[0] - 128) * (1.0f / 128.0f);
        case 16: return (float)(int16_t)le16(s) * (1.0f / 32768.0f);
        case 24: return (float)((int32_t)(((uint32_t)s[0] << 8) | ((uint32_t)s[1] << 16) | ((uint32_t)s[2] << 24)) >> 8) * (1.0f / 8388608.0f);
        default: return (float)(int32_t)le32(s) * (1.0f / 2147483648.0f);
    }
}

// True once *stop is set: long reads and builds give up early so a closing plugin is not held up.
inline bool stopped(const std::atomic<bool>* stop) { return stop != nullptr && stop->load(std::memory_order_relaxed); }

// The first min(maxSeconds, maxFrames) of a PCM 8/16/24/32-bit or float32 WAV, channels averaged.
// Reads only that much of the file, so an hour-long recording costs no more memory or time than
// the cap. A data chunk cut short (or streamed, with no length) is read up to the end of the file.
inline WavStatus readMonoWav(const std::string& path, double maxSeconds, size_t maxFrames, MonoWav& out,
                             const std::atomic<bool>* stop = nullptr)
{
    out = MonoWav();
#if defined(_WIN32)
    std::FILE* f = peacock::fs::open(path, "rb");
#else
    std::FILE* f = std::fopen(path.c_str(), "rb");
#endif
    if (f == nullptr) return errno == ENOENT ? WavStatus::Missing : WavStatus::CannotRead;
    std::unique_ptr<std::FILE, int (*)(std::FILE*)> closer(f, &std::fclose);

    uint8_t h[12];
    if (std::fread(h, 1, 12, f) != 12 || std::memcmp(h, "RIFF", 4) != 0 || std::memcmp(h + 8, "WAVE", 4) != 0)
        return WavStatus::NotWav;
    uint32_t format = 0, channels = 0, rate = 0, bits = 0, dataLen = 0;
    bool haveFmt = false, haveData = false;
    uint8_t c[8];
    while (std::fread(c, 1, 8, f) == 8)
    {
        const uint32_t len = le32(c + 4);
        if (std::memcmp(c, "data", 4) == 0) { dataLen = len; haveData = true; break; }
        uint32_t used = 0;
        if (std::memcmp(c, "fmt ", 4) == 0 && len >= 16)
        {
            uint8_t b[26] = {0};
            used = len < 26 ? len : 26;
            if (std::fread(b, 1, used, f) != used) return WavStatus::NotWav;
            format = le16(b); channels = le16(b + 2); rate = le32(b + 4); bits = le16(b + 14);
            if (format == 0xFFFE && used >= 26) format = le16(b + 24);   // WAVE_FORMAT_EXTENSIBLE
            haveFmt = true;
        }
        if (!skipBytes(f, (uint64_t)len - used + (len & 1u))) return WavStatus::NotWav;
    }
    if (!haveFmt || !haveData) return WavStatus::NotWav;
    const bool isFloat = format == 3 && bits == 32;
    if (channels < 1 || channels > 16 || rate < 8000 || rate > 384000 ||
        !(isFloat || (format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32))))
        return WavStatus::Unsupported;

    const size_t frameBytes = (size_t)(bits / 8) * channels;
    const bool sized = dataLen != 0 && dataLen != 0xFFFFFFFFu;
    const size_t inFile = sized ? dataLen / frameBytes : (size_t)-1;
    const size_t cap = std::min(maxFrames, (size_t)(maxSeconds * rate));
    const size_t want = std::min(inFile, cap);
    out.rate = (double)rate;
    out.samples.reserve(want);
    std::vector<uint8_t> buf(frameBytes * 4096);
    const float g = 1.0f / (float)channels;
    while (out.samples.size() < want)
    {
        if (stopped(stop)) return WavStatus::CannotRead;
        const size_t n = std::min(want - out.samples.size(), (size_t)4096);
        const size_t got = std::fread(buf.data(), frameBytes, n, f);
        for (size_t i = 0; i < got; ++i)
        {
            const uint8_t* s = buf.data() + i * frameBytes;
            float sum = 0.0f;
            for (uint32_t ch = 0; ch < channels; ++ch) sum += pcmSample(s + ch * (bits / 8), bits, isFloat);
            out.samples.push_back(sum * g);
        }
        if (got < n) break;
    }
    out.truncated = out.samples.size() == cap && (sized ? inFile > cap : std::fgetc(f) != EOF);
    return WavStatus::Ok;
}

namespace detail {

constexpr double kPi = 3.14159265358979323846;

inline void removeDc(std::vector<float>& x)
{
    double sum = 0.0;
    for (float v : x) sum += v;
    const float mean = x.empty() ? 0.0f : (float)(sum / (double)x.size());
    for (float& v : x) v -= mean;
}

// Crossfades the tail into the head and drops the tail: x[n-1] -> x[0] is then continuous.
inline void makeCircular(std::vector<float>& x, double rate)
{
    const size_t n = x.size();
    size_t fade = (size_t)(0.25 * rate);
    if (fade > n / 4) fade = n / 4;
    const size_t keep = n - fade;
    for (size_t i = 0; i < fade; ++i)
    {
        const double t = ((double)i + 0.5) / (double)fade * 0.5 * kPi;
        x[i] = (float)(x[i] * std::sin(t) + x[keep + i] * std::cos(t));
    }
    x.resize(keep & ~(size_t)3);   // a multiple of 4 so every level loops on a whole sample
}

// Circular 2:1 decimation through a 95-tap half-band low pass (Blackman-Harris window).
inline std::vector<float> halfRate(const std::vector<float>& x, const std::atomic<bool>* stop = nullptr)
{
    constexpr int K = 47;
    double h[K + 1];
    double sum = 0.0;
    for (int k = 0; k <= K; ++k)
    {
        double v = 0.0;
        if (k == 0) v = 0.5;
        else if (k & 1) v = std::sin(0.5 * kPi * k) / (kPi * k);
        const double t = (double)(k + K + 1) / (double)(2 * K + 2);   // window position 0..1
        const double w = 0.35875 - 0.48829 * std::cos(2.0 * kPi * t) + 0.14128 * std::cos(4.0 * kPi * t)
                       - 0.01168 * std::cos(6.0 * kPi * t);
        h[k] = v * w;
        sum += k == 0 ? h[k] : 2.0 * h[k];
    }
    for (int k = 0; k <= K; ++k) h[k] /= sum;

    const long n = (long)x.size();
    std::vector<float> y((size_t)(n / 2));
    for (long m = 0; m < n / 2; ++m)
    {
        if ((m & 0xFFFF) == 0 && stopped(stop)) return {};
        const long c = 2 * m;
        double acc = h[0] * x[(size_t)c];
        for (int k = 1; k <= K; k += 2)
        {
            long a = c - k, b = c + k;
            if (a < 0) a += n;
            if (b >= n) b -= n;
            acc += h[k] * ((double)x[(size_t)a] + (double)x[(size_t)b]);
        }
        y[(size_t)m] = (float)acc;
    }
    return y;
}

inline void storeLevel(const std::vector<float>& x, float toInt, Source::Level& out)
{
    const int n = (int)x.size();
    out.length = n;
    out.store.assign((size_t)n + 4, 0);
    auto q = [toInt](float v) {
        const float s = std::round(v * toInt);
        return (int16_t)(s > 32767.0f ? 32767.0f : (s < -32768.0f ? -32768.0f : s));
    };
    for (int i = 0; i < n; ++i) out.store[(size_t)i + 1] = q(x[(size_t)i]);
    out.store[0] = out.store[(size_t)n];                 // x[-1]   = x[n-1]
    out.store[(size_t)n + 1] = out.store[1];             // x[n]    = x[0]
    out.store[(size_t)n + 2] = out.store[n > 1 ? 2 : 1]; // x[n+1]  = x[1]
    out.store[(size_t)n + 3] = out.store[n > 2 ? 3 : 1]; // x[n+2]  = x[2] (a read at exactly n after a wrap)
}

// Mosaic's analysis from the 1/2 level (circular): hop 256 there (512 at the source rate), a
// 512-point Hann spectrum per hop (43 Hz bins at 44.1 kHz). See Analysis.
inline void analyse(const std::vector<float>& half, double rate, Analysis& a, const std::atomic<bool>* stop = nullptr)
{
    constexpr int kWin = 512, kHalfHop = Analysis::kHop / 2, kBins = kWin / 2;
    const int m = (int)half.size();
    const int hops = m / kHalfHop;
    if (hops < 2) return;
    RealFft fft(kWin);
    std::vector<float> win(kWin), frame(kWin), re(kBins + 1), im(kBins + 1), logMag(kBins + 1), prevLog(kBins + 1, 0.0f);
    for (int i = 0; i < kWin; ++i) win[(size_t)i] = 0.5f - 0.5f * (float)std::cos(2.0 * kPi * (i + 0.5) / kWin);
    std::vector<float> energy((size_t)hops), bright((size_t)hops), tonal((size_t)hops), flux((size_t)hops);
    const double binHz = 0.5 * rate / kWin;
    const int flatLo = std::max(1, (int)(86.0 / binHz)), flatHi = std::min(kBins - 1, (int)(5200.0 / binHz));
    // Log magnitudes relative to the source's level, so the flux does not depend on how loud it is.
    double sumSq = 0.0;
    for (float v : half) sumSq += (double)v * v;
    const float ref = (float)std::sqrt(sumSq / (double)m) * (float)kWin * 0.25f + 1.0e-9f;
    for (int h = 0; h < hops; ++h)
    {
        if ((h & 63) == 0 && stopped(stop)) return;
        const int c = h * kHalfHop + kHalfHop / 2;
        for (int i = 0; i < kWin; ++i)
        {
            int j = c - kWin / 2 + i;
            j = ((j % m) + m) % m;
            frame[(size_t)i] = half[(size_t)j] * win[(size_t)i];
        }
        fft.forward(frame.data(), re.data(), im.data());
        double e = 0.0, ek = 0.0, logSum = 0.0, linSum = 0.0, fl = 0.0;
        for (int k = 1; k < kBins; ++k)
        {
            const double p = (double)re[(size_t)k] * re[(size_t)k] + (double)im[(size_t)k] * im[(size_t)k];
            e += p;
            ek += p * k;
            if (k >= flatLo && k <= flatHi)
            {
                logSum += std::log(p + 1.0e-12);
                linSum += p + 1.0e-12;
            }
            const float lm = (float)std::log1p(100.0 * std::sqrt(p) / ref);
            logMag[(size_t)k] = lm;
            fl += std::fmax(0.0f, lm - prevLog[(size_t)k]);
        }
        std::swap(logMag, prevLog);
        const int nf = flatHi - flatLo + 1;
        const double flatness = nf > 0 ? std::exp(logSum / nf) / (linSum / nf) : 1.0;
        const double centroidHz = e > 1.0e-12 ? ek / e * binHz : 1000.0;
        energy[(size_t)h] = (float)(e / ((double)kWin * kWin));
        bright[(size_t)h] = (float)std::log2(std::fmax(centroidHz, 60.0) / 1000.0);
        tonal[(size_t)h] = (float)std::fmin(1.0, std::fmax(0.0, 1.0 - 1.6 * flatness));
        flux[(size_t)h] = h > 0 ? (float)fl : 0.0f;
    }
    a.hops = hops;
    a.cumE.assign((size_t)hops + 1, 0.0);
    a.cumEB.assign((size_t)hops + 1, 0.0);
    a.cumET.assign((size_t)hops + 1, 0.0);
    double mL = 0.0, mB = 0.0, mT = 0.0, sL = 0.0, sB = 0.0, sT = 0.0;
    for (int h = 0; h < hops; ++h)
    {
        const double e = energy[(size_t)h];
        a.cumE[(size_t)h + 1] = a.cumE[(size_t)h] + e;
        a.cumEB[(size_t)h + 1] = a.cumEB[(size_t)h] + e * bright[(size_t)h];
        a.cumET[(size_t)h + 1] = a.cumET[(size_t)h] + e * tonal[(size_t)h];
        const double l = 10.0 * std::log10(e + 1.0e-12);
        mL += l; mB += bright[(size_t)h]; mT += tonal[(size_t)h];
        sL += l * l; sB += (double)bright[(size_t)h] * bright[(size_t)h]; sT += (double)tonal[(size_t)h] * tonal[(size_t)h];
    }
    mL /= hops; mB /= hops; mT /= hops;
    // Spreads, with floors so a steady drone's tiny differences do not read as "very different".
    a.sdLoud = (float)std::fmax(3.0, std::sqrt(std::fmax(0.0, sL / hops - mL * mL)));
    a.sdBright = (float)std::fmax(0.25, std::sqrt(std::fmax(0.0, sB / hops - mB * mB)));
    a.sdTonal = (float)std::fmax(0.08, std::sqrt(std::fmax(0.0, sT / hops - mT * mT)));

    // Onsets: flux peaks above 1.5 x the running median (21 hops) plus a tenth of the mean flux,
    // at least 4 hops (46 ms) apart.
    double meanFlux = 0.0;
    for (float f : flux) meanFlux += f;
    meanFlux /= hops;
    a.onsets.clear();
    std::vector<float> nearby;
    int last = -1000;
    for (int h = 1; h + 1 < hops; ++h)
    {
        if (!(flux[(size_t)h] > flux[(size_t)h - 1] && flux[(size_t)h] >= flux[(size_t)h + 1])) continue;
        nearby.clear();
        for (int k = std::max(0, h - 10); k <= std::min(hops - 1, h + 10); ++k) nearby.push_back(flux[(size_t)k]);
        std::nth_element(nearby.begin(), nearby.begin() + (long)nearby.size() / 2, nearby.end());
        const float median = nearby[nearby.size() / 2];
        if (flux[(size_t)h] > 1.5f * median + 0.1f * (float)meanFlux && h - last >= 4)
        {
            a.onsets.push_back(h);
            last = h;
        }
    }
}

// Float mono -> a finished Source. Returns false if the audio is too short or silent.
// `seamless`: the file already loops (the factory sources do, see Content/Sources/SOURCES.md),
// so it keeps its exact length (a bar-aligned phrase stays bar-aligned); anything else gets
// the loop crossfade.
inline bool build(std::vector<float> x, double rate, int rootNote, Source& out, bool seamless = false,
                  const std::atomic<bool>* stop = nullptr)
{
    if (x.size() < 256 || rate < 8000.0) return false;
    removeDc(x);
    if (!seamless || (x.size() & 3) != 0) makeCircular(x, rate);
    if (stopped(stop)) return false;

    float peak = 0.0f;
    double sumSq = 0.0;
    for (float v : x) { peak = std::max(peak, std::fabs(v)); sumSq += (double)v * v; }
    if (peak < 1.0e-5f) return false;
    const double rms = std::sqrt(sumSq / (double)x.size()) / peak;   // RMS with the peak at 1.0

    // Peak at -1 dBFS, then a loudness trim of at most +-4 dB toward an RMS of -15 dBFS so
    // switching sources does not jump in level (percussive sources stay a little quieter).
    const double target = 0.178 / 0.891;
    double trim = rms > 1.0e-6 ? target / rms : 1.0;
    trim = std::min(1.58, std::max(0.63, trim));

    const float toInt = 32000.0f / peak;
    out.scale = (float)(0.891 * trim / 32000.0);
    out.rate = rate;
    out.rootNote = rootNote;

    storeLevel(x, toInt, out.level[0]);
    const Source::Level& l0 = out.level[0];
    for (int k = 0; k < kWavePoints; ++k)
    {
        const int from = (int)((int64_t)l0.length * k / kWavePoints), to = (int)((int64_t)l0.length * (k + 1) / kWavePoints);
        int m = 0;
        for (int i = from; i < to; ++i) m = std::max(m, std::abs((int)l0.data()[i]));
        out.peaks[k] = std::min(1.0f, (float)m / 32000.0f);
    }
    std::vector<float> half = halfRate(x, stop);
    if (stopped(stop)) return false;
    analyse(half, rate, out.mosaic, stop);
    storeLevel(half, toInt, out.level[1]);
    storeLevel(halfRate(half, stop), toInt, out.level[2]);
    return !stopped(stop);
}

// The fallback: C E G C from 261.63 Hz (MIDI 60), two slightly detuned band-limited saws each, softened by two
// one-pole low passes and a slow swell, 6 s long.
inline std::vector<float> fallbackChord(double rate)
{
    const int n = (int)(6.0 * rate);
    std::vector<float> x((size_t)n, 0.0f);
    const float notes[4] = {261.63f, 329.63f, 392.00f, 523.25f};
    for (int k = 0; k < 4; ++k)
        for (int d = 0; d < 2; ++d)
        {
            mpc::dsp::PolyBlepOsc osc;
            osc.setSampleRate(rate);
            osc.setWave(mpc::dsp::Wave::Saw);
            osc.setFrequency(notes[k] * (d == 0 ? 1.0035f : 0.9965f));
            osc.resetPhase(0.137f * (float)(k * 2 + d));
            for (int i = 0; i < n; ++i) x[(size_t)i] += osc.process();
        }
    const float a = 1.0f - std::exp(-2.0f * (float)kPi * 2200.0f / (float)rate);
    float z1 = 0.0f, z2 = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        z1 += a * (x[(size_t)i] - z1);
        z2 += a * (z1 - z2);
        const float swell = 0.8f + 0.2f * std::sin(2.0f * (float)kPi * 0.25f * (float)i / (float)rate);
        x[(size_t)i] = z2 * swell;
    }
    return x;
}

inline void loadBank(SourceBank& bank)
{
    const char* const* names = factoryNames();
    bool fallbackBuilt = false;
    for (int i = 0; i < kNumFactory; ++i)
    {
        std::string file = names[i];
        for (char& c : file) c = (char)std::tolower((unsigned char)c);
        MonoWav w;
        if (readMonoWav(mpc::contentPath("Sources/" + file + ".wav"), kMaxSeconds, kMaxFrames, w) == WavStatus::Ok &&
            build(std::move(w.samples), w.rate, kFactoryRoot, bank.slot[i], true))
        {
            bank.plays[i] = i;
            continue;
        }
        mpc::log("Loom: Sources/%s.wav missing or unreadable, using the built-in chord", file.c_str());
        if (!fallbackBuilt) fallbackBuilt = build(fallbackChord(44100.0), 44100.0, 60, bank.slot[SourceBank::kFallback]);
        bank.plays[i] = SourceBank::kFallback;
    }
}

} // namespace detail

// One bank per process, built by the first instance and freed with the last one.
// Constructor (UI thread) only; the mutex is never touched by the audio thread.
inline std::shared_ptr<const SourceBank> acquireSourceBank()
{
    static std::mutex mutex;
    static std::weak_ptr<const SourceBank> cache;
    std::lock_guard<std::mutex> lock(mutex);
    if (std::shared_ptr<const SourceBank> bank = cache.lock()) return bank;
    std::shared_ptr<SourceBank> bank = std::make_shared<SourceBank>();
    detail::loadBank(*bank);
    cache = bank;
    return bank;
}

} // namespace loom

#endif // LOOM_SOURCE_BANK_H
