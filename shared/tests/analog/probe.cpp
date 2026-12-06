// probe.cpp - renders and times shared/peacock/analog.h for run.py. Links only the header.
//
// SPDX-License-Identifier: MIT
//
//   probe <outdir>
//
// Writes raw float32 renders (aliasing, sync, impulse responses, self-oscillation) into
// <outdir> for run.py to analyse, and the measurements it can make itself (levels, stability,
// lanes, CPU) into <outdir>/results.txt as "section key value..." lines.

#include "../../peacock/analog.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace peacock::analog;

namespace {

const float kSr = 44100.0f;
std::string gDir;
std::FILE* gOut = nullptr;

void writeRaw(const std::string& name, const std::vector<float>& v)
{
    std::FILE* f = std::fopen((gDir + "/" + name).c_str(), "wb");
    std::fwrite(v.data(), sizeof(float), v.size(), f);
    std::fclose(f);
}

uint32_t gRng = 12345;
float urand()   // 0..1
{
    gRng ^= gRng << 13; gRng ^= gRng >> 17; gRng ^= gRng << 5;
    return (float)(gRng >> 8) * (1.0f / 16777216.0f);
}

Mix<float> mixOf(int wave)
{
    Mix<float> m;
    if (wave == 0) m.saw = 1.0f;
    else if (wave == 1 || wave == 2) m.pulse = 1.0f;
    else m.tri = 1.0f;
    return m;
}
const char* kWaveNames[] = {"saw", "square", "pulse25", "tri"};
const float kWavePw[] = {0.5f, 0.5f, 0.25f, 0.5f};

// ------------------------------------------------------------------------- oscillator renders

void aliasRenders()
{
    const float freqs[] = {220.0f, 1000.0f, 2500.0f, 4500.0f};
    const int n = 1 << 17;
    for (int w = 0; w < 4; ++w)
        for (float hz : freqs)
        {
            Osc<float> o;
            o.reset();
            const Mix<float> m = mixOf(w);
            std::vector<float> y(n), naive(n);
            double p = 0.0;
            const double inc = hz / kSr;
            for (int i = -4096; i < n; ++i)
            {
                const float v = o.next(hz / kSr, kWavePw[w], m);
                p += inc;
                p -= std::floor(p);
                const float nv = w == 0 ? (float)(2.0 * p - 1.0)
                               : w == 3 ? (float)(1.0 - 4.0 * std::fabs(p - 0.5))
                               : (float)((p < kWavePw[w] ? 1.0 : -1.0) + 1.0 - 2.0 * kWavePw[w]);
                if (i >= 0) { y[(size_t)i] = v; naive[(size_t)i] = nv; }
            }
            char name[64];
            std::snprintf(name, sizeof name, "alias_%s_%d.f32", kWaveNames[w], (int)hz);
            writeRaw(name, y);
            std::snprintf(name, sizeof name, "naive_%s_%d.f32", kWaveNames[w], (int)hz);
            writeRaw(name, naive);
        }
}

// A saw hard-synced to a master at masterHz, slave at ratio x master; and the same with the
// reset at its exact fractional position but no correction.
void syncRenders()
{
    const int n = 1 << 16;
    for (float masterHz : {220.0f, 880.0f})
        for (int r = 0; r <= 28; ++r)
        {
            const float ratio = 1.0f + 0.25f * (float)r;
            Osc<float> master, slave;
            master.reset();
            slave.reset();
            Mix<float> silent, saw;
            saw.saw = 1.0f;
            std::vector<float> y(n), naive(n);
            const double mi = masterHz / kSr, si = mi * ratio;
            double mp = 0.0, sp = 0.0;
            for (int i = -4096; i < n; ++i)
            {
                master.next(masterHz / kSr, 0.5f, silent);
                const float v = slave.next(masterHz * ratio / kSr, 0.5f, saw, master);
                mp += mi;
                sp += si;
                if (mp >= 1.0) { mp -= 1.0; sp = mp / mi * si; }
                sp -= std::floor(sp);
                if (i >= 0) { y[(size_t)i] = v; naive[(size_t)i] = (float)(2.0 * sp - 1.0); }
            }
            char name[64];
            std::snprintf(name, sizeof name, "sync_%d_%.2f.f32", (int)masterHz, ratio);
            writeRaw(name, y);
            std::snprintf(name, sizeof name, "syncnaive_%d_%.2f.f32", (int)masterHz, ratio);
            writeRaw(name, naive);
        }
}

// ------------------------------------------------------------------------- filter renders

enum Model { kLadder24, kLadder12, kSvfLp, kScream, kHpf, kNumModels };
const char* kModelNames[] = {"ladder24", "ladder12", "svflp", "scream", "hpf"};

struct AnyFilter
{
    Ladder<float> ladder;
    Svf<float> svf;
    Scream<float> scream;
    HighPass<float> hpf;
    int model = 0;

    void init(int m, float sr)
    {
        model = m;
        ladder.prepare(sr); ladder.reset();
        svf.prepare(sr); svf.reset();
        scream.prepare(sr); scream.reset();
        hpf.prepare(sr); hpf.reset();
    }
    float process(float x, float fc, float res, float drive)
    {
        switch (model)
        {
            case kLadder24: return ladder.process(x, fc, res, drive).lp24;
            case kLadder12: return ladder.process(x, fc, res, drive).lp12;
            case kSvfLp: return svf.process(x, fc, res, drive).lp;
            case kScream: return scream.process(x, fc, res, drive).lp;
            default: hpf.setCutoff(fc); return hpf.process(x);
        }
    }
};

// Impulse responses at resonance 0 (an impulse of 1e-3 minus a silent run, so the ladder's
// noise-floor offset cancels and every filter stays linear).
void cutoffRenders()
{
    const float cutoffs[] = {50, 100, 200, 500, 1000, 2000, 5000, 8000, 12000};
    const int n = 1 << 16;
    for (int m = 0; m < kNumModels; ++m)
        for (float fc : cutoffs)
        {
            AnyFilter a, b;
            a.init(m, kSr);
            b.init(m, kSr);
            std::vector<float> ir(n);
            for (int i = 0; i < n; ++i)
                ir[(size_t)i] = (a.process(i == 0 ? 1e-3f : 0.0f, fc, 0.0f, 0.0f) - b.process(0.0f, fc, 0.0f, 0.0f)) * 1000.0f;
            char name[64];
            std::snprintf(name, sizeof name, "ir_%s_%d.f32", kModelNames[m], (int)fc);
            writeRaw(name, ir);
        }
}

// The Ladder at resonance 1 with no input, C1..C7, at three drives: 4 s each.
void selfOscRenders()
{
    const int n = (int)(4.0f * kSr);
    for (int note = 24; note <= 96; note += 12)
        for (float drive : {0.0f, 0.5f, 1.0f})
        {
            const float fc = 440.0f * std::pow(2.0f, (note - 69) / 12.0f);
            Ladder<float> l;
            l.prepare(kSr);
            l.reset();
            std::vector<float> y(n);
            for (int i = 0; i < n; ++i) y[(size_t)i] = l.process(0.0f, fc, 1.0f, drive).lp24;
            char name[64];
            std::snprintf(name, sizeof name, "selfosc_%d_%.1f.f32", note, drive);
            writeRaw(name, y);
        }
}

// ------------------------------------------------------------------------- levels

// Amplitude of the component at hz (lock-in over whole cycles).
float toneAmp(const std::vector<float>& y, float hz)
{
    double s = 0.0, c = 0.0;
    for (size_t i = 0; i < y.size(); ++i)
    {
        const double ph = 2.0 * M_PI * hz * (double)i / kSr;
        s += y[i] * std::sin(ph);
        c += y[i] * std::cos(ph);
    }
    return (float)(2.0 * std::sqrt(s * s + c * c) / (double)y.size());
}

float rmsOf(const std::vector<float>& y)
{
    double s = 0.0;
    for (float v : y) s += (double)v * v;
    return (float)std::sqrt(s / (double)y.size());
}

void levels()
{
    struct Case { int model; float res, comp; const char* name; };
    const Case cases[] = {
        {kLadder24, 0.0f, 0.0f, "ladder24 res0"}, {kLadder24, 1.0f, 0.0f, "ladder24 res1"},
        {kLadder24, 1.0f, 1.0f, "ladder24 res1 comp1"}, {kLadder24, 0.5f, 0.0f, "ladder24 res0.5"},
        {kLadder24, 0.5f, 1.0f, "ladder24 res0.5 comp1"},
        {kSvfLp, 0.0f, 0.0f, "svflp res0"}, {kSvfLp, 1.0f, 0.0f, "svflp res1"},
        {kScream, 0.0f, 0.0f, "scream res0"}, {kScream, 1.0f, 0.0f, "scream res1"},
    };
    const int n = (int)(2.0f * kSr), skip = (int)(0.5f * kSr);
    for (const Case& c : cases)
    {
        // A 100 Hz sine at 0.25 through a 2 kHz cutoff: the passband gain.
        AnyFilter f;
        f.init(c.model, kSr);
        f.ladder.setCompensation(c.comp);
        std::vector<float> y;
        for (int i = 0; i < n; ++i)
        {
            const float v = f.process(0.25f * std::sin(2.0f * (float)M_PI * 100.0f * (float)i / kSr), 2000.0f, c.res, 0.0f);
            if (i >= skip) y.push_back(v);
        }
        const float pass = 20.0f * std::log10(toneAmp(y, 100.0f) / 0.25f);
        // A 110 Hz saw at 0.5 through a 1 kHz cutoff: the output level and peak.
        f.init(c.model, kSr);
        f.ladder.setCompensation(c.comp);
        Osc<float> o;
        o.reset();
        Mix<float> m;
        m.saw = 0.5f;
        y.clear();
        float peak = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const float v = f.process(o.next(110.0f / kSr, 0.5f, m), 1000.0f, c.res, 0.0f);
            if (i >= skip) { y.push_back(v); peak = std::max(peak, std::fabs(v)); }
        }
        std::fprintf(gOut, "level %s|%.2f|%.2f|%.2f\n", c.name, pass, 20.0f * std::log10(rmsOf(y)), 20.0f * std::log10(peak));
    }
}

// ------------------------------------------------------------------------- stability

// 60 s of white noise plus a full-scale square per lane through each model, cutoff, resonance,
// drive (and the ladder's compensation, Svf's morph) re-rolled every 32 samples, the cutoff
// also swept at audio rate by up to 3 octaves.
void stability()
{
    const int n = (int)(60.0f * kSr), block = 32, win = (int)kSr;
    for (int model = 0; model < kNumModels; ++model)
    {
        Ladder<f8> ladder; ladder.prepare(kSr); ladder.reset();
        Svf<f8> svf; svf.prepare(kSr); svf.reset();
        Scream<f8> scream; scream.prepare(kSr); scream.reset();
        HighPass<f8> hpf; hpf.prepare(kSr); hpf.reset();
        f8 fc{}, res{}, drive{}, morph{}, fmHz{}, fmDepth{}, fmPh{}, sqHz{}, sqPh{};
        for (int l = 0; l < 8; ++l) sqHz[l] = 40.0f + 300.0f * urand();
        bool finite = true;
        float peak = 0.0f, worstDc = 0.0f, lastDc = 0.0f;
        f8 sum{};
        for (int i = 0; i < n; ++i)
        {
            if (i % block == 0)
            {
                for (int l = 0; l < 8; ++l)
                {
                    fc[l] = 20.0f * std::pow(1000.0f, urand());
                    res[l] = urand();
                    drive[l] = urand();
                    morph[l] = urand();
                    fmHz[l] = 50.0f * std::pow(60.0f, urand());
                    fmDepth[l] = 3.0f * urand();
                }
                ladder.setCompensation(drive);
                hpf.setCutoff(fc);
            }
            f8 x;
            for (int l = 0; l < 8; ++l) x[l] = 2.0f * urand() - 1.0f;
            sqPh += sqHz * (1.0f / kSr);
            sqPh = sqPh >= 1.0f ? sqPh - 1.0f : sqPh;
            x += sqPh < 0.5f ? splat<f8>(1.0f) : splat<f8>(-1.0f);
            fmPh += fmHz * (1.0f / kSr);
            fmPh = fmPh >= 1.0f ? fmPh - 1.0f : fmPh;
            const f8 cut = fc * fastExp2(fmDepth * sinTurns(fmPh));
            f8 y;
            switch (model)
            {
                case kLadder24: y = ladder.process(x, cut, res, drive).lp24; break;
                case kLadder12: y = ladder.process(x, cut, res, drive).hp; break;
                case kSvfLp: y = svf.process(x, cut, res, drive).morph(morph); break;
                case kScream: y = scream.process(x, cut, res, drive).lp; break;
                default: y = hpf.process(x); break;
            }
            for (int l = 0; l < 8; ++l)
            {
                if (!std::isfinite(y[l])) finite = false;
                peak = std::max(peak, std::fabs(y[l]));
            }
            sum += y;
            if ((i + 1) % win == 0)
            {
                for (int l = 0; l < 8; ++l) worstDc = std::max(worstDc, std::fabs(sum[l]) / (float)win);
                lastDc = 0.0f;
                for (int l = 0; l < 8; ++l) lastDc = std::max(lastDc, std::fabs(sum[l]) / (float)win);
                sum = f8{};
            }
        }
        const char* name = model == kLadder12 ? "ladderhp" : (model == kSvfLp ? "svfmorph" : kModelNames[model]);
        std::fprintf(gOut, "stability %s|%s|%.3f|%.4f|%.4f\n", name, finite ? "yes" : "NO", peak, worstDc, lastDc);
    }
}

// ------------------------------------------------------------------------- lanes

// The 8-lane path against 8 scalar runs fed the same per-lane inputs.
void lanes()
{
    const int n = (int)kSr;
    Osc<f8> m8, s8; m8.reset(); s8.reset();
    Ladder<f8> l8; l8.prepare(kSr); l8.reset();
    Svf<f8> e8; e8.prepare(kSr); e8.reset();
    Scream<f8> k8; k8.prepare(kSr); k8.reset();
    HighPass<f8> h8; h8.prepare(kSr); h8.reset();
    Oversampler2x<f8> o8; o8.reset();
    Drift<f8> d8; d8.setRate(0.4f, kSr / 16.0f);
    Env<f8> v8; v8.set(30.0f, 300.0f, 0.4f, 500.0f, kSr);
    Osc<float> m1[8], s1[8];
    Ladder<float> l1[8]; Svf<float> e1[8]; Scream<float> k1[8]; HighPass<float> h1[8];
    Oversampler2x<float> o1[8]; Drift<float> d1[8]; Env<float> v1[8];
    float baseHz[8], fcBase[8], res[8], drive[8], comp[8];
    for (int l = 0; l < 8; ++l)
    {
        m1[l].reset(); s1[l].reset();
        l1[l].prepare(kSr); l1[l].reset(); e1[l].prepare(kSr); e1[l].reset();
        k1[l].prepare(kSr); k1[l].reset(); h1[l].prepare(kSr); h1[l].reset(); o1[l].reset();
        d8.seed(l, 100u + (uint32_t)l); d1[l].seed(0, 100u + (uint32_t)l); d1[l].setRate(0.4f, kSr / 16.0f);
        v1[l].set(30.0f, 300.0f, 0.4f, 500.0f, kSr);
        baseHz[l] = 60.0f * std::pow(2.0f, 6.0f * urand());
        fcBase[l] = 100.0f * std::pow(2.0f, 7.0f * urand());
        res[l] = urand(); drive[l] = urand(); comp[l] = urand();
        m8.setPhase(l, 0.1f * (float)l); m1[l].setPhase(0, 0.1f * (float)l);
    }
    f8 comp8;
    for (int l = 0; l < 8; ++l) comp8[l] = comp[l];
    l8.setCompensation(comp8);
    for (int l = 0; l < 8; ++l) l1[l].setCompensation(comp[l]);
    Mix<f8> mm8, ms8;
    Mix<float> mm1, ms1;
    mm1.saw = 0.7f; mm1.pulse = 0.4f; mm1.sub = 0.3f;
    ms1.saw = 0.6f; ms1.pulse = 0.3f; ms1.tri = 0.5f; ms1.sine = 0.4f; ms1.sub = 0.2f;
    mm8.saw = splat<f8>(mm1.saw); mm8.pulse = splat<f8>(mm1.pulse); mm8.sub = splat<f8>(mm1.sub);
    ms8.saw = splat<f8>(ms1.saw); ms8.pulse = splat<f8>(ms1.pulse); ms8.tri = splat<f8>(ms1.tri);
    ms8.sine = splat<f8>(ms1.sine); ms8.sub = splat<f8>(ms1.sub);
    float worst[8] = {};
    const char* names[8] = {"osc+sync", "ladder", "svf", "scream", "highpass", "oversampler", "drift", "env"};
    f8 drift8{};
    float drift1[8] = {};
    for (int i = 0; i < n; ++i)
    {
        f8 inc, inc2, pw, fc, rs, dr;
        for (int l = 0; l < 8; ++l)
        {
            const float t = (float)i / kSr;
            inc[l] = baseHz[l] * (1.0f + 0.3f * std::sin(6.0f * t + (float)l)) / kSr;
            inc2[l] = inc[l] * (1.5f + 2.5f * (0.5f + 0.5f * std::sin(0.7f * t * (float)(l + 1))));
            pw[l] = 0.5f + 0.4f * std::sin(3.0f * t + (float)l);
            fc[l] = fcBase[l] * (1.0f + 0.9f * std::sin(400.0f * t + (float)l));
            rs[l] = res[l]; dr[l] = drive[l];
        }
        if (i % 16 == 0)
        {
            drift8 = d8.next();
            for (int l = 0; l < 8; ++l) drift1[l] = d1[l].next();
        }
        if (i % 9000 == 0)
            for (int l = 0; l < 8; ++l)
            {
                const bool on = ((i / 9000 + l) % 3) != 0;
                v8.gate(l, on); v1[l].gate(0, on);
            }
        const f8 a8 = m8.next(inc, pw, mm8);
        const f8 b8 = s8.next(inc2, pw, ms8, m8);
        const f8 x8 = a8 + b8;
        const f8 lo8 = l8.process(x8, fc, rs, dr).lp24, se8 = e8.process(x8, fc, rs, dr).morph(rs);
        const f8 sc8 = k8.process(x8, fc, rs, dr).lp;
        h8.setCutoff(fc);
        const f8 hp8 = h8.process(x8);
        f8 u8a, u8b;
        o8.up(x8, u8a, u8b);
        const f8 os8 = o8.down(u8a, u8b);
        const f8 env8 = v8.next();
        for (int l = 0; l < 8; ++l)
        {
            const float a1 = m1[l].next(inc[l], pw[l], mm1);
            const float b1 = s1[l].next(inc2[l], pw[l], ms1, m1[l]);
            const float x1 = a1 + b1;
            const float vals[8] = {
                b1 - b8[l] + (a1 - a8[l]),
                l1[l].process(x1, fc[l], rs[l], dr[l]).lp24 - lo8[l],
                e1[l].process(x1, fc[l], rs[l], dr[l]).morph(rs[l]) - se8[l],
                k1[l].process(x1, fc[l], rs[l], dr[l]).lp - sc8[l],
                (h1[l].setCutoff(fc[l]), h1[l].process(x1)) - hp8[l],
                0.0f, drift1[l] - drift8[l], v1[l].next() - env8[l]};
            float ua, ub;
            o1[l].up(x1, ua, ub);
            const float osd = o1[l].down(ua, ub) - os8[l];
            for (int k = 0; k < 8; ++k) worst[k] = std::max(worst[k], std::fabs(k == 5 ? osd : vals[k]));
        }
    }
    for (int k = 0; k < 8; ++k) std::fprintf(gOut, "lanes %s|%.3g\n", names[k], worst[k]);
}

// ------------------------------------------------------------------------- CPU

volatile float gSink;

template <class F>
double nsPerSample(F body, int samples)
{
    double best = 1e30;
    for (int run = 0; run < 7; ++run)
    {
        const auto t0 = std::chrono::steady_clock::now();
        body(samples);
        const auto t1 = std::chrono::steady_clock::now();
        best = std::min(best, std::chrono::duration<double, std::nano>(t1 - t0).count() / samples);
    }
    return best;
}

// Eight voices of a chord (C3 E3 G3 B3 C4 E4 G4 B4), two oscillators each (saw + pulse, the
// second 7 cents up), the cutoff moving every sample.
template <int kModel, bool kSync>
double mirageVoices()
{
    Osc<f8> a, b;
    a.reset(); b.reset();
    Ladder<f8> lad; lad.prepare(kSr); lad.reset(); lad.setCompensation(splat<f8>(0.3f));
    Svf<f8> svf; svf.prepare(kSr); svf.reset();
    Scream<f8> scr; scr.prepare(kSr); scr.reset();
    const int notes[8] = {48, 52, 55, 59, 60, 64, 67, 71};
    f8 inc, inc2;
    for (int l = 0; l < 8; ++l)
    {
        inc[l] = 440.0f * std::pow(2.0f, (notes[l] - 69) / 12.0f) / kSr;
        inc2[l] = inc[l] * (kSync ? 2.37f : 1.00405f);
        a.setPhase(l, 0.13f * (float)l);
        b.setPhase(l, 0.29f * (float)l);
    }
    Mix<f8> m;
    m.saw = splat<f8>(0.5f);
    m.pulse = splat<f8>(0.3f);
    const f8 pw = splat<f8>(0.4f), res = splat<f8>(0.5f), drive = splat<f8>(0.2f);
    return nsPerSample([&](int n) {
        f8 acc{}, cut = splat<f8>(1500.0f);
        const f8 step = splat<f8>(1.00001f);
        for (int i = 0; i < n; ++i)
        {
            cut = cut * step;
            cut = cut > 6000.0f ? splat<f8>(1500.0f) : cut;
            const f8 x = kSync ? a.next(inc, pw, m) + b.next(inc2, pw, m, a) : a.next(inc, pw, m) + b.next(inc2, pw, m);
            if (kModel == 0) acc += lad.process(x, cut, res, drive).lp24;
            else if (kModel == 1) acc += svf.process(x, cut, res, drive).lp;
            else acc += scr.process(x, cut, res, drive).lp;
        }
        gSink = acc[0] + acc[7];
    }, 1 << 18);
}

// Ember's voice: three oscillators and the Ladder at 88.2 kHz, then down to 44.1 kHz.
double emberVoice()
{
    const float sr2 = 2.0f * kSr;
    Osc<float> o1, o2, o3;
    o1.reset(); o2.reset(); o3.reset();
    Ladder<float> lad; lad.prepare(sr2); lad.reset(); lad.setCompensation(0.3f);
    Oversampler2x<float> os; os.reset();
    Mix<float> m;
    m.saw = 0.4f; m.pulse = 0.3f;
    const float i1 = 110.0f / sr2, i2 = 110.0f * 1.0041f / sr2, i3 = 55.0f * 0.998f / sr2;
    return nsPerSample([&](int n) {
        float acc = 0.0f, cut = 800.0f;
        for (int i = 0; i < n; ++i)
        {
            float y[2];
            for (float& v : y)
            {
                cut = cut * 1.00001f;
                cut = cut > 5000.0f ? 800.0f : cut;
                const float x = o1.next(i1, 0.5f, m) + o2.next(i2, 0.4f, m) + o3.next(i3, 0.5f, m);
                v = lad.process(x, cut, 0.6f, 0.3f).lp24;
            }
            acc += os.down(y[0], y[1]);
        }
        gSink = acc;
    }, 1 << 18);
}

// One component alone, for the cost table.
template <class T, class F>
double alone(F body)
{
    return nsPerSample([&](int n) {
        T acc{};
        for (int i = 0; i < n; ++i) acc += body(i);
        gSink = getLane(acc, 0);
    }, 1 << 18);
}

template <class T>
void componentCosts(const char* lanesName)
{
    Osc<T> a, b;
    a.reset(); b.reset();
    Mix<T> sp, all;
    sp.saw = splat<T>(0.5f); sp.pulse = splat<T>(0.3f);
    all = sp; all.tri = splat<T>(0.2f); all.sine = splat<T>(0.2f); all.sub = splat<T>(0.3f);
    T inc{};
    const T pw = splat<T>(0.4f), fc = splat<T>(1200.0f), res = splat<T>(0.5f), dr = splat<T>(0.2f);
    for (int l = 0; l < Lanes<T>::N; ++l) setLane(inc, l, (130.0f + 40.0f * (float)l) / kSr);
    Ladder<T> lad; lad.prepare(kSr); lad.reset();
    Svf<T> svf; svf.prepare(kSr); svf.reset();
    Scream<T> scr; scr.prepare(kSr); scr.reset();
    HighPass<T> hp; hp.prepare(kSr); hp.reset(); hp.setCutoff(splat<T>(120.0f));
    Oversampler2x<T> os; os.reset();
    Drift<T> dr8; dr8.setRate(0.3f, kSr);
    Env<T> env; env.set(5.0f, 200.0f, 0.5f, 300.0f, kSr);
    for (int l = 0; l < Lanes<T>::N; ++l) { env.gate(l, true); dr8.seed(l, (uint32_t)l); }
    T x = splat<T>(0.1f);
    std::fprintf(gOut, "cost %s|osc saw+pulse|%.2f\n", lanesName, alone<T>([&](int) { return a.next(inc, pw, sp); }));
    std::fprintf(gOut, "cost %s|osc pair: master saw + pulse, slave all waves synced|%.2f\n", lanesName, alone<T>([&](int) { a.next(inc, pw, sp); return b.next(inc * 2.37f, pw, all, a); }));
    std::fprintf(gOut, "cost %s|ladder|%.2f\n", lanesName, alone<T>([&](int) { x = lad.process(-x * 0.5f + 0.1f, fc, res, dr).lp24; return x; }));
    std::fprintf(gOut, "cost %s|svf|%.2f\n", lanesName, alone<T>([&](int) { x = svf.process(-x * 0.5f + 0.1f, fc, res, dr).lp; return x; }));
    std::fprintf(gOut, "cost %s|scream|%.2f\n", lanesName, alone<T>([&](int) { x = scr.process(-x * 0.5f + 0.1f, fc, res, dr).lp; return x; }));
    std::fprintf(gOut, "cost %s|highpass|%.2f\n", lanesName, alone<T>([&](int) { x = hp.process(-x * 0.5f + 0.1f); return x; }));
    std::fprintf(gOut, "cost %s|oversampler down|%.2f\n", lanesName, alone<T>([&](int) { x = os.down(-x * 0.5f + 0.1f, x); return x; }));
    std::fprintf(gOut, "cost %s|drift (per call)|%.2f\n", lanesName, alone<T>([&](int) { return dr8.next(); }));
    std::fprintf(gOut, "cost %s|env|%.2f\n", lanesName, alone<T>([&](int) { return env.next(); }));
}

void cpu()
{
    std::fprintf(gOut, "cpu a: 8 voices, 2 osc + Ladder|%.2f\n", mirageVoices<0, false>());
    std::fprintf(gOut, "cpu a': same, osc 2 hard-synced|%.2f\n", mirageVoices<0, true>());
    std::fprintf(gOut, "cpu b: 8 voices, 2 osc + Svf|%.2f\n", mirageVoices<1, false>());
    std::fprintf(gOut, "cpu b: 8 voices, 2 osc + Scream|%.2f\n", mirageVoices<2, false>());
    std::fprintf(gOut, "cpu c: Ember, 3 osc + Ladder at 2x + down|%.2f\n", emberVoice());
    componentCosts<f8>("f8 (8 lanes)");
    componentCosts<float>("float (1 lane)");
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: probe <outdir> [cpu]\n");
        return 2;
    }
    gDir = argv[1];
    const bool cpuOnly = argc > 2 && std::string(argv[2]) == "cpu";
    gOut = std::fopen((gDir + (cpuOnly ? "/cpu.txt" : "/results.txt")).c_str(), "w");
    if (cpuOnly)
    {
        cpu();
    }
    else
    {
        aliasRenders();
        syncRenders();
        cutoffRenders();
        selfOscRenders();
        levels();
        stability();
        lanes();
    }
    std::fclose(gOut);
    return 0;
}
