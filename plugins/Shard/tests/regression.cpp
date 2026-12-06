// Shard audio regression tests: 0.1.1's checks (timing through a jittery host clock,
// Freeze, seeks, bounds), adapted where 1.0 changed what an edit plays, and the new edits.
// tests/check.py builds and runs it; by hand, from the repository root:
//
//   clang++ -std=c++17 -O1 -g -fsanitize=address,undefined -Ivendor/mpc-plugin-builder-sdk/framework \
//       plugins/Shard/tests/regression.cpp -o plugins/Shard/build/regression
//   plugins/Shard/build/regression [DIR]     (with DIR: also writes 0.1.1's drum demo WAVs)
//
// What changed from 0.1.1 (and so in the tests): a ratchet (Repeats 2 or more, forward) now
// repeats the start of its own step, captured as it plays, where 0.1.1 repeated the slice
// before the boundary; one repeat, a reversed or a smeared slice is still the slice before.
// reset() now fades the edit playing out over Edge instead of cutting it.

#include "../src/Shard.cpp"

#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

constexpr double SR = 44100.0;
constexpr double PI = 3.141592653589793;

struct Audio
{
    std::vector<float> l, r;
    explicit Audio(size_t n) : l(n), r(n) {}
};

static int passed = 0;
static void check(bool ok, const std::string& message)
{
    if (!ok) throw std::runtime_error(message);
    std::cout << "PASS " << message << '\n';
    ++passed;
}
static double difference(const Audio& a, const Audio& b, size_t from = 0)
{
    double result = 0;
    for (size_t i = from; i < a.l.size(); ++i)
        result = std::max(result, std::max(std::abs(double(a.l[i] - b.l[i])), std::abs(double(a.r[i] - b.r[i]))));
    return result;
}
static double peak(const Audio& a, size_t from = 0, size_t to = 0)
{
    double result = 0;
    if (to == 0 || to > a.l.size()) to = a.l.size();
    for (size_t i = from; i < to; ++i)
    {
        if (!std::isfinite(a.l[i]) || !std::isfinite(a.r[i])) throw std::runtime_error("Non-finite output");
        result = std::max(result, std::max(std::abs(double(a.l[i])), std::abs(double(a.r[i]))));
    }
    return result;
}
static double rmsOf(const Audio& a, size_t from, size_t to)
{
    double s = 0;
    for (size_t i = from; i < to; ++i) s += double(a.l[i]) * a.l[i] + double(a.r[i]) * a.r[i];
    return std::sqrt(s / double(2 * (to - from)));
}
static Audio signal(int frames)
{
    Audio a(frames);
    for (int i = 0; i < frames; ++i)
    {
        a.l[i] = float(.31 * std::sin(i * .021) + .08 * std::cos(i * .097));
        a.r[i] = float(.24 * std::sin(i * .033) - .07 * std::cos(i * .081));
    }
    return a;
}
static Audio sine(int frames, double hz, double amp = 0.3)
{
    Audio a(frames);
    for (int i = 0; i < frames; ++i) a.l[i] = a.r[i] = float(amp * std::sin(2 * PI * hz * i / SR));
    return a;
}
// Upward zero crossings per second in [from, to) of the left channel.
static double frequency(const Audio& a, size_t from, size_t to)
{
    int crossings = 0;
    size_t first = 0, last = 0;
    for (size_t i = from + 1; i < to; ++i)
        if (a.l[i - 1] < 0 && a.l[i] >= 0)
        {
            if (crossings == 0) first = i;
            last = i;
            ++crossings;
        }
    return crossings > 1 ? (crossings - 1) * SR / double(last - first) : 0.0;
}

struct Rig
{
    Shard p;
    double ppq = 0;
    Rig() { p.prepare(SR, 512); p.reset(); }
    void set(int param, float value) { p.set(param, value); }
    Audio run(const Audio& in, int block = 128, double bpm = 120, bool playing = true, bool inPlace = false,
              int clockMode = 0)
    {
        Audio out(in.l.size());
        if (inPlace) out = in;
        for (size_t at = 0; at < in.l.size(); at += block)
        {
            const int n = int(std::min<size_t>(block, in.l.size() - at));
            const float* inputs[] = {inPlace ? out.l.data() + at : in.l.data() + at,
                                     inPlace ? out.r.data() + at : in.r.data() + at};
            float* outputs[] = {out.l.data() + at, out.r.data() + at};
            mpc::ProcessContext ctx;
            ctx.inputs = inputs;
            ctx.outputs = outputs;
            ctx.numInputs = ctx.numOutputs = 2;
            ctx.numFrames = n;
            ctx.sampleRate = SR;
            ctx.transport.valid = ctx.transport.tempoValid = ctx.transport.ppqValid = true;
            ctx.transport.playing = playing;
            ctx.transport.bpm = bpm;
            ctx.transport.ppqPos = ppq;
            // Quantized/jittery PPQ reproduces the hardware clock mismatch.
            if (clockMode == 1) ctx.transport.ppqPos = std::floor(ppq * 960.0) / 960.0;
            if (clockMode == 2) ctx.transport.ppqPos = std::round(ppq * 960.0) / 960.0;
            if (clockMode == 3 && ppq != 0) ctx.transport.ppqPos = ppq + ((at / block) % 2 ? 0.49 : -0.49) / 960.0;
            p.process(ctx);
            if (playing) ppq += n * bpm / (60 * SR);
        }
        return out;
    }
};
static void randomSettings(Rig& r)
{
    r.set(kMutation, 81);
    r.set(kReverse, 45);
    r.set(kRepeats, 3);
    r.set(kScatter, 88);
    r.set(kSeed, 731);
    r.p.reset();
}
// Every step a forward edit of `repeats` at Grid 1/4, nothing else.
static void everyStep(Rig& r, int repeats)
{
    r.set(kMutation, 100);
    r.set(kGrid, kGrid4);
    r.set(kRepeats, (float)repeats);
    r.set(kReverse, 0);
    r.p.reset();
}

static void writeWav(const std::string& path, const Audio& a)
{
    std::ofstream f(path, std::ios::binary);
    auto u16 = [&](uint16_t v) { f.put(char(v)); f.put(char(v >> 8)); };
    auto u32 = [&](uint32_t v) { u16(uint16_t(v)); u16(uint16_t(v >> 16)); };
    const uint32_t bytes = uint32_t(a.l.size() * 4);
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVEfmt ", 8);
    u32(16); u16(1); u16(2); u32(uint32_t(SR)); u32(uint32_t(SR) * 4); u16(4); u16(16);
    f.write("data", 4); u32(bytes);
    for (size_t i = 0; i < a.l.size(); ++i)
    {
        u16(uint16_t(int16_t(std::lround(mpc::clamp(a.l[i], -1.f, 1.f) * 32767))));
        u16(uint16_t(int16_t(std::lround(mpc::clamp(a.r[i], -1.f, 1.f) * 32767))));
    }
    if (!f) throw std::runtime_error("Cannot write WAV");
}
static Audio drums()
{
    // Eight bars at 140 BPM, synthesized here; no third-party samples.
    const double bpm = 140, step = 60.0 / bpm / 4.0;
    Audio a(size_t(std::ceil(32 * 60.0 / bpm * SR)));
    mpc::dsp::Xorshift32 rng(123);
    double kickPhase = 0, snarePhase = 0;
    for (size_t i = 0; i < a.l.size(); ++i)
    {
        const double time = i / SR;
        const int tick = int(time / step), pos = tick % 16;
        const double dt = time - tick * step, beatDt = std::fmod(time, 60 / bpm);
        const double noise = rng.nextBipolar();
        const bool kick = pos == 0 || pos == 6 || pos == 10;
        double k = 0, s = 0, h = 0;
        if (kick)
        {
            const double freq = 47 + 105 * std::exp(-dt * 48);
            kickPhase += 2 * PI * freq / SR;
            k = .52 * std::sin(kickPhase) * std::exp(-dt * 17);
        }
        if (pos == 4 || pos == 12 || ((tick / 16) % 2 == 1 && pos == 15))
        {
            snarePhase += 2 * PI * 180 / SR;
            s = (.20 * noise + .12 * std::sin(snarePhase)) * std::exp(-dt * 30);
        }
        h = .055 * noise * std::exp(-dt * (pos == 14 ? 45 : 120));
        const double bass = .09 * std::sin(2 * PI * 55 * time) * std::exp(-beatDt * 7);
        a.l[i] = float(k + s + h * .8 + bass);
        a.r[i] = float(k + s + h * 1.2 + bass);
    }
    return a;
}

int main(int argc, char** argv)
{
    try
    {
        const Audio in = signal(int(SR * 7));

        // ---------------------------------------------------------------- 0.1.1's checks
        { Rig r; r.set(kMutation, 0); r.p.reset();
          check(difference(in, r.run(in)) == 0, "Mutation=0 is transparent at unity"); }
        { Rig r; r.set(kMix, 0); r.p.reset();
          check(difference(in, r.run(in)) == 0, "Mix=0 is transparent at unity"); }
        { Rig r; check(difference(in, r.run(in, 128, 120, false)) == 0, "Stopped transport passes dry audio"); }
        { Rig a, b; randomSettings(a); randomSettings(b);
          check(difference(a.run(in, 128), b.run(in, 128, 120, true, true)) < 1e-7, "In-place and separate buffers agree"); }
        { Rig a, b, c; randomSettings(a); randomSettings(b); randomSettings(c);
          auto reference = a.run(in, 32, 137.3);
          check(difference(reference, b.run(in, 96, 137.3)) < 1e-6 && difference(reference, c.run(in, 512, 137.3)) < 1e-6,
                "Identical timing at 32/96/512 frames, fractional BPM"); }
        for (int clockMode : {1, 2, 3})
        {
            Rig exact, approximate; randomSettings(exact); randomSettings(approximate);
            check(difference(exact.run(in, 128, 140), approximate.run(in, 128, 140, true, false, clockMode)) < 1e-6,
                  "Quantized/jittery PPQ preserves audio and grid timing (mode " + std::to_string(clockMode) + ")");
        }
        { Rig a, b; a.p.setProgram(2); b.p.setProgram(2); a.p.reset(); b.p.reset();
          Audio warm = signal(int(SR));
          a.run(warm, 128, 140, true, false, 1); b.run(warm, 128, 140, true, false, 1);
          a.set(kFreeze, 1); b.set(kFreeze, 1);
          a.run(warm, 128, 140, true, false, 1); b.run(warm, 128, 140, true, false, 1);
          Audio zeros{size_t(SR)};
          auto frozen = a.run(zeros, 128, 140, true, false, 1);
          check(difference(frozen, b.run(warm, 128, 140, true, false, 1)) < 1e-6 && peak(frozen) > .05,
                "Freeze holds captured audio with quantized host clock");
          a.ppq += 0.125;
          check(peak(a.run(zeros, 128, 140, true, false, 1), 1000) == 0, "A real forward seek still releases frozen history"); }
        { Rig a, b; randomSettings(a); randomSettings(b); b.set(kSeed, 732);
          auto out = a.run(in);
          check(difference(out, b.run(in)) > .05, "Seed changes the mutation pattern");
          check(peak(out) <= peak(in) + 1e-6, "Processing stays within input peak bounds"); }
        {   // 0.1.1 repeated the slice before the boundary; a 1.0 ratchet repeats its own step's start.
            Rig r; everyStep(r, 4);
            auto out = r.run(in);
            const int boundary = 22050, length = 5513, offset = 400;
            check(std::abs(out.l[boundary + offset] - in.l[boundary + offset]) < 1e-6,
                  "A ratchet plays its own step's start, live and at original pitch");
            check(std::abs(out.l[boundary + offset] - out.l[boundary + offset + length]) < 1e-6 &&
                      std::abs(out.l[boundary + offset] - out.l[boundary + offset + 3 * length]) < 1e-6,
                  "Slice repetition period matches selected grid/repeats");
        }
        {   Rig r; everyStep(r, 4); r.set(kReverse, 100); r.p.reset();
            auto out = r.run(in);
            const int boundary = 22050, length = 5513, offset = 400;
            check(std::abs(out.l[boundary + offset] - in.l[boundary - 1 - offset]) < 1e-6,
                  "Reverse reads the preceding slice backwards");
            check(std::abs(out.l[boundary + offset] - out.l[boundary + offset + length]) < 1e-6,
                  "Reversed repetition period matches selected grid/repeats");
        }
        { Rig a, b; a.set(kMutation, 100); b.set(kMutation, 100);
          Audio warm = signal(int(SR)); a.run(warm); b.run(warm);
          a.set(kFreeze, 1); b.set(kFreeze, 1);
          a.run(warm); b.run(warm);
          Audio zeros{size_t(SR)};
          auto frozen = a.run(zeros), other = b.run(warm);
          check(difference(frozen, other) < 1e-6 && peak(frozen) > .05, "Freeze holds audio and ignores new input at full wet");
          auto stopped = a.run(zeros, 128, 120, false);
          check(peak(stopped, 1000) == 0, "Stop releases frozen audio after the short transition");
          a.ppq = 0; a.set(kFreeze, 0);
          check(peak(a.run(zeros)) == 0, "Restart cannot replay stale history"); }
        { Rig r; randomSettings(r); r.run(in);
          r.ppq = 0; Audio zeros{size_t(SR)};
          check(peak(r.run(zeros), 1000) == 0, "Transport loop/seek discards old capture history"); }
        { Rig r; randomSettings(r); auto first = r.run(in); r.p.reset(); r.ppq = 0;
          check(difference(first, r.run(in), 1000) < 1e-7, "Reset and replay reproduces the same seeded result"); }
        for (double bpm : {30., 60., 299., 300.})
        {
            Rig r; r.set(kMutation, 100); r.set(kScatter, 100); r.set(kRepeats, 8); r.set(kGrid, 3);
            check(peak(r.run(in, 32, bpm)) <= peak(in) + 1e-6,
                  "Extreme tempo and repeat settings remain finite and bounded (" + std::to_string((int)bpm) + " BPM)");
        }
        { Rig r; randomSettings(r); r.set(kGrid, 0);
          auto longInput = signal(int(SR * 35));
          check(peak(r.run(longInput, 512, 30)) <= peak(longInput) + 1e-6,
                "History ring wraps safely at slow tempo and maximum scatter"); }

        // ---------------------------------------------------------------- 1.0's edits
        {   // From the second step on (the first has no audio before it to crossfade from), a
            // ratchet's later repeats land their slice's first frame on their slot at full level.
            Rig r; everyStep(r, 4); r.set(kEdge, 4); r.p.reset();
            auto out = r.run(in);
            const int boundary = 22050, length = 5513;
            bool exact = true;
            for (int k = 1; k < 4; ++k)
                for (int o = 0; o < 40; ++o)
                    exact = exact && std::abs(out.l[boundary + k * length + o] - in.l[boundary + o]) < 1e-6;
            check(exact, "Each repeat's first frames play at full level on its slot (crossfade before it)");
        }
        {   Rig r; everyStep(r, 1);
            auto out = r.run(in);
            const int boundary = 44100, length = 22050, offset = 700;
            check(std::abs(out.l[boundary + offset] - in.l[boundary - length + offset]) < 1e-6,
                  "One repeat replays the slice before the boundary");
        }
        {   Rig dry, decayed; everyStep(dry, 4); everyStep(decayed, 4); decayed.set(kDecay, 100); decayed.p.reset();
            const Audio tone = sine(int(SR * 3), 220.0);
            auto a = dry.run(tone), b = decayed.run(tone);
            const size_t b0 = 44100, L = 5513;
            const double first = rmsOf(b, b0 + 200, b0 + L - 200), last = rmsOf(b, b0 + 3 * L + 200, b0 + 4 * L - 200);
            const double drop = 20 * std::log10(last / first);
            check(drop < -15 && drop > -30 && rmsOf(a, b0 + 3 * L + 200, b0 + 4 * L - 200) > 0.15,
                  "Decay 100 % fades a ratchet (" + std::to_string(drop) + " dB from first to last repeat)");
        }
        {   Rig r; everyStep(r, 4); r.set(kGate, 40); r.p.reset();
            const Audio tone = sine(int(SR * 3), 220.0);
            auto out = r.run(tone);
            const size_t b0 = 44100, L = 5513;
            check(peak(out, b0 + L / 2 + 100, b0 + L - 100) < 1e-6 && peak(out, b0 + 100, b0 + 2000) > 0.25,
                  "Gate 40 % silences each repeat after 40 % of its slot");
        }
        {   Rig r; everyStep(r, 4); r.set(kPitch, 12); r.p.reset();
            const Audio tone = sine(int(SR * 3), 220.0);
            auto out = r.run(tone);
            const size_t b0 = 44100, L = 5513;
            const double f0 = frequency(out, b0 + 300, b0 + L - 300), f1 = frequency(out, b0 + L + 300, b0 + L + 2400);
            check(std::abs(f0 - 220) < 3 && std::abs(f1 - 440) < 6,
                  "Pitch +12 st steps the second repeat an octave up (" + std::to_string(f1) + " Hz)");
            check(peak(out) <= 0.3 * 1.02, "Pitched repeats stay within the input peak (+2 %)");
        }
        {   Rig r; everyStep(r, 4); r.set(kPitch, -12); r.set(kPitchMode, kGlide); r.p.reset();
            auto out = r.run(in);
            check(peak(out) <= peak(in) * 1.02 && difference(out, in) > 0.05, "A glide down plays and stays bounded");
        }
        {
            // Stop 100 %: every step a tape stop or, one time in four, a spin-up. On a sine the
            // speed shows as pitch: a stop at 3/4 of the step plays at 1/4 speed, a spin-up at
            // 1/4 of the step at 7/16.
            Rig r; r.set(kMutation, 100); r.set(kStop, 100); r.set(kGrid, kGrid4); r.p.reset();
            const Audio tone = sine(int(SR * 6), 440.0);
            auto out = r.run(tone);
            int stops = 0, spins = 0;
            for (int beat = 1; beat < 11; ++beat)
            {
                const size_t b0 = size_t(beat) * 22050;
                const double early = frequency(out, b0 + 5512 - 1200, b0 + 5512 + 1200);
                const double late = frequency(out, b0 + 16538 - 1500, b0 + 16538 + 1500);
                if (std::abs(early - 330) < 25 && std::abs(late - 110) < 20) ++stops;
                if (std::abs(early - 192) < 25 && std::abs(late - 412) < 25) ++spins;
            }
            check(stops >= 5 && spins >= 1 && stops + spins == 10 && peak(out) <= 0.3 * 1.02,
                  "Tape stops slow down to rest and spin-ups rise from it (" + std::to_string(stops) + " stops, " +
                      std::to_string(spins) + " spins in 10 beats), bounded");
        }
        {   Rig r; r.set(kMutation, 100); r.set(kSmear, 100); r.p.reset();
            const Audio tone = sine(int(SR * 6), 330.0);
            auto out = r.run(tone);
            const double level = rmsOf(out, 22050, out.l.size());
            check(peak(out) <= 0.3 * 1.3 && level > 0.1, "Smear dissolves into grains near the input level (rms " +
                                                              std::to_string(level) + ", peak " + std::to_string(peak(out)) + ")");
        }
        {   Rig a, b; randomSettings(a); randomSettings(b); b.set(kDrift, 100); b.p.reset();
            auto x = a.run(in), y = b.run(in);
            check(difference(x, y) > 0.05 && peak(y) <= peak(in) * 1.02, "Drift loosens the repeats, bounded");
        }
        {   // A program change keeps the history: the next boundary edits with the new program.
            // The change lands 5000 frames into a step (Grid 1/8: 11025 frames); the next step
            // plays that step backwards, so the 5000 frames from before the change come last.
            Rig r; r.set(kMutation, 0); r.p.reset();
            r.run(signal(int(SR * 2) + 5000));
            r.p.setProgram(3);   // REVERSE Reverse Cut: every step the slice before it, backwards
            r.p.reset();         // the SDK calls reset() after setProgram()
            Audio zeros{size_t(SR)};
            auto out = r.run(zeros);
            check(peak(out, 12100, 17000) > 0.05 && peak(out, 0, 12000) < 1e-6,
                  "A program change keeps the history (the next edit plays audio from before it)");
            Rig q; q.set(kMutation, 0); q.p.reset();
            q.run(signal(int(SR * 2)));
            q.set(kMutation, 100); q.set(kRepeats, 1); q.set(kReverse, 100);
            q.p.reset();         // a resume or a state load: forget
            check(peak(q.run(zeros), 1000) == 0, "Any other reset forgets the history");
        }

        if (argc > 1)
        {
            const auto dry = drums();
            Rig r; r.p.setProgram(4); r.p.reset();
            const auto wet = r.run(dry, 128, 140);
            writeWav(std::string(argv[1]) + "/demo-dry.wav", dry);
            writeWav(std::string(argv[1]) + "/demo-shuffle.wav", wet);
            Audio comparison(dry.l.size() * 2);
            std::copy(dry.l.begin(), dry.l.end(), comparison.l.begin());
            std::copy(dry.r.begin(), dry.r.end(), comparison.r.begin());
            std::copy(wet.l.begin(), wet.l.end(), comparison.l.begin() + dry.l.size());
            std::copy(wet.r.begin(), wet.r.end(), comparison.r.begin() + dry.r.size());
            writeWav(std::string(argv[1]) + "/demo-before-after.wav", comparison);
            std::cout << "Rendered original 140 BPM drums: dry, Shuffle, and before/after.\n";
        }
        std::cout << "All " << passed << " regression checks passed.\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << "FAIL " << e.what() << '\n';
        return 1;
    }
}
