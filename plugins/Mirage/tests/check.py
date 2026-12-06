#!/usr/bin/env python3
"""Mirage sound checks: plays scores through tests/mirage_host.cpp (and tools/render for the CPU
figures) and measures the output.

Run from anywhere with the workspace venv, after building the plugin:
    .venv/bin/python -I plugins/Mirage/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

Most checks listen to one sine: Osc 1's saw and pulse off and its Sub on Sine, an octave under
the key (PLAIN). The checks, and what each one is really asking:

  tuning      Octave, Semi and Fine land on note x 2^(st/12 + ct/1200) for both oscillators; Osc2
              Key Off plays C1 shifted by its tuning whatever the key; Unison 2, 3 and 4 put
              their copies at the stated fractions of Detune, and Spread pans them apart.
  oscillators Saw harmonics fall as 1/n; Pulse's follow |sin(pi n PW)| / n at PW 50 and 25 %;
              Saw and Pulse mix at once; hard sync leaves only Osc 1's harmonics; the square sub
              is odd harmonics an octave down; the alias floor from C1 to C8.
  polymod     F Env into Osc 1's pitch (+-36 st at 100 %), pulse width (+45 points) and cutoff
              (+5 octaves) with the toggles; Osc 2 into Osc 1's frequency (linear FM, index 1.5 at
              100 %) and into the cutoff (+-3 octaves).
  instability Drift: each oscillator of each card wanders on its own, 10 ct RMS at 100 % and
              slow; Vintage: successive notes land on different cards, each with its fixed
              tuning (+-15 ct), cutoff and envelope speed, and nothing at 0; Wobble: the tape's
              wow at its rate and depth, free or locked to the song; Flutter: fast and small.
  filter      LP 24 and LP 12 slopes, SVF's morph from LP through a notch to HP, the high pass,
              Key Track, Env Amt and Vel>Filter as cutoff moves, resonance 100 % self-oscillates.
  envelopes   Attack, Decay, Sustain and Release land in their times (RC curves); the filter
              envelope peaks at F Attack; Vel Sens scales the level by 1 - sens x (1 - vel).
  matrix      Sources with the right sign and scale (on Pitch: 100 % = 24 st), each destination
              doing what the same amount on its knob does; Noise into Pitch is per sample.
  lfo         LFO 1 synced restarts with each note and turns at the division; LFO 2 synced
              locks to the song position; LFO1 Delay fades LFO 1 in over its time.
  ensemble    Off is the dry signal; Ens Mix 0 is the dry signal in every mode; I, II and I+II
              sweep their two lines in antiphase at 0.513, 0.863 and 9.75 Hz; Drift is wide.
  voicing     Mono retriggers, Legato does not, last-note priority, Glide reaches 95 % in its
              time; a free voice does not glide, a stolen one glides from where it was.
  pedal, steal, bend, controllers   As Strata's.
  unison      Copies before voices: a patch whose cards fill the CPU budget still plays every
              note of an eight-note chord, on fewer copies; four notes keep all four copies.
  recall      Every program, traced out of the plugin and set again by name, gives the same
              parameters and the same sound, sample for sample; program 0 is Init and equals
              the defaults; a program change keeps Steal and Dice Mode; the names are "TAG Name".
  distinct    Every two programs differ in at least two parameters.
  clicks      No knob move, mode change, program change or steal clicks; a planted click of
              -60 dB is found.
  bounded     Resonance 100 % with Drive 100 % and a loud stack, every filter: finite, bounded.
  programs    Every program with 4 and 8 notes at velocity 100 and 127: finite, under 0 dBFS, not
              silent, no DC; the bank's loudness within 6 dB of the median; 40 random patches.
  dice        Dice in each mode: only what the mode names moves; Output, Mode, Steal, Bend and
              Dice Mode never move; the button springs back; every roll sounds.
  cpu         Init with an 8-note chord within 0.3 %; the costliest program and the worst case
              within 0.6 %.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

import numpy as np
from scipy.signal import butter, hilbert, lfilter, sosfilt, sosfiltfilt
from scipy.signal.windows import blackmanharris

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Mirage", "build", "native",
                   "mirage.dylib" if sys.platform == "darwin" else "mirage.so")
SR = 44100
CHUNK_HZ = SR / 16.0          # the control rate

OUT_DIR = None
OUT_KEEP = False
HOST = None
results = []

# One sine: Osc 1's waves off, its Sub (an octave under the key) on Sine, the ladder open, the
# envelopes square, no velocity.
PLAIN = ["Saw 1=0", "Pulse 1=0", "Sub=50", "Sub Wave=Sine", "Vel Sens=0", "Attack=0.5", "Decay=5", "Sustain=100",
         "Release=5"]
# Osc 1's saw alone at half level (under the ladder's input knee).
TONE = ["Level 1=50", "Vel Sens=0", "Attack=0.5", "Release=5"]
# White noise alone into the filter.
NOISE = ["Saw 1=0", "Noise=50", "Vel Sens=0", "Attack=0.5", "Release=5"]


def build():
    global HOST
    HOST = os.path.join(OUT_DIR, "mirage_host")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(SDK, "framework"),
                    os.path.join(HERE, "mirage_host.cpp"), "-o", HOST], check=True)


def run(name, events=(), sets=(), seconds=2.0, block=128, program=None, bpm=None, dump_end=False):
    """Plays a score; returns (stats, stereo float64 [n, 2]). With dump_end, stats["params"] holds
    every parameter as the render left it."""
    path = os.path.join(OUT_DIR, name + ".f32")
    cmd = [HOST, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path]
    if dump_end:
        cmd.append("--dump-end")
    if program is not None:
        cmd += ["--program", str(program)]
    if bpm is not None:
        cmd += ["--bpm", str(bpm)]
    for s in sets:
        cmd += ["--set", s]
    cmd += list(events)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("mirage_host failed: %s\n%s" % (" ".join(cmd), p.stderr))
    lines = p.stdout.strip().splitlines()
    stats = json.loads(lines[-1])
    if dump_end:
        stats["params"] = json.loads(lines[-2])
    x = np.fromfile(path, dtype=np.float32).astype(np.float64).reshape(-1, 2)
    if not OUT_KEEP:
        os.remove(path)
    return stats, x


def note(n, t0=0.0, t1=None, vel=100):
    ev = ["%g:on:%d:%d" % (t0, n, vel)]
    if t1 is not None:
        ev.append("%g:off:%d" % (t1, n))
    return ev


def held(notes, seconds, vel=100, t0=0.0):
    ev = []
    for n in notes:
        ev += note(n, t0, seconds, vel)
    return ev


def mod(i, src, dst, amt):
    return ["Mod %d Src=%s" % (i, src), "Mod %d Dst=%s" % (i, dst), "Mod %d Amt=%.6g" % (i, amt)]


def db(x):
    return 20.0 * np.log10(max(float(x), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


def mono(x):
    return 0.5 * (x[:, 0] + x[:, 1])


def seg(x, t0, t1):
    return x[int(t0 * SR):int(t1 * SR)]


def report(name, ok, **numbers):
    results.append((name, ok, numbers))

    def f(v):
        if isinstance(v, (float, np.floating)):
            return "%.4g" % v
        if isinstance(v, (list, tuple)):
            return "[" + " ".join(f(u) for u in v) + "]"
        return str(v)
    print("%-34s %s  %s" % (name, "PASS" if ok else "FAIL", ", ".join("%s=%s" % (k, f(v)) for k, v in numbers.items())),
          flush=True)


def hz(n):
    return 440.0 * 2.0 ** ((n - 69) / 12.0)


def spectrum(y):
    """Power spectrum with a Blackman-Harris window (side lobes -92 dB)."""
    w = blackmanharris(len(y))
    p = np.abs(np.fft.rfft(y * w)) ** 2
    return np.fft.rfftfreq(len(y), 1.0 / SR), p / (np.sum(w) ** 2 / 4.0)


def line(f, p, at, half=None):
    """Power of the spectral line at `at` (sum over its main lobe)."""
    df = f[1] - f[0]
    half = half if half is not None else 4.5 * df
    m = (f >= at - half) & (f <= at + half)
    return float(np.sum(p[m]))


def peak_freq(y, lo=10.0, hi=20000.0):
    """Frequency of the strongest line (Gaussian interpolation on a zero-padded FFT)."""
    n = len(y)
    X = np.abs(np.fft.rfft(y * np.hanning(n), 8 * n))
    f = np.fft.rfftfreq(8 * n, 1.0 / SR)
    m = (f >= lo) & (f <= hi)
    i = int(np.argmax(np.where(m, X, 0.0)))
    a, b, c = np.log(X[i - 1] + 1e-30), np.log(X[i] + 1e-30), np.log(X[i + 1] + 1e-30)
    d = 0.5 * (a - c) / (a - 2 * b + c)
    return float(f[i] + d * (f[1] - f[0]))


def cents(f, ref):
    return 1200.0 * np.log2(f / ref)


def harmonics(y, f0, count):
    """Amplitudes of harmonics 1..count of f0."""
    f, p = spectrum(y)
    return np.array([np.sqrt(2.0 * line(f, p, k * f0)) for k in range(1, count + 1)])


def inst_freq(y, smooth_ms=3.0):
    """Instantaneous frequency of one sine (Hilbert), smoothed; one value per sample."""
    ph = np.unwrap(np.angle(hilbert(y)))
    f = np.diff(ph) * SR / (2 * np.pi)
    k = max(1, int(smooth_ms * 1e-3 * SR))
    return np.convolve(f, np.ones(k) / k, mode="same")


def sub_cents(x, n, t0=0.3, t1=1.3, lo=10.0, hi=20000.0):
    """The sub's pitch against key n an octave down, in cents."""
    return cents(peak_freq(seg(mono(x), t0, t1), lo, hi), hz(n - 12))


def dev_cents(y, ref_hz, t0, t1, lo=1 / 1.6, hi=1.6):
    """The pitch of a single sine, in cents against ref_hz, sample by sample from t0 to t1. The
    sine is band-passed first (zero phase, ref x lo .. ref x hi): the ladder's input knee gives it
    a third harmonic near -46 dB, which alone would swing the reading by 5 ct RMS."""
    y = sosfiltfilt(butter(3, [ref_hz * lo, ref_hz * hi], "bandpass", fs=SR, output="sos"), y)
    return cents(np.maximum(seg(inst_freq(y), t0, t1), 1.0), ref_hz)


def times(t0, t1):
    return np.arange(int(t0 * SR), int(t1 * SR)) / SR


def fit_sine(y, f, t):
    """Amplitude and phase in degrees of the best y ~ A sin(2 pi f t + phase) + c."""
    m = np.column_stack([np.sin(2 * np.pi * f * t), np.cos(2 * np.pi * f * t), np.ones_like(t)])
    c = np.linalg.lstsq(m, y, rcond=None)[0]
    return float(np.hypot(c[0], c[1])), float(np.degrees(np.arctan2(c[1], c[0])))


def amp_env(y, smooth_ms=1.0):
    a = np.abs(hilbert(y))
    k = max(1, int(smooth_ms * 1e-3 * SR))
    return np.convolve(a, np.ones(k) / k, mode="same")


def env_db(y, frame_ms=2.0):
    n = int(frame_ms * 1e-3 * SR)
    m = len(y) // n
    r = np.sqrt(np.mean(np.square(y[: m * n].reshape(m, n)), axis=1))
    return 20 * np.log10(np.maximum(r, 1e-12))


def welch(y, n=4096):
    hop = n // 2
    w = np.hanning(n)
    frames = [y[i:i + n] * w for i in range(0, len(y) - n, hop)]
    p = np.mean([np.abs(np.fft.rfft(fr)) ** 2 for fr in frames], axis=0)
    return np.fft.rfftfreq(n, 1.0 / SR), p


def band_db(f, p, lo, hi):
    m = (f >= lo) & (f < hi)
    return 10 * np.log10(np.mean(p[m]) + 1e-30)


def same_sound(name, sets_a, sets_b, events, seconds=1.4, t0=0.3, t1=1.3):
    """How far (dB) render a is from render b: the RMS of their difference against b."""
    _, a = run(name + "_a", events, sets_a, seconds=seconds)
    _, b = run(name + "_b", events, sets_b, seconds=seconds)
    a, b = seg(a, t0, t1), seg(b, t0, t1)
    return db(rms((a - b).ravel()) / max(rms(b.ravel()), 1e-12))


# ------------------------------------------------------------------------------------ tuning

def check_tuning():
    worst = 0.0
    for o, s, c in ((1, 0, 0), (-1, 7, 0), (0, 0, 25), (0, -12, -50), (2, 3, 10)):
        _, x = run("tune1_%d_%d_%d" % (o, s, c), note(57, 0, 1.4),
                   PLAIN + ["Octave 1=%d" % o, "Semi 1=%d" % s, "Fine 1=%d" % c], seconds=1.4)
        worst = max(worst, abs(sub_cents(x, 57) - (1200 * o + 100 * s + c)))
    report("tuning_osc1", worst < 0.5, worst_cents=worst)

    worst = 0.0
    for o, s, c in ((1, 0, 0), (-1, 7, 0), (0, 0, -25), (0, 12, 50)):
        _, x = run("tune2_%d_%d_%d" % (o, s, c), note(57, 0, 1.4),
                   TONE + ["Level 1=0", "Level 2=50", "Octave 2=%d" % o, "Semi 2=%d" % s, "Fine 2=%d" % c], seconds=1.4)
        got = cents(peak_freq(seg(mono(x), 0.3, 1.3), 20, 5000), hz(57))
        worst = max(worst, abs(got - (1200 * o + 100 * s + c)))
    report("tuning_osc2", worst < 0.5, worst_cents=worst)

    got = []
    for n in (48, 72):
        _, x = run("tune2_keyoff_%d" % n, note(n, 0, 1.4),
                   TONE + ["Level 1=0", "Level 2=50", "Osc2 Key=0", "Octave 2=2", "Semi 2=7"], seconds=1.4)
        got.append(cents(peak_freq(seg(mono(x), 0.3, 1.3), 20, 5000), hz(24 + 24 + 7)))
    report("osc2_key_off", max(abs(g) for g in got) < 0.5, cents_off_c1_plus_31st=got)

    # Unison: Detune 100 ct, Spread 0: the copies' subs at the stated offsets, nothing else.
    want = {2: [-50, 50], 3: [0, -50, 50], 4: [-50, 50, -100 / 6.0, 100 / 6.0]}
    worst, extra = 0.0, 0
    for u, offs in want.items():
        _, x = run("unison_%d" % u, note(81, 0, 3.4), PLAIN + ["Unison=%d" % u, "Detune=100", "Spread=0"], seconds=3.4)
        f, p = spectrum(seg(mono(x), 0.3, 3.3))
        ref = hz(69)
        m = (f > ref * 0.9) & (f < ref * 1.1)
        top = p[m].max()
        peaks = [k for k in np.where(m)[0] if p[k] > top * 10 ** (-2.0) and p[k] >= p[k - 1] and p[k] >= p[k + 1]]
        found = sorted(cents(f[k], ref) for k in peaks)
        extra += max(0, len(found) - len(offs))
        for o in offs:
            worst = max(worst, min(abs(o - g) for g in found))
    report("unison_detune_offsets", worst < 2.0 and extra == 0, worst_cents=worst, extra_lines=extra)

    # Spread 100 with two copies: the one detuned down is hard left, the one up hard right.
    _, x = run("unison_spread", note(81, 0, 2.4), PLAIN + ["Unison=2", "Detune=100", "Spread=100"], seconds=2.4)
    fL, pL = spectrum(seg(x[:, 0], 0.3, 2.3))
    _, pR = spectrum(seg(x[:, 1], 0.3, 2.3))
    lo, hi = hz(69) * 2 ** (-50 / 1200.0), hz(69) * 2 ** (50 / 1200.0)
    sepL = 10 * np.log10(line(fL, pL, lo) / line(fL, pL, hi))
    sepR = 10 * np.log10(line(fL, pR, hi) / line(fL, pR, lo))
    report("unison_spread_pans_copies", sepL > 40 and sepR > 40, left_low_over_high_db=sepL, right_high_over_low_db=sepR)


# ------------------------------------------------------------------------------------ oscillators

def alias_floor(y, f0, top=16000.0):
    """Strongest line below `top` that is not a harmonic of f0, against the strongest line, dB."""
    f, p = spectrum(y)
    df = f[1] - f[0]
    harm = np.zeros(len(f), bool)
    for c in np.arange(1, int(SR / 2 / f0) + 1) * f0:
        harm |= np.abs(f - c) <= 5.0 * df + 2e-4 * c
    band = (~harm) & (f > 20.0) & (f < top)
    return db(np.sqrt(p[band].max() / p.max()))


def check_oscillators():
    f0 = hz(48)
    _, x = run("osc_saw", note(48, 0, 1.4), TONE, seconds=1.4)
    a = harmonics(seg(mono(x), 0.3, 1.3), f0, 8)
    err = max(abs(db(a[k] * (k + 1) / a[0])) for k in range(8))
    report("saw_harmonics_1_over_n", err < 0.8, worst_db=err)

    for pw in (50, 25):
        _, x = run("osc_pulse_%d" % pw, note(48, 0, 1.4), TONE + ["Saw 1=0", "Pulse 1=100", "PW 1=%d" % pw], seconds=1.4)
        a = harmonics(seg(mono(x), 0.3, 1.3), f0, 8)
        want = np.array([abs(np.sin(np.pi * k * pw / 100.0)) / k for k in range(1, 9)])
        live = want > 0.05 * want[0]
        err = max(abs(db(a[k] / a[0]) - db(want[k] / want[0])) for k in range(8) if live[k])
        gone = max([db(a[k] / a[0]) for k in range(8) if not live[k]] + [-200])
        report("pulse_%d_harmonics" % pw, err < 1.0 and gone < -35, worst_db=err, missing_harmonics_db=gone)

    _, s = run("osc_mix_saw", note(48, 0, 1.4), TONE + ["Level 1=25"], seconds=1.4)
    _, p = run("osc_mix_pulse", note(48, 0, 1.4), TONE + ["Level 1=25", "Saw 1=0", "Pulse 1=100"], seconds=1.4)
    _, b = run("osc_mix_both", note(48, 0, 1.4), TONE + ["Level 1=25", "Pulse 1=100"], seconds=1.4)
    d = db(rms(seg(b - s - p, 0.3, 1.3).ravel()) / rms(seg(b, 0.3, 1.3).ravel()))
    report("saw_and_pulse_mix", d < -30, both_minus_sum_db=d)

    # Hard sync: Osc 2 alone at +7 st synced to Osc 1 has only Osc 1's harmonics.
    _, x = run("osc_sync", note(48, 0, 1.4), TONE + ["Level 1=0", "Level 2=50", "Semi 2=7", "Sync=1"], seconds=1.4)
    fl = alias_floor(seg(mono(x), 0.3, 1.3), f0, top=4000.0)
    _, x = run("osc_nosync", note(48, 0, 1.4), TONE + ["Level 1=0", "Level 2=50", "Semi 2=7"], seconds=1.4)
    off = alias_floor(seg(mono(x), 0.3, 1.3), f0, top=4000.0)
    report("hard_sync_locks_to_osc1", fl < -40 and off > -10, synced_non_harmonic_db=fl, unsynced_db=off)

    _, x = run("osc_subsq", note(60, 0, 1.4), TONE + ["Saw 1=0", "Sub=100", "Sub Wave=Square"], seconds=1.4)
    a = harmonics(seg(mono(x), 0.3, 1.3), hz(48), 6)
    ok = all(abs(db(a[k] / a[0]) - db(1.0 / (k + 1))) < 1.0 for k in (2, 4)) and max(db(a[k] / a[0]) for k in (1, 3, 5)) < -35
    report("sub_square_odd_octave_down", ok, harmonics_db=[round(db(v / a[0]), 1) for v in a])
    _, x = run("osc_subsine", note(60, 0, 1.4), PLAIN, seconds=1.4)
    a = harmonics(seg(mono(x), 0.3, 1.3), hz(48), 6)
    report("sub_sine_one_line", max(db(v / a[0]) for v in a[1:]) < -40, worst_harmonic_db=max(db(v / a[0]) for v in a[1:]))

    floors = []
    ev = []
    for k, n in enumerate(range(24, 109, 12)):
        ev += note(n, 0.6 * k, 0.6 * k + 0.45)
    _, x = run("osc_alias", ev, TONE, seconds=0.6 * 8)
    for k, n in enumerate(range(24, 109, 12)):
        floors.append(alias_floor(seg(mono(x), 0.6 * k + 0.05, 0.6 * k + 0.45), hz(n)))
    report("saw_alias_floor_c1_c8", max(floors[:6]) < -45 and max(floors) < -33,
           floor_db=[round(v, 1) for v in floors])


# ------------------------------------------------------------------------------------ poly mod

PM_ENV_ON = ["F Attack=0.5", "F Decay=10000", "F Sustain=100"]


def check_polymod():
    got = {}
    for amt, toggle in ((50, 1), (-50, 1), (50, 0)):
        _, x = run("pm_env_pitch_%d_%d" % (amt, toggle), note(57, 0, 1.4),
                   PLAIN + PM_ENV_ON + ["PM Env=%d" % amt, "PM>Pitch=%d" % toggle], seconds=1.4)
        got[(amt, toggle)] = sub_cents(x, 57, 0.3, 1.3, 20, 10000)
    ok = abs(got[(50, 1)] - 1800) < 3 and abs(got[(-50, 1)] + 1800) < 3 and abs(got[(50, 0)]) < 1
    report("pm_env_into_pitch", ok, cents_plus50_minus50_off=list(got.values()), want=[1800, -1800, 0])

    # Into PW: Pulse 1 at 50 %, PM Env 50 -> PW 72.5 %: the 2nd harmonic 3.75 dB under the 1st.
    _, x = run("pm_env_pw", note(48, 0, 1.4), TONE + PM_ENV_ON + ["Saw 1=0", "Pulse 1=100", "PM Env=50", "PM>Pitch=0",
                                                               "PM>PW=1"], seconds=1.4)
    a = harmonics(seg(mono(x), 0.3, 1.3), hz(48), 2)
    want = db(abs(np.sin(2 * np.pi * 0.725)) / 2 / abs(np.sin(np.pi * 0.725)))
    report("pm_env_into_pw", abs(db(a[1] / a[0]) - want) < 0.5, h2_re_h1_db=db(a[1] / a[0]), want=want)

    d = same_sound("pm_env_filter", NOISE + PM_ENV_ON + ["Cutoff=500", "PM Env=40", "PM>Pitch=0", "PM>Filter=1"],
                   NOISE + PM_ENV_ON + ["Cutoff=2000"], note(60, 0, 1.4))
    report("pm_env_into_cutoff", d < -40, diff_from_knob_db=d)

    # Osc 2 at 8.18 Hz (key off, C1 two octaves down), a square, unheard: Osc 1's frequency
    # alternates between x(1 + 0.3) and x(1 - 0.3) at PM Osc 2 = 20 %.
    osc2_lfo = ["Level 2=0", "Saw 2=0", "Pulse 2=100", "Osc2 Key=0", "Octave 2=-2"]
    _, x = run("pm_osc_pitch", note(69, 0, 1.4), PLAIN + osc2_lfo + ["PM Osc 2=20"], seconds=1.4)
    d = dev_cents(mono(x), hz(57), 0.3, 1.3)
    hi, lo = np.percentile(d, 90), np.percentile(d, 10)
    want = (cents(1.3, 1.0), cents(0.7, 1.0))
    report("pm_osc2_into_pitch", abs(hi - want[0]) < 15 and abs(lo - want[1]) < 15, cents_high_low=[hi, lo],
           want=list(want))

    _, x = run("pm_osc_filter", note(60, 0, 1.4), NOISE + osc2_lfo + ["Cutoff=1000", "PM Osc 2=33", "PM>Pitch=0",
                                                                      "PM>Filter=1"], seconds=1.4)
    r = env_db(sosfilt(butter(4, 3000, "hp", fs=SR, output="sos"), mono(x)), 10.0)[30:130]
    swing = np.percentile(r, 90) - np.percentile(r, 10)
    report("pm_osc2_into_cutoff", swing > 20, hf_swing_db=swing, want="2 octaves x 24 dB/oct, smeared")


# ------------------------------------------------------------------------------------ instability

def check_instability():
    # Drift: one oscillator's wander, alone.
    _, x = run("drift_100", note(57, 0, 12.5), PLAIN + ["Drift=100"], seconds=12.5)
    d = dev_cents(mono(x), hz(45), 1.0, 12.0)
    d = d - d.mean()
    f, p = welch(d[:: 64], 256)
    fs = SR / 64.0
    f = f * (fs / SR)
    slow = np.sum(p[f < 3.0]) / np.sum(p)
    _, x0 = run("drift_0", note(57, 0, 3.0), PLAIN, seconds=3.0)
    d0 = dev_cents(mono(x0), hz(45), 1.0, 2.9)
    report("drift_wander", 4 < rms(d) < 16 and slow > 0.9 and rms(d0 - d0.mean()) < 1.0, rms_cents=rms(d),
           share_below_3hz=slow, rms_at_0=rms(d0 - d0.mean()))

    # Two copies of one note, panned apart, Detune 0: each card drifts on its own.
    _, x = run("drift_cards", note(57, 0, 12.5), PLAIN + ["Drift=100", "Unison=2", "Detune=0", "Spread=100"], seconds=12.5)
    dl = dev_cents(x[:, 0], hz(45), 1.0, 12.0)
    dr = dev_cents(x[:, 1], hz(45), 1.0, 12.0)
    report("drift_each_card_its_own", rms(dl - dr) > 5, rms_left_minus_right_cents=rms(dl - dr))

    # Vintage: the same key eight times; successive notes land on successive cards.
    ev = []
    for k in range(8):
        ev += note(57, 0.5 * k, 0.5 * k + 0.4)
    offs = {}
    for v in (0, 100):
        _, x = run("vintage_%d" % v, ev, PLAIN + ["Vintage=%d" % v], seconds=4.0)
        offs[v] = [sub_cents(x, 57, 0.5 * k + 0.1, 0.5 * k + 0.4) for k in range(8)]
    o = np.array(offs[100])
    report("vintage_tuning_per_card", np.ptp(o) > 8 and np.abs(o).max() < 15.5 and np.ptp(offs[0]) < 0.3,
           cents=[round(c, 1) for c in o], spread_at_0=np.ptp(offs[0]))

    # Vintage moves each card's cutoff (a dark saw: the level above 2 kHz) and envelope speed.
    lv, tp = [], []
    for k in range(8):
        pass
    _, x = run("vintage_cut", ev, TONE + ["Vintage=100", "Cutoff=800", "Attack=200", "Sustain=100"], seconds=4.0)
    hp = sosfilt(butter(4, 2000, "hp", fs=SR, output="sos"), mono(x))
    e = amp_env(mono(x), 5.0)
    for k in range(8):
        lv.append(db(rms(seg(hp, 0.5 * k + 0.3, 0.5 * k + 0.4))))
        s = seg(e, 0.5 * k, 0.5 * k + 0.4)
        tp.append(np.argmax(s > 0.9 * s.max()) / SR)
    report("vintage_cutoff_and_envelope_per_card", np.ptp(lv) > 3 and max(tp) / min(tp) > 1.1,
           hf_level_spread_db=np.ptp(lv), attack_ratio=max(tp) / min(tp))

    # Wobble at 1 Hz: a 60 ct wow (its depth wanders +-30 %); synced at 1/4 and 120 bpm, 2 Hz
    # locked to the song (phase 0 on the beat, whenever the note starts).
    _, x = run("wobble_free", note(57, 0, 6.0), PLAIN + ["Wobble=100", "Wob Rate=1"], seconds=6.0)
    amp, _ = fit_sine(dev_cents(mono(x), hz(45), 0.5, 5.5), 1.0, times(0.5, 5.5))
    _, x = run("wobble_sync", note(57, 0.37, 6.0), PLAIN + ["Wobble=100", "Wob Sync=1", "Wob Div=1/4"], seconds=6.0,
               bpm=120)
    amp2, ph = fit_sine(dev_cents(mono(x), hz(45), 0.5, 5.5), 2.0, times(0.5, 5.5))
    report("wobble_wow", 35 < amp < 85 and 35 < amp2 < 85 and abs(ph) < 15, free_1hz_depth_cents=amp,
           synced_2hz_depth_cents=amp2, phase_to_song_deg=ph)

    _, x = run("flutter", note(57, 0, 8.0), PLAIN + ["Flutter=100"], seconds=8.0)
    d = dev_cents(mono(x), hz(45), 0.5, 7.5)
    d = d - d.mean()
    fast = rms(sosfilt(butter(2, 1.0, "hp", fs=SR, output="sos"), d))
    report("flutter", 5 < rms(d) < 25 and fast > 2, rms_cents=rms(d), above_1hz_rms_cents=fast)


# ------------------------------------------------------------------------------------ filter

def response(name, sets, notes=(60,), seconds=4.0, vel=100):
    """Output spectrum over the input noise spectrum (the same seed: the filter's response)."""
    _, x = run(name, held(notes, seconds, vel), NOISE + sets, seconds=seconds)
    _, ref = run(name + "_ref", held(notes, seconds, vel), NOISE + ["Cutoff=20000"], seconds=seconds)
    f, p = welch(seg(mono(x), 0.2, seconds))
    _, r = welch(seg(mono(ref), 0.2, seconds))
    return f, 10 * np.log10((p + 1e-30) / (r + 1e-30))


def at(f, h, hz_):
    return float(np.interp(np.log(hz_), np.log(f[1:]), h[1:]))


def check_filter():
    f, h = response("filt_lp24", ["Cutoff=1000"])
    slope24 = at(f, h, 4000) - at(f, h, 8000)
    f, h = response("filt_lp12", ["Cutoff=1000", "Filter=LP 12"])
    slope12 = at(f, h, 4000) - at(f, h, 8000)
    report("ladder_slopes", abs(slope24 - 24) < 3 and abs(slope12 - 12) < 2, lp24_db_per_oct=slope24,
           lp12_db_per_oct=slope12)

    rows = {}
    for m in (0, 50, 100):
        f, h = response("filt_svf_%d" % m, ["Cutoff=1000", "Filter=SVF", "Morph=%d" % m])
        rows[m] = (at(f, h, 125), at(f, h, 1000), at(f, h, 8000))
    ok = (rows[0][0] > -1 and rows[0][2] < -30 and rows[100][0] < -30 and rows[100][2] > -1 and
          rows[50][1] < min(rows[50][0], rows[50][2]) - 15)
    report("svf_morph_lp_notch_hp", ok, lp=rows[0], notch=rows[50], hp=rows[100], at_hz="125 1000 8000")

    f, h = response("filt_hpf", ["Low Cut=500"])
    report("hpf_pre", at(f, h, 125) < -10 and abs(at(f, h, 4000)) < 0.5, at_125_db=at(f, h, 125),
           at_4k_db=at(f, h, 4000))

    def crossing(f, h, level):
        m = (f > 50) & (f < 15000)
        k = np.where(m & (h < level))[0][0]
        return float(f[k])
    f, h = response("filt_kt60", ["Cutoff=1000", "Key Track=100"], notes=(60,))
    c60 = crossing(f, h, -12)
    f, h = response("filt_kt72", ["Cutoff=1000", "Key Track=100"], notes=(72,))
    c72 = crossing(f, h, -12)
    report("key_track_100", abs(c72 / c60 - 2) < 0.15, cutoff_ratio_c5_c4=c72 / c60)

    d = same_sound("filt_env", NOISE + PM_ENV_ON + ["Cutoff=100", "Env Amt=100"], NOISE + ["Cutoff=3200"], note(60, 0, 1.4))
    d2 = same_sound("filt_env_neg", NOISE + PM_ENV_ON + ["Cutoff=4000", "Env Amt=-40"], NOISE + ["Cutoff=1000"],
                    note(60, 0, 1.4))
    d3 = same_sound("filt_velf", NOISE + PM_ENV_ON + ["Cutoff=100", "Env Amt=100", "Vel>Filter=100"],
                    NOISE + ["Cutoff=%.6g" % (100 * 2 ** (5 * 64 / 127.0))], note(60, 0, 1.4, vel=64))
    report("env_amt_and_vel_filter", max(d, d2, d3) < -40, plus100_db=d, minus40_db=d2, vel64_db=d3)

    _, x = run("filt_selfosc", note(60, 0, 2.0), ["Saw 1=0", "Cutoff=1000", "Resonance=100"], seconds=2.0)
    y = seg(mono(x), 0.8, 1.9)
    report("ladder_self_oscillates", db(rms(y)) > -40 and abs(cents(peak_freq(y, 200, 5000), 1000)) < 100,
           level_dbfs=db(rms(y)), cents_off_cutoff=cents(peak_freq(y, 200, 5000), 1000))


# ------------------------------------------------------------------------------------ envelopes

def check_envelopes():
    sets = PLAIN + ["Attack=200", "Decay=300", "Sustain=50", "Release=400"]
    _, x = run("env_amp", note(69, 0, 1.5), sets, seconds=2.5)
    e = amp_env(mono(x))
    top = e[: int(0.6 * SR)].max()
    t_peak = np.argmax(e[: int(0.6 * SR)]) / SR
    sus = np.median(e[int(1.0 * SR):int(1.4 * SR)])
    at_decay = e[int((t_peak + 0.3) * SR)]
    rel_from = np.median(e[int(1.4 * SR):int(1.5 * SR)])
    after = e[int(1.5 * SR):]
    t60 = np.where(after < rel_from * 1e-3)[0][0] / SR
    # Release heads for -0.1 and arrives at 0 in its time: from 50 %, -60 dB comes at 0.745 of it.
    want60 = 0.4 * np.log((0.5e-3 + 0.1) / 0.6) / np.log(0.1 / 1.1)
    ok = (abs(t_peak - 0.2) < 0.012 and abs(db(sus / top) + 6.02) < 0.2 and abs(db(at_decay / sus)) < 0.3 and
          abs(t60 / want60 - 1) < 0.05)
    report("amp_envelope", ok, attack_s=t_peak, sustain_db=db(sus / top), at_decay_end_db=db(at_decay / sus),
           release_minus60_s=t60, release_want_s=want60)

    _, x = run("env_filter", note(60, 0, 1.5), NOISE + ["Cutoff=100", "Env Amt=100", "F Attack=300", "F Decay=2000",
                                                       "F Sustain=0"], seconds=1.5)
    r = env_db(sosfilt(butter(4, 2000, "hp", fs=SR, output="sos"), x[:, 0]), 10.0)
    t_peak = (np.argmax(r) + 0.5) * 0.01
    report("filter_envelope", abs(t_peak - 0.3) < 0.03, peak_s=t_peak)

    levels = {}
    for vs in (0, 50, 100):
        for v in (127, 64):
            _, x = run("vel_%d_%d" % (vs, v), note(69, 0, 0.8, v), PLAIN + ["Vel Sens=%d" % vs], seconds=0.8)
            levels[(vs, v)] = rms(seg(mono(x), 0.2, 0.7))
    got = {vs: db(levels[(vs, 64)] / levels[(vs, 127)]) for vs in (0, 50, 100)}
    want = {vs: db(1 - vs / 100.0 * (1 - 64 / 127.0)) for vs in (0, 50, 100)}
    report("vel_sens", all(abs(got[k] - want[k]) < 0.1 for k in got), vel64_re_127_db=[round(got[k], 2) for k in got],
           want=[round(want[k], 2) for k in want])


# ------------------------------------------------------------------------------------ matrix

def check_matrix():
    # Sources on Pitch (100 % = 24 st): constant ones by their value, signs kept.
    rows = []
    for src, amt, vel, n, want in (("Velocity", 10, 127, 57, 240.0), ("Velocity", -10, 64, 57, -240 * 64 / 127.0),
                                   ("Key", 10, 100, 81, 240 * 21 / 48.0), ("F Env", 10, 100, 57, 240.0),
                                   ("Amp Env", -5, 100, 57, -120.0)):
        _, x = run("mx_src_%s_%d" % (src.replace(" ", ""), amt), note(n, 0, 1.4, vel),
                   PLAIN + PM_ENV_ON + mod(1, src, "Pitch", amt), seconds=1.4)
        rows.append((src, sub_cents(x, n), want))
    report("matrix_sources_on_pitch", all(abs(g - w) < 1.5 for _, g, w in rows),
           cents=[round(g, 1) for _, g, _ in rows], want=[round(w, 1) for _, _, w in rows])

    ev = []
    for k in range(6):
        ev += note(57, 0.4 * k, 0.4 * k + 0.35)
    _, x = run("mx_src_random", ev, PLAIN + mod(1, "Random", "Pitch", 50 / 24.0), seconds=2.4)
    offs = [sub_cents(x, 57, 0.4 * k + 0.1, 0.4 * k + 0.33) for k in range(6)]
    report("matrix_src_random", min(offs) > -1 and max(offs) < 51 and np.ptp(offs) > 10, cents=[round(o) for o in offs],
           want="0..50, a new one per note")

    _, x = run("mx_lfo2_neg", note(69, 0, 2.4), PLAIN + mod(1, "LFO 2", "Pitch", -10) + ["LFO2 Rate=2",
                                                                                         "LFO2 Shape=Sine"], seconds=2.4)
    amp, ph = fit_sine(dev_cents(mono(x), hz(57), 0.3, 2.3), 2.0, times(0.3, 2.3))
    report("matrix_src_lfo2", abs(amp / 240 - 1) < 0.04, depth_cents=amp, want=240.0)

    # Destinations against their knobs (Velocity at 127 is a constant 1).
    tests = [("pw1", TONE + ["Saw 1=0", "Pulse 1=100", "PW 1=50"] + mod(1, "Velocity", "PW 1", -40),
              TONE + ["Saw 1=0", "Pulse 1=100", "PW 1=30"]),
             ("cutoff", NOISE + ["Cutoff=500"] + mod(1, "Velocity", "Cutoff", 20), NOISE + ["Cutoff=1000"]),
             ("reso", TONE + ["Cutoff=800", "Resonance=20"] + mod(1, "Velocity", "Reso", 30),
              TONE + ["Cutoff=800", "Resonance=50"]),
             ("morph", NOISE + ["Filter=SVF", "Cutoff=1000"] + mod(1, "Velocity", "Morph", 60),
              NOISE + ["Filter=SVF", "Cutoff=1000", "Morph=60"]),
             ("sub", TONE + ["Saw 1=0", "Sub=20"] + mod(1, "Velocity", "Sub", 30), TONE + ["Saw 1=0", "Sub=50"]),
             ("noise", NOISE + ["Noise=20"] + mod(1, "Velocity", "Noise", 30), NOISE + ["Noise=50"]),
             ("pitch2", TONE + ["Level 1=0", "Level 2=50"] + mod(1, "Velocity", "Pitch 2", 700 / 24.0),
              TONE + ["Level 1=0", "Level 2=50", "Semi 2=7"]),
             ("polymod", PLAIN + PM_ENV_ON + ["PM Env=20"] + mod(1, "Velocity", "PolyMod", 50),
              PLAIN + PM_ENV_ON + ["PM Env=30"])]
    worst = []
    for name, a, b in tests:
        worst.append((round(same_sound("mx_dst_" + name, a, b, note(57, 0, 1.4, 127)), 1), name))
    report("matrix_destinations_match_knobs", max(w for w, _ in worst) < -40, diff_db=[w for w, _ in worst],
           dests=[n for _, n in worst])

    _, x = run("mx_dst_amp", note(57, 0, 1.4, 127), PLAIN + mod(1, "Velocity", "Amp", -50), seconds=1.4)
    _, r = run("mx_dst_amp_ref", note(57, 0, 1.4, 127), PLAIN, seconds=1.4)
    amp = db(rms(seg(x, 0.3, 1.3).ravel()) / rms(seg(r, 0.3, 1.3).ravel()))
    _, x = run("mx_dst_pan", note(57, 0, 1.4, 127), PLAIN + mod(1, "Velocity", "Pan", -100), seconds=1.4)
    pan = db(rms(seg(x[:, 1], 0.3, 1.3)) / rms(seg(x[:, 0], 0.3, 1.3)))
    report("matrix_amp_and_pan", abs(amp + 6.02) < 0.1 and pan < -60, amp_minus50_db=amp, pan_left_r_over_l_db=pan)

    _, x = run("mx_dst_lfo1rate", note(69, 0, 2.4, 127), PLAIN + mod(1, "LFO 1", "Pitch", 2) +
               mod(2, "Velocity", "LFO1 Rate", 100 / 3.0) + ["LFO1 Rate=1"], seconds=2.4)
    d = dev_cents(mono(x), hz(57), 0.3, 2.3)
    got = peak_freq(np.repeat(d - d.mean(), 1), 0.3, 30.0)
    report("matrix_lfo1_rate", abs(got / 2.0 - 1) < 0.02, lfo_hz=got, want=2.0)

    # Noise into Pitch is per sample: the sidebands have no notch at the control rate.
    _, x = run("mx_noise_pitch", note(69, 0, 4.0), PLAIN + mod(1, "Noise", "Pitch", 0.2), seconds=4.0)
    f, p = welch(seg(mono(x), 0.3, 3.9), 8192)
    f0 = hz(57)
    d = band_db(f, p, f0 + CHUNK_HZ - 40, f0 + CHUNK_HZ + 40) - 0.5 * (
        band_db(f, p, f0 + CHUNK_HZ / 1.25 - 40, f0 + CHUNK_HZ / 1.25 + 40) +
        band_db(f, p, f0 + CHUNK_HZ * 1.25 - 40, f0 + CHUNK_HZ * 1.25 + 40))
    report("matrix_noise_pitch_per_sample", d > -3, notch_at_control_rate_db=d)

    # Wheel and pressure (into Pitch, +6 st at full): channel, poly, the latest wins.
    ev = note(48, 0, 4.4) + note(64, 0, 4.4) + ["0.5:cp:127", "1.5:pp:48:0", "2.5:cp:0", "3.5:pp:64:127"]
    _, x = run("ctl_pressure", ev, PLAIN + mod(1, "Pressure", "Pitch", 25), seconds=4.4)
    want = [(600, 600), (0, 600), (0, 0), (0, 600)]
    got = []
    for i in range(4):
        y = seg(mono(x), 0.8 + i, 1.3 + i)
        got.append((round(cents(peak_freq(y, 60, 110), hz(36))), round(cents(peak_freq(y, 150, 260), hz(52)))))
    ok = all(abs(g[0] - w[0]) < 3 and abs(g[1] - w[1]) < 3 for g, w in zip(got, want))
    report("pressure_channel_poly_latest", ok, cents_c3_e4=got, want=want)
    _, x = run("ctl_wheel", note(69, 0, 1.0) + ["0.5:cc:1:127"], PLAIN + mod(1, "Wheel", "Pitch", 50), seconds=1.0)
    d = dev_cents(mono(x), hz(57), 0.45, 0.95, 0.7, 2.6)
    i63 = np.where(d > 1200 * (1 - np.exp(-1)))[0][0]
    t63 = (i63 / SR) - 0.05
    report("mod_wheel", 0.004 < t63 < 0.02 and abs(np.median(d[-SR // 10:]) - 1200) < 2, time_to_63pct_s=t63,
           final_cents=float(np.median(d[-SR // 10:])))


# ------------------------------------------------------------------------------------ LFO

def check_lfo():
    for bpm in (120, 90):
        rate = bpm / 60.0 * 2
        ev = note(69, 0.0, 0.7) + note(69, 0.83, 1.6)
        _, x = run("sync_lfo1_%d" % bpm, ev, PLAIN + mod(1, "LFO 1", "Pitch", 10) +
                   ["LFO1 Sync=1", "LFO1 Div=1/8", "LFO1 Shape=Sine"], seconds=1.7, bpm=bpm)
        rows = []
        for t0, t1 in ((0.05, 0.65), (0.88, 1.55)):
            amp, ph = fit_sine(dev_cents(mono(x), hz(57), t0, t1), rate, times(t0, t1) - (t0 - 0.05))
            rows.append((amp, ph))
        ok = all(abs(a / 240 - 1) < 0.04 and abs(p) < 12 for a, p in rows)
        report("lfo1_sync_1_8_at_%d" % bpm, ok, hz=rate, depth_cents=[r[0] for r in rows],
               phase_at_note_deg=[r[1] for r in rows])
    for bpm in (120, 90):
        rate = bpm / 60.0
        _, x = run("sync_lfo2_%d" % bpm, note(69, 0.37, 3.0), PLAIN + mod(1, "LFO 2", "Pitch", 10) +
                   ["LFO2 Sync=1", "LFO2 Div=1/4", "LFO2 Shape=Sine"], seconds=3.1, bpm=bpm)
        amp, ph = fit_sine(dev_cents(mono(x), hz(57), 0.5, 2.9), rate, times(0.5, 2.9))
        report("lfo2_sync_1_4_at_%d" % bpm, abs(amp / 240 - 1) < 0.04 and abs(ph) < 12, hz=rate, depth_cents=amp,
               phase_to_song_deg=ph)

    # LFO1 Delay 1 s: an S-curve fade-in, half depth at 0.5 s, full from 1 s.
    _, x = run("lfo1_delay", note(69, 0, 2.5), PLAIN + mod(1, "LFO 1", "Pitch", 10) + ["LFO1 Rate=8", "LFO1 Delay=1000"],
               seconds=2.5)
    d = dev_cents(mono(x), hz(57), 0.0, 2.5)
    depth = lambda t: fit_sine(d[int((t - 0.0625) * SR):int((t + 0.0625) * SR)], 8.0,
                               times(t - 0.0625, t + 0.0625))[0]
    early, mid, full = depth(0.1), depth(0.5), depth(1.8)
    report("lfo1_delay_fades_in", early < 0.1 * full and abs(mid / full - 0.5) < 0.1 and abs(full / 240 - 1) < 0.04,
           depth_at_0_1_0_5_1_8_s=[early, mid, full])


# ------------------------------------------------------------------------------------ ensemble

def check_ensemble():
    ev = held([48, 55, 64], 3.0)
    _, off = run("ens_off", ev, ["Ensemble=Off", "Ens Mix=100"], seconds=3.0)
    _, init = run("ens_init", ev, [], seconds=3.0)
    zero = []
    for m in ("I", "II", "I+II", "Drift"):
        _, x = run("ens_zero_" + m, ev, ["Ensemble=" + m, "Ens Mix=0"], seconds=3.0)
        zero.append(float(np.abs(x - init).max()))
    report("ensemble_off_and_mix_0_are_dry", np.abs(off - init).max() == 0.0 and max(zero) == 0.0,
           off_max_diff=float(np.abs(off - init).max()), mix0_max_diff=max(zero))

    # A sine through the two antiphase lines: |L - R| beats at twice the sweep rate (the sine low
    # enough that the sweep turns its phase by less than a quarter turn: 110 Hz for I and II).
    for m, rate, key in (("I", 0.513, 57), ("II", 0.863, 57), ("I+II", 9.75, 81)):
        secs = 12.0 if rate < 1 else 4.0
        _, x = run("ens_rate_" + m, note(key, 0, secs), PLAIN + ["Ensemble=" + m, "Ens Mix=100"], seconds=secs)
        side = env_db(seg(x[:, 0] - x[:, 1], 0.5, secs), 5.0)
        e = 10 ** (side / 20.0)
        n = len(e)
        X = np.abs(np.fft.rfft((e - e.mean()) * np.hanning(n), 16 * n))
        fr = np.fft.rfftfreq(16 * n, 0.005)
        k = int(np.argmax(np.where(fr > 0.3, X, 0)))
        report("ensemble_%s_sweep" % m.replace("+", "_"), abs(fr[k] / (2 * rate) - 1) < 0.05, beat_hz=float(fr[k]),
               want=2 * rate)

    _, x = run("ens_drift", ev, ["Ensemble=Drift", "Ens Mix=100"], seconds=3.0)
    y = seg(x, 0.5, 3.0)
    corr = float(np.corrcoef(y[:, 0], y[:, 1])[0, 1])
    report("ensemble_drift_wide", corr < 0.9 and np.abs(init - x).max() > 0.01, lr_correlation=corr)


# ------------------------------------------------------------------------------------ voicing

def check_voicing():
    adsr = ["Attack=200", "Decay=300", "Sustain=50"]
    ev = note(60, 0, 2.0) + note(64, 1.0, 2.0)
    rise = {}
    for m in ("Mono", "Legato"):
        _, x = run("voice_retrig_%s" % m, ev, PLAIN + adsr + ["Mode=" + m], seconds=2.0)
        e = env_db(mono(x), 20.0)          # 20 ms frames: the pitch step's blip in a Hilbert envelope averages out
        rise[m] = e[50:68].max() - np.median(e[42:49])
    report("mono_retriggers_legato_not", abs(rise["Mono"] - 6.02) < 0.6 and abs(rise["Legato"]) < 0.5,
           mono_rise_db=rise["Mono"], legato_rise_db=rise["Legato"])

    ev = note(60, 0, 2.0) + note(64, 0.5, 1.0)
    for m in ("Mono", "Legato"):
        _, x = run("voice_last_%s" % m, ev, PLAIN + ["Mode=" + m], seconds=2.0)
        got = [sub_cents(x, n, a, b) for n, a, b in ((60, 0.2, 0.45), (64, 0.7, 0.95), (60, 1.3, 1.9))]
        report("last_note_priority_%s" % m.lower(), max(abs(g) for g in got) < 2.0, cents_off=got)

    _, x = run("voice_glide", note(60, 0, 2.0) + note(72, 1.0, 2.0), PLAIN + ["Mode=Legato", "Glide=300"], seconds=2.0)
    s = 57 + dev_cents(mono(x), hz(57), 0.9, 1.6, 0.45, 1.6) / 100.0
    at_ = lambda t: float(s[int((t - 0.9) * SR)])
    want = (48 + 12 * (1 - np.exp(-1)), 48 + 12 * 0.95)
    got = (at_(1.1), at_(1.3))
    report("glide_300ms", max(abs(g - w) for g, w in zip(got, want)) < 0.15, semis_at_t3_t=got, want=want)

    _, x = run("voice_poly_free", note(60, 0, 0.5) + note(72, 1.0, 1.5), PLAIN + ["Glide=300"], seconds=1.5)
    got = sub_cents(x, 72, 1.02, 1.12)
    report("poly_free_voice_no_glide", abs(got) < 5, cents_off_20ms_in=got)
    keys = [36, 38, 40, 41, 43, 45, 47, 48]
    ev = []
    for i, n in enumerate(keys):
        ev += note(n, 0.01 * i, 2.0)
    ev += note(100, 1.0, 2.0)
    _, x = run("voice_poly_steal", ev, PLAIN + ["Glide=300", "Steal=Oldest"], seconds=2.0)
    y = sosfilt(butter(6, [600, 2500], "bandpass", fs=SR, output="sos"), mono(x))
    f = np.convolve(np.diff(np.unwrap(np.angle(hilbert(y)))) * SR / (2 * np.pi), np.ones(132) / 132, mode="same")
    p = lambda t: 69 + 12 * np.log2(f[int(t * SR)] / 440.0) + 12
    p3, pT = p(1.1), p(1.3)
    start = 100 - (100 - p3) / np.exp(-1)
    ok = min(abs(start - h) for h in keys) < 0.5 and abs(pT - (100 - 0.05 * (100 - start))) < 0.3
    report("poly_stolen_voice_glides", ok, glided_from=start, oldest=keys[0], semis_at_t=pT)


def present(x, notes, t0=1.3, t1=1.8):
    """Each key's sub line, in dB against the strongest."""
    y = seg(mono(x), t0, t1) * np.hanning(int((t1 - t0) * SR))
    spec = np.abs(np.fft.rfft(y))
    f = np.fft.rfftfreq(len(y), 1.0 / SR)
    ref = spec.max()
    return {n: db(spec[np.argmin(np.abs(f - hz(n - 12)))] / ref) for n in notes}


def check_steal():
    order = [53, 48, 60, 55, 50, 59, 52, 57]
    vels = {55: 30}
    base = PLAIN + ["Vel Sens=100"]

    def score(extra):
        ev = []
        for i, n in enumerate(order):
            ev += note(n, 0.02 * i, 2.0, vels.get(n, 100))
        return ev + extra

    expect = {"Released": 72, "Oldest": 53, "Newest": 57, "Quietest": 55, "Lowest": 48, "Highest": 60}
    for m, gone in expect.items():
        _, x = run("steal_" + m, score(note(72, 1.0, 2.0)), base + ["Steal=" + m], seconds=2.0)
        lv = present(x, order + [72])
        silent = [n for n in lv if lv[n] < -40.0]
        report("steal_" + m.lower(), silent == [gone], silent=silent, expected=gone)

    for m, cut in (("Poly 2", False), ("Poly", True)):
        _, x = run("steal_repeat_" + m, score(note(55, 1.0, 2.0)), base + ["Steal=Oldest", "Mode=" + m], seconds=2.0)
        lv = present(x, [53])
        report("steal_repeat_" + m.replace(" ", "").lower(), (lv[53] < -40.0) == cut, oldest_db=lv[53])

    chord = [48, 55, 60, 64]
    ev = held(chord, 3.0)
    for k in range(16):
        ev += note(72 + (k % 5) * 2, 0.2 + 0.1 * k, 0.25 + 0.1 * k)
    _, x = run("steal_overdub", ev, base + ["Release=3000"], seconds=3.0)
    _, alone = run("steal_overdub_chord", held(chord, 3.0), base + ["Release=3000"], seconds=3.0)
    a, b = present(x, chord, 2.2, 2.7), present(alone, chord, 2.2, 2.7)
    worst = min(a[n] - b[n] for n in chord)
    report("steal_overdub_keeps_chord", worst > -1.0, worst_chord_note_db=worst)


def check_pedal():
    for m in ("Poly", "Mono"):
        ev = note(69, 0, 0.3) + ["0.1:cc:64:127", "1.0:cc:64:0"]
        _, x = run("pedal_%s" % m, ev, PLAIN + ["Mode=" + m, "Release=50"], seconds=1.5)
        y = mono(x)
        hold = db(rms(seg(y, 0.6, 0.9)) / rms(seg(y, 0.1, 0.25)))
        after = db(rms(seg(y, 1.4, 1.5)) / rms(seg(y, 0.1, 0.25)))
        report("sustain_pedal_%s" % m.lower(), abs(hold) < 0.1 and after < -60, held_db=hold, after_release_db=after)


def check_bend():
    for rng, v, want in ((2, 8191, 200 * 8191 / 8192), (2, -8192, -200.0), (12, 8191, 1200 * 8191 / 8192),
                         (12, -8192, -1200.0), (0, 8191, 0.0)):
        _, x = run("bend_%d_%d" % (rng, v), ["0:bend:%d" % v] + note(69, 0, 1.4), PLAIN + ["Bend=%d" % rng], seconds=1.4)
        got = sub_cents(x, 69)
        report("bend_%d_%s" % (rng, "up" if v > 0 else "down"), abs(got - want) < 1.0, cents=got, want=want)


# ------------------------------------------------------------------------------------ unison and the guard

EIGHT = [48, 52, 55, 59, 60, 64, 67, 71]
FOUR = [48, 55, 60, 64]
# Every card feature on: one bank of eight cards fills the budget.
HEAVY = ["Level 2=50", "Sync=1", "Octave 2=1", "Sub=40", "Sub Wave=Sine", "Noise=10", "PM Osc 2=20", "PM>Filter=1",
         "Ensemble=Drift"] + mod(1, "Noise", "Cutoff", 5) + mod(2, "Noise", "Pitch", 0.5)


def copies_of(x, n, t0, t1, detune=100):
    """How many detuned copies of key n's sub sound (Detune 100, Spread 0)."""
    f, p = spectrum(seg(mono(x), t0, t1))
    ref = hz(n - 12)
    m = (f > ref * 0.95) & (f < ref * 1.05)
    top = p[m].max()
    return int(sum(1 for k in np.where(m)[0] if p[k] > top * 0.02 and p[k] >= p[k - 1] and p[k] >= p[k + 1]))


def check_unison():
    _, x = run("uni_four", held([69, 76, 81, 88], 3.4), PLAIN + ["Unison=4", "Detune=100", "Spread=0"], seconds=3.4)
    four = copies_of(x, 88, 0.3, 3.3)
    _, x = run("uni_heavy8", held(EIGHT, 3.0), PLAIN + HEAVY + ["Unison=4", "Level 2=0"], seconds=3.0)
    lv = present(x, EIGHT, 0.5, 2.9)
    report("unison_copies_before_voices", four == 4 and min(lv.values()) > -30, copies_with_four_notes=four,
           weakest_of_eight_heavy_db=min(lv.values()))


# ------------------------------------------------------------------------------------ recall

def params_meta():
    with open(os.path.join(ROOT, "plugins", "Mirage", "build", "params.json")) as f:
        return json.load(f)


def is_viz(p):
    return not p["automatable"]


def dump(sets=(), program=None):
    cmd = [HOST, LIB, "--dump"]
    if program is not None:
        cmd += ["--program", str(program)]
    for s in sets:
        cmd += ["--set", s]
    return json.loads(subprocess.run(cmd, stdout=subprocess.PIPE, text=True, check=True).stdout)


def each_program(f):
    names = params_meta()["programs"]
    with ThreadPoolExecutor(8) as ex:
        return list(ex.map(f, range(len(names)), names))


def check_recall():
    meta = params_meta()
    nonviz = [p["index"] for p in meta["params"] if not is_viz(p)]
    ev = note(48, 0, 1.5) + note(55, 0, 1.5) + note(60, 0.2, 1.5) + note(64, 0.4, 1.5)

    def one(i, name):
        a = dump(program=i)
        sets = ["%s=@%.9g" % (a[k]["name"], a[k]["value"]) for k in nonviz]
        b = dump(sets)
        bad = [a[k]["name"] for k in nonviz if abs(a[k]["value"] - b[k]["value"]) > 1e-6]
        _, xa = run("recall_%d_prog" % i, ev, program=i, seconds=2.0)
        _, xb = run("recall_%d_set" % i, ev, sets, seconds=2.0)
        return name, bad, float(np.abs(xa - xb).max())
    rows = each_program(one)
    wrong = [n for n, bad, diff in rows if bad or diff != 0.0]
    report("recall_every_program", not wrong, programs=len(rows), values=len(nonviz),
           mismatched_values=sum(len(r[1]) for r in rows), max_sample_diff=max(r[2] for r in rows),
           failing=wrong[:6] or 0)

    names = meta["programs"]
    defaults, init = dump(), dump(program=0)
    off = [defaults[k]["name"] for k in nonviz if abs(defaults[k]["value"] - init[k]["value"]) > 1e-6]
    report("program_0_init_equals_defaults", names[0] == "Init" and not off, program_0=names[0], differing=off or 0)

    player = ["Steal=Oldest", "Dice Mode=Motion"]
    ev = note(60, 0, 1.5) + ["%.3f:prog:%d" % (0.2 + 0.01 * i, i) for i in range(len(names))]
    stats, _ = run("program_change_keeps_player", ev, player, seconds=1.6, dump_end=True)
    end, start, last = stats["params"], dump(player), dump(program=len(names) - 1)
    kept = {k: end[k]["value"] == start[k]["value"] for k in nonviz if end[k]["name"] in ("Steal", "Dice Mode")}
    panel = [end[k]["name"] for k in nonviz if k not in kept and end[k]["name"] != "Dice" and
             abs(end[k]["value"] - last[k]["value"]) > 1e-6]
    report("program_change_keeps_steal_and_dice_mode", len(kept) == 2 and all(kept.values()) and not panel,
           changes=len(names), kept=" ".join("%s=%s" % (end[k]["name"], ok) for k, ok in kept.items()),
           panel_not_on_last_program=panel[:4] or 0)

    tags = [n.split(" ", 1)[0] for n in names[1:]]
    blocks = [t for k, t in enumerate(tags) if k == 0 or t != tags[k - 1]]
    bad = [n for n in names[1:] if not re.fullmatch(r"[A-Z]{2,6} [A-Z0-9][A-Za-z0-9 '\-]+", n)]   # 6: STRING
    report("program_names", len(names) == 128 and len(set(names)) == len(names) and not bad and
           len(blocks) == len(set(blocks)) and 8 <= len(blocks) <= 12 and max(map(len, names)) <= 24,
           programs=len(names), longest=max(map(len, names)),
           blocks=" ".join("%s:%d" % (t, tags.count(t)) for t in blocks), malformed=bad[:4] or 0)


def check_distinct():
    meta = params_meta()
    nonviz = [p["index"] for p in meta["params"] if not is_viz(p)]
    v = np.array([[d[k]["value"] for k in nonviz] for d in each_program(lambda i, name: dump(program=i))])
    diff = (np.abs(v[:, None, :] - v[None, :, :]) > 1e-6).sum(axis=2)
    np.fill_diagonal(diff, len(nonviz))
    i, j = np.unravel_index(int(np.argmin(diff)), diff.shape)
    names = meta["programs"]
    report("programs_distinct", diff.min() >= 2, programs=len(names), fewest_differences=int(diff.min()),
           closest_pair="%s / %s" % (names[i], names[j]))


# ------------------------------------------------------------------------------------ clicks

FRAME = int(0.001 * SR)


def fr(t):
    return int(round(t * SR / FRAME))


def hf_frames(x):
    """1 ms frames of the 9 kHz high-passed output (the peak of both channels)."""
    hp = np.abs(sosfilt(butter(4, 9000, "hp", fs=SR, output="sos"), x, axis=0)).max(axis=1)
    n = len(hp) // FRAME
    return hp[: n * FRAME].reshape(n, FRAME).max(axis=1)


def click_metric(x, t_from):
    """Each 1 ms frame of a 9 kHz high pass against the 90th percentile of the frames within
    +-250 ms; frames 70 dB under the signal RMS are ignored. Returns (worst ratio, its time)."""
    i0 = fr(t_from)
    f = hf_frames(x)[i0:]
    half = 250
    window = np.lib.stride_tricks.sliding_window_view(np.pad(f, half, mode="edge"), 2 * half + 1)[: len(f)]
    ref = np.percentile(window, 90.0, axis=1)
    floor = rms(x[int(t_from * SR):].ravel()) * 10 ** (-70 / 20)
    ratio = np.where(f > floor, f / np.maximum(ref, floor), 0.0)
    i = int(np.argmax(ratio))
    return float(ratio[i]), (i0 + i) * FRAME / SR


def move_clicks(x, at, settle=0.1):
    """The loudest high-passed frame from 5 ms before a move to `settle` after it, against the
    loudest frame of the steady sound before it (300 to 20 ms before) and after it (`settle` to
    400 ms after), floored 70 dB under the signal RMS. Returns (worst ratio, its time)."""
    f = hf_frames(x)
    floor = rms(x.ravel()) * 10 ** (-70 / 20)
    worst = (0.0, at[0])
    for t in at:
        during = f[fr(t - 0.005):fr(t + settle)].max()
        ref = max(f[fr(t - 0.3):fr(t - 0.02)].max(), f[fr(t + settle):fr(t + 0.4)].max(), floor)
        if during / ref > worst[0]:
            worst = (float(during / ref), t)
    return worst


CHORD = [48, 55, 60]
# A dark pad (above 9 kHz, where the detector listens, a step shows), and a busy one.
SMOOTH = ["Cutoff=1200", "Resonance=20", "Attack=50", "Release=400", "Drift=30", "Vintage=40", "Ensemble=I"]
BUSY = SMOOTH + ["Unison=3", "Level 2=60", "Pulse 2=50", "Fine 2=7", "Sub=40", "Noise=8", "Wobble=30", "Flutter=30",
                 "PM Osc 2=10", "PM Env=10", "LFO1 Delay=300"] + \
    mod(1, "LFO 1", "PW 1", 20) + mod(2, "F Env", "Cutoff", 20) + mod(3, "Wander", "Pitch", 0.5) + \
    mod(4, "Noise", "Cutoff", 3)
# Parameter groups by index (Mode last in its group: it releases the chord).
GROUPS = [("osc", list(range(1, 20))), ("polymod_unison", list(range(20, 28))), ("instability", list(range(28, 35))),
          ("filter", list(range(35, 48))), ("amp", [48, 49, 50, 51, 52, 54, 55, 53]), ("lfo", list(range(56, 65))),
          ("matrix", list(range(65, 89))), ("output_ensemble", [0, 89, 90])]


def far_move(p, value):
    """Where a move takes parameter p: the far end of its range, or a choice half the list away."""
    if p["kind"] in ("choice", "bool"):
        n = len(p["choices"]) if p.get("choices") else 2
        i = int(round(value * (n - 1)))
        return "@%.9g" % (((i + n // 2) % n) / float(n - 1))
    return "@1" if value < 0.5 else "@0"


def check_clicks():
    meta = params_meta()
    params = meta["params"]
    dt = 0.5
    for base_name, base in (("smooth", SMOOTH), ("busy", BUSY)):
        now = {d["index"]: d["value"] for d in dump(base)}
        for gname, idx in GROUPS:
            ev, at_, t = [], [], 1.5
            for i in idx:
                p = params[i]
                ev += ["%.3f:set:%s=%s" % (t, p["name"], far_move(p, now[i])),
                       "%.3f:set:%s=@%.9g" % (t + dt, p["name"], now[i])]
                at_ += [t, t + dt]
                t += 2 * dt
            secs = t + 0.5
            _, x = run("clicks_%s_%s" % (base_name, gname), held(CHORD, secs) + ev, base, seconds=secs)
            r, tt = move_clicks(x, at_)
            who = params[idx[min(len(idx) - 1, int((tt - 1.5) // (2 * dt)))]]["name"]
            report("clicks_%s_%s" % (base_name, gname), r < 4.0, moves=len(at_), worst_ratio=r, at_s=tt, param=who)

    # Program changes while a chord sounds: the old voices fade on the old sound.
    names = meta["programs"]
    ev = held(CHORD, 8.0)
    t, changes = 1.5, []
    for prog in range(1, len(names), max(1, len(names) // 6))[:6]:
        ev += ["%.2f:prog:%d" % (t, prog), "%.2f:on:48:100" % (t + 0.4), "%.2f:on:55:100" % (t + 0.4)]
        changes.append(t)
        t += 1.2
    if changes:
        _, x = run("clicks_program_change", ev, seconds=t + 0.5, program=0)
        r, tt = move_clicks(x, changes, settle=0.05)
        report("clicks_program_change", r < 4.0, changes=len(changes), worst_ratio=r, at_s=tt)

    # Steals: eight held keys, then four more with Steal on Oldest (each takes a sounding voice).
    ev = []
    for i, n in enumerate(EIGHT):
        ev += note(n, 0.02 * i, 6.0)
    steals = [2.0, 2.8, 3.6, 4.4]
    for k, t in enumerate(steals):
        ev += note(74 + 2 * k, t, 6.0)
    _, x = run("clicks_steal", ev, SMOOTH + ["Steal=Oldest", "Attack=5"], seconds=6.0)
    r, tt = move_clicks(x, steals)
    report("clicks_steal", r < 4.0, steals=len(steals), worst_ratio=r, at_s=tt)

    _, idle = run("clicks_idle", held(CHORD, 8.0), SMOOTH, seconds=8.0)
    r, tt = click_metric(idle, 1.4)
    report("clicks_idle", r < 4.0, worst_ratio=r, at_s=tt)
    a = int(5.5 * SR)
    pos = a + int(np.argmax(np.abs(idle[a:a + SR // 50, 0])))
    ticked = idle.copy()
    ticked[pos, 0] += 1e-3
    r1, t1 = click_metric(ticked, 1.4)
    r2, _ = move_clicks(ticked, [pos / SR])
    report("clicks_detects_one_sample_minus60dB", r1 > 4.0 and abs(t1 - pos / SR) < 0.005 and r2 > 4.0,
           running_ratio=r1, per_move_ratio=r2)


# ------------------------------------------------------------------------------------ bounded, programs

def check_bounded():
    loud = ["Level 1=100", "Pulse 1=100", "Level 2=100", "Pulse 2=100", "Unison=4", "Sub=100", "Noise=100",
            "Resonance=100", "Drive=100", "Output=-24", "Cutoff=800", "PM Osc 2=100", "PM>Filter=1", "PM Env=100",
            "PM>Pitch=1", "LFO1 Rate=0.2", "Ensemble=I+II"] + mod(1, "LFO 1", "Cutoff", 60) + mod(2, "LFO 2", "Reso", 50)
    for kind in ("LP 24", "LP 12", "SVF"):
        stats, x = run("bounded_" + kind.replace(" ", ""), held(EIGHT, 20.0, 127), loud + ["Filter=" + kind],
                       seconds=20.0)
        grow = db(rms(seg(x, 15, 20).ravel()) / rms(seg(x, 5, 10).ravel()))
        report("bounded_res100_drive100_" + kind.replace(" ", "").lower(),
               stats["nonfinite"] == 0 and stats["peak_db"] < 0 and grow < 1.0, peak_dbfs=stats["peak_db"],
               last_5s_vs_5_to_10s_db=grow)


def kweight(x):
    """BS.1770's K-weighting at 44.1 kHz (RBJ biquads): a +4 dB shelf from 1.5 kHz, a 38 Hz high pass."""
    w0 = 2 * np.pi * 1500.0 / SR
    a, c = 10 ** (4.0 / 40), np.cos(w0)
    sa = 2 * np.sqrt(a) * np.sin(w0) / 2 * np.sqrt(2)
    x = lfilter([a * ((a + 1) + (a - 1) * c + sa), -2 * a * ((a - 1) + (a + 1) * c), a * ((a + 1) + (a - 1) * c - sa)],
                [(a + 1) - (a - 1) * c + sa, 2 * ((a - 1) - (a + 1) * c), (a + 1) - (a - 1) * c - sa], x, axis=0)
    w0 = 2 * np.pi * 38.0 / SR
    al, c = np.sin(w0), np.cos(w0)
    return lfilter([(1 + c) / 2, -(1 + c), (1 + c) / 2], [1 + al, -2 * c, 1 - al], x, axis=0)


def loudness(x):
    """The loudest 100 ms of the K-weighted output (both channels' power summed), in dB."""
    n = SR // 10
    e = np.convolve(np.sum(kweight(x) ** 2, axis=1), np.ones(n) / n, mode="valid")
    return 10 * np.log10(max(float(e.max()), 1e-24))


LOUDNESS_WINDOW_DB = 6.0


def check_programs():
    """Each program plays 4 and 8 held notes at velocity 100 and 127 (Init at blocks 32, 128 and
    512 too). Loudness is taken on the 4-note chord at velocity 100, held 3 s."""
    def one(i, name):
        blocks = (32, 128, 512) if i == 0 else (128,)
        worst, nonfinite, dc, quiet, loud = -240.0, 0, -240.0, 0.0, None
        for block in blocks:
            for notes in (FOUR, EIGHT):
                for vel in (100, 127):
                    stats, x = run("prog_%d_%d_%d_%d" % (i, block, len(notes), vel), held(notes, 3.0, vel), program=i,
                                   seconds=3.5, block=block)
                    worst = max(worst, stats["peak_db"])
                    nonfinite += stats["nonfinite"]
                    dc = max(dc, db(np.abs(x.mean(axis=0)).max()))
                    quiet = min(quiet, db(rms(seg(x, 0.2, 1.9).ravel())))
                    if block == 128 and notes is FOUR and vel == 100:
                        loud = loudness(x)
        return dict(name=name, ok=nonfinite == 0 and worst < 0.0 and dc < -40 and quiet > -60, peak=worst,
                    nonfinite=nonfinite, dc=dc, quiet=quiet, loud=loud, renders=4 * len(blocks))
    rows = each_program(one)
    top = max(rows, key=lambda r: r["peak"])
    low = min(rows, key=lambda r: r["quiet"])
    report("programs_play", all(r["ok"] for r in rows), programs=len(rows), renders=sum(r["renders"] for r in rows),
           nonfinite=sum(r["nonfinite"] for r in rows), worst_peak_dbfs="%.2f %s" % (top["peak"], top["name"]),
           worst_dc_dbfs=max(r["dc"] for r in rows), quietest_rms_dbfs="%.1f %s" % (low["quiet"], low["name"]),
           failing=[r["name"] for r in rows if not r["ok"]][:6] or 0)
    med = float(np.median([r["loud"] for r in rows]))
    lo = min(rows, key=lambda r: r["loud"])
    hi = max(rows, key=lambda r: r["loud"])
    report("programs_loudness", lo["loud"] - med > -LOUDNESS_WINDOW_DB and hi["loud"] - med < LOUDNESS_WINDOW_DB,
           median_db=med, quietest="%+.1f %s" % (lo["loud"] - med, lo["name"]),
           loudest="%+.1f %s" % (hi["loud"] - med, hi["name"]), window_db=LOUDNESS_WINDOW_DB)

    meta = params_meta()
    rng = np.random.default_rng(2026)
    worst, nonfinite = -240.0, 0
    for k in range(40):
        sets = ["%s=@%.6f" % (p["name"], rng.random()) for p in meta["params"] if not is_viz(p)] + ["Output=0"]
        stats, x = run("random_%d" % k, held(FOUR, 1.5, 127), sets, seconds=2.0)
        worst = max(worst, stats["peak_db"])
        nonfinite += stats["nonfinite"]
    report("random_patches_40", nonfinite == 0 and worst < 0.0, nonfinite=nonfinite, worst_peak_dbfs=worst)


# ------------------------------------------------------------------------------------ dice

DICE_KEEP = ("Output", "Mode", "Steal", "Bend", "Dice Mode")


def is_motion(name):
    # Vintage is not here: it is what each voice card is, not what moves it, so the Dice rolls it
    # in Sound, as Ferro, Loom and Relic roll Age and Wear.
    return name.startswith(("LFO1 ", "LFO2 ", "Drift", "Wobble", "Wob ", "Flutter")) or \
        re.match(r"Mod \d ", name) is not None


def check_dice():
    meta = params_meta()
    params = [p for p in meta["params"] if not is_viz(p)]
    ev = [e for n in FOUR for e in note(n, 0.3, 2.3)]
    for m in ("All", "Sound", "Motion", "Nudge"):
        start = {d["name"]: d for d in dump(["Dice Mode=" + m])}
        worst, quiet, nonfinite, kept, wrong, spring, moved, step = -240.0, 0.0, 0, [], [], [], [], (0.0, "")
        patches = set()
        for k in range(8):
            stats, x = run("dice_%s_%d" % (m.lower(), k), ["%g:set:Dice=@1" % (0.05 + 0.0113 * k)] + ev,
                           ["Dice Mode=" + m], seconds=2.8, dump_end=True)
            after = {d["name"]: d for d in stats["params"]}
            worst = max(worst, stats["peak_db"])
            nonfinite += stats["nonfinite"]
            quiet = min(quiet, db(rms(seg(x, 0.5, 2.4).ravel())))
            changed = [p["name"] for p in params if abs(after[p["name"]]["value"] - start[p["name"]]["value"]) > 1e-6]
            kept += [n for n in changed if n in DICE_KEEP]
            if m == "Sound":
                wrong += [n for n in changed if is_motion(n)]
            if m == "Motion":
                wrong += [n for n in changed if not is_motion(n)]
            if after["Dice"]["value"] != 0.0:
                spring.append(k)
            moved.append(len(changed))
            if m == "Nudge":
                step = max([step] + [(abs(after[n]["value"] - start[n]["value"]), n)
                                     for n in changed if meta["params"][after[n]["index"]]["kind"] == "float"])
            patches.add(tuple(round(after[p["name"]]["value"], 6) for p in params))
        ok = nonfinite == 0 and worst < 0.0 and quiet > -50 and not kept and not wrong and not spring and \
            len(patches) == 8 and min(moved) >= (3 if m == "Nudge" else 10)
        if m == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + m.lower(), ok, worst_peak_dbfs=worst, quietest_rms_dbfs=quiet, nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches), kept_moved=sorted(set(kept)) or 0,
               outside_mode=sorted(set(wrong))[:6] or 0, **({"largest_knob_step": "%.3f %s" % step} if m == "Nudge" else {}))


# ------------------------------------------------------------------------------------ cpu

def cpu_of(sets=(), program=None, runs=3, seconds=10.0):
    """The render harness's CPU figure for an 8-note chord, the best of `runs`."""
    best = None
    for i in range(runs):
        cmd = [RENDER, LIB, "--seconds", str(seconds), "--notes", ",".join(map(str, EIGHT)), "--note-len", str(seconds)]
        if program is not None:
            cmd += ["--program", str(program)]
        for s in sets:
            cmd += ["--set", s]
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=True)
        c = json.loads(p.stdout.strip().splitlines()[-1])["cpu_pct"]
        best = c if best is None else min(best, c)
    return best


# The worst case: every card feature, Unison 4, the ensemble; and the costliest guard edge, a
# patch two banks just fit (Osc 2 with the ensemble).
WORST = ["Unison=4"] + HEAVY
EDGE = ["Unison=4", "Level 2=60", "Ensemble=I", "Drift=50", "Vintage=50"] + mod(1, "LFO 1", "Cutoff", 20)


def check_cpu():
    typical = cpu_of(program=0)
    report("cpu_default_program_init_8_notes", typical < 0.3, cpu_pct=typical, budget=0.3)
    names = params_meta()["programs"]
    rank = sorted((cpu_of(program=i, runs=1), i) for i in range(len(names)))[-3:]
    top = max((cpu_of(program=i), names[i]) for _, i in rank)
    report("cpu_costliest_program_8_notes", top[0] < 0.6, cpu_pct=top[0], budget=0.6, program=top[1])
    worst = max(cpu_of(WORST), cpu_of(EDGE), cpu_of(["Unison=4"]))
    report("cpu_worst_case", worst < 0.6, cpu_pct=worst, budget=0.6,
           settings="Unison 4, 8 notes: every card feature with the ensemble; Osc 2 with the ensemble; Init")


CHECKS = {
    "tuning": check_tuning,
    "oscillators": check_oscillators,
    "polymod": check_polymod,
    "instability": check_instability,
    "filter": check_filter,
    "envelopes": check_envelopes,
    "matrix": check_matrix,
    "lfo": check_lfo,
    "ensemble": check_ensemble,
    "voicing": check_voicing,
    "pedal": check_pedal,
    "steal": check_steal,
    "bend": check_bend,
    "unison": check_unison,
    "recall": check_recall,
    "distinct": check_distinct,
    "clicks": check_clicks,
    "bounded": check_bounded,
    "programs": check_programs,
    "dice": check_dice,
    "cpu": check_cpu,
}


def main():
    global OUT_DIR, OUT_KEEP
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="", help="comma-separated check names")
    ap.add_argument("--keep", default="", help="keep the renders (raw float32 stereo) in this folder")
    a = ap.parse_args()
    OUT_KEEP = bool(a.keep)
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="mirage_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    if not os.path.exists(LIB):
        print("Build the plugin first: python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Mirage")
        return 2
    build()
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    try:
        for n in names:
            CHECKS[n]()
    finally:
        if not OUT_KEEP:
            shutil.rmtree(OUT_DIR, ignore_errors=True)
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed." % (len(results), len(fails)))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
