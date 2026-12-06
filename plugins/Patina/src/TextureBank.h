// TextureBank.h - Patina's textures: loading, looping, band-limited copies, int16 storage.
//
// SPDX-License-Identifier: MIT
//
// Adapted from Plume's SourceBank.h (plugins/Plume/src), which Patina does not include: the WAV
// reader, the loop crossfade, the half-band levels and the int16 storage are the same; what
// differs is the factory list, the level rule (textures are levelled by their script, files by
// their RMS) and the fallback (soft noise, not a chord).
//
// Never runs on the audio thread (file I/O, allocation). The factory bank is built in the
// constructor, immutable once built and shared by every Patina instance in the process
// (acquireTextureBank). A file opened with the browser is built the same way on the instance's
// loader thread (Browser.h).
//
// Per texture, in order:
//   1. mono float, DC removed (channels averaged; at most 60 s and 2.88 M frames are read)
//   2. made circular: factory textures already are (Content/Textures/TEXTURES.md); a file has its
//      last 250 ms (at most a quarter of it) crossfaded into its start, so grains wrap through
//      the end without a click
//   3. three levels: the audio itself, then 1/2 and 1/4 rate copies through a 95-tap half-band
//      filter (circular, so they loop too). A grain reads the level that keeps its step at or
//      below 1.3, so pitched-up grains do not alias.
//   4. int16 with one guard sample before and three after (copies across the loop point), so
//      4-point interpolation never tests for the wrap.
//   5. 32 peaks (one per 1/32 of the loop) for the waveform the skin draws.
//
// Level: a factory texture plays at the level its script wrote (every one sits at the same
// weighted loudness, see TEXTURES.md). A file is brought to the same RMS, -20 dBFS, by at most
// +-24 dB, and never past a -1 dBFS peak. A missing factory file plays the generated fallback.

#ifndef PATINA_TEXTURE_BANK_H
#define PATINA_TEXTURE_BANK_H

#include "mpc_plugin.h"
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

namespace patina {

constexpr int kNumFactory = 20;
constexpr int kFileSlot = kNumFactory;  // Texture index of the file opened with the browser
constexpr int kNumLevels = 3;
constexpr float kLevelStepMax = 1.3f;   // highest read step before a grain moves to the next level
constexpr int kWavePoints = 32;
// Every file is read up to 60 s, and never past 2.88 M frames (60 s at 48 kHz, 30 s at 96 kHz):
// a built texture then holds at most 2.88 M x 2 bytes x 1.75 (three levels) = 10.1 MB.
constexpr double kMaxSeconds = 60.0;
constexpr size_t kMaxFrames = 2880000;
constexpr double kFileRms = 0.1;        // -20 dBFS, the factory textures' plain RMS give or take 6 dB

// Choice labels, in Texture order: organic, foley, noise, machine, tonal. The file names are
// these in lower case (Content/Textures/<name>.wav).
inline const char* const* factoryNames()
{
    static const char* const names[kNumFactory] = {
        "Rain", "Drips", "Stream", "Wind", "Fire",
        "Paper", "Sand", "Gravel", "Glass",
        "Vinyl", "Tape", "Radio", "Crackle",
        "Hum", "Motor", "Clock", "Data",
        "Drone", "Shimmer", "Bowl"};
    return names;
}

struct Texture
{
    struct Level
    {
        std::vector<int16_t> store;   // [guard][length samples][3 guards]
        int length = 0;
        const int16_t* data() const { return store.data() + 1; }
    };

    Level level[kNumLevels];
    double rate = 44100.0;          // sample rate of level 0
    float scale = 1.0f / 32768.0f;  // int16 -> float, including the level trim
    float peaks[kWavePoints] = {};  // 0..1, the loudest sample of each 1/32 of level 0

    bool loaded() const { return level[0].length > 0; }
};

struct TextureBank
{
    static constexpr int kFallback = kNumFactory;   // slot[kFallback] holds the generated noise
    Texture slot[kNumFactory + 1];
    int plays[kNumFactory] = {0};   // which slot actually plays: a missing factory file plays the fallback

    // Out of range (the File index with no file loaded) plays what Rain plays.
    const Texture& get(int index) const { return slot[plays[index >= 0 && index < kNumFactory ? index : 0]]; }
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

inline void storeLevel(const std::vector<float>& x, float toInt, Texture::Level& out)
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

// Float mono -> a finished Texture. Returns false if the audio is too short or silent.
// `factory`: a factory texture, already a seamless loop and levelled by its script, keeps its
// length and level; anything else gets the loop crossfade and is levelled by its RMS.
inline bool build(std::vector<float> x, double rate, Texture& out, bool factory, const std::atomic<bool>* stop = nullptr)
{
    if (x.size() < 256 || rate < 8000.0) return false;
    removeDc(x);
    if (!factory || (x.size() & 3) != 0) makeCircular(x, rate);
    if (stopped(stop)) return false;

    float peak = 0.0f;
    double sumSq = 0.0;
    for (float v : x) { peak = std::max(peak, std::fabs(v)); sumSq += (double)v * v; }
    if (peak < 1.0e-5f) return false;
    const double rms = std::sqrt(sumSq / (double)x.size());

    double trim = 1.0;
    if (!factory) trim = std::min({kFileRms / std::max(rms, 1.0e-9), 0.891 / peak, 15.85});   // +24 dB at most
    trim = std::max(trim, 0.063);                                                               // -24 dB at most

    const float toInt = 32000.0f / peak;
    out.scale = (float)((double)peak * trim / 32000.0);
    out.rate = rate;

    storeLevel(x, toInt, out.level[0]);
    const Texture::Level& l0 = out.level[0];
    for (int k = 0; k < kWavePoints; ++k)
    {
        const int from = (int)((int64_t)l0.length * k / kWavePoints), to = (int)((int64_t)l0.length * (k + 1) / kWavePoints);
        int m = 0;
        for (int i = from; i < to; ++i) m = std::max(m, std::abs((int)l0.data()[i]));
        out.peaks[k] = std::min(1.0f, (float)m / 32000.0f);
    }
    std::vector<float> half = halfRate(x, stop);
    if (stopped(stop)) return false;
    storeLevel(half, toInt, out.level[1]);
    storeLevel(halfRate(half, stop), toInt, out.level[2]);
    return !stopped(stop);
}

// The fallback: 6 s of soft rain-like noise (pink-ish noise through two one-pole low passes,
// with sparse soft drops), at the factory textures' level.
inline std::vector<float> fallbackNoise(double rate)
{
    const int n = (int)(6.0 * rate);
    std::vector<float> x((size_t)n, 0.0f);
    uint32_t s = 0x1234567u;
    auto rnd = [&s]() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(s >> 8) * (2.0f / 16777216.0f) - 1.0f; };
    const float a = 1.0f - std::exp(-2.0f * (float)kPi * 3000.0f / (float)rate);
    float z1 = 0.0f, z2 = 0.0f, drop = 0.0f, ph = 0.0f, f = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        z1 += a * (rnd() - z1);
        z2 += a * (z1 - z2);
        if (rnd() > 0.9993f) { drop = 0.5f + 0.5f * rnd(); f = 900.0f + 600.0f * rnd(); ph = 0.0f; }
        ph += f / (float)rate;
        drop *= 0.9985f;
        x[(size_t)i] = 0.6f * z2 + 0.25f * drop * std::sin(2.0f * (float)kPi * ph);
    }
    return x;
}

inline void loadBank(TextureBank& bank)
{
    const char* const* names = factoryNames();
    bool fallbackBuilt = false;
    for (int i = 0; i < kNumFactory; ++i)
    {
        std::string file = names[i];
        for (char& c : file) c = (char)std::tolower((unsigned char)c);
        MonoWav w;
        if (readMonoWav(mpc::contentPath("Textures/" + file + ".wav"), kMaxSeconds, kMaxFrames, w) == WavStatus::Ok &&
            build(std::move(w.samples), w.rate, bank.slot[i], true))
        {
            bank.plays[i] = i;
            continue;
        }
        mpc::log("Patina: Textures/%s.wav missing or unreadable, using the built-in noise", file.c_str());
        if (!fallbackBuilt) fallbackBuilt = build(fallbackNoise(44100.0), 44100.0, bank.slot[TextureBank::kFallback], false);
        bank.plays[i] = TextureBank::kFallback;
    }
}

} // namespace detail

// One bank per process, built by the first instance and freed with the last one.
// Constructor (UI thread) only; the mutex is never touched by the audio thread.
inline std::shared_ptr<const TextureBank> acquireTextureBank()
{
    static std::mutex mutex;
    static std::weak_ptr<const TextureBank> cache;
    std::lock_guard<std::mutex> lock(mutex);
    if (std::shared_ptr<const TextureBank> bank = cache.lock()) return bank;
    std::shared_ptr<TextureBank> bank = std::make_shared<TextureBank>();
    detail::loadBank(*bank);
    cache = bank;
    return bank;
}

} // namespace patina

#endif // PATINA_TEXTURE_BANK_H
