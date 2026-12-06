// render.cpp - offline renderer and checker for the Peacock MPC plugins.
//
// Loads the plugin's native build (the same source the MPC runs, compiled for this
// computer), plays a musical test signal or MIDI notes through it in MPC-sized blocks,
// writes a 32-bit float stereo WAV and prints one JSON line of measurements.
//
//   render <lib> [options]
//     --in <src>           effects: sine:<hz> | noise | drums | chord | pluck | click | silence | <file.wav>
//                          (default drums)
//     --in-len <s>         input goes silent after s seconds (default: whole render)
//     --notes <n,n,..>     instruments: MIDI notes held together (default 48,55,60,64)
//     --phrase <file>      instruments: play a score instead ("t note velocity duration" a line,
//                          # comments; tools/render/phrase.txt is the set's shared phrase)
//     --note-len <s>       instruments: seconds the notes are held (default seconds - 2, min 0.5)
//     --velocity <v>       instruments: note-on velocity (default 100)
//     --seconds <s>        render length (default 8)
//     --program <n>        select program n before anything else
//     --set "Name=value"   set a parameter by its screen name, plain value or choice label (repeatable)
//     --at "t:Name=value"  set a parameter at time t seconds, between blocks (repeatable)
//     --trace "Name"       print that parameter's 0..1 value every 0.25 s on stderr (repeatable)
//     --block <n>          frames per process call (default 128)
//     --bpm <x>            host tempo (default 120); transport is playing from sample 0
//     --out <file.wav>     write the output
//     --pair <k>           write output pair k instead of 1-2 (0 is 1-2, 1 is 3-4, ...; default 0)
//     --skip <s>           ignore the first s seconds in the level statistics (default 0)
//
// JSON keys: peak_db, rms_db, dc, nonfinite, tail_rms_db (last second), cpu_pct (process time
// over audio time on this computer), max_block_pct (worst block vs its real-time budget),
// lufs (ITU-R BS.1770-4 integrated loudness) and mmax (its loudest 400 ms, momentary).
//
//   render --lufs-selftest   the meter against a reference: a full-scale 997 Hz sine reads
//                            0.00 LUFS on both channels and -3.01 on one (no plugin loaded)
//   render --in-lufs <src> [--seconds s] [--in-len s]
//                            the loudness of a test input through the same meter, so an
//                            effect's figure can be stated as the gain it adds (no plugin)
//
// Build: clang++ -std=c++17 -O2 -I<sdk>/framework render.cpp -o render (tools/render/build.sh)

#include "mpc_vst2_abi.h"

#if defined(_WIN32)
  #define WIN32_LEAN_AND_MEAN
  #define NOMINMAX
  #include <windows.h>
#else
  #include <dlfcn.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr double kSampleRate = 44100.0;

struct Options
{
    std::string lib, in = "drums", out;
    double inLen = -1.0, seconds = 8.0, noteLen = -1.0, bpm = 120.0, skip = 0.0;
    int block = 128, program = -1, velocity = 100, pair = 0;
    std::vector<int> notes = {48, 55, 60, 64};
    std::string phrase;
    std::vector<std::pair<std::string, std::string>> sets;
    struct Timed { double t; std::string name, value; };
    std::vector<Timed> ats;
    std::vector<std::string> traces;
    bool ids = false;
};

// One MIDI event of a --phrase score.
struct Ev { double t; uint8_t st, d1, d2; };

struct Host
{
    VstTimeInfo time{};
    double samplePos = 0.0, bpm = 120.0;
} g;

VstIntPtr hostCallback(AEffect*, VstInt32 opcode, VstInt32, VstIntPtr, void* ptr, float)
{
    switch (opcode)
    {
        case audioMasterVersion: return 2400;
        case audioMasterGetTime:
        {
            VstTimeInfo& t = g.time;
            std::memset(&t, 0, sizeof(t));
            t.samplePos = g.samplePos;
            t.sampleRate = kSampleRate;
            t.tempo = g.bpm;
            t.ppqPos = g.samplePos / kSampleRate * g.bpm / 60.0;
            t.barStartPos = std::floor(t.ppqPos / 4.0) * 4.0;
            t.timeSigNumerator = 4;
            t.timeSigDenominator = 4;
            t.flags = kVstTempoValid | kVstTimeSigValid | kVstPpqPosValid | kVstBarsValid | kVstTransportPlaying;
            return (VstIntPtr)&t;
        }
        case audioMasterCanDo:
        {
            const char* q = static_cast<const char*>(ptr);
            if (q && (!std::strcmp(q, "sendVstTimeInfo") || !std::strcmp(q, "sendVstEvents") ||
                      !std::strcmp(q, "sendVstMidiEvent") || !std::strcmp(q, "receiveVstEvents")))
                return 1;
            return 0;
        }
        default: return 0;
    }
}

VstIntPtr disp(AEffect* e, VstInt32 op, VstInt32 index = 0, VstIntPtr value = 0, void* ptr = nullptr, float opt = 0.0f)
{
    return e->dispatcher(e, op, index, value, ptr, opt);
}

std::string paramString(AEffect* e, VstInt32 op, int index)
{
    char buf[256] = {0};
    disp(e, op, index, 0, buf);
    return buf;
}

int findParam(AEffect* e, const std::string& name)
{
    for (int i = 0; i < e->numParams; ++i)
        if (paramString(e, effGetParamName, i) == name) return i;
    return -1;
}

bool setByName(AEffect* e, const std::string& name, const std::string& value)
{
    const int i = findParam(e, name);
    if (i < 0) { std::fprintf(stderr, "render: no parameter named \"%s\"\n", name.c_str()); return false; }
    std::vector<char> v(value.begin(), value.end());
    v.push_back('\0');
    if (disp(e, effString2Parameter, i, 0, v.data()) == 0)
    {
        std::fprintf(stderr, "render: parameter \"%s\" did not accept \"%s\"\n", name.c_str(), value.c_str());
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Test signals (stereo, deterministic)
// ---------------------------------------------------------------------------

struct Rng
{
    uint32_t s = 0x12345678u;
    float bipolar() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(s >> 8) * (2.0f / 16777216.0f) - 1.0f; }
};

std::vector<float> readWavMono(const std::string& path, std::vector<float>& right)
{
    std::vector<float> left;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { std::fprintf(stderr, "render: cannot open %s\n", path.c_str()); std::exit(2); }
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) d.insert(d.end(), buf, buf + n);
    std::fclose(f);
    auto u16 = [&](size_t p) { return (uint32_t)d[p] | ((uint32_t)d[p + 1] << 8); };
    auto u32 = [&](size_t p) { return u16(p) | (u16(p + 2) << 16); };
    if (d.size() < 44 || std::memcmp(d.data(), "RIFF", 4) || std::memcmp(d.data() + 8, "WAVE", 4))
    { std::fprintf(stderr, "render: %s is not a WAV file\n", path.c_str()); std::exit(2); }
    size_t p = 12;
    int fmt = 0, ch = 0, bits = 0;
    size_t dataPos = 0, dataLen = 0;
    while (p + 8 <= d.size())
    {
        const uint32_t len = u32(p + 4);
        if (!std::memcmp(d.data() + p, "fmt ", 4)) { fmt = (int)u16(p + 8); ch = (int)u16(p + 10); bits = (int)u16(p + 22); if (fmt == 0xFFFE) fmt = (int)u16(p + 32); }
        if (!std::memcmp(d.data() + p, "data", 4)) { dataPos = p + 8; dataLen = std::min<size_t>(len, d.size() - dataPos); }
        p += 8 + len + (len & 1);
    }
    if (!dataPos || ch < 1 || (bits != 16 && bits != 24 && bits != 32))
    { std::fprintf(stderr, "render: unsupported WAV %s\n", path.c_str()); std::exit(2); }
    const size_t bytes = (size_t)bits / 8, frames = dataLen / (bytes * (size_t)ch);
    auto sample = [&](size_t frame, int c) -> float {
        const uint8_t* s = d.data() + dataPos + (frame * (size_t)ch + (size_t)c) * bytes;
        if (fmt == 3 && bits == 32) { float v; std::memcpy(&v, s, 4); return v; }
        if (bits == 16) return (float)(int16_t)(s[0] | (s[1] << 8)) / 32768.0f;
        if (bits == 24) { int32_t v = (s[0] << 8) | (s[1] << 16) | (s[2] << 24); return (float)(v >> 8) / 8388608.0f; }
        int32_t v; std::memcpy(&v, s, 4); return (float)v / 2147483648.0f;
    };
    for (size_t i = 0; i < frames; ++i) { left.push_back(sample(i, 0)); right.push_back(sample(i, ch > 1 ? 1 : 0)); }
    return left;
}

void makeInput(const Options& o, size_t frames, std::vector<float>& L, std::vector<float>& R)
{
    L.assign(frames, 0.0f);
    R.assign(frames, 0.0f);
    const double sr = kSampleRate;
    Rng rng;
    const std::string& s = o.in;
    if (s.rfind("sine:", 0) == 0)
    {
        const double hz = std::atof(s.c_str() + 5);
        for (size_t i = 0; i < frames; ++i) L[i] = R[i] = 0.25f * (float)std::sin(2.0 * M_PI * hz * (double)i / sr);
    }
    else if (s == "noise")
    {
        for (size_t i = 0; i < frames; ++i) { L[i] = 0.2f * rng.bipolar(); R[i] = 0.2f * rng.bipolar(); }
    }
    else if (s == "click")
    {
        const size_t at = (size_t)(0.1 * sr);
        if (at < frames) L[at] = R[at] = 0.9f;
    }
    else if (s == "drums")
    {
        // 16-step pattern at the host tempo: kick, snare, closed hats.
        const double step = 60.0 / o.bpm / 4.0 * sr;
        const int kick[16] = {1,0,0,0, 0,0,1,0, 1,0,0,0, 0,0,0,0};
        const int snare[16] = {0,0,0,0, 1,0,0,0, 0,0,0,0, 1,0,0,1};
        double hpState = 0.0;
        for (size_t i = 0; i < frames; ++i)
        {
            const long st = (long)((double)i / step);
            const double t = (double)i / sr - (double)st * step / sr;
            const int k = (int)(st % 16);
            double v = 0.0;
            for (int back = 0; back < 4; ++back)   // let tails of the last few steps ring
            {
                const long sb = st - back;
                if (sb < 0) break;
                const int kb = (int)(sb % 16);
                const double tb = t + back * step / sr;
                if (kick[kb]) { const double f = 45.0 + 90.0 * std::exp(-tb * 30.0); v += 0.9 * std::sin(2 * M_PI * f * tb) * std::exp(-tb * 7.0); }
                if (snare[kb]) v += (0.35 * rng.bipolar() * std::exp(-tb * 18.0) + 0.3 * std::sin(2 * M_PI * 185.0 * tb) * std::exp(-tb * 25.0));
            }
            const double n = rng.bipolar();
            const double hp = n - hpState; hpState = n;
            v += 0.18 * hp * std::exp(-t * 60.0) * ((k % 2) == 0 ? 1.0 : 0.6);
            L[i] = (float)(v * 0.6);
            R[i] = (float)(v * 0.6);
        }
    }
    else if (s == "chord")
    {
        // Cmaj7 saw pad: 2 s attack, held, released at 60 % of the render; one-pole low pass.
        const double hz[4] = {130.81, 164.81, 196.0, 246.94};
        double ph[8] = {0}, lpL = 0, lpR = 0;
        const double rel = 0.6 * (double)frames / sr;
        for (size_t i = 0; i < frames; ++i)
        {
            const double t = (double)i / sr;
            double env = std::min(1.0, t / 2.0);
            if (t > rel) env *= std::exp(-(t - rel) * 3.0);
            double l = 0, r = 0;
            for (int v = 0; v < 4; ++v)
            {
                ph[v] += hz[v] * 1.003 / sr; ph[v] -= std::floor(ph[v]);
                ph[v + 4] += hz[v] * 0.997 / sr; ph[v + 4] -= std::floor(ph[v + 4]);
                l += 2.0 * ph[v] - 1.0;
                r += 2.0 * ph[v + 4] - 1.0;
            }
            lpL += 0.08 * (l - lpL); lpR += 0.08 * (r - lpR);
            L[i] = (float)(0.12 * env * lpL);
            R[i] = (float)(0.12 * env * lpR);
        }
    }
    else if (s == "pluck")
    {
        // Karplus-Strong plucks every half second on a C minor pentatonic line.
        const double notes[8] = {261.63, 311.13, 349.23, 392.0, 466.16, 523.25, 392.0, 311.13};
        std::vector<float> line;
        size_t pos = 0, nextAt = 0;
        int which = 0;
        for (size_t i = 0; i < frames; ++i)
        {
            if (i == nextAt)
            {
                const int len = (int)(sr / notes[which % 8]);
                line.assign((size_t)len, 0.0f);
                for (float& x : line) x = 0.5f * rng.bipolar();
                pos = 0; ++which; nextAt += (size_t)(0.5 * sr);
            }
            if (line.empty()) continue;
            const size_t nxt = (pos + 1) % line.size();
            const float y = line[pos];
            line[pos] = 0.996f * 0.5f * (line[pos] + line[nxt]);
            pos = nxt;
            L[i] = R[i] = 0.5f * y;
        }
    }
    else if (s == "silence")
    {
    }
    else
    {
        std::vector<float> wr;
        std::vector<float> wl = readWavMono(s, wr);
        for (size_t i = 0; i < frames && i < wl.size(); ++i) { L[i] = wl[i]; R[i] = wr[i]; }
    }
    if (o.inLen >= 0.0)
        for (size_t i = (size_t)(o.inLen * sr); i < frames; ++i) L[i] = R[i] = 0.0f;
}

// ITU-R BS.1770-4 integrated loudness, the meter the set is levelled with: K-weighting (a
// +4 dB shelf at 1682 Hz and a 38.1 Hz high pass, libebur128's design, which reproduces the
// standard's 48 kHz coefficients at any rate), 400 ms blocks every 100 ms, absolute gate
// -70 LUFS, relative gate -10 LU. `render --lufs-selftest` checks it against a reference sine.
struct Biquad
{
    double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
    double tick(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};

void kFilters(Biquad& shelf, Biquad& hp)
{
    {
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K = std::tan(M_PI * f0 / kSampleRate), Vh = std::pow(10.0, G / 20.0);
        const double Vb = std::pow(Vh, 0.4996667741545416), a0 = 1.0 + K / Q + K * K;
        shelf = {(Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0,
                 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0};
    }
    {
        const double f0 = 38.13547087602444, Q = 0.5003270373238773, K = std::tan(M_PI * f0 / kSampleRate);
        const double a0 = 1.0 + K / Q + K * K;
        hp = {1.0, -2.0, 1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0};
    }
}

// Integrated loudness in LUFS; momentaryMax takes the loudest 400 ms block.
double lufs(const std::vector<float>& L, const std::vector<float>& R, double* momentaryMax = nullptr)
{
    Biquad sl, hl, sr, hr;
    kFilters(sl, hl);
    kFilters(sr, hr);
    const size_t n = L.size();
    std::vector<double> cum(n + 1, 0.0);
    for (size_t i = 0; i < n; ++i)
    {
        const double l = std::isfinite(L[i]) ? L[i] : 0.0, r = std::isfinite(R[i]) ? R[i] : 0.0;
        const double yl = hl.tick(sl.tick(l)), yr = hr.tick(sr.tick(r));
        cum[i + 1] = cum[i] + yl * yl + yr * yr;
    }
    const size_t blk = (size_t)(0.4 * kSampleRate), hop = (size_t)(0.1 * kSampleRate);
    std::vector<double> z;
    for (size_t s = 0; s + blk <= n; s += hop) z.push_back((cum[s + blk] - cum[s]) / (double)blk);
    auto loud = [](double ms) { return -0.691 + 10.0 * std::log10(std::max(ms, 1e-30)); };
    if (momentaryMax)
    {
        *momentaryMax = -99.0;
        for (double v : z) *momentaryMax = std::max(*momentaryMax, loud(v));
    }
    double sum = 0.0;
    int count = 0;
    for (double v : z) if (loud(v) > -70.0) { sum += v; ++count; }
    if (!count) return -99.0;
    const double rel = loud(sum / (double)count) - 10.0;
    sum = 0.0; count = 0;
    for (double v : z) if (loud(v) > -70.0 && loud(v) > rel) { sum += v; ++count; }
    return count ? loud(sum / (double)count) : -99.0;
}

// A score for --phrase: "t note velocity duration" a line, # comments, any order.
std::vector<Ev> readPhrase(const std::string& path)
{
    std::vector<Ev> ev;
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) { std::fprintf(stderr, "render: cannot open phrase %s\n", path.c_str()); std::exit(2); }
    char line[256];
    while (std::fgets(line, sizeof line, f))
    {
        double t, dur;
        int note, vel;
        if (line[0] == '#') continue;
        if (std::sscanf(line, "%lf %d %d %lf", &t, &note, &vel, &dur) == 4)
        {
            ev.push_back({t, 0x90, (uint8_t)note, (uint8_t)vel});
            ev.push_back({t + dur, 0x80, (uint8_t)note, 0});
        }
    }
    std::fclose(f);
    std::stable_sort(ev.begin(), ev.end(), [](const Ev& a, const Ev& b) { return a.t < b.t; });
    return ev;
}

void writeWav(const std::string& path, const std::vector<float>& L, const std::vector<float>& R)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::fprintf(stderr, "render: cannot write %s\n", path.c_str()); return; }
    const uint32_t frames = (uint32_t)L.size(), dataBytes = frames * 8;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + dataBytes); std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(3); u16(2); u32(44100); u32(44100 * 8); u16(8); u16(32);
    std::fwrite("data", 1, 4, f); u32(dataBytes);
    for (uint32_t i = 0; i < frames; ++i) { std::fwrite(&L[i], 4, 1, f); std::fwrite(&R[i], 4, 1, f); }
    std::fclose(f);
}

void usage()
{
    std::fprintf(stderr, "usage: render <lib> [--in src] [--in-len s] [--notes a,b] [--note-len s] [--velocity v]\n"
                         "       [--seconds s] [--program n] [--set Name=value]... [--at t:Name=value]...\n"
                         "       [--trace Name]... [--block n] [--bpm x] [--skip s] [--pair k] [--out file.wav]\n"
                         "       render <lib> --ids     the parameter ids from the state chunk, as JSON\n"
                         "       render --lufs-selftest | --in-lufs <src>   the meter, with no plugin\n");
    std::exit(2);
}

bool splitAssign(const std::string& s, std::string& name, std::string& value)
{
    const size_t eq = s.find('=');
    if (eq == std::string::npos) return false;
    name = s.substr(0, eq);
    value = s.substr(eq + 1);
    return true;
}

Options parse(int argc, char** argv)
{
    Options o;
    if (argc < 2) usage();
    o.lib = argv[1];
    for (int i = 2; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) usage(); return argv[++i]; };
        if (a == "--in") o.in = next();
        else if (a == "--in-len") o.inLen = std::atof(next().c_str());
        else if (a == "--notes")
        {
            o.notes.clear();
            const std::string s = next();
            size_t p = 0;
            while (p < s.size()) { o.notes.push_back(std::atoi(s.c_str() + p)); p = s.find(',', p); if (p == std::string::npos) break; ++p; }
        }
        else if (a == "--note-len") o.noteLen = std::atof(next().c_str());
        else if (a == "--phrase") o.phrase = next();
        else if (a == "--velocity") o.velocity = std::atoi(next().c_str());
        else if (a == "--seconds") o.seconds = std::atof(next().c_str());
        else if (a == "--program") o.program = std::atoi(next().c_str());
        else if (a == "--set") { std::string n, v; if (!splitAssign(next(), n, v)) usage(); o.sets.push_back({n, v}); }
        else if (a == "--at")
        {
            const std::string s = next();
            const size_t c = s.find(':');
            std::string n, v;
            if (c == std::string::npos || !splitAssign(s.substr(c + 1), n, v)) usage();
            o.ats.push_back({std::atof(s.substr(0, c).c_str()), n, v});
        }
        else if (a == "--trace") o.traces.push_back(next());
        else if (a == "--block") o.block = std::max(1, std::atoi(next().c_str()));
        else if (a == "--bpm") o.bpm = std::atof(next().c_str());
        else if (a == "--skip") o.skip = std::atof(next().c_str());
        else if (a == "--out") o.out = next();
        else if (a == "--pair") o.pair = std::max(0, std::atoi(next().c_str()));
        else if (a == "--ids") o.ids = true;
        else usage();
    }
    if (o.noteLen < 0.0) o.noteLen = std::max(0.5, o.seconds - 2.0);
    std::sort(o.ats.begin(), o.ats.end(), [](const Options::Timed& x, const Options::Timed& y) { return x.t < y.t; });
    return o;
}

// The ids as the state chunk stores them ("MPCP" | u32 version | u32 count | {u8 len, id, f32,
// f32}*), in parameter order. The chunk restores a value by id, so two parameters sharing an id
// both load the first one's value and the second's is lost.
int printIds(AEffect* e)
{
    void* data = nullptr;
    const VstIntPtr size = disp(e, effGetChunk, 0, 0, &data);
    const uint8_t* b = static_cast<const uint8_t*>(data);
    if (!b || size < 12 || std::memcmp(b, "MPCP", 4) != 0)
    {
        std::fprintf(stderr, "render: no MPCP state chunk\n");
        return 2;
    }
    auto u32 = [b](size_t at) { return (uint32_t)b[at] | (uint32_t)b[at + 1] << 8 | (uint32_t)b[at + 2] << 16 | (uint32_t)b[at + 3] << 24; };
    const uint32_t count = u32(8);
    size_t pos = 12;
    std::printf("{\"ids\": [");
    for (uint32_t i = 0; i < count && pos < (size_t)size; ++i)
    {
        const size_t len = b[pos++];
        std::printf("%s\"%.*s\"", i ? ", " : "", (int)len, reinterpret_cast<const char*>(b + pos));
        pos += len + 8;
    }
    std::printf("]}\n");
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc >= 3 && std::string(argv[1]) == "--in-lufs")
    {
        // One of the test inputs through the same meter. An effect is levelled by what it does
        // to the material, not by an absolute figure, so a caller measuring effects wants the
        // input's loudness to subtract. Defaults match a measurement render: 10 s, input for 8.
        Options o;
        o.in = argv[2];
        o.seconds = 10.0;
        o.inLen = 8.0;
        for (int i = 3; i < argc; i += 2)
        {
            if (i + 1 >= argc) usage();
            const std::string a = argv[i];
            if (a == "--seconds") o.seconds = std::atof(argv[i + 1]);
            else if (a == "--in-len") o.inLen = std::atof(argv[i + 1]);
            else if (a == "--bpm") o.bpm = std::atof(argv[i + 1]);
            else usage();
        }
        std::vector<float> L, R;
        makeInput(o, (size_t)(o.seconds * kSampleRate), L, R);
        double mm = 0.0;
        const double v = lufs(L, R, &mm);
        std::printf("{\"in\": \"%s\", \"lufs\": %.2f, \"mmax\": %.2f, \"seconds\": %.2f, \"in_len\": %.2f}\n",
                    o.in.c_str(), v, mm, o.seconds, o.inLen);
        return 0;
    }

    if (argc >= 2 && std::string(argv[1]) == "--lufs-selftest")
    {
        // The reference: a full-scale 997 Hz sine reads 0.00 LUFS on both channels, -3.01 on one.
        const size_t n = (size_t)(10.0 * kSampleRate);
        std::vector<float> L(n), R(n), Z(n, 0.0f);
        for (size_t i = 0; i < n; ++i) L[i] = R[i] = (float)std::sin(2.0 * M_PI * 997.0 * (double)i / kSampleRate);
        double mm = 0.0;
        const double both = lufs(L, R, &mm), one = lufs(L, Z);
        std::printf("{\"stereo_997hz_lufs\": %.2f, \"mono_997hz_lufs\": %.2f, \"momentary_max\": %.2f, "
                    "\"want\": [0.00, -3.01]}\n", both, one, mm);
        return (std::fabs(both) <= 0.05 && std::fabs(one + 3.01) <= 0.05) ? 0 : 1;
    }

    const Options o = parse(argc, argv);
    g.bpm = o.bpm;

    typedef AEffect* (*Entry)(audioMasterCallback);
#if defined(_WIN32)
    HMODULE h = LoadLibraryA(o.lib.c_str());
    if (!h) { std::fprintf(stderr, "render: LoadLibrary failed (error %lu)\n", GetLastError()); return 2; }
    Entry entry = (Entry)(void*)GetProcAddress(h, "VSTPluginMain");
#else
    void* h = dlopen(o.lib.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) { std::fprintf(stderr, "render: dlopen failed: %s\n", dlerror()); return 2; }
    Entry entry = (Entry)dlsym(h, "VSTPluginMain");
#endif
    if (!entry) { std::fprintf(stderr, "render: no VSTPluginMain\n"); return 2; }
    AEffect* e = entry(&hostCallback);
    if (!e) { std::fprintf(stderr, "render: VSTPluginMain returned null\n"); return 2; }

    const bool instrument = (e->flags & effFlagsIsSynth) != 0;
    disp(e, effOpen);
    disp(e, effSetSampleRate, 0, 0, nullptr, (float)kSampleRate);
    disp(e, effSetBlockSize, 0, o.block);
    if (o.ids) return printIds(e);
    if (o.program >= 0) disp(e, effSetProgram, 0, o.program);
    for (const auto& s : o.sets) if (!setByName(e, s.first, s.second)) return 2;
    std::vector<int> traceIdx;
    for (const std::string& t : o.traces)
    {
        const int i = findParam(e, t);
        if (i < 0) { std::fprintf(stderr, "render: no parameter named \"%s\" to trace\n", t.c_str()); return 2; }
        traceIdx.push_back(i);
    }
    disp(e, effMainsChanged, 0, 1);

    const size_t frames = (size_t)(o.seconds * kSampleRate);
    std::vector<float> inL, inR, outL(frames, 0.0f), outR(frames, 0.0f);
    if (!instrument) makeInput(o, frames, inL, inR);

    const int nIn = std::max(e->numInputs, 0), nOut = std::max(e->numOutputs, 2);
    std::vector<std::vector<float>> bufs((size_t)std::max(nIn, nOut), std::vector<float>((size_t)o.block, 0.0f));
    std::vector<float*> ins((size_t)std::max(nIn, 1)), outs((size_t)nOut);
    if (2 * o.pair + 1 >= nOut) { std::fprintf(stderr, "render: no output pair %d (%d outputs)\n", o.pair, nOut); return 2; }
    const size_t outL0 = (size_t)(2 * o.pair), outR0 = outL0 + 1;

    std::vector<uint8_t> evStorage(sizeof(VstEvents) + sizeof(VstEvent*) * 64, 0);
    std::vector<VstMidiEvent> midi(64);
    const size_t noteOffAt = (size_t)(o.noteLen * kSampleRate);
    bool notesOn = false, notesOff = false;
    const std::vector<Ev> score = o.phrase.empty() ? std::vector<Ev>() : readPhrase(o.phrase);
    size_t nextEv = 0;

    double processSeconds = 0.0, worstBlock = 0.0;
    size_t nextAt = 0;
    double nextTrace = 0.0;
    for (size_t pos = 0; pos < frames; pos += (size_t)o.block)
    {
        const int n = (int)std::min<size_t>((size_t)o.block, frames - pos);
        g.samplePos = (double)pos;
        while (nextAt < o.ats.size() && o.ats[nextAt].t * kSampleRate <= (double)pos)
        {
            setByName(e, o.ats[nextAt].name, o.ats[nextAt].value);
            ++nextAt;
        }
        // In place, like the MPC: inputs and outputs share memory for effects.
        for (int c = 0; c < nOut; ++c)
        {
            float* b = bufs[(size_t)c].data();
            for (int i = 0; i < n; ++i) b[i] = (!instrument && c < 2) ? (c == 0 ? inL[pos + (size_t)i] : inR[pos + (size_t)i]) : 0.0f;
            outs[(size_t)c] = b;
        }
        for (int c = 0; c < nIn; ++c) ins[(size_t)c] = bufs[(size_t)c].data();

        if (instrument)
        {
            int count = 0;
            auto addMidi = [&](uint8_t st, int d1, int d2, int offset) {
                VstMidiEvent& m = midi[(size_t)count];
                std::memset(&m, 0, sizeof(m));
                m.type = kVstMidiType; m.byteSize = sizeof(VstMidiEvent); m.deltaFrames = offset;
                m.midiData[0] = (char)st; m.midiData[1] = (char)d1; m.midiData[2] = (char)d2;
                reinterpret_cast<VstEvents*>(evStorage.data())->events[count] = reinterpret_cast<VstEvent*>(&m);
                ++count;
            };
            if (!score.empty())
            {
                while (nextEv < score.size() && (size_t)(score[nextEv].t * kSampleRate) < pos + (size_t)n && count < 64)
                {
                    const size_t at = (size_t)(score[nextEv].t * kSampleRate);
                    addMidi(score[nextEv].st, score[nextEv].d1, score[nextEv].d2, at > pos ? (int)(at - pos) : 0);
                    ++nextEv;
                }
            }
            else
            {
                if (!notesOn) { for (int note : o.notes) addMidi(0x90, note, o.velocity, 0); notesOn = true; }
                if (!notesOff && noteOffAt >= pos && noteOffAt < pos + (size_t)n)
                { for (int note : o.notes) addMidi(0x80, note, 0, (int)(noteOffAt - pos)); notesOff = true; }
            }
            VstEvents* evs = reinterpret_cast<VstEvents*>(evStorage.data());
            evs->numEvents = count;
            disp(e, effProcessEvents, 0, 0, evs);
        }

        const auto t0 = std::chrono::steady_clock::now();
        e->processReplacing(e, ins.data(), outs.data(), n);
        const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        processSeconds += dt;
        worstBlock = std::max(worstBlock, dt / ((double)n / kSampleRate));

        for (int i = 0; i < n; ++i) { outL[pos + (size_t)i] = outs[outL0][i]; outR[pos + (size_t)i] = outs[outR0][i]; }

        if (!traceIdx.empty() && (double)pos / kSampleRate >= nextTrace)
        {
            std::fprintf(stderr, "t=%6.2f", (double)pos / kSampleRate);
            for (size_t k = 0; k < traceIdx.size(); ++k)
                std::fprintf(stderr, "  %s=%.3f", o.traces[k].c_str(), (double)e->getParameter(e, traceIdx[k]));
            std::fprintf(stderr, "\n");
            nextTrace += 0.25;
        }
    }
    disp(e, effMainsChanged, 0, 0);

    // Statistics
    double peak = 0.0, sumSq = 0.0, sum = 0.0, tailSq = 0.0;
    long nonfinite = 0;
    const size_t from = std::min(frames, (size_t)(o.skip * kSampleRate));
    const size_t tailFrom = frames > (size_t)kSampleRate ? frames - (size_t)kSampleRate : 0;
    for (size_t i = from; i < frames; ++i)
        for (float v : {outL[i], outR[i]})
        {
            if (!std::isfinite(v)) { ++nonfinite; continue; }
            peak = std::max(peak, (double)std::fabs(v));
            sumSq += (double)v * v;
            sum += v;
            if (i >= tailFrom) tailSq += (double)v * v;
        }
    const double count = 2.0 * (double)(frames - from);
    auto db = [](double x) { return x > 1e-12 ? 20.0 * std::log10(x) : -240.0; };
    const double rms = count > 0 ? std::sqrt(sumSq / count) : 0.0;
    const double tailRms = std::sqrt(tailSq / (2.0 * (double)(frames - tailFrom)));
    double momentaryMax = 0.0;
    const double integrated = lufs(outL, outR, &momentaryMax);
    std::printf("{\"peak_db\": %.3f, \"rms_db\": %.2f, \"dc\": %.6f, \"nonfinite\": %ld, \"tail_rms_db\": %.2f, "
                "\"lufs\": %.2f, \"mmax\": %.2f, "
                "\"cpu_pct\": %.4f, \"max_block_pct\": %.3f, \"block\": %d, \"seconds\": %.2f}\n",
                db(peak), db(rms), count > 0 ? sum / count : 0.0, nonfinite, db(tailRms), integrated, momentaryMax,
                100.0 * processSeconds / o.seconds, 100.0 * worstBlock, o.block, o.seconds);

    if (!o.out.empty()) writeWav(o.out, outL, outR);
    disp(e, effClose);
    return nonfinite ? 1 : 0;
}
