#!/usr/bin/env python3
"""Aura sound checks: plays scores through tests/aura_host.cpp (and tools/render for the CPU
figures) and measures the output.

Run from anywhere with the workspace venv, after building the plugin:
    .venv/bin/python -I plugins/Aura/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

The checks, and what each one is really asking:

  tuning      Partial 1 on C1, C2, C3, C4, C5, C6 and C7: the cents error against the key.
  aliasing    A sweep up the keyboard to C8: nothing sounds that is not a partial of the note,
              because a partial fades out before Nyquist rather than folding back.
  shapes      Every spectrum's partial levels against the law in aura_engine.h (dB error), and
              Morph halfway between two of them lands partial by partial between them.
  stretch     Stretch moves partial h to h^(1 + 0.25 * Stretch): the ratios against the formula
              at -100, -50, 0, +50 and +100 %, in cents.
  spectrum    Tilt tips the spectrum by 0.75 octaves of gain per octave of frequency at 100 %;
              Odd/Even takes one family out and leaves the other; Cutoff falls at 24 dB per
              octave above it; Emphasis lifts the partial at the cutoff; Low Cut cuts under it;
              Partials stops the series where it says.
  life        Drift wanders each partial's pitch (its square law in cents, none at 0 %);
              Shimmer swings their levels at Shim Rate (none at 0 %); Bloom lets them in over
              6 s x Bloom^2, low to high and high to low; Damping takes partial h down at h^0.75;
              Detune beats at half the interval; Width 0 % is mono sample for sample.
  envelopes   The amp envelope's attack, decay to sustain and release; the mod envelope through
              Env>Cutoff moves the cutoff five octaves at 100 %; Vel Sens brightens through Tilt.
  lfosync     The LFO synced to 1/8 restarts with each note and turns at the division, at 120
              and 90 bpm; LFO>Pitch is in semitones.
  voicing     Mono starts the envelope again on a new key, Legato only moves the pitch;
              last-note priority; Glide reaches 95 % in its time; Poly 2 reuses a key's voice.
  pedal       The sustain pedal holds released notes until it lifts, Poly and Mono.
  steal       Eight held keys and a ninth: Released drops the ninth, Oldest, Newest, Quietest,
              Lowest and Highest each silence the key they name and nothing else; a held chord
              under a fast line keeps every note.
  bend        Pitch bend reaches +-Bend semitones.
  controllers The mod wheel and channel pressure open the cutoff, two octaves at the top.
  recall      Every program, traced out of the plugin and set again by name, gives the same
              parameters and the same sound, sample for sample. Program 0 is Init and equals the
              defaults; the names are "TAG Name" in 24 characters, one block per tag; a program
              change keeps Steal and Dice Mode.
  distinct    Every two programs differ in at least two parameters.
  clicks      No knob move or program change clicks, on a held pad and a busy drifting one, at
              block 512 as well as 128; a planted click of -60 dB is found.
  bounded     Every gain at its top, eight notes held at velocity 127: finite, bounded, no growth.
  programs    Every program on the set audit's shared instrument phrase: finite, under -1 dBFS,
              not silent, no DC, and within 6 LU of the bank's median; the bank's median within
              1 LU of -20.9 and Init within 1.5 LU of -18.05, the set's instrument bank and Init
              medians (tools/verify_all.py). Then every program with 4 and 8
              notes at velocity 100 and 127, and 40 random patches at Output -6 dB.
  dice        Dice in each mode, eight rolls: only what the mode names moves, Output, Mode,
              Glide, Transpose, Bend, Steal and Dice Mode never move, the button springs back,
              every roll sounds, finite and under 0 dBFS.
  cpu         Init with an 8-note chord within 0.3 %; the costliest program and the worst case
              (every partial drifting, shimmering, beating and blooming at once) within 0.6 %.
"""
import argparse
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

import numpy as np
from scipy.signal import butter, hilbert, lfilter, sosfilt
from scipy.signal.windows import blackmanharris

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Aura", "build", "native",
                   "aura.dylib" if sys.platform == "darwin" else "aura.so")
SR = 44100
PARTS = 24          # aura_engine.h kParts
BANDS = 16

OUT_DIR = None
HOST = None
OUT_KEEP = False
results = []

# A plain additive tone: one spectrum, flat, nothing moving, mono, held.
PLAIN = ["Spec A=Saw", "Spec B=Saw", "Morph=0", "Tilt=0", "Odd/Even=0", "Stretch=0", "Partials=24",
         "Cutoff=20000", "Emphasis=0", "Low Cut=20", "Noise=0", "Drift=0", "Shimmer=0", "Bloom=0",
         "Damping=0", "Detune=0", "Width=0", "Attack=0.5", "Decay=20000", "Sustain=100", "Release=5",
         "Env>Cutoff=0", "Env>Emph=0", "Env>Morph=0", "LFO>Morph=0", "LFO>Cutoff=0", "LFO>Pitch=0",
         "Vel Sens=0", "Glide=0", "Mode=Poly", "Transpose=0"]

SHAPES = ("Saw", "Square", "Organ", "Bell", "Glass", "Odd", "Even", "Sub", "Comb", "Hollow")


# ------------------------------------------------------------------- the engine's own laws

def shape_amp(shape, h):
    """aura_engine.h shapeAmp(), partial h (1-based), before the peak normalisation."""
    f = float(h)
    if shape == "Saw":
        return 1.0 / f
    if shape == "Square":
        return 1.0 / f if h % 2 else 0.0
    if shape == "Organ":
        hh = (1, 2, 3, 4, 6, 8, 10, 12, 16)
        w = (1.0, 0.78, 0.50, 0.62, 0.33, 0.42, 0.20, 0.14, 0.22)
        return w[hh.index(h)] if h in hh else 0.02 / f
    if shape == "Bell":
        b = (1.0, 0.85, 0.55, 0.30, 0.60, 0.18, 0.28, 0.12)
        return b[h - 1] if h <= 8 else 0.12 * (8.0 / f) ** 1.8
    if shape == "Glass":
        return f ** -0.55 * (1.0 if h % 2 else 0.30)
    if shape == "Odd":
        return f ** -0.85 if h % 2 else 0.0
    if shape == "Even":
        return 1.0 if h == 1 else (0.0 if h % 2 else 1.1 / f)
    if shape == "Sub":
        return f ** -2.6
    if shape == "Comb":
        c = math.cos(math.pi * (h - 1) / 8.0)
        return f ** -0.8 * (0.06 + 0.94 * c * c)
    if shape == "Hollow":
        return f ** -0.75 * (1.0 if h % 2 else 0.08) * (0.18 if 4 <= h <= 9 else 1.0)
    raise ValueError(shape)


def shape_table(shape):
    """The shape over the 24 partials, scaled so its loudest partial is 1."""
    a = np.array([shape_amp(shape, h) for h in range(1, PARTS + 1)])
    return a / a.max()


def hinge(x):
    """aura_engine.h hinge(): a soft one-sided ramp, 0 under the knee and x above it."""
    return 0.5 * (x + np.sqrt(np.asarray(x, float) ** 2 + 0.3))


def stretch_exp(stretch_pct):
    return 1.0 + 0.25 * stretch_pct / 100.0


def partial_hz(f0, h, stretch_pct=0.0):
    return f0 * h ** stretch_exp(stretch_pct)


# ------------------------------------------------------------------------------- the host

def build():
    global HOST
    HOST = os.path.join(OUT_DIR, "aura_host")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(SDK, "framework"),
                    os.path.join(HERE, "aura_host.cpp"), "-o", HOST], check=True)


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
        raise RuntimeError("aura_host failed: %s\n%s" % (" ".join(cmd), p.stderr))
    lines = p.stdout.strip().splitlines()
    stats = json.loads(lines[-1])
    if dump_end:
        stats["params"] = json.loads(lines[-2])
    x = np.fromfile(path, dtype=np.float32).astype(np.float64).reshape(-1, 2)
    if not OUT_KEEP:
        os.remove(path)
    return stats, x


def dump(sets=(), program=None):
    cmd = [HOST, LIB, "--dump"]
    if program is not None:
        cmd += ["--program", str(program)]
    for s in sets:
        cmd += ["--set", s]
    return json.loads(subprocess.run(cmd, stdout=subprocess.PIPE, text=True, check=True).stdout)


def note(n, t0=0.0, t1=None, vel=100):
    ev = ["%g:on:%d:%d" % (t0, n, vel)]
    if t1 is not None:
        ev.append("%g:off:%d" % (t1, n))
    return ev


def held(notes, seconds, vel=100):
    ev = []
    for n in notes:
        ev += note(n, 0, seconds, vel)
    return ev


# --------------------------------------------------------------------------- measurement

def db(x):
    return 20.0 * np.log10(max(float(x), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


def mono(x):
    return 0.5 * (x[:, 0] + x[:, 1])


def seg(x, t0, t1):
    return x[int(t0 * SR):int(t1 * SR)]


def hz(n):
    return 440.0 * 2.0 ** ((n - 69) / 12.0)


def cents(f, ref):
    return 1200.0 * np.log2(f / ref)


def report(name, ok, **numbers):
    results.append((name, ok, numbers))

    def f(v):
        if isinstance(v, float):
            return "%.4g" % v
        if isinstance(v, (list, tuple)):
            return "[" + " ".join(f(u) for u in v) + "]"
        return str(v)
    print("%-36s %s  %s" % (name, "PASS" if ok else "FAIL", ", ".join("%s=%s" % (k, f(v)) for k, v in numbers.items())),
          flush=True)


def spectrum(y):
    """Power spectrum with a Blackman-Harris window (side lobes -92 dB)."""
    w = blackmanharris(len(y))
    p = np.abs(np.fft.rfft(y * w)) ** 2
    return np.fft.rfftfreq(len(y), 1.0 / SR), p / (np.sum(w) ** 2 / 4.0)


def line_db(y, at, half_ct=50.0):
    """Level (dB) of the strongest line within +-half_ct cents of `at`."""
    f, p = spectrum(y)
    m = (f >= at * 2 ** (-half_ct / 1200)) & (f <= at * 2 ** (half_ct / 1200))
    if not m.any():
        return -240.0
    return 10 * np.log10(max(float(p[m].max()), 1e-30))


def peak_freq(y, lo=10.0, hi=20000.0):
    """Frequency of the strongest line (Gaussian interpolation on a zero-padded FFT)."""
    n = len(y)
    w = np.hanning(n)
    X = np.abs(np.fft.rfft(y * w, 8 * n))
    f = np.fft.rfftfreq(8 * n, 1.0 / SR)
    m = (f >= lo) & (f <= hi)
    i = int(np.argmax(np.where(m, X, 0.0)))
    a, b, c = np.log(X[i - 1] + 1e-30), np.log(X[i] + 1e-30), np.log(X[i + 1] + 1e-30)
    d = 0.5 * (a - c) / (a - 2 * b + c)
    return float(f[i] + d * (f[1] - f[0]))


def line_freq(y, at, half_ct=70.0):
    return peak_freq(y, at * 2 ** (-half_ct / 1200), at * 2 ** (half_ct / 1200))


def band(y, f0, width_oct=0.5):
    sos = butter(4, [f0 * 2 ** -width_oct, min(f0 * 2 ** width_oct, 0.45 * SR)], "bandpass", fs=SR, output="sos")
    return sosfilt(sos, y)


def inst_freq(y, smooth_ms=3.0):
    ph = np.unwrap(np.angle(hilbert(y)))
    f = np.diff(ph) * SR / (2 * np.pi)
    k = max(1, int(smooth_ms * 1e-3 * SR))
    return np.convolve(f, np.ones(k) / k, mode="same")


def env_db(y, frame_ms=10.0):
    n = int(frame_ms * 1e-3 * SR)
    m = len(y) // n
    r = np.sqrt(np.mean(np.square(y[: m * n].reshape(m, n)), axis=1))
    return 20 * np.log10(np.maximum(r, 1e-12))


def line_env(y, f0, frame_ms=10.0, width_oct=1.0 / 6.0):
    """The amplitude of the partial near f0 over time, one value per frame."""
    b = band(y, f0, width_oct)
    n = int(frame_ms * 1e-3 * SR)
    m = len(b) // n
    return np.sqrt(2.0 * np.mean(np.square(b[: m * n].reshape(m, n)), axis=1))


def partial_track(y, f, win_ms=40.0, hop_ms=5.0):
    """The amplitude of the line at exactly f, over time: a Hann-windowed projection onto f.
    A band-pass cannot separate partial 20 from partial 21 (84 cents apart) and a frame RMS
    wobbles with the period it is not aligned to; this does neither."""
    n = int(win_ms * 1e-3 * SR)
    hop = int(hop_ms * 1e-3 * SR)
    w = np.hanning(n)
    e = np.exp(-2j * np.pi * f * np.arange(n) / SR) * w
    starts = np.arange(0, max(len(y) - n, 1), hop)
    return np.abs(np.array([np.dot(y[s:s + n], e) for s in starts])) * (2.0 / w.sum()), hop_ms * 1e-3


def partial_cents(y, f, win_ms=60.0, hop_ms=10.0):
    """The pitch of the line at f over time, cents against f: the phase of the same projection.
    A band-pass leaks the neighbouring partials in and they swing the measured pitch by cents
    that are not there; a 60 ms Hann window puts them seven bins away."""
    n = int(win_ms * 1e-3 * SR)
    hop = int(hop_ms * 1e-3 * SR)
    w = np.hanning(n)
    e = np.exp(-2j * np.pi * f * np.arange(n) / SR) * w
    starts = np.arange(0, max(len(y) - n, 1), hop)
    z = np.array([np.dot(y[s:s + n], e) for s in starts])
    df = np.diff(np.unwrap(np.angle(z))) / (2 * np.pi * hop / SR)
    return 1200.0 * np.log2(np.maximum(f + df, 1.0) / f), hop_ms * 1e-3


def t60_of(y, f0, t0, t1, frame_ms=20.0):
    e = 20 * np.log10(np.maximum(line_env(y, f0, frame_ms), 1e-12))
    t = (np.arange(len(e)) + 0.5) * frame_ms * 1e-3
    m = (t >= t0) & (t <= t1)
    slope = np.polyfit(t[m], e[m], 1)[0]
    return -60.0 / slope if slope < 0 else float("inf")


def centroid(y):
    f, p = spectrum(y)
    return float(np.sum(f * p) / max(np.sum(p), 1e-30))


def harm_db(y, f0, hs, stretch_pct=0.0):
    """The level of each named partial, dB, relative to nothing."""
    return [line_db(y, partial_hz(f0, h, stretch_pct)) for h in hs]


# ------------------------------------------------------------------------------- tuning

C_KEYS = (24, 36, 48, 60, 72, 84, 96)


def check_tuning():
    def one(n):
        _, x = run("tune_%d" % n, note(n, 0, 1.6), PLAIN, seconds=1.5)
        return n, cents(line_freq(seg(mono(x), 0.3, 1.3), hz(n)), hz(n))
    with ThreadPoolExecutor(8) as ex:
        got = list(ex.map(one, C_KEYS))
    worst = max(abs(c) for _, c in got)
    report("tuning_c1_to_c7", worst < 1.0, worst_cents=worst,
           per_key=" ".join("%d:%+.2f" % (n, c) for n, c in got))

    # Transpose and the key agree: +12 is the octave.
    _, x = run("tune_trans", note(48, 0, 1.6), PLAIN + ["Transpose=12"], seconds=1.5)
    c = cents(line_freq(seg(mono(x), 0.3, 1.3), hz(60)), hz(60))
    report("transpose_is_semitones", abs(c) < 1.0, cents=c)


def check_aliasing():
    """Every line that is not a partial of the note, against the note's own level."""
    def one(n):
        _, x = run("alias_%d" % n, note(n, 0, 1.0), PLAIN + ["Spec A=Saw"], seconds=0.9)
        y = seg(mono(x), 0.2, 0.85)
        f, p = spectrum(y)
        f0 = hz(n)
        harm = np.zeros_like(f, dtype=bool)
        for h in range(1, 400):
            if f0 * h > SR * 0.5:
                break
            harm |= (f >= f0 * h * 2 ** (-0.5 / 12)) & (f <= f0 * h * 2 ** (0.5 / 12))
        inb = (f > 40) & (f < SR * 0.49)
        top = 10 * np.log10(max(float(p[inb & harm].max()), 1e-30))
        bad = 10 * np.log10(max(float(p[inb & ~harm].max()), 1e-30))
        return n, top - bad
    with ThreadPoolExecutor(8) as ex:
        got = list(ex.map(one, (60, 72, 84, 96, 103, 108)))
    worst = min(d for _, d in got)
    report("no_aliasing_up_the_keyboard", worst > 80.0, worst_db_below_fundamental=worst,
           per_key=" ".join("%d:%.0f" % (n, d) for n, d in got))


# ------------------------------------------------------------------------------- spectra

def measured_shape(name, sets, f0=hz(48), seconds=1.6):
    """Every partial's level, dB, relative to the loudest, from a held note."""
    _, x = run(name, note(48, 0, seconds + 0.2), PLAIN + sets, seconds=seconds)
    y = seg(mono(x), 0.4, seconds - 0.1)
    lev = np.array(harm_db(y, f0, range(1, PARTS + 1)))
    return lev - lev.max()


def shape_error(got, want, floor=-55.0):
    """The largest dB error over the partials the law puts above `floor`."""
    w = 20 * np.log10(np.maximum(want, 1e-12))
    w = w - w.max()
    m = w > floor
    return float(np.max(np.abs(got[m] - w[m]))), m.sum()


def check_shapes():
    def one(s):
        got = measured_shape("shape_" + s.lower(), ["Spec A=%s" % s])
        want = shape_table(s)
        err, n = shape_error(got, want)
        # the partials the law makes silent have to be silent
        quiet = float(got[want < 1e-9].max()) if (want < 1e-9).any() else -240.0
        return s, err, n, quiet
    with ThreadPoolExecutor(8) as ex:
        rows = list(ex.map(one, SHAPES))
    worst = max(r[1] for r in rows)
    loud_quiet = max(r[3] for r in rows)
    report("shape_levels_match_the_law", worst < 1.2 and loud_quiet < -45.0, worst_db=worst,
           loudest_silent_partial_db=loud_quiet,
           per_shape=" ".join("%s:%.2f" % (r[0], r[1]) for r in rows))

    # Random: a seeded spectrum, the same every time and different per Seed.
    a = measured_shape("shape_rnd1", ["Spec A=Random", "Seed=1"])
    b = measured_shape("shape_rnd1b", ["Spec A=Random", "Seed=1"])
    c = measured_shape("shape_rnd7", ["Spec A=Random", "Seed=7"])
    report("random_is_seeded", float(np.abs(a - b).max()) < 0.01 and float(np.abs(a - c).max()) > 3.0,
           same_seed_db=float(np.abs(a - b).max()), other_seed_db=float(np.abs(a - c).max()))

    # Morph 50 % sits partial by partial halfway between A and B, in amplitude.
    got = measured_shape("shape_morph", ["Spec A=Saw", "Spec B=Bell", "Morph=50"])
    want = 0.5 * (shape_table("Saw") + shape_table("Bell"))
    err, n = shape_error(got, want)
    report("morph_is_partial_by_partial", err < 1.2, worst_db=err, partials_judged=int(n))


def check_stretch():
    hs = (2, 3, 4, 6, 8, 12)

    def one(s):
        _, x = run("stretch_%d" % s, note(48, 0, 1.8), PLAIN + ["Spec A=Saw", "Stretch=%d" % s], seconds=1.6)
        y = seg(mono(x), 0.4, 1.5)
        f0 = hz(48)
        out = []
        for h in hs:
            # Compressed, the partials crowd: search less than half the way to the next one.
            gap = 1200.0 * stretch_exp(s) * np.log2((h + 1.0) / h)
            want = partial_hz(f0, h, s)
            out.append(cents(line_freq(y, want, min(140.0, 0.4 * gap)), want))
        return s, out
    with ThreadPoolExecutor(5) as ex:
        rows = list(ex.map(one, (-100, -50, 0, 50, 100)))
    worst = max(max(abs(c) for c in r[1]) for r in rows)
    report("stretch_ratios_match_the_formula", worst < 3.0, worst_cents=worst, partials=list(hs),
           per_setting=" ".join("%+d:%.2f" % (r[0], max(abs(c) for c in r[1])) for r in rows))


def check_spectrum():
    f0 = hz(48)
    flat = measured_shape("sp_flat", ["Spec A=Saw"])

    # Tilt: 0.75 octaves of gain per octave of frequency at 100 %, i.e. +4.5 dB per octave.
    up = measured_shape("sp_tilt_up", ["Spec A=Saw", "Tilt=100"])
    dn = measured_shape("sp_tilt_dn", ["Spec A=Saw", "Tilt=-100"])
    hs = np.arange(1, PARTS + 1)
    want_up = 0.75 * np.log2(hs) * 6.0206
    # Each render normalises its own power, so compare the shapes with their means taken out.
    du = (up - flat) - (up - flat).mean()
    dd = (dn - flat) - (dn - flat).mean()
    wu = want_up - want_up.mean()
    e_up = float(np.max(np.abs(du - wu)))
    e_dn = float(np.max(np.abs(dd + wu)))
    report("tilt_is_0p75_octave_per_octave", max(e_up, e_dn) < 1.2, up_db=e_up, down_db=e_dn)

    # Odd/Even: +100 % doubles the odd partials and takes the even ones out, and the other way.
    odd = measured_shape("sp_oe_odd", ["Spec A=Saw", "Odd/Even=100"])
    even = measured_shape("sp_oe_even", ["Spec A=Saw", "Odd/Even=-100"])
    report("odd_even_takes_one_family_out",
           odd[1::2].max() < -45.0 and even[2::2].max() < -45.0 and even[0] > -3.0,
           loudest_even_at_plus100=float(odd[1::2].max()), loudest_odd_at_minus100=float(even[2::2].max()))

    # Cutoff: four octaves of gain per octave above it, 24 dB per octave.
    cut = measured_shape("sp_cut", ["Spec A=Saw", "Cutoff=600"])
    lf = np.log2(f0 * hs / 600.0)
    far = lf > 1.2
    slope = np.polyfit(lf[far], (cut - flat)[far], 1)[0]
    report("cutoff_falls_24db_per_octave", abs(slope + 24.0) < 3.0, db_per_octave=float(slope),
           partials_judged=int(far.sum()))

    # Emphasis: a peak at the cutoff, 2.6 octaves of gain (15.7 dB) at 100 %.
    base = measured_shape("sp_emph0", ["Spec A=Saw", "Cutoff=1200", "Emphasis=0"])
    lift = measured_shape("sp_emph1", ["Spec A=Saw", "Cutoff=1200", "Emphasis=100"])
    d = (lift - base) - (lift - base).min()
    at = int(np.argmax(d))
    peak_hz = f0 * (at + 1)
    report("emphasis_peaks_at_the_cutoff", abs(cents(peak_hz, 1200.0)) < 350 and 12.0 < d.max() < 19.0,
           peak_hz=peak_hz, lift_db=float(d.max()))

    # Low Cut: the soft shoulder of aura_engine.h, four octaves of gain per octave under it.
    low = measured_shape("sp_low", ["Spec A=Saw", "Low Cut=500"])
    want_low = -4.0 * hinge(np.log2(500.0) - np.log2(f0 * hs)) * 6.0206
    dl = (low - flat) - (low - flat).mean()
    wl = want_low - want_low.mean()
    report("low_cut_follows_its_shoulder", float(np.max(np.abs(dl - wl))) < 1.2,
           worst_db=float(np.max(np.abs(dl - wl))), partial_1_cut_db=float((low - flat)[0] - (low - flat)[-1]))

    # Partials: the series stops where it says.
    few = measured_shape("sp_parts", ["Spec A=Saw", "Partials=10"])
    report("partials_stops_the_series", few[10:].max() < -50.0 and few[9] > -30.0,
           loudest_above_10_db=float(few[10:].max()), partial_10_db=float(few[9]))


# ---------------------------------------------------------------------------------- life

def check_life():
    f0 = hz(48)

    # Drift: each partial wanders on its own, as the square of the control. Drift<T> runs at
    # about 0.4 RMS of its range, so 100 % (+-50 cents) is about 20 cents RMS.
    def wander(d):
        _, x = run("drift_%d" % d, note(48, 0, 11.0), PLAIN + ["Drift=%d" % d, "Drift Rate=2"], seconds=10.0)
        c, dt = partial_cents(mono(x), f0 * 2)
        return float(np.std(c[int(1.0 / dt):int(9.5 / dt)]))
    with ThreadPoolExecutor(3) as ex:
        w0, w50, w100 = list(ex.map(wander, (0, 50, 100)))
    report("drift_wanders_in_cents", w0 < 0.2 and 10.0 < w100 < 32.0 and 3.0 < w100 / max(w50, 1e-6) < 5.2,
           rms_cents_0_50_100=[w0, w50, w100], square_law_ratio=w100 / max(w50, 1e-6), law_ratio=4.0)

    # Shimmer: partial 20's level swings by 0.6 x Shimmer x (0.3 + 0.7 x 19/23), the engine's law.
    def swing(s):
        _, x = run("shim_%d" % s, note(48, 0, 7.0), PLAIN + ["Shimmer=%d" % s, "Shim Rate=2"], seconds=6.0)
        e, dt = partial_track(mono(x), f0 * 20)
        e = e[int(0.6 / dt):int(5.6 / dt)]
        return float((np.percentile(e, 98) - np.percentile(e, 2)) / (2 * np.mean(e)))
    with ThreadPoolExecutor(3) as ex:
        s0, s50, s100 = list(ex.map(swing, (0, 50, 100)))
    want = 0.6 * (0.3 + 0.7 * 19.0 / (PARTS - 1))
    report("shimmer_swings_the_top_partials",
           s0 < 0.03 and abs(s100 - want) < 0.12 and abs(s50 - 0.5 * want) < 0.12,
           depth_0_50_100=[s0, s50, s100], law_at_100=want)

    # Bloom: the partials enter over 6 s x Bloom^2, low to high, and the other way when negative.
    # Partial h reaches half its level at bloomSec x frac + rise / 2 (a smoothstep is half way
    # through at half its rise), frac = (h - 1) / 23 going up, 1 - that going down.
    def entry(sets, name):
        _, x = run(name, note(48, 0, 13.0), PLAIN + sets, seconds=12.0)
        y = mono(x)
        out = []
        for h in (1, 12, 24):
            e, dt = partial_track(y, f0 * h)
            over = np.where(e > 0.5 * float(np.percentile(e, 97)))[0]
            out.append(round(float(over[0] * dt), 2) if len(over) else 99.0)
        return out
    with ThreadPoolExecutor(3) as ex:
        up, dn, none = list(ex.map(lambda a: entry(*a),
                                   ((["Bloom=100"], "bloom_up"), (["Bloom=-100"], "bloom_dn"),
                                    ([], "bloom_none"))))

    def due(h, rising):
        frac = (h - 1) / float(PARTS - 1)
        return 6.0 * (frac if rising else 1.0 - frac) + 0.5
    want_up = [due(h, True) for h in (1, 12, 24)]
    want_dn = [due(h, False) for h in (1, 12, 24)]
    err = max(max(abs(a - b) for a, b in zip(up, want_up)), max(abs(a - b) for a, b in zip(dn, want_dn)))
    report("bloom_lets_the_partials_in", err < 0.45 and max(none) < 0.2, low_to_high_s=up, want_s=want_up,
           high_to_low_s=dn, bloom_0_s=none, worst_error_s=err)

    _, x = run("bloom_half", note(48, 0, 6.0), PLAIN + ["Bloom=50"], seconds=5.0)
    e, dt = partial_track(mono(x), f0 * 24)
    over = np.where(e > 0.5 * float(np.percentile(e, 97)))[0]
    half = float(over[0] * dt) if len(over) else 99.0
    report("bloom_time_is_six_seconds_squared", abs(half - (6.0 * 0.25 + 0.125)) < 0.3,
           bloom_50_top_partial_s=half, law_s=6.0 * 0.25 + 0.125)

    # Damping: partial h falls at h^0.75 times the rate of the first.
    _, x = run("damp", note(48, 0, 6.0), PLAIN + ["Damping=60"], seconds=5.0)
    y = mono(x)
    rows = []
    for h in (2, 4, 8, 16):
        a = t60_of(y, f0 * 1, 0.3, 3.0)
        b = t60_of(y, f0 * h, 0.3, min(3.0, 3.0 / h ** 0.75 + 0.3))
        rows.append((h, a / b, h ** 0.75))
    worst = max(abs(r[1] / r[2] - 1) for r in rows)
    _, x0 = run("damp0", note(48, 0, 4.0), PLAIN + ["Damping=0"], seconds=3.0)
    flat_h = t60_of(mono(x0), f0 * 16, 0.3, 2.5)
    report("damp_law_is_h_to_the_0p75", worst < 0.2 and flat_h > 20.0, worst_error=worst,
           t60_ratio_vs_law=[(r[0], round(r[1], 2), round(r[2], 2)) for r in rows],
           damp_0_partial_16_t60_s=flat_h)

    # Detune: the pair beats at the interval in Hz, scaled by each partial's own figure (0.6..1.4).
    for ct in (50, 20):
        _, x = run("detune_%d" % ct, note(48, 0, 9.0), PLAIN + ["Detune=%d" % ct, "Width=0"], seconds=8.0)
        e, dt = partial_track(mono(x), f0)
        e = e[int(0.5 / dt):int(7.5 / dt)]
        e = e - e.mean()
        E = np.abs(np.fft.rfft(e * np.hanning(len(e))))
        fr = np.fft.rfftfreq(len(e), dt)
        got = float(fr[1 + int(np.argmax(E[1:]))])
        want = (2 ** (ct / 1200.0) - 1) * f0
        report("detune_%dct_beats_at_the_interval" % ct, 0.6 * want < got < 1.4 * want,
               beat_hz=got, interval_hz=want, per_partial_window=[0.6, 1.4])
    _, x = run("detune_0", note(48, 0, 6.0), PLAIN + ["Detune=0"], seconds=5.0)
    e, dt = partial_track(mono(x), f0)
    e = e[int(0.5 / dt):int(4.5 / dt)]
    report("detune_0_does_not_beat", float(e.max() / max(e.min(), 1e-9)) < 1.05,
           swing=float(e.max() / max(e.min(), 1e-9)))

    # Width: 0 % is mono sample for sample, 100 % spreads.
    _, x = run("width_0", note(48, 0, 2.0), PLAIN + ["Width=0", "Drift=0"], seconds=1.5)
    _, xw = run("width_100", note(48, 0, 2.0), PLAIN + ["Width=100"], seconds=1.5)
    same = float(np.abs(x[:, 0] - x[:, 1]).max())
    corr = float(np.corrcoef(seg(xw, 0.3, 1.4)[:, 0], seg(xw, 0.3, 1.4)[:, 1])[0, 1])
    report("width", same == 0.0 and corr < 0.9, width0_channel_diff=same, width100_correlation=corr)


# ----------------------------------------------------------------------------- envelopes

def check_envelopes():
    f0 = hz(48)
    _, x = run("env_adsr", note(48, 0, 1.0), PLAIN + ["Attack=200", "Decay=400", "Sustain=50", "Release=300"],
               seconds=2.0)
    e = line_env(mono(x), f0, 5.0)
    top = float(e[:120].max())
    at = int(np.argmax(e[:120])) * 0.005
    sus = float(np.mean(e[160:195]))
    rel = e[200:]
    over = np.where(rel < 0.05 * top)[0]
    rel_s = float(over[0] * 0.005) if len(over) else 9.0
    report("amp_envelope", abs(at - 0.2) < 0.05 and abs(db(sus / top) + 6.02) < 1.5 and
           abs(rel_s - 0.3) < 0.12, attack_peak_s=at, sustain_db=db(sus / top), release_to_minus26db_s=rel_s)

    # Env>Cutoff: the mod envelope moves the cutoff five octaves at 100 %.
    _, x = run("env_cut", note(48, 0, 2.5), PLAIN + ["Cutoff=200", "Env>Cutoff=100", "Mod Attack=0.5",
                                                     "Mod Decay=20000", "Mod Sustain=100"], seconds=2.0)
    y = seg(mono(x), 0.6, 1.8)
    _, x0 = run("env_cut0", note(48, 0, 2.5), PLAIN + ["Cutoff=200", "Env>Cutoff=0"], seconds=2.0)
    _, x1 = run("env_cut1", note(48, 0, 2.5), PLAIN + ["Cutoff=6400", "Env>Cutoff=0"], seconds=2.0)
    c_open, c_shut, c_want = centroid(y), centroid(seg(mono(x0), 0.6, 1.8)), centroid(seg(mono(x1), 0.6, 1.8))
    report("env_to_cutoff_is_five_octaves", c_open > 2 * c_shut and abs(db(c_open / c_want)) < 1.0,
           centroid_hz_open=c_open, centroid_hz_shut=c_shut, centroid_hz_at_5_octaves_up=c_want)

    # Vel Sens: a hard key is brighter (through Tilt) and louder.
    out = []
    for v in (40, 127):
        _, x = run("vel_%d" % v, note(48, 0, 1.5, v), PLAIN + ["Vel Sens=100"], seconds=1.2)
        y = seg(mono(x), 0.2, 1.0)
        out.append((centroid(y), db(rms(y))))
    _, xf = run("vel_flat", note(48, 0, 1.5, 40), PLAIN + ["Vel Sens=0"], seconds=1.2)
    flat = centroid(seg(mono(xf), 0.2, 1.0))
    report("vel_sens_brightens_and_lifts", out[0][0] < out[1][0] * 0.8 and out[0][1] < out[1][1] - 3.0 and
           abs(db(flat / centroid(seg(mono(run("vel_flat2", note(48, 0, 1.5, 127), PLAIN + ["Vel Sens=0"],
                                                 seconds=1.2)[1]), 0.2, 1.0)))) < 0.5,
           centroid_hz_v40_v127=[out[0][0], out[1][0]], level_db_v40_v127=[out[0][1], out[1][1]])


# ------------------------------------------------------------------------------- the LFO

def check_lfosync():
    f0 = hz(48)
    for bpm, div, beats in ((120, "1/8", 0.5), (90, "1/8", 0.5), (120, "1/4", 1.0)):
        _, x = run("lfo_%d_%s" % (bpm, div.replace("/", "")), note(48, 0, 5.0),
                   PLAIN + ["LFO Sync=1", "LFO Div=" + div, "LFO Shape=Sine", "LFO>Cutoff=40", "Cutoff=1500"],
                   seconds=4.0, bpm=bpm)
        e = line_env(mono(x), f0 * 12, 5.0)[40:760]
        e = e - e.mean()
        E = np.abs(np.fft.rfft(e * np.hanning(len(e))))
        fr = np.fft.rfftfreq(len(e), 0.005)
        got = float(fr[1 + int(np.argmax(E[1:]))])
        want = bpm / 60.0 / beats
        report("lfo_sync_%dbpm_%s" % (bpm, div), abs(got / want - 1) < 0.08, rate_hz=got, want_hz=want)

    # LFO>Pitch is in semitones: a depth of d is +-d st, so 200*d cents peak to peak. A square
    # holds each of its two values for half a cycle, so the first partial's frequency is read
    # straight off the two plateaus (a phase-derivative track cannot: its analysis window is as
    # wide as the swing it is measuring, and it smears the plateaus into each other).
    for depth in (1, 2, 6):
        _, x = run("lfo_pitch_%d" % depth, note(48, 0, 7.0),
                   PLAIN + ["LFO Rate=0.5", "LFO Shape=Square", "LFO>Pitch=%d" % depth], seconds=6.0)
        y = mono(x)
        lo, hi = f0 * 2 ** (-(depth + 1) / 12.0), f0 * 2 ** ((depth + 1) / 12.0)
        up = peak_freq(y[int(0.25 * SR):int(0.85 * SR)], lo, hi)       # phase 0..0.5, LFO at +1
        dn = peak_freq(y[int(1.25 * SR):int(1.85 * SR)], lo, hi)       # phase 0.5..1, LFO at -1
        span = 1200.0 * np.log2(up / dn)
        report("lfo_to_pitch_is_semitones_%dst" % depth, abs(span - 200.0 * depth) < 6.0,
               peak_to_peak_cents=span, want_cents=200 * depth)

    # It restarts with each note: two notes a second apart reach the same place at the same age.
    _, x = run("lfo_restart", note(48, 0, 1.2) + note(55, 2.0, 3.2),
               PLAIN + ["LFO Rate=2", "LFO Shape=Saw", "LFO>Cutoff=60", "Cutoff=1200"], seconds=4.0)
    a = line_env(mono(x), hz(48) * 8, 5.0)[20:200]
    b = line_env(mono(x), hz(55) * 8, 5.0)[420:600]
    r = float(np.corrcoef(a / max(a.max(), 1e-9), b / max(b.max(), 1e-9))[0, 1])
    report("lfo_restarts_with_each_note", r > 0.8, shape_correlation=r)


# -------------------------------------------------------------------------- the keyboard

def check_voicing():
    # Mono: a new key starts the envelope again, so a patch that has decayed to its sustain
    # comes back up. Legato: only the pitch moves, and the level goes on falling.
    for mode, restart in (("Mono", True), ("Legato", False)):
        _, x = run("voice_" + mode.lower(), note(48, 0, 1.4) + note(55, 0.7, 1.4),
                   PLAIN + ["Mode=" + mode, "Attack=1", "Decay=200", "Sustain=20", "Damping=0"], seconds=1.4)
        e = env_db(mono(x), 5.0)
        bump = float(e[145:165].max() - e[120:138].mean())
        report("voicing_%s_retrigger" % mode.lower(), (bump > 6.0) == restart, level_bump_at_new_key_db=bump,
               expected="envelope restarts" if restart else "pitch only")

    # Last-note priority in Mono: the newest key sounds.
    _, x = run("voice_last", note(48, 0, 1.5) + note(60, 0.4, 1.5), PLAIN + ["Mode=Mono"], seconds=1.4)
    c = cents(line_freq(seg(mono(x), 0.8, 1.3), hz(60)), hz(60))
    report("voicing_last_note_priority", abs(c) < 2.0, cents_off_the_new_key=c)

    # Glide reaches 95 % of the way in its time.
    _, x = run("voice_glide", note(48, 0, 2.0) + note(60, 0.5, 2.0),
               PLAIN + ["Mode=Legato", "Glide=300"], seconds=1.8)
    f = inst_freq(band(mono(x), hz(54), 1.2), 4.0)
    at = cents(max(float(np.mean(f[int(0.80 * SR):int(0.81 * SR)])), 1.0), hz(48))
    full = cents(hz(60), hz(48))
    report("glide_reaches_95pc_in_its_time", 0.90 < at / full < 1.02, reached=at / full, cents_at_300ms=at)

    # Poly 2: a repeated key takes its own voice back instead of stacking.
    ev = note(60, 0, 1.2) + note(60, 0.3, 1.2)
    _, a = run("voice_poly2", ev, PLAIN + ["Mode=Poly 2"], seconds=1.0)
    _, b = run("voice_poly", ev, PLAIN + ["Mode=Poly"], seconds=1.0)
    ra, rb = db(rms(seg(a, 0.6, 0.9).ravel())), db(rms(seg(b, 0.6, 0.9).ravel()))
    report("poly2_does_not_stack", rb - ra > 3.0, poly2_db=ra, poly_db=rb)


def check_pedal():
    for mode in ("Poly", "Mono"):
        ev = ["0:cc:64:127"] + note(60, 0.1, 0.5) + ["1.5:cc:64:0"]
        _, x = run("pedal_" + mode.lower(), ev, PLAIN + ["Mode=" + mode, "Release=80"], seconds=2.2)
        y = mono(x)
        holding = db(rms(seg(y, 1.0, 1.4)))
        after = db(rms(seg(y, 1.8, 2.1)))
        report("pedal_holds_" + mode.lower(), holding > -60 and after - holding < -40,
               while_down_db=holding, after_lift_db=after)

    # All notes off ends everything.
    _, x = run("all_notes_off", note(60, 0, 3.0) + note(64, 0, 3.0) + ["1.0:cc:123:0"],
               PLAIN + ["Release=50"], seconds=2.0)
    report("all_notes_off", db(rms(seg(mono(x), 1.5, 1.9))) < -70, after_db=db(rms(seg(mono(x), 1.5, 1.9))))


# The steal chord is a chromatic cluster, and for a reason: a partial of a held note can land
# on another held note's fundamental and hide its loss, and a stack of thirds is full of those
# (a sixth partial of E3 sits a cent from B5). No interval inside a cluster of eight puts any
# of the twenty-four partials within 45 cents of a fundamental, so every key can be watched.
EIGHT = [60, 61, 62, 63, 64, 65, 66, 67]
NINTH = 68
# The order the keys go down, so that the oldest (63), the newest (61), the lowest (60) and the
# highest (67) are four different keys and each Steal has its own victim. 64 comes in soft, and
# Vel Sens is turned up for this check alone, which makes 64 the quietest voice by about 3 dB.
# (The engine ranks Quietest on each voice's measured output power, and with Vel Sens at 0 every
# voice of this chord carries the same power to within its last bits, so nothing would decide it.)
ORDER = [63, 60, 67, 65, 62, 66, 64, 61]
SOFT = 64
FOUR = [48, 55, 60, 64]


def check_steal():
    """Eight keys held, then a ninth: what each Steal gives up."""
    base = PLAIN + ["Release=40", "Damping=0", "Vel Sens=60"]
    held8 = []
    for i, n in enumerate(ORDER):
        held8 += note(n, 0.02 * i, 3.0, vel=40 if n == SOFT else 100)
    ev = held8 + note(NINTH, 1.0, 3.0)
    want = {"Released": None, "Oldest": 63, "Newest": 61, "Quietest": SOFT, "Lowest": 60, "Highest": 67}

    def one(steal):
        _, x = run("steal_" + steal.lower(), ev, base + ["Steal=" + steal], seconds=2.6)
        y = seg(mono(x), 1.6, 2.4)
        return steal, {n: line_db(y, hz(n)) for n in EIGHT}, line_db(y, hz(NINTH))
    # the same eight keys with no ninth: what each key's level is when nothing is taken
    _, x = run("steal_ref", held8, base + ["Steal=Oldest"], seconds=2.6)
    y = seg(mono(x), 1.6, 2.4)
    rest = {n: line_db(y, hz(n)) for n in EIGHT}
    floor = line_db(y, hz(NINTH))                       # the ninth's line with the ninth not played
    with ThreadPoolExecutor(6) as ex:
        rows = list(ex.map(one, ("Released", "Oldest", "Newest", "Quietest", "Lowest", "Highest")))
    ok, notes = True, []
    for steal, lv, new in rows:
        gone = [n for n, v in lv.items() if v < rest[n] - 24.0]
        if steal == "Released":                         # nothing was let go, so the ninth waits
            good = new < floor + 12.0 and not gone
        else:
            good = new > floor + 24.0 and gone == [want[steal]]
        ok = ok and good
        notes.append("%s:%s" % (steal, "-" if not gone else ",".join(str(g) for g in gone)))
    report("steal_gives_up_the_key_it_names", ok, silenced=" ".join(notes))

    # A held chord under a fast line keeps every note (the line takes the released voices).
    ev = held(FOUR, 4.0)
    for i in range(12):
        ev += note(76 + (i % 5), 0.6 + 0.2 * i, 0.75 + 0.2 * i)
    _, x = run("steal_line", ev, base + ["Steal=Released"], seconds=4.0)
    y = seg(mono(x), 3.2, 3.9)
    lv = [line_db(y, hz(n)) for n in FOUR]
    report("held_chord_survives_a_line", max(lv) - min(lv) < 26.0, chord_partial_db=[round(v, 1) for v in lv])


def check_bend():
    for b in (2, 12):
        _, x = run("bend_%d" % b, note(60, 0, 2.0) + ["0.5:bend:8191", "1.2:bend:-8192"],
                   PLAIN + ["Bend=%d" % b], seconds=1.8)
        y = mono(x)
        up = cents(line_freq(seg(y, 0.7, 1.1), hz(60) * 2 ** (b / 12.0), 300.0), hz(60))
        dn = cents(line_freq(seg(y, 1.4, 1.75), hz(60) * 2 ** (-b / 12.0), 300.0), hz(60))
        report("bend_%d_semitones" % b, abs(up - 100 * b) < 12 and abs(dn + 100 * b) < 12,
               up_cents=up, down_cents=dn, want_cents=100 * b)


def check_controllers():
    """The wheel and channel pressure each open the cutoff an octave, and both together two.
    Read on the partials above the cutoff, not on the centroid: the filter's shoulder is gentle
    and the low partials carry most of the weight, so an octave of cutoff moves the centroid by
    only a quarter while it lifts the sixteenth partial by twenty decibels."""
    base = PLAIN + ["Cutoff=400"]
    f0 = hz(48)
    HIGH = (8, 12, 16, 24)

    def one(name, sets, ev):
        _, x = run("ctl_" + name, ev + note(48, 0, 2.0), sets, seconds=1.6)
        y = seg(mono(x), 0.4, 1.4)
        return np.array([line_db(y, f0 * h) for h in HIGH])
    jobs = (("shut", base, []), ("wheel", base, ["0:cc:1:127"]), ("pressure", base, ["0:cp:127"]),
            ("both", base, ["0:cc:1:127", "0:cp:127"]),
            ("up1", PLAIN + ["Cutoff=800"], []), ("up2", PLAIN + ["Cutoff=1600"], []))
    with ThreadPoolExecutor(6) as ex:
        got = dict(zip([j[0] for j in jobs], ex.map(lambda j: one(*j), jobs)))
    err = {k: float(np.abs(got[k] - got[w]).max()) for k, w in
           (("wheel", "up1"), ("pressure", "up1"), ("both", "up2"))}
    lift = float((got["wheel"] - got["shut"]).min())
    report("wheel_and_pressure_open_the_cutoff", max(err.values()) < 1.0 and lift > 15.0,
           worst_error_db=err, wheel_lift_db=lift,
           partial_db=[(k, np.round(got[k], 1)) for k in ("shut", "wheel", "both")])


# -------------------------------------------------------------------------------- recall

def params_meta():
    with open(os.path.join(ROOT, "plugins", "Aura", "build", "params.json")) as f:
        return json.load(f)


def is_viz(p):
    return not p["automatable"]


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
    stats, _ = run("program_change_keeps_player", ev, player, seconds=1.6 + 0.01 * len(names), dump_end=True)
    end, start, last = stats["params"], dump(player), dump(program=len(names) - 1)
    kept = {k: end[k]["value"] == start[k]["value"] for k in nonviz if end[k]["name"] in ("Steal", "Dice Mode")}
    panel = [end[k]["name"] for k in nonviz if k not in kept and end[k]["name"] != "Dice" and
             abs(end[k]["value"] - last[k]["value"]) > 1e-6]
    report("program_change_keeps_steal_and_dice_mode", len(kept) == 2 and all(kept.values()) and not panel,
           changes=len(names), kept=" ".join("%s=%s" % (end[k]["name"], ok) for k, ok in kept.items()),
           panel_not_on_last_program=panel[:4] or 0)

    tags = [n.split(" ", 1)[0] for n in names[1:]]
    blocks = [t for k, t in enumerate(tags) if k == 0 or t != tags[k - 1]]
    bad = [n for n in names[1:] if not re.fullmatch(r"[A-Z]{2,8} [A-Z0-9][A-Za-z0-9 '\-]+", n)]
    report("program_names", len(names) == 128 and len(set(names)) == len(names) and not bad and
           len(blocks) == len(set(blocks)) and 5 <= len(blocks) <= 10 and max(map(len, names)) <= 24,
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


# -------------------------------------------------------------------------------- clicks

FRAME = int(0.001 * SR)


def fr(t):
    return int(round(t * SR / FRAME))


def hf_frames(x):
    hp = np.abs(sosfilt(butter(4, 9000, "hp", fs=SR, output="sos"), x, axis=0)).max(axis=1)
    n = len(hp) // FRAME
    return hp[: n * FRAME].reshape(n, FRAME).max(axis=1)


def click_metric(x, t_from):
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
# Held and steady: where a step in any gain shows at once.
SMOOTH = PLAIN + ["Spec A=Organ", "Spec B=Glass", "Morph=40", "Cutoff=4000", "Emphasis=20", "Width=60",
                  "Attack=20", "Damping=0"]
# Everything moving: drift, shimmer, a beating detune, the LFO on the morph and the filter.
BUSY = PLAIN + ["Spec A=Glass", "Spec B=Comb", "Morph=50", "Cutoff=5000", "Emphasis=30", "Drift=40",
                "Shimmer=40", "Detune=25", "Width=80", "Damping=20", "Bloom=30", "Noise=20",
                "LFO Rate=0.7", "LFO>Morph=30", "LFO>Cutoff=25"]
GROUPS = [("shape", [1, 2, 3, 4]), ("colour", [5, 6, 7, 8]), ("filter", [9, 10, 11, 12]),
          ("motion", [13, 14, 15, 16]), ("body", [17, 18, 19, 20]), ("amp", [0, 21, 22, 23, 24]),
          ("mod", [25, 26, 27, 28, 29, 30, 31]), ("lfo", [32, 33, 34, 35, 36, 37, 38]),
          ("play", [39, 40, 41, 42, 43])]


def far_move(p, value):
    if p["kind"] == "choice":
        n = len(p["choices"])
        i = int(round(value * (n - 1)))
        return "@%.9g" % (((i + n // 2) % n) / float(n - 1))
    return "@1" if value < 0.5 else "@0"


def chord(seconds, vel=100):
    ev = []
    for n in CHORD:
        ev += note(n, 0, seconds, vel)
    return ev


def check_clicks():
    meta = params_meta()
    params = meta["params"]
    dt = 0.5
    for base_name, base, block in (("smooth", SMOOTH, 128), ("busy", BUSY, 128), ("busy512", BUSY, 512)):
        now = {d["index"]: d["value"] for d in dump(base)}
        for gname, idx in GROUPS:
            ev, at, t = [], [], 1.5
            for i in idx:
                p = params[i]
                ev += ["%.3f:set:%s=%s" % (t, p["name"], far_move(p, now[i])),
                       "%.3f:set:%s=@%.9g" % (t + dt, p["name"], now[i])]
                at += [t, t + dt]
                t += 2 * dt
            secs = t + 0.5
            _, x = run("clicks_%s_%s" % (base_name, gname), chord(secs) + ev, base, seconds=secs, block=block)
            r, tt = move_clicks(x, at)
            who = params[idx[min(len(idx) - 1, int((tt - 1.5) // (2 * dt)))]]["name"]
            report("clicks_%s_%s" % (base_name, gname), r < 4.0, moves=len(at), worst_ratio=r, at_s=tt, param=who)

    # Program changes while a chord sounds: the old voices fade, the new program's notes come
    # 0.4 s later, outside the judged window.
    names = meta["programs"]
    picks = [n for n in names[1:] if n.split(" ")[0] in ("PAD", "DRONE", "ORGAN", "TEXTURE")][:6] or names[:1]
    ev = chord(1.0 + 1.2 * len(picks) + 1.0)
    t, changes = 1.5, []
    for prog in picks:
        ev += ["%.2f:prog:%d" % (t, names.index(prog)), "%.2f:on:48:100" % (t + 0.4), "%.2f:on:55:100" % (t + 0.4)]
        changes.append(t)
        t += 1.2
    _, x = run("clicks_program_change", ev, seconds=t + 0.5, program=names.index(picks[-1]))
    r, tt = move_clicks(x, changes, settle=0.05)
    report("clicks_program_change", r < 4.0, changes=len(changes), worst_ratio=r, at_s=tt)

    # Voice steal: a ninth key over eight held ones fades a voice out in 40 ms.
    ev = []
    for i, n in enumerate(EIGHT):
        ev += note(n, 0.02 * i, 5.0)
    for i in range(6):
        ev += note(74 + i, 1.5 + 0.5 * i, 5.0)
    _, x = run("clicks_steal", ev, SMOOTH + ["Steal=Oldest"], seconds=4.2)
    r, tt = move_clicks(x, [1.5 + 0.5 * i for i in range(6)], settle=0.08)
    report("clicks_voice_steal", r < 4.0, steals=6, worst_ratio=r, at_s=tt)

    _, idle = run("clicks_idle", chord(8.0), SMOOTH, seconds=8.0)
    r, tt = click_metric(idle, 1.4)
    report("clicks_idle", r < 4.0, worst_ratio=r, at_s=tt)
    # What the detector above can see, measured rather than assumed: a one-sample tick is dropped
    # into that same render and grown until both metrics catch it at the right moment. The limit
    # is set by the music, not by the detector: these partials put a 9 kHz-and-up peak of about
    # -62 dBFS in every millisecond frame, and a tick has to stand clear of that.
    a = int(5.5 * SR)
    pos = a + int(np.argmax(np.abs(idle[a:a + SR // 50, 0])))
    found = None
    for dbv in range(-60, -17):
        ticked = idle.copy()
        ticked[pos, 0] += 10 ** (dbv / 20.0)
        r1, t1 = click_metric(ticked, 1.4)
        r2, _ = move_clicks(ticked, [pos / SR])
        if r1 > 4.0 and r2 > 4.0 and abs(t1 - pos / SR) < 0.005:
            found = dbv
            break
    report("clicks_detector_sees_a_one_sample_tick", found is not None and found <= -36,
           detects_from_dbfs=found, want_at_most_dbfs=-36,
           programs_own_hf_dbfs=round(20 * np.log10(float(np.median(hf_frames(idle)))), 1))


# --------------------------------------------------------------------- bounded, programs

def check_bounded():
    for name, sets in (
            ("everything_up", PLAIN + ["Spec A=Saw", "Spec B=Comb", "Morph=50", "Tilt=100", "Emphasis=100",
                                       "Cutoff=8000", "Noise=100", "Drift=100", "Shimmer=100", "Detune=100",
                                       "Bloom=100", "Width=100", "Damping=0", "Attack=5", "Sustain=100"]),
            ("lfo_and_env", PLAIN + ["Spec A=Random", "Spec B=Glass", "Morph=50", "Emphasis=100",
                                     "Cutoff=300", "Env>Cutoff=100", "Env>Emph=100", "Env>Morph=100",
                                     "Mod Attack=0.5", "Mod Decay=20000", "Mod Sustain=100", "LFO Rate=12",
                                     "LFO Shape=S&H", "LFO>Morph=100", "LFO>Cutoff=100", "LFO>Pitch=12",
                                     "Noise=100", "Damping=0"]),
            ("stretched_beat", PLAIN + ["Spec A=Bell", "Stretch=100", "Detune=100", "Drift=100",
                                        "Shimmer=100", "Emphasis=100", "Cutoff=12000", "Damping=0",
                                        "Width=100"])):
        stats, x = run("bounded_" + name, held(EIGHT, 16.0, 127), sets + ["Output=-12"], seconds=16.0)
        grow = db(rms(seg(x, 12, 16).ravel()) / rms(seg(x, 4, 8).ravel()))
        report("bounded_" + name, stats["nonfinite"] == 0 and stats["peak_db"] < 0 and grow < 1.0,
               peak_dbfs=stats["peak_db"], last_4s_vs_4_to_8s_db=grow)


def kweight(x):
    """BS.1770-4 K weighting, the audit's constants."""
    f0, G, Q = 1681.974450955533, 3.999843853973347, 0.7071752369554196
    K = np.tan(np.pi * f0 / SR)
    Vh = 10 ** (G / 20)
    Vb = Vh ** 0.4996667741545416
    b1 = [Vh + Vb * K / Q + K * K, 2 * (K * K - Vh), Vh - Vb * K / Q + K * K]
    a1 = [1 + K / Q + K * K, 2 * (K * K - 1), 1 - K / Q + K * K]
    f0, Q = 38.13547087602444, 0.5003270373238773
    K = np.tan(np.pi * f0 / SR)
    a0 = 1 + K / Q + K * K
    b2, a2 = [1, -2, 1], [1, 2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0]
    return lfilter(b2, a2, lfilter(b1, a1, x, axis=0), axis=0)


def lufs(x):
    y = kweight(x)
    e = (y ** 2).sum(axis=1)
    blk, hop = int(0.4 * SR), int(0.1 * SR)
    z = np.array([e[s:s + blk].mean() for s in range(0, len(e) - blk + 1, hop)])
    L = -0.691 + 10 * np.log10(np.maximum(z, 1e-30))
    g = z[L > -70]
    if not len(g):
        return -70.0
    rel = -0.691 + 10 * np.log10(g.mean()) - 10
    m = (L > -70) & (L > rel)
    return float(-0.691 + 10 * np.log10(z[m].mean())) if m.any() else -70.0


# The set audit's shared instrument phrase: a held chord, an eighth-note line, a low note under
# a high dyad. The same notes every instrument of the set is measured on.
PHRASE = ((0.00, 48, 90, 3.50), (0.00, 55, 84, 3.50), (0.00, 59, 80, 3.50), (0.00, 62, 86, 3.50),
          (4.00, 60, 100, 0.30), (4.25, 63, 70, 0.30), (4.50, 67, 90, 0.30), (4.75, 70, 60, 0.30),
          (5.00, 72, 110, 0.30), (5.25, 70, 64, 0.30), (5.50, 67, 96, 0.30), (5.75, 63, 72, 0.30),
          (6.00, 36, 100, 1.50), (6.00, 67, 80, 1.50), (6.00, 74, 76, 1.50))
PHRASE_EV = [e for t, n, v, d in PHRASE for e in ("%g:on:%d:%d" % (t, n, v), "%g:off:%d" % (t + d, n))]
PHRASE_S = 10.0
SET_INSTRUMENT_MEDIAN = -18.05      # LUFS, the median of the set's eight instruments on this phrase
SET_BANK_MEDIAN, BANK_WINDOW_LU = -20.9, 1.0    # LUFS, the set's instrument bank median
LOUDNESS_WINDOW_LU = 6.0


def check_programs():
    def one(i, name):
        stats, x = run("phrase_%d" % i, PHRASE_EV, program=i, seconds=PHRASE_S)
        return dict(name=name, lufs=lufs(x), peak=stats["peak_db"], nonfinite=stats["nonfinite"],
                    dc=db(np.abs(x.mean(axis=0)).max()))
    rows = each_program(one)
    med = float(np.median([r["lufs"] for r in rows]))
    top = max(rows, key=lambda r: r["peak"])
    bad = [r["name"] for r in rows if r["nonfinite"] or r["peak"] > -1.0 or r["dc"] > -40 or r["lufs"] < -45]
    report("programs_on_the_audit_phrase", not bad, programs=len(rows),
           worst_peak_dbfs="%.2f %s" % (top["peak"], top["name"]), worst_dc_dbfs=max(r["dc"] for r in rows),
           nonfinite=sum(r["nonfinite"] for r in rows), failing=bad[:6] or 0)
    report("init_matches_the_set_median", abs(rows[0]["lufs"] - SET_INSTRUMENT_MEDIAN) < 1.5,
           init_lufs=rows[0]["lufs"], set_median_lufs=SET_INSTRUMENT_MEDIAN,
           off_by_lu=rows[0]["lufs"] - SET_INSTRUMENT_MEDIAN)
    lo = min(rows, key=lambda r: r["lufs"])
    hi = max(rows, key=lambda r: r["lufs"])
    report("programs_loudness", lo["lufs"] - med > -LOUDNESS_WINDOW_LU and hi["lufs"] - med < LOUDNESS_WINDOW_LU
           and abs(med - SET_BANK_MEDIAN) < BANK_WINDOW_LU,
           median_lufs=med, set_bank_median_lufs=SET_BANK_MEDIAN,
           quietest="%+.1f %s" % (lo["lufs"] - med, lo["name"]),
           loudest="%+.1f %s" % (hi["lufs"] - med, hi["name"]), window_lu=LOUDNESS_WINDOW_LU)

    def chords(i, name):
        blocks = (32, 128, 512) if i == 0 else (128,)
        worst, nonfinite = -240.0, 0
        for block in blocks:
            for notes in (FOUR, EIGHT):
                for vel in (100, 127):
                    stats, _ = run("prog_%d_%d_%d_%d" % (i, block, len(notes), vel), held(notes, 2.5, vel),
                                   program=i, seconds=3.0, block=block)
                    worst = max(worst, stats["peak_db"])
                    nonfinite += stats["nonfinite"]
        return dict(name=name, peak=worst, nonfinite=nonfinite, renders=4 * len(blocks))
    rows = each_program(chords)
    top = max(rows, key=lambda r: r["peak"])
    report("programs_4_and_8_notes", all(r["peak"] < 0.0 and not r["nonfinite"] for r in rows),
           renders=sum(r["renders"] for r in rows), nonfinite=sum(r["nonfinite"] for r in rows),
           worst_peak_dbfs="%.2f %s" % (top["peak"], top["name"]))

    meta = params_meta()
    rng = np.random.default_rng(2026)
    worst, nonfinite = -240.0, 0
    for k in range(40):
        sets = ["%s=@%.6f" % (p["name"], rng.random()) for p in meta["params"] if not is_viz(p)] + ["Output=-6"]
        stats, _ = run("random_%d" % k, held(FOUR, 1.5, 127), sets, seconds=2.0)
        worst = max(worst, stats["peak_db"])
        nonfinite += stats["nonfinite"]
    report("random_patches_40_output_minus6", nonfinite == 0 and worst < 0.0, nonfinite=nonfinite,
           worst_peak_dbfs=worst)


# ---------------------------------------------------------------------------------- dice

DICE_KEEP = ("Output", "Mode", "Glide", "Transpose", "Bend", "Steal", "Dice Mode")
MOTION = ("Drift", "Drift Rate", "Shimmer", "Shim Rate", "Bloom", "Detune", "Mod Attack", "Mod Decay",
          "Mod Sustain", "Mod Release", "Env>Cutoff", "Env>Emph", "Env>Morph", "LFO Sync", "LFO Rate",
          "LFO Div", "LFO Shape", "LFO>Morph", "LFO>Cutoff", "LFO>Pitch")


def check_dice():
    meta = params_meta()
    params = [p for p in meta["params"] if not is_viz(p)]
    ev = [e for n in FOUR for e in note(n, 0.3, 2.3)]
    least = {"All": 12, "Sound": 8, "Motion": 4, "Nudge": 4}
    for mode in ("All", "Sound", "Motion", "Nudge"):
        start = {d["name"]: d for d in dump(["Dice Mode=" + mode])}
        worst, quiet, nonfinite, kept, wrong, spring, moved, step = -240.0, 0.0, 0, [], [], [], [], (0.0, "")
        patches = set()
        for k in range(8):
            stats, x = run("dice_%s_%d" % (mode.lower(), k), ["%g:set:Dice=@1" % (0.05 + 0.0113 * k)] + ev,
                           ["Dice Mode=" + mode], seconds=2.8, dump_end=True)
            after = {d["name"]: d for d in stats["params"]}
            worst = max(worst, stats["peak_db"])
            nonfinite += stats["nonfinite"]
            quiet = min(quiet, lufs(x))
            changed = [p["name"] for p in params if abs(after[p["name"]]["value"] - start[p["name"]]["value"]) > 1e-6]
            kept += [n for n in changed if n in DICE_KEEP]
            if mode == "Sound":
                wrong += [n for n in changed if n in MOTION]
            if mode == "Motion":
                wrong += [n for n in changed if n not in MOTION]
            if after["Dice"]["value"] != 0.0:
                spring.append(k)
            moved.append(len(changed))
            if mode == "Nudge":
                step = max([step] + [(abs(after[n]["value"] - start[n]["value"]), n)
                                     for n in changed if meta["params"][after[n]["index"]]["kind"] == "float"])
            patches.add(tuple(round(after[p["name"]]["value"], 6) for p in params))
        ok = nonfinite == 0 and worst < 0.0 and quiet > -45 and not kept and not wrong and not spring and \
            len(patches) == 8 and min(moved) >= least[mode]
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, quietest_lufs=quiet, nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches), kept_moved=sorted(set(kept)) or 0,
               outside_mode=sorted(set(wrong))[:6] or 0,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))


# ----------------------------------------------------------------------------------- cpu

def cpu_of(sets=(), program=None, runs=3, seconds=10.0):
    """The render harness's CPU figure for an 8-note chord, the best of `runs`."""
    best = None
    for _ in range(runs):
        cmd = [RENDER, LIB, "--seconds", str(seconds), "--notes", ",".join(map(str, EIGHT)),
               "--note-len", str(seconds)]
        if program is not None:
            cmd += ["--program", str(program)]
        for s in sets:
            cmd += ["--set", s]
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=True)
        c = json.loads(p.stdout.strip().splitlines()[-1])["cpu_pct"]
        best = c if best is None else min(best, c)
    return best


# Every costly path at once: all twenty-four partials, the spectrum recomputed every tick by the
# LFO and the mod envelope, every partial drifting, shimmering, beating and blooming, plus noise.
WORST = ["Partials=24", "Spec A=Random", "Spec B=Comb", "Morph=50", "Damping=60", "Drift=80", "Shimmer=80",
         "Detune=60", "Bloom=60", "Width=100", "Noise=50", "Emphasis=70", "Cutoff=4000",
         "Env>Cutoff=50", "Env>Morph=40", "Mod Attack=20", "Mod Decay=9000", "Mod Sustain=60",
         "LFO Rate=7", "LFO>Morph=60", "LFO>Cutoff=60", "LFO>Pitch=0.3"]


def check_cpu():
    typical = cpu_of(program=0)
    report("cpu_default_program_init_8_notes", typical < 0.3, cpu_pct=typical, budget=0.3)
    names = params_meta()["programs"]
    rank = sorted((cpu_of(program=i, runs=1), i) for i in range(len(names)))[-3:]
    top = max((cpu_of(program=i), names[i]) for _, i in rank)
    report("cpu_costliest_program_8_notes", top[0] < 0.6, cpu_pct=top[0], budget=0.6, program=top[1])
    worst = cpu_of(WORST)
    report("cpu_worst_case", worst < 0.6, cpu_pct=worst, budget=0.6,
           settings="24 partials drifting, shimmering, beating and blooming, LFO and envelope on the spectrum")


CHECKS = {
    "tuning": check_tuning,
    "aliasing": check_aliasing,
    "shapes": check_shapes,
    "stretch": check_stretch,
    "spectrum": check_spectrum,
    "life": check_life,
    "envelopes": check_envelopes,
    "lfosync": check_lfosync,
    "voicing": check_voicing,
    "pedal": check_pedal,
    "steal": check_steal,
    "bend": check_bend,
    "controllers": check_controllers,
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
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="aura_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    if not os.path.exists(LIB):
        print("Build the plugin first: python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Aura")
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
