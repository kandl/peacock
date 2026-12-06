// Smear.h - Loom's spectral smear: a bank of frozen spectral loops of the region, rendered on
// the loader thread (never in process()), and the request the audio thread sends for one.
//
// SPDX-License-Identifier: MIT
//
// Paulstretch keeps each windowed frame's magnitudes and scatters its phases. A stretch of x100
// rendered out would be 100 times the region long (a 10 s region: 88 MB at 16 bits), so Loom
// renders what stays the same whatever the stretch: one frozen loop per frame. For each of up
// to kMaxFrames points evenly across the region, a 16384-point Hann window's magnitude spectrum
// is given random phases and transformed back: 16384 samples (372 ms) that loop seamlessly
// (an inverse FFT is periodic) and hold the spectrum of that moment with no time in it. The
// voices (Loom.cpp) play overlapping grains of these loops at random offsets, choosing the frame
// at their position, which moves through the region at 1/Stretch of real time: Stretch is a
// playback control and changes nothing here. Blur does: each frame's power spectrum is the
// average of its neighbours' within Blur x 1.5 s of source either side (Hann weights), so the
// smear's spectra run into each other and its moments wash out. A new source, region or Blur
// renders a new bank; the grains move to it as they end, so the change is a crossfade.
//
// Each frame keeps three levels like a Source: the loop, and the same spectrum's lower half and
// quarter as loops of 8192 and 4096 samples (one inverse FFT each, the same phases), so a grain
// pitched up reads a band-limited copy. int16 with a gain per frame, one guard sample before and
// three after each loop (copies across its seam) for interpolation.
//
// Threads: the audio thread writes a Request (a sequence lock of atomics, one writer) and takes
// finished banks from a Mailbox; the loader thread renders a few frames per pass (Browser.h's
// Worker) and frees the banks the audio thread discarded at the top of each pass. The audio
// thread never discards the Source its current request names, and the loader frees discarded
// Sources only at the top of a pass, before the Weaver checks the request again, so the Source
// it reads can never be freed under it.

#ifndef LOOM_SMEAR_H
#define LOOM_SMEAR_H

#include "Browser.h"
#include "Fft.h"
#include "SourceBank.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace loom {

constexpr int kSmearN = 16384;        // window and loop length (level 0)
constexpr int kSmearLevels = 3;
constexpr int kSmearMaxFrames = 96;   // 5.5 MB at most

struct SmearBank
{
    struct Level
    {
        std::vector<int16_t> store;   // frames x (length + 4)
        int length = 0;
    };
    uint32_t key = 0;                 // the source it was made from (Loom's sourceKey)
    double lo = 0.0, hi = 1.0;        // the region its frames span, fractions of the source
    float blur = 0.0f;                // the Blur it was rendered with, 0..1
    int frames = 0;
    Level level[kSmearLevels];
    std::vector<float> gain;          // per frame, int16 -> float

    const int16_t* data(int lvl, int f) const
    {
        const Level& l = level[lvl];
        return l.store.data() + (size_t)f * (size_t)(l.length + 4) + 1;
    }
    bool ready() const { return frames > 0; }
};

inline uint32_t smearHash(uint32_t a, uint32_t b)
{
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u + (a << 6) + (a >> 2));
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h ? h : 1u;
}

class Weaver : public Worker
{
public:
    Mailbox<SmearBank> banks;   // finished banks (audio thread takes; the loader frees the bin)

    // ---- audio thread -----------------------------------------------------------------------
    // Ask for a bank of `src` (identified by key) over lo..hi at blur 0..1. Only the newest
    // request is worked on.
    void request(const Source* src, uint32_t key, float lo, float hi, float blur)
    {
        const uint32_t s = serial_.load(std::memory_order_relaxed);
        serial_.store(s + 1, std::memory_order_relaxed);   // odd: being written
        std::atomic_thread_fence(std::memory_order_release);
        src_.store(src, std::memory_order_relaxed);
        key_.store(key, std::memory_order_relaxed);
        lo_.store(lo, std::memory_order_relaxed);
        hi_.store(hi, std::memory_order_relaxed);
        blur_.store(blur, std::memory_order_relaxed);
        serial_.store(s + 2, std::memory_order_release);
    }
    const Source* requested() const { return src_.load(std::memory_order_relaxed); }   // audio thread only
    float progress() const { return progress_.load(std::memory_order_relaxed); }       // 0..1 of the job running

    // ---- loader thread ----------------------------------------------------------------------
    void beginPass() override { banks.empty(); }

    bool work() override
    {
        Job req;
        if (!readRequest(req) || req.serial == doneSerial_) return false;
        if (!job_ || job_->serial != req.serial) start(req);
        if (job_->src == nullptr || !job_->src->loaded())
        {
            doneSerial_ = req.serial;
            job_.reset();
            return false;
        }
        // Two steps per frame: every frame's spectrum first (Blur averages across them), then
        // every frame's loops.
        const auto t0 = std::chrono::steady_clock::now();
        const int frames = job_->bank->frames;
        while (job_->next < 2 * frames)
        {
            const int k = job_->next++;
            if (k < frames) analyseFrame(*job_, k);
            else renderFrame(*job_, k - frames);
            progress_.store((float)job_->next / (float)(2 * frames), std::memory_order_relaxed);
            if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(8)) break;
        }
        if (job_->next < 2 * frames) return true;
        doneSerial_ = req.serial;
        banks.post(job_->bank.release());
        job_.reset();
        return false;
    }

    // Seconds to render a bank of `seconds` of region at 44.1 kHz (tests and README).
    static int framesFor(double regionSamples)
    {
        const int f = (int)std::lround(regionSamples / (kSmearN / 4.0));
        return f < 1 ? 1 : (f > kSmearMaxFrames ? kSmearMaxFrames : f);
    }

private:
    struct Job
    {
        uint32_t serial = 0, key = 0;
        const Source* src = nullptr;
        float lo = 0.0f, hi = 1.0f, blur = 0.0f;
        std::unique_ptr<SmearBank> bank;
        std::vector<float> power;     // frames x (kSmearN / 2 + 1): each frame's power spectrum
        std::vector<float> inPower;   // frames: the source's mean power under each window
        int next = 0;
    };

    bool readRequest(Job& out) const
    {
        for (int tries = 0; tries < 4; ++tries)
        {
            const uint32_t s1 = serial_.load(std::memory_order_acquire);
            if (s1 & 1u) continue;
            out.src = src_.load(std::memory_order_relaxed);
            out.key = key_.load(std::memory_order_relaxed);
            out.lo = lo_.load(std::memory_order_relaxed);
            out.hi = hi_.load(std::memory_order_relaxed);
            out.blur = blur_.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (serial_.load(std::memory_order_relaxed) == s1)
            {
                out.serial = s1;
                return s1 != 0;
            }
        }
        return false;
    }

    void start(const Job& req)
    {
        job_.reset(new Job());
        job_->serial = req.serial;
        job_->key = req.key;
        job_->src = req.src;
        job_->lo = req.lo;
        job_->hi = req.hi;
        job_->blur = req.blur;
        job_->next = 0;
        progress_.store(0.0f, std::memory_order_relaxed);
        if (req.src == nullptr || !req.src->loaded()) return;
        SmearBank* b = new SmearBank();
        job_->bank.reset(b);
        b->key = req.key;
        b->lo = req.lo;
        b->hi = req.hi;
        b->blur = req.blur;
        const int len = req.src->level[0].length;
        b->frames = framesFor((double)(req.hi - req.lo) * len);
        job_->power.assign((size_t)b->frames * (size_t)(kSmearN / 2 + 1), 0.0f);
        job_->inPower.assign((size_t)b->frames, 0.0f);
        for (int l = 0; l < kSmearLevels; ++l)
        {
            b->level[l].length = kSmearN >> l;
            b->level[l].store.assign((size_t)b->frames * (size_t)(b->level[l].length + 4), 0);
        }
        b->gain.assign((size_t)b->frames, 0.0f);
        if (!fft_)
        {
            fft_.reset(new RealFft(kSmearN));
            fft2_.reset(new RealFft(kSmearN / 2));
            fft4_.reset(new RealFft(kSmearN / 4));
            win_.resize(kSmearN);
            for (int i = 0; i < kSmearN; ++i) win_[(size_t)i] = 0.5f - 0.5f * (float)std::cos(2.0 * 3.14159265358979323846 * (i + 0.5) / kSmearN);
            frame_.resize(kSmearN);
            acc_.resize(kSmearN / 2 + 1);
            re_.resize(kSmearN / 2 + 1);
            im_.resize(kSmearN / 2 + 1);
            for (std::vector<float>& o : out_) o.resize(kSmearN);
        }
    }

    // Step 1 for frame f: the power spectrum of the window round its centre.
    void analyseFrame(Job& job, int f)
    {
        SmearBank& b = *job.bank;
        const Source& src = *job.src;
        const Source::Level& l0 = src.level[0];
        const int len = l0.length;
        const double span = (double)(job.hi - job.lo) * len;
        const double centre = (double)job.lo * len + (f + 0.5) * span / b.frames;
        const int start = (int)std::floor(centre) - kSmearN / 2;
        const int16_t* d = l0.data();
        double inSq = 0.0, winSq = 0.0;
        for (int i = 0; i < kSmearN; ++i)
        {
            int j = (start + i) % len;
            if (j < 0) j += len;
            const float x = (float)d[j] * src.scale * win_[(size_t)i];
            frame_[(size_t)i] = x;
            inSq += (double)x * x;
            winSq += (double)win_[(size_t)i] * win_[(size_t)i];
        }
        fft_->forward(frame_.data(), re_.data(), im_.data());
        float* pw = job.power.data() + (size_t)f * (size_t)(kSmearN / 2 + 1);
        for (int k = 0; k <= kSmearN / 2; ++k) pw[k] = re_[(size_t)k] * re_[(size_t)k] + im_[(size_t)k] * im_[(size_t)k];
        job.inPower[(size_t)f] = (float)(inSq / std::fmax(winSq, 1.0e-9));
    }

    // Step 2 for frame f: its power averaged with its neighbours' (Blur), fresh phases, three loops.
    void renderFrame(Job& job, int f)
    {
        SmearBank& b = *job.bank;
        const Source& src = *job.src;
        const double spacing = (double)(job.hi - job.lo) * src.level[0].length / b.frames;   // source samples per frame
        const int reach = (int)std::floor(job.blur * 1.5 * src.rate / std::fmax(spacing, 1.0));
        const int bins = kSmearN / 2;
        const int j0 = std::max(0, f - reach), j1 = std::min(b.frames - 1, f + reach);
        float wsum = 0.0f;
        double inPow = 0.0;
        std::fill(acc_.begin(), acc_.end(), 0.0f);
        for (int j = j0; j <= j1; ++j)
        {
            const float w = reach > 0 ? 0.5f + 0.5f * (float)std::cos(3.14159265358979 * (j - f) / (reach + 1.0)) : 1.0f;
            const float* pw = job.power.data() + (size_t)j * (size_t)(bins + 1);
            for (int k = 1; k < bins; ++k) acc_[(size_t)k] += w * pw[k];
            inPow += w * job.inPower[(size_t)j];
            wsum += w;
        }
        const float inv = 1.0f / wsum;
        uint32_t rng = smearHash(job.key ^ (uint32_t)(job.lo * 1.0e6f), smearHash((uint32_t)f, (uint32_t)(job.hi * 1.0e6f)));
        auto rand01 = [&rng]() {
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            return (float)(rng >> 8) * (1.0f / 16777216.0f);
        };
        re_[0] = im_[0] = 0.0f;
        for (int k = 1; k < bins; ++k)
        {
            const float mag = std::sqrt(acc_[(size_t)k] * inv);
            const float ph = 6.28318530718f * rand01();
            re_[(size_t)k] = mag * std::cos(ph);
            im_[(size_t)k] = mag * std::sin(ph);
        }
        re_[(size_t)bins] = im_[(size_t)bins] = 0.0f;
        fft_->inverse(re_.data(), im_.data(), out_[0].data());
        // Levels 1 and 2: the lower half and quarter of the same bins (Nyquist zeroed), so
        // level k is level 0 band-limited and decimated by 2^k: x 1/2^k (see the header).
        const float keep1 = re_[(size_t)bins / 2], keep1i = im_[(size_t)bins / 2];
        re_[(size_t)bins / 2] = im_[(size_t)bins / 2] = 0.0f;
        fft2_->inverse(re_.data(), im_.data(), out_[1].data());
        re_[(size_t)bins / 2] = keep1; im_[(size_t)bins / 2] = keep1i;
        re_[(size_t)bins / 4] = im_[(size_t)bins / 4] = 0.0f;
        fft4_->inverse(re_.data(), im_.data(), out_[2].data());

        // The loop's RMS is the window's RMS of the source there (the window's own power divided out).
        double outSq = 0.0;
        for (int i = 0; i < kSmearN; ++i) outSq += (double)out_[0][(size_t)i] * out_[0][(size_t)i];
        const double rmsIn = std::sqrt(inPow / wsum);
        const double rmsOut = std::sqrt(outSq / kSmearN);
        float g[kSmearLevels] = {1.0f, 0.5f, 0.25f};
        const float norm = rmsOut > 1.0e-12 ? (float)(rmsIn / rmsOut) : 0.0f;
        float peak = 0.0f;
        for (int l = 0; l < kSmearLevels; ++l)
        {
            g[l] *= norm;
            for (int i = 0; i < (kSmearN >> l); ++i) peak = std::fmax(peak, std::fabs(out_[l][(size_t)i] * g[l]));
        }
        b.gain[(size_t)f] = peak > 0.0f ? peak / 32000.0f : 0.0f;
        const float toInt = peak > 0.0f ? 32000.0f / peak : 0.0f;
        for (int l = 0; l < kSmearLevels; ++l)
        {
            const int n = kSmearN >> l;
            int16_t* s = b.level[l].store.data() + (size_t)f * (size_t)(n + 4);
            for (int i = 0; i < n; ++i)
            {
                const float v = std::round(out_[l][(size_t)i] * g[l] * toInt);
                s[i + 1] = (int16_t)(v > 32767.0f ? 32767.0f : (v < -32768.0f ? -32768.0f : v));
            }
            s[0] = s[n];
            s[n + 1] = s[1];
            s[n + 2] = s[2];
            s[n + 3] = s[3];
        }
    }

    // Request, written by the audio thread (sequence lock).
    std::atomic<uint32_t> serial_{0};
    std::atomic<const Source*> src_{nullptr};
    std::atomic<uint32_t> key_{0};
    std::atomic<float> lo_{0.0f}, hi_{1.0f}, blur_{0.0f};
    std::atomic<float> progress_{1.0f};

    // Loader thread.
    uint32_t doneSerial_ = 0;
    std::unique_ptr<Job> job_;
    std::unique_ptr<RealFft> fft_, fft2_, fft4_;
    std::vector<float> win_, frame_, re_, im_, acc_;
    std::vector<float> out_[kSmearLevels];
};

} // namespace loom

#endif // LOOM_SMEAR_H
