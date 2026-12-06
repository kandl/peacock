#!/usr/bin/env python3
"""Strata sound checks: plays scores through tests/strata_host.cpp (and tools/render for the
CPU figures) and measures the output.

Run from anywhere with the workspace venv, after building the plugin:
    .venv/bin/python -I plugins/Strata/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

The checks, and what each one is really asking:

  tables      The 16 tables build in under 50 ms into under 16 MB, and the FFT that builds them
              agrees with direct sums.
  bandlimit   Every table, at three positions, one note per octave from C1 to C8: no line below
              16 kHz that is not a harmonic stands within 45 dB of the strongest line (the
              alias floor per octave is printed; strata_tables.h explains the -50 dB design).
  position    A frame read at a position between two frames is the linear crossfade of the two
              (against the tables dumped by tables_probe), and a slow sweep across all 64
              frames changes the spectrum in steps far smaller than one frame to the next.
  warpzero    Every Warp mode at Warp 0 is the plain table, sample for sample, and Warp 0.01 %
              stays within -30 dB of it; at Warp 100 each mode on a sine has the harmonics of
              the shape it promises (Bend's half cycle in 5 %, Sync 8x, Mirror's fold, Crush's
              four treads) within 0.5 dB.
  warpalias   Each Warp mode at 50 and 100 % on a sine, a saw and a vowel: alias floor below
              -40 dB from C1 to C5 and -25 dB at C6; C7 and C8 printed.
  tuning      Coarse and Fine land on note x 2^(st/12 + ct/1200); Unison 2, 3 and 4 put their
              copies at the stated offsets of Detune.
  subnoise    Sub is an octave below Osc 1 (sine: one line; square: odd harmonics at 1/n);
              Noise Color tilts white noise to dark or bright and keeps its RMS.
  cross       FM 3>1 and FM 3>2 give the Bessel sidebands of 100 % = 2 pi rad; Ring 1x3 at
              100 % removes the carrier and at 50 % puts the sidebands 6 dB under it; Osc3 Key
              Off plays C1 shifted by Coarse whatever the key.
  filter      The five types have their shapes on white noise; Key Track and Env Amt move the
              cutoff by the stated octaves; Drive adds harmonics and moves the level under 4 dB.
  envelopes   Attack reaches the top in its time, Decay lands on Sustain, Release falls 60 dB in
              0.74 x its time; Vel Sens scales the level by 1 - sens x (1 - vel).
  matrix      Every source with the right sign and scale (on Pitch); every destination does
              what the same amount on its own knob does, or what its scaling says.
  audiorate   Noise and Osc 3 into Pitch and into Cutoff are per sample: an Osc 3 above the
              control rate's Nyquist puts its sidebands where they belong, and noise sidebands
              have no notch at the 2756 Hz control rate.
  random      Wander glides between random targets (0.5 to 1.5 s apart) without steps, and
              each note starts at its own point; Jitter does the same every 40 to 120 ms;
              Grit into Amp puts its sidebands 60 to 400 Hz from the carrier (white Noise
              spreads them evenly); into Cutoff, Jitter and Wander move the band above 1.2 kHz
              in 10 ms frames at least three times as much as white Noise does.
  lfosync     LFO 1 synced restarts with each note and turns at the division; LFO 2 synced
              locks to the song position.
  voicing     Mono retriggers, Legato does not, last-note priority, Glide reaches 95 % in its
              time.
  pedal       The sustain pedal holds released notes until it lifts, Poly and Mono.
  steal       Eight held keys and a ninth: Released drops the ninth, Oldest, Newest, Quietest,
              Lowest and Highest each silence the key they name and nothing else; Poly 2 plays
              a repeated key on its own voice and cuts nobody; a held chord with a fast line
              over it keeps every chord note in Released.
  bend        Pitch bend reaches +-Bend semitones.
  controllers Mod wheel and pressure, channel and poly; the most recent of the two wins.
  recall      Every program, traced out of the plugin and set again by name (all 95 non-viz
              values), gives the same parameters and the same sound, sample for sample.
              Program 0 is Init and equals the defaults; the names are "TAG Name" in 24
              characters, one block per tag.
  distinct    Every two programs differ in at least two parameters.
  clicks      No knob move, table change, warp-mode change or program change clicks; a planted
              click of -60 dB is found.
  bounded     Resonance 100 % with Drive 100 % and a loud stack: finite, bounded, no growth.
  programs    Every program with 4 and 8 notes at velocity 100 and 127 (block 128; Init and the
              nine programs older than the bank at blocks 32, 128 and 512 too): finite, under
              0 dBFS, not silent, no DC. The bank's loudness spread, every program within 6 dB
              of the median. 40 random patches: finite, under 0 dBFS.
  dice        Dice in each mode, eight rolls: only what the mode names moves (Sound leaves the
              LFOs, mod envelope and matrix; Motion leaves everything else; Nudge moves a knob
              by a quarter of its travel at most; a stepped value such as Coarse is redrawn one time
              in five), Output, Mode, Steal, Bend and Dice Mode never
              move, the button springs back, and every roll sounds, finite and under 0 dBFS.
  cpu         Init (the default program) with an 8-note chord within 0.3 %; the costliest
              program and the worst case in docs/DESIGN.md within 0.6 %.

Checks written on the defaults before Init (clicks, bounded, guard, cpu) start from
STRATA_PAD, those defaults by name, so they still test what they tested.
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
from scipy.signal import butter, hilbert, lfilter, sosfilt
from scipy.signal.windows import blackmanharris

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Strata", "build", "native",
                   "strata.dylib" if sys.platform == "darwin" else "strata.so")
SR = 44100
CHUNK_HZ = SR / 16.0          # the control rate

OUT_DIR = None
HOST = None
PROBE = None
results = []

# One plain oscillator straight through: Osc 1 alone on Basic frame 0 (a sine), no unison, no
# drift, the filter a 20 Hz Butterworth high pass (Resonance 7.53 % is Q 0.707: flat within
# 0.05 dB above 60 Hz), envelopes square, nothing in the matrix.
PLAIN = ["Unison=1", "Drift=0", "Width=0", "Level 1=50", "Level 2=0", "Level 3=0", "Table 1=Basic",
         "Position 1=0", "Filter=HP", "Cutoff=20", "Resonance=7.53", "Drive=0", "Env Amt=0", "Key Track=0",
         "Vel>Filter=0", "Vel Sens=0", "Attack=0.5", "Decay=5", "Sustain=100", "Release=5",
         "Mod 1 Src=Off", "Mod 2 Src=Off", "Mod 3 Src=Off"]


def build():
    global HOST, PROBE
    HOST = os.path.join(OUT_DIR, "strata_host")
    PROBE = os.path.join(OUT_DIR, "tables_probe")
    for src, exe in (("strata_host.cpp", HOST), ("tables_probe.cpp", PROBE)):
        subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(SDK, "framework"),
                        os.path.join(HERE, src), "-o", exe], check=True)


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
        raise RuntimeError("strata_host failed: %s\n%s" % (" ".join(cmd), p.stderr))
    lines = p.stdout.strip().splitlines()
    stats = json.loads(lines[-1])
    if dump_end:
        stats["params"] = json.loads(lines[-2])
    x = np.fromfile(path, dtype=np.float32).astype(np.float64).reshape(-1, 2)
    if not OUT_KEEP:
        os.remove(path)
    return stats, x


OUT_KEEP = False


def note(n, t0=0.0, t1=None, vel=100):
    ev = ["%g:on:%d:%d" % (t0, n, vel)]
    if t1 is not None:
        ev.append("%g:off:%d" % (t1, n))
    return ev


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
        if isinstance(v, float):
            return "%.4g" % v
        if isinstance(v, (list, tuple)):
            return "[" + " ".join(f(u) for u in v) + "]"
        return str(v)
    print("%-28s %s  %s" % (name, "PASS" if ok else "FAIL", ", ".join("%s=%s" % (k, f(v)) for k, v in numbers.items())),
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
    w = np.hanning(n)
    X = np.abs(np.fft.rfft(y * w, 8 * n))
    f = np.fft.rfftfreq(8 * n, 1.0 / SR)
    m = (f >= lo) & (f <= hi)
    i = int(np.argmax(np.where(m, X, 0.0)))
    a, b, c = np.log(X[i - 1] + 1e-30), np.log(X[i] + 1e-30), np.log(X[i + 1] + 1e-30)
    d = 0.5 * (a - c) / (a - 2 * b + c)
    return float(f[i] + d * (f[1] - f[0]))


def cents(f, ref):
    return 1200.0 * np.log2(f / ref)


def harmonics(y, f0, count):
    """Amplitudes of harmonics 1..count of f0 (line power, as amplitude)."""
    f, p = spectrum(y)
    return np.array([np.sqrt(2.0 * line(f, p, k * f0)) for k in range(1, count + 1)])


def inst_freq(y, smooth_ms=3.0):
    """Instantaneous frequency of one sine (Hilbert), smoothed; one value per sample."""
    ph = np.unwrap(np.angle(hilbert(y)))
    f = np.diff(ph) * SR / (2 * np.pi)
    k = max(1, int(smooth_ms * 1e-3 * SR))
    return np.convolve(f, np.ones(k) / k, mode="same")


def env_db(y, frame_ms=2.0):
    """RMS per frame, in dB; one value per frame."""
    n = int(frame_ms * 1e-3 * SR)
    m = len(y) // n
    r = np.sqrt(np.mean(np.square(y[: m * n].reshape(m, n)), axis=1))
    return 20 * np.log10(np.maximum(r, 1e-12))


# ------------------------------------------------------------------------------------ tables

TABLES = ["Basic", "Pulse", "Reso", "Vowel", "Choir", "Additive", "Organ", "HardSync",
          "Fold", "PhaseDst", "FM", "Bell", "Glass", "Comb", "Digital", "Grit"]


def check_tables():
    p = subprocess.run([PROBE, "time", "15"], stdout=subprocess.PIPE, text=True, check=True)
    t = json.loads(p.stdout)
    report("tables_build", t["median_ms"] < 50.0 and t["bytes"] < 16e6, median_ms=t["median_ms"],
           max_ms=t["max_ms"], mbytes=t["bytes"] / 1e6)
    p = subprocess.run([PROBE, "verify"], stdout=subprocess.PIPE, text=True)
    v = json.loads(p.stdout)
    report("tables_fft", p.returncode == 0, **v)


def alias_floor(y, f0, top=16000.0, f0s=None):
    """Strongest spectral line below `top` that is not a harmonic of f0 (or of any of f0s),
    against the strongest line, in dB. The mask around each harmonic is the window's main lobe
    plus 2e-5 of the harmonic's frequency (tuning error)."""
    f, p = spectrum(y)
    df = f[1] - f[0]
    harm = np.zeros(len(f), bool)
    for base in (f0s if f0s is not None else [f0]):
        k = np.arange(1, int(SR / 2 / base) + 1)
        for c in k * base:
            harm |= np.abs(f - c) <= 5.0 * df + 2e-5 * c
    band = (~harm) & (f > 20.0) & (f < top)
    return db(np.sqrt(p[band].max() / p.max()))


OCTAVES = [24, 36, 48, 60, 72, 84, 96, 108]


def octave_score(step=0.6, hold=0.45):
    ev = []
    for k, n in enumerate(OCTAVES):
        ev += note(n, k * step, k * step + hold)
    return ev, len(OCTAVES) * step


def octave_floors(x, step=0.6, hold=0.45, f0s_of=None):
    y = mono(x)
    out = []
    for k, n in enumerate(OCTAVES):
        s = seg(y, k * step + 0.05, k * step + hold)
        out.append(alias_floor(s, hz(n), f0s=f0s_of(n) if f0s_of else None))
    return out


def check_bandlimit():
    ev, secs = octave_score()
    worst = np.full(len(OCTAVES), -300.0)
    where = [""] * len(OCTAVES)
    for t in TABLES:
        for pos in (0, 50, 100):
            _, x = run("bl_%s_%d" % (t, pos), ev, PLAIN + ["Table 1=" + t, "Position 1=%d" % pos], seconds=secs)
            fl = octave_floors(x)
            for k, v in enumerate(fl):
                if v > worst[k]:
                    worst[k], where[k] = v, "%s@%d" % (t, pos)
    k = int(np.argmax(worst))
    report("bandlimit_tables", worst.max() < -45.0, floor_db_per_octave_C1_C8=[round(v, 1) for v in worst],
           worst_at="C%d %s" % (k + 1, where[k]))


# ------------------------------------------------------------------------------------ position

def load_tables():
    """Level 0 of every table from tables_probe dump: {name: [64, L] array}."""
    path = os.path.join(OUT_DIR, "tables.f32")
    subprocess.run([PROBE, "dump", path], check=True)
    raw = open(path, "rb").read()
    out, off = {}, 0
    for t in TABLES:
        n = int(np.frombuffer(raw, np.int32, 1, off)[0])
        off += 4
        out[t] = np.frombuffer(raw, np.float32, 64 * n, off).reshape(64, n).astype(np.float64)
        off += 4 * 64 * n
    return out


def frame_harmonics(wave, count):
    X = np.fft.rfft(wave) / (len(wave) / 2.0)
    return np.abs(X[1:count + 1])


FINE_441 = 1200.0 * np.log2(441.0 / 440.0)    # A4 + this many cents is 441 Hz: 100 samples a cycle


def check_position():
    tables = load_tables()
    # A read between two frames is their linear crossfade: C2 (level 0), 24 harmonics compared.
    worst = 0.0
    for t in ("Basic", "Vowel", "Digital", "Grit", "Bell"):
        for f, w in ((10, 0.0), (10, 0.5), (40, 0.25), (62, 0.75)):
            pos = 100.0 * (f + w) / 63.0
            _, x = run("pos_%s_%d" % (t, f), note(36, 0, 1.4), PLAIN + ["Table 1=" + t, "Position 1=%.6f" % pos],
                       seconds=1.5)
            got = harmonics(seg(mono(x), 0.3, 1.3), hz(36), 24)
            want = frame_harmonics((1 - w) * tables[t][f] + w * tables[t][f + 1], 24)
            g = np.dot(got, want) / np.dot(want, want)
            err = np.linalg.norm(got - g * want) / np.linalg.norm(g * want)
            worst = max(worst, err)
    report("position_crossfade", worst < 0.02, worst_rel_err=worst)

    # A slow sweep over all 64 frames (Mod Env into Pos 1 over 8 s, at 441 Hz so a cycle is
    # exactly 100 samples): how much each cycle differs from the one before. A crossfade spreads
    # one frame's change over every cycle between two frames; a stepped read would put it all
    # in one cycle, the peak then standing (cycles per frame) x above the local median.
    for t in ("Vowel", "Digital"):
        _, x = run("pos_sweep_" + t, note(69, 0, 9.5),
                   PLAIN + ["Table 1=" + t, "Fine 1=%.5f" % FINE_441, "Mod 1 Src=Mod Env", "Mod 1 Dst=Pos 1",
                            "Mod 1 Amt=100", "Mod Attack=8000", "Mod Sustain=100"], seconds=10.0)
        y = mono(x)
        c = y[: len(y) // 100 * 100].reshape(-1, 100)
        d = np.sqrt(np.mean(np.square(np.diff(c, axis=0)), axis=1))
        a, b = int(0.2 * 441), int(8.0 * 441)
        d = d[a:b]
        k = 220
        med = np.array([np.median(d[max(0, i - k):i + k]) for i in range(len(d))])
        ratio = float((d / np.maximum(med, 1e-12)).max())
        # Frames crossed per cycle at the sweep's fastest (the envelope's start): its attack
        # curve starts 1.9x faster than its average.
        per_frame = 1.0 / (63.0 * 1.9 / (8.0 * 441.0))
        report("position_sweep_" + t, ratio < 4.0, worst_cycle_step_re_median=ratio,
               stepped_read_would_be=per_frame)


# ------------------------------------------------------------------------------------ warp

MODES = ("Bend", "Sync", "Mirror", "Crush")


def warp_sets(mode, warp, table="Basic", pos=0):
    return PLAIN + ["Table 1=" + table, "Position 1=%g" % pos, "Warp Mode 1=" + mode, "Warp 1=%g" % warp]


def ideal_harmonics(fn, count, n=1 << 16):
    t = np.arange(n) / n
    return frame_harmonics(fn(t), count)


def check_warpzero():
    _, ref = run("wz_ref", note(69, 0, 1.0), warp_sets("Bend", 0, "Vowel", 40), seconds=1.2)
    for m in MODES:
        _, x = run("wz_" + m, note(69, 0, 1.0), warp_sets(m, 0, "Vowel", 40), seconds=1.2)
        same = float(np.abs(x - ref).max())
        _, x1 = run("wz1_" + m, note(69, 0, 1.0), warp_sets(m, 0.01, "Vowel", 40), seconds=1.2)
        near = db(rms(seg(x1 - ref, 0.1, 1.0)) / rms(seg(ref, 0.1, 1.0)))
        report("warp0_plain_" + m, same == 0.0 and near < -30.0, max_diff_at_0=same, diff_at_0_01pct_db=near)

    # Warp 100 on a sine (Basic frame 0) against the shape each mode promises.
    def bend(t):
        k = 0.5 * (1 - 0.9)
        p = np.where(t < k, t * 0.5 / k, 0.5 + (t - k) * 0.5 / (1 - k))
        return np.sin(2 * np.pi * p)
    promises = {
        "Bend": bend,                                                 # first half of the cycle in 5 %
        "Sync": lambda t: np.sin(2 * np.pi * 8 * t),                  # 8x, restarting each cycle
        "Mirror": lambda t: np.abs(np.sin(2 * np.pi * t)),            # forward to 0.5, back to 0
        "Crush": lambda t: np.sin(2 * np.pi * np.floor(4 * t) / 4),   # 4 flat treads a cycle
    }
    for m in MODES:
        _, x = run("w100_" + m, note(57, 0, 1.4), warp_sets(m, 100), seconds=1.5)
        got = harmonics(seg(mono(x), 0.3, 1.3), hz(57), 12)
        want = ideal_harmonics(promises[m], 12)
        top = want.max()
        sig = want > top * 0.01                    # harmonics above -40 dB
        g = np.dot(got[sig], want[sig]) / np.dot(want[sig], want[sig])
        dev = np.abs(20 * np.log10(np.maximum(got[sig], 1e-12) / (g * want[sig])))
        stray = got[~sig].max() / (g * top) if (~sig).any() else 0.0
        report("warp100_" + m, dev.max() < 0.5 and stray < 0.01, worst_harmonic_dev_db=float(dev.max()),
               stray_db=db(stray))


WARP_GATE = np.array([-40, -40, -40, -40, -40, -25, 0, 0], float)   # C1..C8; C7 and C8 printed only


def check_warpalias():
    """A warped phase has steps and corners the tables cannot band-limit; polyBLEP and polyBLAMP
    take the worst out, and what is left grows with the note. Gated up to C6 (1 kHz), printed
    above: a warped saw at 2 to 4 kHz fundamentals aliases audibly without oversampling."""
    ev, secs = octave_score()
    for m in MODES:
        worst = np.full(len(OCTAVES), -300.0)
        for w in (50, 100):
            for t, pos in (("Basic", 0), ("Basic", 60), ("Vowel", 50)):
                _, x = run("wa_%s_%d_%s%d" % (m, w, t, pos), ev, warp_sets(m, w, t, pos), seconds=secs)
                worst = np.maximum(worst, octave_floors(x))
        report("warp_alias_" + m, bool(np.all(worst[:6] < WARP_GATE[:6])),
               floor_db_per_octave_C1_C8=[round(v, 1) for v in worst])


# ------------------------------------------------------------------------------------ tuning

def check_tuning():
    worst = 0.0
    cases = [(c, f) for c in (-24, -7, 0, 7, 24) for f in (0,)] + [(0, f) for f in (-100, -33, 50, 100)] + [(12, -50)]
    for o in (1, 2, 3):
        mute = ["Level %d=0" % k for k in (1, 2, 3) if k != o]
        for crs, fine in cases if o == 1 else cases[::3]:
            sets = PLAIN + mute + ["Level %d=50" % o, "Table %d=Basic" % o, "Position %d=0" % o,
                                   "Coarse %d=%d" % (o, crs), "Fine %d=%g" % (o, fine)]
            _, x = run("tune_%d_%d_%g" % (o, crs, fine), note(69, 0, 1.4), sets, seconds=1.5)
            want = 440.0 * 2 ** ((crs + fine / 100.0) / 12.0)
            got = peak_freq(seg(mono(x), 0.2, 1.4))
            worst = max(worst, abs(cents(got, want)))
    report("tuning_coarse_fine", worst < 0.5, worst_cents=worst)

    # Unison: copies at the stated fractions of Detune (Width 0, Drift 0), at A5.
    offsets = {2: [-0.5, 0.5], 3: [-0.5, 0.0, 0.5], 4: [-0.5, -1 / 6, 1 / 6, 0.5]}
    for u, frac in offsets.items():
        _, x = run("uni_%d" % u, note(81, 0, 4.2), PLAIN + ["Unison=%d" % u, "Detune=40"], seconds=4.3)
        y = seg(mono(x), 0.2, 4.2)
        f, p = spectrum(y)
        m = (f > 860) & (f < 900)
        idx = np.where(m)[0]
        loc = [i for i in idx if p[i] > p[i - 1] and p[i] >= p[i + 1] and p[i] > p[m].max() * 0.1]
        got = sorted(cents(f[i], 880.0) for i in sorted(loc, key=lambda i: -p[i])[:u])
        want = [40 * v for v in frac]
        err = max(abs(g - w) for g, w in zip(got, want)) if len(got) == u else 99.0
        report("unison_%d_detune" % u, err < 0.6, copies_cents=[round(g, 2) for g in got], want=want)


# ------------------------------------------------------------------------------------ sub, noise

def welch(y, n=4096):
    from scipy.signal import welch as w
    return w(y, SR, nperseg=n)


def band_db(f, p, lo, hi):
    m = (f >= lo) & (f <= hi)
    return 10 * np.log10(np.mean(p[m]))


def check_subnoise():
    for wave, want in (("Sine", {2: -200, 3: -200}), ("Square", {2: -200, 3: -9.54, 5: -13.98})):
        _, x = run("sub_" + wave, note(69, 0, 1.4), PLAIN + ["Level 1=0", "Sub Level=100", "Sub Wave=" + wave,
                                                             "Coarse 1=7"], seconds=1.5)
        y = seg(mono(x), 0.2, 1.4)
        f0 = 440.0 * 2 ** (7 / 12.0) / 2
        h = harmonics(y, f0, 6)
        rel = {k: db(h[k - 1] / h[0]) for k in want}
        ok = all((rel[k] < -40) if v < -100 else abs(rel[k] - v) < 0.5 for k, v in want.items())
        got = peak_freq(y)
        report("sub_" + wave.lower(), ok and abs(cents(got, f0)) < 0.5, f0_cents=cents(got, f0),
               harmonics_db={k: round(v, 2) for k, v in rel.items()})

    levels, tilt = {}, {}
    for col in (-100, -50, 0, 50, 100):
        _, x = run("noise_%d" % col, note(69, 0, 4.0), PLAIN + ["Level 1=0", "Noise=100", "Noise Color=%d" % col],
                   seconds=4.0)
        y = seg(x[:, 0], 0.2, 3.9)
        f, p = welch(y)
        levels[col] = db(rms(y))
        tilt[col] = band_db(f, p, 7000, 9000) - band_db(f, p, 150, 250)
    spread = max(levels.values()) - min(levels.values())
    ok = tilt[-100] < -18 and tilt[100] > 15 and abs(tilt[0]) < 1.5 and tilt[-100] < tilt[-50] < tilt[0] < tilt[50] < tilt[100]
    report("noise_color", ok and spread < 1.5, tilt_8k_vs_200_db=[round(tilt[c], 1) for c in sorted(tilt)],
           rms_spread_db=spread)


# ------------------------------------------------------------------------------------ cross modulation

def check_cross():
    from scipy.special import jv
    fm_mod = 32.7031957 * 4.0          # Osc3 Key Off: C1 + 24 st = C3, whatever the key
    osc3 = ["Table 3=Basic", "Position 3=0", "Level 3=0", "Osc3 Key=0", "Coarse 3=24"]
    car = hz(81)
    for which, sets in (("31", ["FM 3>1=%g"]), ("32", ["Level 1=0", "Level 2=50", "Table 2=Basic", "Position 2=0",
                                                       "Fine 2=0", "FM 3>2=%g"])):
        worst = 0.0
        for amt in (10, 30):
            ss = PLAIN + osc3 + [v % amt if "%" in v else v for v in sets]
            _, x = run("fm%s_%d" % (which, amt), note(81, 0, 1.4), ss, seconds=1.5)
            y = seg(mono(x), 0.2, 1.4)
            f, p = spectrum(y)
            beta = 2 * np.pi * amt / 100.0
            l0 = line(f, p, car)
            for k in (1, 2):
                got = 10 * np.log10((line(f, p, car + k * fm_mod) + line(f, p, car - k * fm_mod)) / 2 / l0)
                want = 20 * np.log10(abs(jv(k, beta) / jv(0, beta)))
                worst = max(worst, abs(got - want))
        report("fm_3to%s_bessel" % which[1], worst < 0.5, worst_sideband_err_db=worst)

    res = {}
    for amt in (50, 100):
        _, x = run("ring_%d" % amt, note(81, 0, 1.4), PLAIN + osc3 + ["Ring 1x3=%d" % amt], seconds=1.5)
        y = seg(mono(x), 0.2, 1.4)
        f, p = spectrum(y)
        side = (line(f, p, car + fm_mod) + line(f, p, car - fm_mod)) / 2
        res[amt] = 10 * np.log10(side / line(f, p, car))
    report("ring_1x3", res[100] > 40 and abs(res[50] - (-6.02)) < 0.3, sideband_re_carrier_100_db=res[100],
           sideband_re_carrier_50_db=res[50])

    worst = 0.0
    for crs in (0, 12):
        for n in (60, 72):
            _, x = run("o3off_%d_%d" % (crs, n), note(n, 0, 2.4),
                       PLAIN + ["Level 1=0", "Level 3=50", "Table 3=Basic", "Position 3=0", "Osc3 Key=0",
                                "Coarse 3=%d" % crs], seconds=2.5)
            got = peak_freq(seg(mono(x), 0.3, 2.4))
            worst = max(worst, abs(cents(got, 32.7031957 * 2 ** (crs / 12.0))))
    report("osc3_key_off", worst < 1.0, worst_cents=worst)


# ------------------------------------------------------------------------------------ filter

# Noise at 10 %: quiet enough that the filter's in-loop soft clip stays linear on resonant peaks.
NOISE = PLAIN + ["Level 1=0", "Noise=10"]


def res_k(res_pct):
    return 2.0 * 0.01 ** (res_pct / 100.0)


def svf_db(f, fc, k, kind):
    """The TPT state-variable filter's response: the analog prototype at the prewarped frequency."""
    s = 1j * np.tan(np.pi * f / SR) / np.tan(np.pi * fc / SR)
    d1 = s * s + k * s + 1
    d2 = s * s + np.sqrt(2) * s + 1
    h = {"LP 24": 1 / d1 / d2, "LP 12": 1 / d1, "BP": k * s / d1, "HP": s * s / d1, "Notch": (s * s + 1) / d1}[kind]
    return 20 * np.log10(np.abs(h))


def noise_response(name, sets, n=60, seconds=6.0, ref=None):
    """|H|^2 in dB of the filter on white noise, against the open (20 Hz high pass) render."""
    _, x = run(name, note(n, 0, seconds), NOISE + sets, seconds=seconds)
    f, p = welch(seg(x[:, 0], 0.3, seconds - 0.1), 8192)
    return f, 10 * np.log10(p / ref)


def crossing(f, h, level):
    """The lowest frequency above 40 Hz where h falls through `level` dB (interpolated)."""
    i = np.where((f > 40) & (h < level))[0][0]
    return float(np.interp(level, [h[i], h[i - 1]], [f[i], f[i - 1]]))


def check_filter():
    _, x = run("filt_ref", note(60, 0, 6.0), NOISE, seconds=6.0)
    f, ref = welch(seg(x[:, 0], 0.3, 5.9), 8192)
    probe = np.array([125, 250, 500, 700, 1000, 1400, 2000, 4000, 8000], float)
    for kind in ("LP 24", "LP 12", "BP", "HP", "Notch"):
        worst = 0.0
        for res in (7.53, 50):
            ff, h = noise_response("filt_%s_%g" % (kind, res), ["Filter=" + kind, "Cutoff=1000", "Resonance=%g" % res],
                                   ref=ref)
            want = svf_db(probe, 1000.0, res_k(res), kind)
            got = np.interp(probe, ff, h)
            m = want > -40
            worst = max(worst, float(np.abs(got[m] - want[m]).max()))
        report("filter_" + kind.replace(" ", "").lower(), worst < 1.5, worst_dev_db=worst)

    # Key Track: 100 % is an octave of cutoff per octave of key from C4 (LP 12, Q 0.707, -3 dB point).
    lp = ["Filter=LP 12", "Cutoff=500", "Resonance=7.53"]
    for kt, want in ((100, 4.0), (50, 2.0), (0, 1.0)):
        a = crossing(*noise_response("kt_%d_60" % kt, lp + ["Key Track=%d" % kt], n=60, ref=ref), -3.0)
        b = crossing(*noise_response("kt_%d_84" % kt, lp + ["Key Track=%d" % kt], n=84, ref=ref), -3.0)
        report("key_track_%d" % kt, abs(b / a / want - 1) < 0.03, cutoff_ratio_2_octaves=b / a, want=want)

    # Env Amt at sustain 100: +-5 octaves at 100 %; Vel>Filter scales it by velocity.
    env = lp + ["F Attack=0.5", "F Decay=5", "F Sustain=100"]
    base = crossing(*noise_response("env_0", lp, ref=ref), -3.0)
    for amt, vf, vel, want in ((40, 0, 100, 4.0), (-40, 0, 100, 0.25), (40, 100, 64, 2 ** (2 * 64 / 127.0))):
        name = "env_%d_%d_%d" % (amt, vf, vel)
        _, x = run(name, note(60, 0, 6.0, vel), NOISE + env + ["Env Amt=%d" % amt, "Vel>Filter=%d" % vf], seconds=6.0)
        ff, p = welch(seg(x[:, 0], 0.3, 5.9), 8192)
        got = crossing(ff, 10 * np.log10(p / ref), -3.0) / base
        report("env_amt_%+d_velf%d_vel%d" % (amt, vf, vel), abs(got / want - 1) < 0.03, cutoff_ratio=got, want=want)

    # Drive: harmonics grow; the make-up gain holds a full oscillator's peak, so the RMS rises only
    # as the sine squares off (a square's RMS is 3 dB over a sine's of the same peak).
    out = {}
    for d in (0, 50, 100):
        _, x = run("drive_%d" % d, note(57, 0, 1.4), PLAIN + ["Level 1=80", "Drive=%d" % d], seconds=1.5)
        y = seg(mono(x), 0.2, 1.4)
        h = harmonics(y, hz(57), 5)
        out[d] = (db(h[2] / h[0]), db(rms(y)))
    lvl = out[100][1] - out[0][1]
    report("drive", out[0][0] < -55 and out[100][0] > -25 and out[0][0] < out[50][0] < out[100][0] and abs(lvl) < 4,
           h3_db=[round(out[d][0], 1) for d in (0, 50, 100)], level_change_db=lvl)


# ------------------------------------------------------------------------------------ envelopes

def amp_env(y, smooth_ms=1.0):
    a = np.abs(hilbert(y))
    k = max(1, int(smooth_ms * 1e-3 * SR))
    return np.convolve(a, np.ones(k) / k, mode="same")


def check_envelopes():
    sets = PLAIN + ["Attack=200", "Decay=300", "Sustain=50", "Release=400"]
    _, x = run("env_amp", note(69, 0, 1.5), sets, seconds=2.5)
    e = amp_env(mono(x))
    top = e[: int(0.6 * SR)].max()
    t_peak = np.argmax(e[: int(0.6 * SR)]) / SR
    sus = np.median(e[int(1.0 * SR):int(1.4 * SR)])
    at_decay = e[int((t_peak + 0.3) * SR)]
    early = e[int((t_peak + 0.228 * 0.3) * SR)]
    rel_from = np.median(e[int(1.4 * SR):int(1.5 * SR)])
    after = e[int(1.5 * SR):]
    t60 = np.where(after < rel_from * 1e-3)[0][0] / SR
    ok = (abs(t_peak - 0.2) < 0.01 and abs(db(sus / top) + 6.02) < 0.2 and abs(db(at_decay / sus)) < 0.15
          and abs(db(early / sus) - 1.0) < 0.3 and abs(t60 / (0.74 * 0.4) - 1) < 0.05)
    report("amp_envelope", ok, attack_s=t_peak, sustain_db=db(sus / top), at_decay_end_db=db(at_decay / sus),
           decay_23pct_db=db(early / sus), release_minus60_s=t60, release_want_s=0.74 * 0.4)

    # Filter envelope: the cutoff climbs for F Attack and peaks then (noise through LP 24).
    _, x = run("env_filter", note(60, 0, 1.5), NOISE + ["Filter=LP 24", "Cutoff=100", "Env Amt=100", "F Attack=300",
                                                       "F Decay=2000", "F Sustain=0"], seconds=1.5)
    hp = sosfilt(butter(4, 2000, "hp", fs=SR, output="sos"), x[:, 0])
    r = env_db(hp, 10.0)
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

def mod(i, src, dst, amt):
    return ["Mod %d Src=%s" % (i, src), "Mod %d Dst=%s" % (i, dst), "Mod %d Amt=%.6g" % (i, amt)]


# The defaults before Init, now the program PAD Strata Pad: every value where it differs from Init.
STRATA_PAD = ["Position 1=30", "Table 2=Choir", "Position 2=40", "Fine 2=7", "Coarse 3=-12", "Unison=2", "Drift=20",
              "Cutoff=3000", "Resonance=15", "Filter=LP 12", "Drive=10", "Env Amt=20", "Key Track=50",
              "Vel>Filter=30", "F Attack=400", "F Decay=2500", "F Sustain=50", "F Release=1500", "Attack=300",
              "Decay=2000", "Sustain=85", "Release=1500"] + \
    mod(1, "LFO 2", "Pos 1", 25) + mod(2, "Wheel", "Cutoff", 40) + mod(3, "Pressure", "Pos 1", 25)


def steady_cents(x, n, t0=0.3, t1=1.3, lo=10.0, hi=20000.0):
    return cents(peak_freq(seg(mono(x), t0, t1), lo, hi), hz(n))


def dev_cents(x, ref_hz, t0, t1):
    """The pitch of a single sine, in cents against ref_hz, sample by sample from t0 to t1."""
    return cents(np.maximum(seg(inst_freq(mono(x)), t0, t1), 1.0), ref_hz)


def times(t0, t1):
    return np.arange(int(t0 * SR), int(t1 * SR)) / SR


def fit_sine(y, f, t):
    """Amplitude and phase in degrees of the best y ~ A sin(2 pi f t + phase) + c."""
    m = np.column_stack([np.sin(2 * np.pi * f * t), np.cos(2 * np.pi * f * t), np.ones_like(t)])
    c = np.linalg.lstsq(m, y, rcond=None)[0]
    return float(np.hypot(c[0], c[1])), float(np.degrees(np.arctan2(c[1], c[0])))


def same_sound(name, mx_sets, knob_sets, events, seconds=1.4, t0=0.3, t1=1.3):
    """How far (dB) the matrix render is from the knob render: the RMS of their difference."""
    _, a = run(name + "_mx", events, mx_sets, seconds=seconds)
    _, b = run(name + "_knob", events, knob_sets, seconds=seconds)
    a, b = seg(a, t0, t1), seg(b, t0, t1)
    return db(rms((a - b).ravel()) / max(rms(b.ravel()), 1e-12))


OSC2_ALONE = ["Level 1=0", "Level 2=50", "Table 2=Basic", "Position 2=0", "Coarse 2=0", "Fine 2=0"]
OSC3_ALONE = ["Level 1=0", "Level 3=50", "Table 3=Basic", "Position 3=0", "Coarse 3=0", "Fine 3=0", "Osc3 Key=1"]
OSC3_FM = ["Table 3=Basic", "Position 3=0", "Level 3=0", "Osc3 Key=0", "Coarse 3=24", "Fine 3=0"]


def check_matrix():
    a4 = 69
    # Sources, each into Pitch (100 % = 24 st), against the cents they should give.
    vel = mod(1, "Velocity", "Pitch", 50)
    cases = [
        ("velocity_127", note(a4, 0, 1.4, 127), vel, a4, 1200.0),
        ("velocity_64", note(a4, 0, 1.4, 64), vel, a4, 1200.0 * 64 / 127),
        ("key_81", note(81, 0, 1.4), mod(1, "Key", "Pitch", 50), 81, 1200.0 * 21 / 48),
        ("key_45", note(45, 0, 1.4), mod(1, "Key", "Pitch", 50), 45, -1200.0 * 15 / 48),
        ("wheel_127", ["0:cc:1:127"] + note(a4, 0, 1.4), mod(1, "Wheel", "Pitch", 50), a4, 1200.0),
        ("wheel_64_negative", ["0:cc:1:64"] + note(a4, 0, 1.4), mod(1, "Wheel", "Pitch", -50), a4, -1200.0 * 64 / 127),
        ("pressure_127_negative", ["0:cp:127"] + note(a4, 0, 1.4), mod(1, "Pressure", "Pitch", -25), a4, -600.0),
        ("mod_env_sustain_50", note(a4, 0, 1.4),
         mod(1, "Mod Env", "Pitch", 25) + ["Mod Attack=0.5", "Mod Decay=100", "Mod Sustain=50"], a4, 300.0),
    ]
    for name, ev, sets, n, want in cases:
        _, x = run("mx_" + name, ev, PLAIN + sets, seconds=1.4)
        got = steady_cents(x, n)
        report("matrix_src_" + name, abs(got - want) < 2.0, cents=got, want=want)

    # Random: a new value per note, 0..1.
    ev = []
    for i in range(12):
        ev += note(a4, 0.3 * i, 0.3 * i + 0.25)
    _, x = run("mx_random", ev, PLAIN + mod(1, "Random", "Pitch", 50), seconds=3.7)
    offs = [steady_cents(x, a4, 0.3 * i + 0.04, 0.3 * i + 0.24) for i in range(12)]
    ok = min(offs) > -5 and max(offs) < 1205 and max(offs) - min(offs) > 600 and len(set(np.round(offs, -1))) >= 10
    report("matrix_src_random", ok, cents=[round(o) for o in offs], want="0..1200, a new one per note")

    # LFO 1 (per voice, from phase 0 at the note), LFO 2 (one, free running from the start).
    t = times(0.1, 2.1)
    _, x = run("mx_lfo1", note(a4, 0, 2.2), PLAIN + mod(1, "LFO 1", "Pitch", 10) + ["LFO1 Shape=Sine", "LFO1 Rate=2"],
               seconds=2.2)
    amp, ph = fit_sine(dev_cents(x, 440.0, 0.1, 2.1), 2.0, t)
    report("matrix_src_lfo1", abs(amp / 240 - 1) < 0.03 and abs(ph) < 10, depth_cents=amp, want=240.0, phase_deg=ph)
    _, x = run("mx_lfo2", note(a4, 0, 2.2), PLAIN + mod(1, "LFO 2", "Pitch", -10) + ["LFO2 Shape=Sine", "LFO2 Rate=1"],
               seconds=2.2)
    amp, ph = fit_sine(dev_cents(x, 440.0, 0.1, 2.1), 1.0, t)
    report("matrix_src_lfo2_negative", abs(amp / 240 - 1) < 0.03 and abs(abs(ph) - 180) < 10, depth_cents=amp,
           want=240.0, phase_deg=ph, want_phase=180)

    # Osc 3 (audio rate): fixed at C1 - 24 st = 8.18 Hz, a sine from phase 0; 5 % = +-0.1 octave.
    f3 = 32.7031957 / 4
    _, x = run("mx_osc3", note(a4, 0, 2.2), PLAIN + ["Table 3=Basic", "Position 3=0", "Level 3=0", "Osc3 Key=0",
                                                    "Coarse 3=-24", "Fine 3=0"] + mod(1, "Osc 3", "Pitch", 5),
               seconds=2.2)
    amp, ph = fit_sine(dev_cents(x, 440.0, 0.1, 2.1), f3, t)
    report("matrix_src_osc3", abs(amp / 120 - 1) < 0.03 and abs(ph) < 10, depth_cents=amp, want=120.0, phase_deg=ph)

    # Noise (audio rate, uniform -1..1): into Amp at 50 % the carrier stays and the noise around
    # it carries 0.25 x 1/3 of its power.
    _, x = run("mx_noise_amp", note(a4, 0, 1.4), PLAIN + mod(1, "Noise", "Amp", 50), seconds=1.4)
    y = seg(x[:, 0], 0.3, 1.3)
    tt = times(0.3, 1.3)[: len(y)]
    f0 = peak_freq(y)
    m = np.column_stack([np.sin(2 * np.pi * f0 * tt), np.cos(2 * np.pi * f0 * tt)])
    fit = m @ np.linalg.lstsq(m, y, rcond=None)[0]
    _, ref = run("mx_ref", note(a4, 0, 1.4, 127), PLAIN, seconds=1.4)
    noise_db = db(rms(y - fit) / rms(fit))
    carrier_db = db(rms(fit) / rms(seg(ref[:, 0], 0.3, 1.3)))
    report("matrix_src_noise", abs(noise_db - db(np.sqrt(0.25 / 3))) < 0.3 and abs(carrier_db) < 0.1,
           noise_re_carrier_db=noise_db, want=db(np.sqrt(0.25 / 3)), carrier_db=carrier_db)

    # Destinations: Velocity 127 (exactly 1) through a slot sounds as the same amount on the knob.
    fm = OSC3_FM
    dests = [
        ("Pitch", 50, [], ["Coarse 1=12"]),
        ("Pitch", -50, [], ["Coarse 1=-12"]),
        ("Pos 1", 30, ["Table 1=Vowel", "Position 1=20"], ["Position 1=50"]),
        ("Pos 2", 30, OSC2_ALONE + ["Table 2=Vowel", "Position 2=20"], ["Position 2=50"]),
        ("Pos 3", 30, OSC3_ALONE + ["Table 3=Vowel", "Position 3=20"], ["Position 3=50"]),
        ("Pos All", 30, ["Table 1=Vowel", "Position 1=20", "Level 2=50", "Table 2=Vowel", "Position 2=10", "Coarse 2=0",
                         "Fine 2=0"], ["Position 1=50", "Position 2=40"]),
        ("Warp 1", 40, ["Position 1=60"], ["Warp 1=40"]),
        ("Warp 2", 40, OSC2_ALONE + ["Position 2=60", "Warp Mode 2=Mirror"], ["Warp 2=40"]),
        ("Warp 3", 40, OSC3_ALONE + ["Position 3=60", "Warp Mode 3=Crush"], ["Warp 3=40"]),
        ("Level 1", 20, ["Level 1=30"], ["Level 1=50"]),
        ("Level 2", 20, OSC2_ALONE + ["Level 2=30"], ["Level 2=50"]),
        ("Level 3", 20, OSC3_ALONE + ["Level 3=30"], ["Level 3=50"]),
        ("Noise", 20, ["Level 1=0"], ["Noise=20"]),
        ("Cutoff", 20, ["Position 1=60", "Filter=LP 12", "Cutoff=500"], ["Cutoff=1000"]),
        ("Reso", 30, ["Position 1=60", "Filter=LP 12", "Cutoff=1000", "Resonance=20"], ["Resonance=50"]),
        ("FM 3>1", 30, fm, ["FM 3>1=30"]),
    ]
    ev = note(a4, 0, 1.4, 127)
    for dst, amt, base, knob in dests:
        err = same_sound("mx_dst_%s_%d" % (dst.replace(" ", "").replace(">", ""), amt),
                         PLAIN + base + mod(1, "Velocity", dst, amt), PLAIN + base + knob, ev)
        report("matrix_dst_%s_%+d" % (dst.replace(" ", "_").replace(">", "to").lower(), amt), err < -40,
               difference_db=err, same_as=" ".join(knob))

    # Pan (a balance, +-100 points) and Amp (gain 1 + m, 0..2) by their scaling.
    def lr(x):
        return np.array([rms(seg(x[:, c], 0.3, 1.3)) for c in (0, 1)])
    base = lr(ref)
    for amt, want in ((50, (-6.02, 0.0)), (-50, (0.0, -6.02))):
        _, x = run("mx_pan_%d" % amt, ev, PLAIN + mod(1, "Velocity", "Pan", amt), seconds=1.4)
        got = [db(v) for v in lr(x) / base]
        report("matrix_dst_pan_%+d" % amt, max(abs(g - w) for g, w in zip(got, want)) < 0.05, left_right_db=got,
               want=list(want))
    for amt, want in ((50, db(1.5)), (-50, db(0.5)), (-100, None)):
        _, x = run("mx_amp_%d" % amt, ev, PLAIN + mod(1, "Velocity", "Amp", amt), seconds=1.4)
        got = db(lr(x).mean() / base.mean())
        ok = got < -100 if want is None else abs(got - want) < 0.05
        report("matrix_dst_amp_%+d" % amt, ok, gain_db=got, want=want if want is not None else "silence")

    # LFO rates: x 2^(3 m), so 33.3 % doubles and -33.3 % halves.
    for lfo, amt, rate, want, secs in (("LFO 1", 100 / 3.0, 2.0, 4.0, 2.4), ("LFO 2", -100 / 3.0, 2.0, 1.0, 3.4)):
        k = lfo.replace(" ", "")
        sets = PLAIN + mod(2, lfo, "Pitch", 10) + ["%s Shape=Sine" % k, "%s Rate=%g" % (k, rate)] + \
            mod(1, "Velocity", "%s Rate" % k, amt)
        _, x = run("mx_%s_rate" % k.lower(), note(a4, 0, secs, 127), sets, seconds=secs)
        d = dev_cents(x, 440.0, 0.2, secs - 0.2)
        got = peak_freq(d - d.mean(), 0.3, 30.0)
        report("matrix_dst_%s_rate_%+d" % (k.lower(), round(amt)), abs(got / want - 1) < 0.01, lfo_hz=got, want=want)


# ------------------------------------------------------------------------------------ audio rate

CTRL = 16     # samples per control step


def notch_depth(y, f0, at=CHUNK_HZ, demod=False):
    """The density at `at` Hz from the carrier f0 (of the sidebands, or with demod of the
    demodulated frequency) against the geometric mean of the densities at at / 1.25 and at x
    1.25, in dB: about 0 for any power law, negative where a control rate notches it."""
    if demod:
        f, p = welch(np.diff(np.unwrap(np.angle(hilbert(y)))), 8192)
        f0 = 0.0
    else:
        f, p = welch(y, 8192)

    def d(off):
        return band_db(f, p, f0 + off - 40, f0 + off + 40)
    return d(at) - 0.5 * (d(at / 1.25) + d(at * 1.25))


def control_rate(n):
    """What a control-rate path would make of the per-sample noise n: the value at each control
    step's end, interpolated linearly across the next step."""
    ends = n[CTRL - 1::CTRL]
    idx = np.arange(len(n)) / CTRL
    return np.interp(idx, np.arange(len(ends)) + 1.0, ends, left=0.0)


def svf_lp(x, logcut):
    """A TPT state-variable low pass, Q 0.707, cutoff 2^logcut Hz per sample (the positive
    control for Noise into Cutoff)."""
    g = np.tan(np.pi * np.minimum(2.0 ** logcut, 0.45 * SR) / SR)
    k = np.sqrt(2.0)
    a1 = 1.0 / (1.0 + g * (g + k))
    a2, a3 = g * a1, g * g * a1
    out = np.empty_like(x)
    s1 = s2 = 0.0
    for i in range(len(x)):
        v3 = x[i] - s2
        v1 = a1[i] * s1 + a2[i] * v3
        v2 = s2 + a2[i] * s1 + a3[i] * v3
        s1, s2 = 2 * v1 - s1, 2 * v2 - s2
        out[i] = v2
    return out


def frame_db(x, ms=10.0):
    """RMS of the mono output in frames of `ms`, in dB."""
    y = mono(x)
    n = int(ms * SR / 1000)
    k = len(y) // n
    return 20.0 * np.log10(np.sqrt(np.mean(np.square(y[: k * n].reshape(k, n)), axis=1)) + 1e-12)


def turns(c, swing):
    """How often a trace changes direction by at least `swing` (a turn needs that much travel
    back from the extreme, so estimator ripple does not count)."""
    n, up, ext = 0, None, c[0]
    for v in c:
        if up is None:
            if abs(v - ext) >= swing:
                up, ext = v > ext, v
        elif (v > ext) == up:
            ext = v
        elif abs(v - ext) >= swing:
            n, up, ext = n + 1, not up, v
    return n


def check_random():
    """Wander, Jitter and Grit: random sources a player hears as movement. Noise is white and per
    sample, so into Cutoff it averages away within a few ms; these three move slower."""
    a4 = 69
    per_ms = SR // 1000
    # Wander, 50 % into Pitch (+-1200 cents): a new target every 0.5 to 1.5 s, reached through
    # two 250 ms poles, so the pitch glides (at most 2400 cents / (0.25 s x e) = 3.5 cents per ms).
    _, x = run("rnd_wander", note(a4, 0, 6.2), PLAIN + mod(1, "Wander", "Pitch", 50), seconds=6.2)
    c = dev_cents(x, 440.0, 0.2, 6.0)
    slope = float(np.abs(np.diff(c[::per_ms])).max())
    tw = turns(c[::per_ms], 100)
    report("random_wander_pitch", np.abs(c).max() < 1210 and np.ptp(c) > 600 and slope < 8 and 2 <= tw <= 15,
           range_cents=[round(float(c.min())), round(float(c.max()))], max_cents_per_ms=slope, turns_in_5_8s=tw)
    # Each note starts somewhere on its own path.
    ev = []
    for i in range(10):
        ev += note(a4, 0.3 * i, 0.3 * i + 0.25)
    _, x = run("rnd_wander_notes", ev, PLAIN + mod(1, "Wander", "Pitch", 50), seconds=3.1)
    starts = [float(np.median(dev_cents(x, 440.0, 0.3 * i + 0.03, 0.3 * i + 0.08))) for i in range(10)]
    report("random_wander_note_starts", np.ptp(starts) > 600 and len(set(np.round(starts, -1))) >= 8,
           cents=[round(v) for v in starts])
    # Jitter, 10 % into Pitch (+-240 cents): a new target every 40 to 120 ms through 20 ms poles.
    _, x = run("rnd_jitter", note(a4, 0, 3.2), PLAIN + mod(1, "Jitter", "Pitch", 10), seconds=3.2)
    c = dev_cents(x, 440.0, 0.2, 3.0)
    slope = float(np.abs(np.diff(c[::per_ms])).max())
    tj = turns(c[::per_ms], 40) / 2.8
    report("random_jitter_pitch", np.abs(c).max() < 245 and np.ptp(c) > 200 and slope < 40 and 5 <= tj <= 40,
           range_cents=[round(float(c.min())), round(float(c.max()))], max_cents_per_ms=slope, turns_per_s=tj)
    # Grit into Amp at 50 %: the sidebands are its spectrum, 60..400 Hz from the carrier, while
    # white Noise spreads them evenly (per Hz, the band against 800..2400 Hz).
    def sidebands(src):
        _, x = run("rnd_side_" + src, note(a4, 0, 2.4), PLAIN + mod(1, src, "Amp", 50), seconds=2.4)
        f, p = welch(seg(mono(x), 0.3, 2.3))
        off = np.abs(f - 440.0)
        return band_db(off, p, 60, 400) - band_db(off, p, 800, 2400)
    grit, white = sidebands("Grit"), sidebands("Noise")
    report("random_grit_band", grit > 10 and abs(white) < 3, grit_band_re_high_db=grit, noise_band_re_high_db=white)
    # Into Cutoff (40 %, +-2 octaves around 1 kHz on a bright wave): how much the part above
    # 1.2 kHz moves in 10 ms frames. White Noise averages away inside a frame; Jitter and Wander
    # move it clearly. Grit (60..400 Hz) roughens the tone inside a frame and is printed.
    base = PLAIN + ["Position 1=60", "Filter=LP 12", "Cutoff=1000"]
    hp = butter(4, 1200, "hp", fs=SR, output="sos")

    def moves(name, sets):
        _, x = run("rnd_cut_" + name, note(a4 - 12, 0, 3.4), sets, seconds=3.4)
        return float(np.std(frame_db(sosfilt(hp, seg(x, 0.3, 3.3), axis=0))))
    spread = {src: moves(src, base + mod(1, src, "Cutoff", 40)) for src in ("Noise", "Grit", "Jitter", "Wander")}
    still = moves("ref", base)
    report("random_into_cutoff", all(spread[s] > 3 * max(spread["Noise"], still) and spread[s] > 2.0
                                     for s in ("Jitter", "Wander")),
           high_band_frame_std_db=[round(spread[s], 2) for s in spread], order="Noise Grit Jitter Wander",
           without_mod_db=still)


def check_audiorate():
    a4 = hz(69)
    # Osc 3 at A6 (1760 Hz, above the control rate's 1378 Hz Nyquist) into Pitch and into
    # Cutoff of an A4 sine: per sample the sidebands sit at 440 +- 1760 (2200, 1320); sampled
    # every 16 samples they would fold to 440 +- 996 (1436, 556).
    o3 = ["Table 3=Basic", "Position 3=0", "Level 3=0", "Osc3 Key=1", "Coarse 3=24", "Fine 3=0"]
    for dst, amt, extra in (("Pitch", 1, []), ("Cutoff", 10, ["Filter=LP 12", "Cutoff=600"])):
        _, x = run("ar_osc3_%s" % dst.lower(), note(69, 0, 2.2), PLAIN + o3 + extra + mod(1, "Osc 3", dst, amt),
                   seconds=2.2)
        f, p = spectrum(seg(mono(x), 0.2, 2.2))
        true = line(f, p, 2200, 60) + line(f, p, 1320, 60)
        folded = line(f, p, 1436, 60) + line(f, p, 556, 60)
        c = line(f, p, 440)
        ratio = 10 * np.log10(true / max(folded, 1e-30))
        report("audiorate_osc3_%s" % dst.lower(), ratio > 30 and 10 * np.log10(true / c) > -80,
               true_vs_folded_db=ratio, sidebands_re_carrier_db=10 * np.log10(true / c))

    # Noise at 1 % into Pitch and into Cutoff of a B7 sine (3951 Hz, high enough that no lower
    # sideband folds over 0 Hz into the bands measured): the demodulated pitch, and the
    # sidebands of the filtered sine, have no notch at the control rate (2756 Hz). Python's own
    # control-rate versions of the same modulation are the positive controls: their notch is
    # partly filled by the modulation's second-order products, but clear. Small amounts keep
    # those products down.
    b7 = hz(107)
    rng = np.random.default_rng(7)
    n = rng.uniform(-1, 1, int(3.0 * SR))
    t = np.arange(len(n)) / SR
    for dst, amt, extra in (("Pitch", 1, []), ("Cutoff", 1, ["Filter=LP 12", "Cutoff=4000"])):
        _, x = run("ar_noise_%s" % dst.lower(), note(107, 0, 3.4), PLAIN + extra + mod(1, "Noise", dst, amt),
                   seconds=3.4)
        got = notch_depth(seg(x[:, 0], 0.3, 3.3), b7, demod=dst == "Pitch")
        ctl = {}
        for label, m in (("audio", n), ("control", control_rate(n))):
            if dst == "Pitch":
                y = np.sin(2 * np.pi * np.cumsum(b7 * 2.0 ** (2 * amt / 100.0 * m)) / SR)
            else:
                y = svf_lp(np.sin(2 * np.pi * b7 * t), np.log2(4000.0) + 5 * amt / 100.0 * m)
            ctl[label] = notch_depth(y[int(0.3 * SR):], b7, demod=dst == "Pitch")
        report("audiorate_noise_%s" % dst.lower(), got > -3 and ctl["control"] < -6 and ctl["audio"] > -3,
               depth_at_2756hz_db=got, python_audio_rate_db=ctl["audio"], python_control_rate_db=ctl["control"])


# ------------------------------------------------------------------------------------ LFO sync

def check_lfosync():
    # LFO 1 at 1/8: restarts at phase 0 with every note, whenever it comes, at 120 and 90 bpm.
    for bpm in (120, 90):
        rate = bpm / 60.0 * 2
        ev = note(69, 0.0, 0.7) + note(69, 0.83, 1.6)
        _, x = run("sync_lfo1_%d" % bpm, ev, PLAIN + mod(1, "LFO 1", "Pitch", 10) +
                   ["LFO1 Sync=1", "LFO1 Div=1/8", "LFO1 Shape=Sine"], seconds=1.7, bpm=bpm)
        rows = []
        for t0, t1 in ((0.05, 0.65), (0.88, 1.55)):
            amp, ph = fit_sine(dev_cents(x, 440.0, t0, t1), rate, times(t0, t1) - (t0 - 0.05))
            rows.append((amp, ph))
        ok = all(abs(a / 240 - 1) < 0.04 and abs(p) < 12 for a, p in rows)
        report("lfo1_sync_1_8_at_%d" % bpm, ok, hz=rate, depth_cents=[r[0] for r in rows],
               phase_at_note_deg=[r[1] for r in rows])

    # LFO 2 at 1/4: locked to the song position (phase 0 on the beat), whenever the note comes.
    for bpm in (120, 90):
        rate = bpm / 60.0
        _, x = run("sync_lfo2_%d" % bpm, note(69, 0.37, 3.0), PLAIN + mod(1, "LFO 2", "Pitch", 10) +
                   ["LFO2 Sync=1", "LFO2 Div=1/4", "LFO2 Shape=Sine"], seconds=3.1, bpm=bpm)
        amp, ph = fit_sine(dev_cents(x, 440.0, 0.5, 2.9), rate, times(0.5, 2.9))
        report("lfo2_sync_1_4_at_%d" % bpm, abs(amp / 240 - 1) < 0.04 and abs(ph) < 12, hz=rate, depth_cents=amp,
               phase_to_song_deg=ph)


# ------------------------------------------------------------------------------------ voicing

def semis_trace(x, t0, t1):
    return 69 + dev_cents(x, 440.0, t0, t1) / 100.0


def check_voicing():
    adsr = ["Attack=200", "Decay=300", "Sustain=50"]
    ev = note(60, 0, 2.0) + note(64, 1.0, 2.0)
    rise = {}
    for mode in ("Mono", "Legato"):
        _, x = run("voice_retrig_%s" % mode, ev, PLAIN + adsr + ["Mode=" + mode], seconds=2.0)
        e = amp_env(mono(x))
        before = np.median(e[int(0.85 * SR):int(0.98 * SR)])
        rise[mode] = db(e[int(1.0 * SR):int(1.35 * SR)].max() / before)
    report("mono_retriggers_legato_not", abs(rise["Mono"] - 6.02) < 0.6 and abs(rise["Legato"]) < 0.3,
           mono_rise_db=rise["Mono"], legato_rise_db=rise["Legato"])

    # Last-note priority: hold C4, play E4 and let it go: back to C4.
    ev = note(60, 0, 2.0) + note(64, 0.5, 1.0)
    for mode in ("Mono", "Legato"):
        _, x = run("voice_last_%s" % mode, ev, PLAIN + ["Mode=" + mode], seconds=2.0)
        got = [steady_cents(x, n, a, b) for n, a, b in ((60, 0.2, 0.45), (64, 0.7, 0.95), (60, 1.3, 1.9))]
        report("last_note_priority_%s" % mode.lower(), max(abs(g) for g in got) < 2.0, cents_off=got)

    # Glide 300 ms: 1 - e^-1 of the way at T/3, 95 % at T.
    _, x = run("voice_glide", note(60, 0, 2.0) + note(72, 1.0, 2.0), PLAIN + ["Mode=Legato", "Glide=300"], seconds=2.0)
    s = semis_trace(x, 0.9, 1.6)
    at = lambda t: float(s[int((t - 0.9) * SR)])
    want = (60 + 12 * (1 - np.exp(-1)), 60 + 12 * 0.95)
    got = (at(1.1), at(1.3))
    report("glide_300ms", max(abs(g - w) for g, w in zip(got, want)) < 0.15, semis_at_t3_t=got, want=want)

    # Poly: a free voice does not glide; a stolen one glides from the pitch it had.
    _, x = run("voice_poly_free", note(60, 0, 0.5) + note(72, 1.0, 1.5), PLAIN + ["Glide=300"], seconds=1.5)
    got = steady_cents(x, 72, 1.02, 1.12)
    report("poly_free_voice_no_glide", abs(got) < 5, cents_off_20ms_in=got)
    held = [36, 38, 40, 41, 43, 45, 47, 48]
    ev = []
    for i, n in enumerate(held):
        ev += note(n, 0.01 * i, 2.0)
    ev += note(100, 1.0, 2.0)
    _, x = run("voice_poly_steal", ev, PLAIN + ["Glide=300", "Steal=Oldest"], seconds=2.0)
    y = sosfilt(butter(6, [1000, 4000], "bandpass", fs=SR, output="sos"), mono(x))
    f = np.convolve(np.diff(np.unwrap(np.angle(hilbert(y)))) * SR / (2 * np.pi), np.ones(132) / 132, mode="same")
    p = lambda t: 69 + 12 * np.log2(f[int(t * SR)] / 440.0)
    p3, pT = p(1.1), p(1.3)
    start = 100 - (100 - p3) / np.exp(-1)               # the pitch it glided from
    ok = min(abs(start - h) for h in held) < 0.5 and abs(pT - (100 - 0.05 * (100 - start))) < 0.3
    report("poly_stolen_voice_glides", ok, glided_from=start, held=held[0], semis_at_t=pT)


# ------------------------------------------------------------------------------------ pedal, bend

def check_steal():
    order = [53, 48, 60, 55, 50, 59, 52, 57]          # pressed in this order: oldest is not lowest
    vels = {55: 30}                                    # the quietest
    base = PLAIN + ["Level 1=40", "Vel Sens=100"]

    def present(x, notes):
        y = seg(mono(x), 1.3, 1.8) * np.hanning(int(0.5 * SR))
        spec = np.abs(np.fft.rfft(y))
        f = np.fft.rfftfreq(len(y), 1.0 / SR)
        ref = spec.max()
        return {n: db(spec[np.argmin(np.abs(f - hz(n)))] / ref) for n in notes}

    def score(extra):
        ev = []
        for i, n in enumerate(order):
            ev += note(n, 0.02 * i, 2.0, vels.get(n, 100))
        return ev + extra

    expect = {"Released": 72, "Oldest": 53, "Newest": 57, "Quietest": 55, "Lowest": 48, "Highest": 60}
    for mode, gone in expect.items():
        _, x = run("steal_" + mode, score(note(72, 1.0, 2.0)), base + ["Steal=" + mode], seconds=2.0)
        lv = present(x, order + [72])
        silent = [n for n in lv if lv[n] < -40.0]
        report("steal_" + mode.lower(), silent == [gone], silent=silent, expected=gone)

    # Poly 2: pressing a held key again takes its own voice; with Steal on Oldest, Poly would cut 53.
    for mode, cut in (("Poly 2", False), ("Poly", True)):
        _, x = run("steal_repeat_" + mode, score(note(55, 1.0, 2.0)), base + ["Steal=Oldest", "Mode=" + mode], seconds=2.0)
        lv = present(x, [53])
        report("steal_repeat_" + mode.replace(" ", "").lower(), (lv[53] < -40.0) == cut, oldest_db=lv[53])

    # The overdub: a held chord, then a fast line with a long release (more notes than voices).
    chord = [48, 55, 60, 64]
    ev = []
    for n in chord:
        ev += note(n, 0.0, 3.0)
    for k in range(16):
        ev += note(72 + (k % 5) * 2, 0.2 + 0.1 * k, 0.25 + 0.1 * k)
    _, x = run("steal_overdub", ev, base + ["Release=3000"], seconds=3.0)
    y = seg(mono(x), 2.2, 2.7) * np.hanning(int(0.5 * SR))
    spec = np.abs(np.fft.rfft(y))
    f = np.fft.rfftfreq(len(y), 1.0 / SR)
    _, alone = run("steal_overdub_chord", ev[:2 * len(chord)], base + ["Release=3000"], seconds=3.0)
    ya = seg(mono(alone), 2.2, 2.7) * np.hanning(int(0.5 * SR))
    sa = np.abs(np.fft.rfft(ya))
    worst = min(db(spec[np.argmin(np.abs(f - hz(n)))] / sa[np.argmin(np.abs(f - hz(n)))]) for n in chord)
    report("steal_overdub_keeps_chord", worst > -1.0, worst_chord_note_db=worst)


def check_pedal():
    for mode in ("Poly", "Mono"):
        ev = note(69, 0, 0.3) + ["0.1:cc:64:127", "1.0:cc:64:0"]
        _, x = run("pedal_%s" % mode, ev, PLAIN + ["Mode=" + mode, "Release=50"], seconds=1.5)
        y = mono(x)
        held = db(rms(seg(y, 0.6, 0.9)) / rms(seg(y, 0.1, 0.25)))
        after = db(rms(seg(y, 1.4, 1.5)) / rms(seg(y, 0.1, 0.25)))
        report("sustain_pedal_%s" % mode.lower(), abs(held) < 0.1 and after < -60, held_db=held, after_release_db=after)


def check_bend():
    for rng, v, want in ((2, 8191, 200 * 8191 / 8192), (2, -8192, -200.0), (12, 8191, 1200 * 8191 / 8192),
                         (12, -8192, -1200.0), (0, 8191, 0.0)):
        _, x = run("bend_%d_%d" % (rng, v), ["0:bend:%d" % v] + note(69, 0, 1.4), PLAIN + ["Bend=%d" % rng],
                   seconds=1.4)
        got = steady_cents(x, 69)
        report("bend_%d_%s" % (rng, "up" if v > 0 else "down"), abs(got - want) < 1.0, cents=got, want=want)


# ------------------------------------------------------------------------------------ controllers

def check_controllers():
    # Pressure into Pitch (+6 st at full) on C3 and E4: channel pressure moves both, poly
    # pressure one, and the most recent message wins per voice.
    ev = note(48, 0, 4.4) + note(64, 0, 4.4) + ["0.5:cp:127", "1.5:pp:48:0", "2.5:cp:0", "3.5:pp:64:127"]
    _, x = run("ctl_pressure", ev, PLAIN + mod(1, "Pressure", "Pitch", 25), seconds=4.4)
    want = [(600, 600), (0, 600), (0, 0), (0, 600)]
    got = []
    for i in range(4):
        y = seg(mono(x), 0.8 + i, 1.3 + i)
        got.append((round(cents(peak_freq(y, 100, 220), hz(48))), round(cents(peak_freq(y, 300, 520), hz(64)))))
    ok = all(abs(g[0] - w[0]) < 3 and abs(g[1] - w[1]) < 3 for g, w in zip(got, want))
    report("pressure_channel_poly_latest", ok, cents_c3_e4=got, want=want)

    # Mod wheel: smoothed by a 10 ms one-pole, then the full amount.
    _, x = run("ctl_wheel", note(69, 0, 1.0) + ["0.5:cc:1:127"], PLAIN + mod(1, "Wheel", "Pitch", 50), seconds=1.0)
    d = dev_cents(x, 440.0, 0.45, 0.95)
    i63 = np.where(d > 1200 * (1 - np.exp(-1)))[0][0]
    t63 = (i63 / SR) - 0.05
    report("mod_wheel", 0.004 < t63 < 0.02 and abs(np.median(d[-SR // 10:]) - 1200) < 2, time_to_63pct_s=t63,
           final_cents=float(np.median(d[-SR // 10:])))


# ------------------------------------------------------------------------------------ recall

def params_meta():
    with open(os.path.join(ROOT, "plugins", "Strata", "build", "params.json")) as f:
        return json.load(f)


def is_viz(p):
    return not p["automatable"]          # the Viz parameters are the only ones a host cannot automate


def dump(sets=(), program=None):
    """Every parameter as the plugin holds it: [{"index", "name", "value" (normalized)}]."""
    cmd = [HOST, LIB, "--dump"]
    if program is not None:
        cmd += ["--program", str(program)]
    for s in sets:
        cmd += ["--set", s]
    return json.loads(subprocess.run(cmd, stdout=subprocess.PIPE, text=True, check=True).stdout)


def each_program(f):
    """f(index, name) for every program, eight at a time (renders and dumps only, never CPU)."""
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

    # A program sets the sound, not how it is played: Steal and Dice Mode, set away from their
    # defaults, survive a change through every program, and the panel lands on the last one.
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

    # "TAG Name": a short caps tag, one block of programs per tag, 24 characters at most (the VST2
    # program name).
    tags = [n.split(" ", 1)[0] for n in names[1:]]
    blocks = [t for k, t in enumerate(tags) if k == 0 or t != tags[k - 1]]
    bad = [n for n in names[1:] if not re.fullmatch(r"[A-Z]{2,5} [A-Z0-9][A-Za-z0-9 '\-]+", n)]
    report("program_names", len(names) == 128 and len(set(names)) == len(names) and not bad and
           len(blocks) == len(set(blocks)) and 5 <= len(blocks) <= 9 and max(map(len, names)) <= 24,
           programs=len(names), longest=max(map(len, names)),
           blocks=" ".join("%s:%d" % (t, tags.count(t)) for t in blocks), malformed=bad[:4] or 0)


def check_distinct():
    """No two programs one knob apart: every pair differs in at least two non-viz parameters."""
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
    """For renders where nothing moves (as Orbit and Helix): each 1 ms frame of a 9 kHz high
    pass against the 90th percentile of the frames within +-250 ms; frames 70 dB under the
    signal RMS are ignored. Returns (worst ratio, its time)."""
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
    """For renders with moves at times `at` (as Orbit): the loudest high-passed frame from 5 ms
    before a move to `settle` after it, against the loudest frame of the steady sound before it
    (300 to 20 ms before) and after it (`settle` to 400 ms after), floored 70 dB under the
    signal RMS. A move clicks only if it makes something louder than either sound it moves
    between. Returns (worst ratio, its time)."""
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
BUSY = STRATA_PAD + ["Unison=4", "Warp 1=40", "Warp Mode 1=Sync", "Level 2=60", "Table 2=Vowel", "Warp 2=30",
                     "Level 3=40", "Table 3=Bell", "Coarse 3=12", "FM 3>1=15", "Sub Level=40", "Noise=8",
                     "Cutoff=6000"] + \
    mod(4, "LFO 1", "Pos All", 30) + mod(5, "Mod Env", "Cutoff", 20) + mod(6, "Osc 3", "Level 1", 10) + \
    mod(7, "Noise", "Pitch", 2)
# The clicks base: PAD Strata Pad with LP 24. Above 9 kHz, where the detectors listen, its chord
# with LP 12 is 10 dB louder (-66 against -76 dBFS), and there the positive controls below are
# lost: a 0.04 dB step reads 2.2, under the threshold of 4. Darker, the moves are judged where a
# click shows most.
SMOOTH = STRATA_PAD + ["Filter=LP 24"]
GROUPS = [("output_mix", [0] + list(range(25, 37))), ("osc1", list(range(1, 9))), ("osc2", list(range(9, 17))),
          ("osc3", list(range(17, 25))), ("filter", list(range(37, 48))), ("amp", [48, 49, 50, 51, 53, 54, 55, 52]),
          ("lfo_menv", list(range(56, 68))), ("matrix", list(range(68, 92)))]


def far_move(p, value):
    """Where a move takes parameter p from its normalized value: the far end of its range, or a
    choice half the list away."""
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
    for base_name, base in (("smooth", SMOOTH), ("busy", BUSY)):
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
            _, x = run("clicks_%s_%s" % (base_name, gname), chord(secs) + ev, base, seconds=secs)
            r, tt = move_clicks(x, at)
            who = params[idx[int((tt - 1.5) // (2 * dt))]]["name"]
            report("clicks_%s_%s" % (base_name, gname), r < 4.0, moves=len(at), worst_ratio=r, at_s=tt, param=who)

    # Every table on Osc 1 in turn, and every warp mode at Warp 60 %.
    for name, sets, moves in (("tables", SMOOTH, [("Table 1", tb) for tb in TABLES[1:] + TABLES[:1]]),
                              ("warp_modes", BUSY + ["Warp 1=60"],
                               [("Warp Mode 1", m) for m in ("Bend", "Mirror", "Crush", "Sync", "Mirror", "Bend",
                                                             "Crush", "Sync")])):
        ev = ["%.3f:set:%s=%s" % (1.5 + 0.5 * k, n, v) for k, (n, v) in enumerate(moves)]
        secs = 1.5 + 0.5 * len(moves) + 0.5
        _, x = run("clicks_" + name, chord(secs) + ev, sets, seconds=secs)
        r, tt = move_clicks(x, [1.5 + 0.5 * k for k in range(len(moves))])
        report("clicks_" + name, r < 4.0, moves=len(moves), worst_ratio=r, at_s=tt)

    # Program changes while a chord sounds: the old voices fade on the old sound, and the new
    # program's notes come 0.4 s later, outside the judged window.
    names = meta["programs"]
    ev = chord(8.0)
    t, changes = 1.5, []
    for prog in ("LEAD Hyper Stack", "PAD Choir Ahh", "PLK Glass Pluck", "LEAD Sync Lead", "PAD Strata Pad"):
        ev += ["%.2f:prog:%d" % (t, names.index(prog)), "%.2f:on:48:100" % (t + 0.4), "%.2f:on:55:100" % (t + 0.4)]
        changes.append(t)
        t += 1.2
    _, x = run("clicks_program_change", ev, seconds=t + 0.5, program=names.index("PAD Strata Pad"))
    r, tt = move_clicks(x, changes, settle=0.05)
    report("clicks_program_change", r < 4.0, changes=len(changes), worst_ratio=r, at_s=tt)

    # Nothing moves: the floor, and the positive controls planted in it (a 0.04 dB gain step at a
    # peak, and one sample of -60 dBFS) must both trip the threshold the moves are judged by.
    _, idle = run("clicks_idle", chord(8.0), SMOOTH, seconds=8.0)
    r, tt = click_metric(idle, 1.4)
    report("clicks_idle", r < 4.0, worst_ratio=r, at_s=tt)
    a = int(5.5 * SR)
    pos = a + int(np.argmax(np.abs(idle[a:a + SR // 50, 0])))
    stepped = idle.copy()
    stepped[pos:] *= 0.995
    ticked = idle.copy()
    ticked[pos, 0] += 1e-3
    for label, y in (("gain_step_0.04dB", stepped), ("one_sample_minus60dB", ticked)):
        r1, t1 = click_metric(y, 1.4)
        r2, _ = move_clicks(y, [pos / SR])
        report("clicks_detects_" + label, r1 > 4.0 and abs(t1 - pos / SR) < 0.005 and r2 > 4.0, running_ratio=r1,
               per_move_ratio=r2)


# ------------------------------------------------------------------------------------ bounded, programs

EIGHT = [48, 52, 55, 59, 60, 64, 67, 71]
FOUR = [48, 55, 60, 64]


def held(notes, seconds, vel=100):
    ev = []
    for n in notes:
        ev += note(n, 0, seconds, vel)
    return ev


def check_bounded():
    loud = STRATA_PAD + ["Level 1=100", "Level 2=100", "Level 3=100", "Unison=4", "Sub Level=100", "Sub Wave=Square",
                         "Noise=100", "Table 1=Digital", "Table 2=Fold", "Table 3=HardSync", "Resonance=100",
                         "Drive=100", "Output=-24", "Cutoff=800", "Env Amt=0", "Sustain=100", "LFO1 Rate=0.2",
                         "LFO1 Shape=Triangle"] + \
        mod(4, "LFO 1", "Cutoff", 60)
    for kind in ("LP 24", "LP 12", "BP", "HP", "Notch"):
        stats, x = run("bounded_" + kind.replace(" ", ""), held(EIGHT, 20.0, 127), loud + ["Filter=" + kind],
                       seconds=20.0)
        grow = db(rms(seg(x, 15, 20).ravel()) / rms(seg(x, 5, 10).ravel()))
        report("bounded_res100_drive100_" + kind.replace(" ", "").lower(),
               stats["nonfinite"] == 0 and stats["peak_db"] < 0 and grow < 1.0, peak_dbfs=stats["peak_db"],
               last_5s_vs_5_to_10s_db=grow)


# The programs from before the bank: with Init, they play at every block size.
OLD_NINE = ["PAD Strata Pad", "PLK Glass Pluck", "LEAD Vowel Lead", "BASS Fold Bass", "LEAD Hyper Stack",
            "BELL Digi Bells", "LEAD Sync Lead", "FX Wind Tunnel", "PAD Choir Ahh"]


def kweight(x):
    """BS.1770's K-weighting, its two filters designed at 44.1 kHz (RBJ biquads): a +4 dB high
    shelf from 1.5 kHz (slope 1) and a 38 Hz high pass (Q 0.5)."""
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


# Every program within this many dB of the bank's median loudness: stepping through the bank, a
# program 6 dB louder or quieter than the rest reads as a level mistake, not a character. The
# nine programs from before the bank, balanced by ear, span 4.5 dB on this measure.
LOUDNESS_WINDOW_DB = 6.0


def check_programs():
    """Each program plays 4 and 8 held notes at velocity 100 and 127. Loudness is taken on the
    4-note chord at velocity 100, held 3 s (a mono program plays one note of it)."""
    def one(i, name):
        blocks = (32, 128, 512) if name == "Init" or name in OLD_NINE else (128,)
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

    # 40 random patches (every non-viz parameter anywhere in its range, Output at 0 dB): finite,
    # and under 0 dBFS (the output's safety clip, which acts above 0.8, sees to the peak).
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

# What a roll never touches: how loud the plugin is and how it is played.
DICE_KEEP = ("Output", "Mode", "Steal", "Bend", "Dice Mode")


def is_motion(name):
    return name.startswith(("LFO1 ", "LFO2 ", "Mod Attack", "Mod Decay", "Mod Sustain", "Mod Release")) or \
        re.match(r"Mod \d ", name) is not None


def check_dice():
    """Dice pressed while nothing plays, then a chord: in every mode the patch changes where the
    mode says and nowhere else, the button springs back, and the result sounds, finite and under
    0 dBFS. Each roll lands at a different sample, so each draws a different patch."""
    meta = params_meta()
    params = [p for p in meta["params"] if not is_viz(p)]
    ev = [e for n in FOUR for e in note(n, 0.3, 2.3)]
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
            quiet = min(quiet, db(rms(seg(x, 0.5, 2.4).ravel())))
            changed = [p["name"] for p in params if abs(after[p["name"]]["value"] - start[p["name"]]["value"]) > 1e-6]
            kept += [n for n in changed if n in DICE_KEEP]
            if mode == "Sound":
                wrong += [n for n in changed if is_motion(n)]
            if mode == "Motion":
                wrong += [n for n in changed if not is_motion(n)]
            if after["Dice"]["value"] != 0.0:
                spring.append(k)
            moved.append(len(changed))
            if mode == "Nudge":
                step = max([step] + [(abs(after[n]["value"] - start[n]["value"]), n)
                                     for n in changed if meta["params"][after[n]["index"]]["kind"] == "float"])
            patches.add(tuple(round(after[p["name"]]["value"], 6) for p in params))
        ok = nonfinite == 0 and worst < 0.0 and quiet > -50 and not kept and not wrong and not spring and \
            len(patches) == 8 and min(moved) >= (3 if mode == "Nudge" else 10)
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, quietest_rms_dbfs=quiet, nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches), kept_moved=sorted(set(kept)) or 0,
               outside_mode=sorted(set(wrong))[:6] or 0, **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))


# ------------------------------------------------------------------------------------ cpu

def cpu_of(sets=(), program=None, runs=3, seconds=10.0):
    """The render harness's CPU figure (process time over audio time) for an 8-note chord, the
    best of `runs` (the least disturbed by whatever else the machine does)."""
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


WORST = STRATA_PAD + ["Unison=4", "Level 2=60", "Level 3=60"] + \
    ["Warp %d=50" % o for o in (1, 2, 3)] + ["Warp Mode %d=Sync" % o for o in (1, 2, 3)] + \
    mod(1, "Noise", "Pitch", 10) + mod(2, "Osc 3", "Pitch", 10) + mod(3, "Noise", "Cutoff", 20) + \
    mod(4, "Osc 3", "Cutoff", 20)


def check_guard():
    """The CPU guard's voice limit. Three Crush oscillators with LP 24 cost 44.8 units a voice,
    so 275 fit six. With Steal on Oldest, notes 7 and 8 take the two oldest voices: Unison 1 and
    Drift 0 make a voice depend only on its note and start, so after the fade the eight-note
    render must be the render of the last six notes alone; the first two alone are the control
    (what would be left over without the limit). With Steal on Released (the default) every key
    is held, so notes 7 and 8 do not sound: the render is the first six alone."""
    heavy = STRATA_PAD + ["Unison=1", "Drift=0", "Level 2=60", "Level 3=60", "Filter=LP 24"] + \
        ["Warp %d=50" % o for o in (1, 2, 3)] + ["Warp Mode %d=Crush" % o for o in (1, 2, 3)]
    keys = [36, 43, 48, 55, 60, 64, 67, 72]
    def score(which):
        ev = []
        for k, n in enumerate(keys):
            if k in which:
                ev += note(n, 0.1 * k, 3.0, 100)
        return ev
    _, all8 = run("guard_all8", score(range(8)), heavy + ["Steal=Oldest"], seconds=3.0)
    _, last6 = run("guard_last6", score(range(2, 8)), heavy, seconds=3.0)
    _, first2 = run("guard_first2", score(range(2)), heavy, seconds=3.0)
    ref = rms(seg(last6, 1.2, 2.8))
    diff = db(rms(seg(all8 - last6, 1.2, 2.8)) / ref)
    control = db(rms(seg(first2, 1.2, 2.8)) / ref)
    report("cpu_guard_voice_limit", diff < -60.0 and control > -20.0, eight_minus_last_six_db=diff,
           first_two_alone_db=control)
    _, kept = run("guard_released", score(range(8)), heavy, seconds=3.0)
    _, first6 = run("guard_first6", score(range(6)), heavy, seconds=3.0)
    diff = db(rms(seg(kept - first6, 1.2, 2.8)) / rms(seg(first6, 1.2, 2.8)))
    report("cpu_guard_released_keeps_held", diff < -60.0, eight_minus_first_six_db=diff)


def check_cpu():
    typical = cpu_of(program=0)
    report("cpu_default_program_init_8_notes", typical < 0.3, cpu_pct=typical, budget=0.3)
    # Every program once, then the three that measured costliest by the best of three.
    names = params_meta()["programs"]
    rank = sorted((cpu_of(program=i, runs=1), i) for i in range(len(names)))[-3:]
    top = max((cpu_of(program=i), names[i]) for _, i in rank)
    report("cpu_costliest_program_8_notes", top[0] < 0.6, cpu_pct=top[0], budget=0.6, program=top[1])
    worst = cpu_of(WORST)
    report("cpu_worst_case", worst < 0.6, cpu_pct=worst, budget=0.6,
           settings="Unison 4 on three oscillators, Warp Sync 50, Noise and Osc 3 into Pitch and Cutoff, 8 notes")


CHECKS = {
    "tables": check_tables,
    "bandlimit": check_bandlimit,
    "position": check_position,
    "warpzero": check_warpzero,
    "warpalias": check_warpalias,
    "tuning": check_tuning,
    "subnoise": check_subnoise,
    "cross": check_cross,
    "filter": check_filter,
    "envelopes": check_envelopes,
    "matrix": check_matrix,
    "audiorate": check_audiorate,
    "random": check_random,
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
    "guard": check_guard,
    "cpu": check_cpu,
}


def main():
    global OUT_DIR, OUT_KEEP
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="", help="comma-separated check names")
    ap.add_argument("--keep", default="", help="keep the renders (raw float32 stereo) in this folder")
    a = ap.parse_args()
    OUT_KEEP = bool(a.keep)
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="strata_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    if not os.path.exists(LIB):
        print("Build the plugin first: python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Strata")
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
