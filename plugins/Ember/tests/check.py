#!/usr/bin/env python3
"""Ember sound checks: plays scores through tests/ember_host.cpp (and tools/render for the CPU
figures) and measures the output.

Run from anywhere with the workspace venv, after building the plugin:
    .venv/bin/python -I plugins/Ember/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

The checks, and what each one is really asking:

  tuning      Octave, Semi and Fine land on note x 2^(st/12 + ct/1200) on all three oscillators;
              Detune moves Osc 2 up and Osc 3 down by its cents; Osc3 Key Off plays C4 whatever
              the key; Osc3 Lo is seven octaves down.
  waves       Each Wave anchor has its shape's harmonics (sine; triangle odd 1/n^2; saw 1/n;
              square odd 1/n; PW 25 % drops every fourth); the morph keeps its RMS within 1 dB
              of the saw's at every position and never cancels its fundamental.
  alias       Saw, square and a synced saw from C2 to C7: no line below 16 kHz that is not a
              harmonic within 50 dB of the strongest (55 to C6).
  sync        Osc 2 synced to Osc 1 is periodic at Osc 1 whatever its tuning (unsynced, not);
              Env>Pitch 2 moves Osc 2 alone by its semitones at full filter envelope, and a
              synced sweep changes the timbre while the pitch stays on Osc 1.
  fm          FM 3>1 at 1:1 adds harmonics and keeps the pitch (linear FM, no drift).
  osc3        Osc 3 at Lo, a square, into Pitch at 12 st: Osc 1 jumps an octave either way; into
              Cutoff and Wave it moves the sound at Osc 3's rate.
  noise       White is flat, pink falls 3 dB an octave, both at the same RMS within 1.5 dB.
  filter      Ladder, SVF and Scream on white noise cross their level at the Cutoff (4, 2 and 2
              poles) and fall at their slopes; Key Track, Env Amt, Vel>Filter and the wheel move
              the cutoff by their stated octaves; Drive adds harmonics and keeps the level.
  envelopes   Attack, Sustain and Release in their times; a retrigger restarts from the level it
              is at (it rises, never dips), Legato does not retrigger; Vel Sens scales the level.
  play        Priority Last, Low and High pick the right key and go back to the held one; Glide
              reaches 95 % in its time; Glide Auto glides only between overlapping notes; Bend;
              wheel vibrato; sustain pedal; All Notes Off and All Sound Off.
  accent      At or above Accent Vel, Accent 100 % is 4.1 dB louder and sweeps the filter open;
              below it, or at Accent 0, nothing changes.
  instability Drift 0 holds the pitch still; Drift 100 wanders each oscillator its own way, within
              tens of cents; Wobble is a slow swing of its depth at about its rate.
  lfo         LFO Rate and LFO>Pitch at their values; synced, the LFO turns at the division and
              locks to the song position at 120 and 90 bpm.
  feedback    Feedback alone (no oscillator) stays silent; on a sine it adds harmonics; every
              filter model at Resonance, Drive and Feedback 100 with all sources full is finite,
              under 0 dBFS and does not grow over 20 s.
  recall      Every program, traced out of the plugin and set again by name, gives the same
              parameters and the same sound, sample for sample. Program 0 is Init and equals the
              defaults; names are "TAG Name" in 24 characters, one block per tag; a program
              change keeps Dice Mode.
  distinct    Every two programs differ in at least two parameters.
  clicks      No knob move (every parameter, on a plain and a busy patch), filter model change,
              switch, retrigger, glide or program change clicks (six on a held note, then every
              consecutive change through the bank in a release tail); a planted click is found.
  programs    Every program at velocity 100 and 127, held and played as a line: finite, under
              0 dBFS, not silent, no DC; loudness within 6 dB of the bank's median; 40 random
              patches finite and under 0 dBFS.
  dice        Each mode, eight rolls: only what the mode names moves; Output, Priority, Legato,
              Bend and the player's controls never move; the button springs back; every roll
              sounds, finite and under 0 dBFS.
  cpu         Init with an 8-note chord within 0.3 %; the costliest program and the worst case
              (everything on) within 0.6 %.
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
LIB = os.path.join(ROOT, "plugins", "Ember", "build", "native",
                   "ember.dylib" if sys.platform == "darwin" else "ember.so")
SR = 44100

OUT_DIR = None
HOST = None
OUT_KEEP = False
results = []

# One oscillator straight through: Osc 1 a sine at Level 50, the Ladder wide open, no
# resonance, drive, envelope, key tracking or drift; the envelope square.
PLAIN = ["Wave 1=0", "Level 1=50", "Level 2=0", "Level 3=0", "Cutoff=20000", "Resonance=0", "Drive=0",
         "Env Amt=0", "Key Track=0", "Vel>Filter=0", "Vel Sens=0", "Attack=0.5", "Decay=5", "Sustain=100",
         "Release=5", "Drift=0"]
WAVES = {"Sine": 0.0, "Tri": 100.0 / 3, "Saw": 200.0 / 3, "Pulse": 100.0}


def build():
    global HOST
    HOST = os.path.join(OUT_DIR, "ember_host")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(SDK, "framework"),
                    os.path.join(HERE, "ember_host.cpp"), "-o", HOST], check=True)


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
        raise RuntimeError("ember_host failed: %s\n%s" % (" ".join(cmd), p.stderr))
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


def inharmonic_floor(y, f0, top=16000.0):
    """The strongest line below `top` that is not a harmonic of f0, in dB under the strongest
    line: the alias floor of a periodic sound."""
    f, p = spectrum(y)
    df = f[1] - f[0]
    near = np.abs(f / f0 - np.round(f / f0)) * f0 <= 6 * df
    band = (f > 20.0) & (f < top)
    other = np.where(band & ~near, p, 0.0)
    return 10 * np.log10(max(other.max(), 1e-30) / p[band].max())


def inst_freq(y, smooth_ms=3.0):
    """Instantaneous frequency of one sine (Hilbert), smoothed; one value per sample."""
    ph = np.unwrap(np.angle(hilbert(y)))
    f = np.diff(ph) * SR / (2 * np.pi)
    k = max(1, int(smooth_ms * 1e-3 * SR))
    return np.convolve(f, np.ones(k) / k, mode="same")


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


def amp_env(y, smooth_ms=1.0):
    a = np.abs(hilbert(y))
    k = max(1, int(smooth_ms * 1e-3 * SR))
    return np.convolve(a, np.ones(k) / k, mode="same")


def welch(y, n=4096):
    from scipy.signal import welch as w
    return w(y, SR, nperseg=n)


def band_db(f, p, lo, hi):
    m = (f >= lo) & (f <= hi)
    return 10 * np.log10(np.mean(p[m]))


def frame_db(x, ms=10.0):
    n = int(ms * 1e-3 * SR)
    m = len(x) // n
    return 20 * np.log10(np.maximum(np.sqrt(np.mean(np.square(x[: m * n].reshape(m, n)), axis=1)), 1e-12))


def held(notes, seconds, vel=100):
    ev = []
    for n in notes:
        ev += note(n, 0, seconds, vel)
    return ev


# ------------------------------------------------------------------------------------ oscillators

def check_tuning():
    worst = 0.0
    octs = {"32'": -24, "16'": -12, "8'": 0, "4'": 12, "2'": 24}
    cases = [(o, 0, 0.0) for o in octs] + [("8'", s, 0.0) for s in (-12, -7, 5, 12)] + \
        [("8'", 0, f) for f in (-50.0, -13.0, 25.0, 50.0)] + [("16'", 7, -20.0)]
    for o in (1, 2, 3):
        mute = ["Level %d=0" % k for k in (1, 2, 3) if k != o]
        for oc, semi, fine in cases if o == 1 else cases[::3]:
            sets = PLAIN + mute + ["Level %d=50" % o, "Wave %d=0" % o, "Octave %d=%s" % (o, oc),
                                   "Semi %d=%d" % (o, semi), "Fine %d=%g" % (o, fine)]
            _, x = run("tune_%d_%s_%d_%g" % (o, oc, semi, fine), note(69, 0, 1.4), sets, seconds=1.5)
            want = 440.0 * 2 ** ((octs[oc] + semi + fine / 100.0) / 12.0)
            worst = max(worst, abs(cents(peak_freq(seg(mono(x), 0.2, 1.4)), want)))
    report("tuning_octave_semi_fine", worst < 0.5, worst_cents=worst)

    got = []
    for o, sign in ((2, 1), (3, -1)):
        sets = PLAIN + ["Level 1=0", "Level %d=50" % o, "Wave %d=0" % o, "Detune=20"]
        _, x = run("detune_%d" % o, note(69, 0, 1.4), sets, seconds=1.5)
        got.append(steady_cents(x, 69, 0.2, 1.4) - 20 * sign)
    report("detune_osc2_up_osc3_down", max(abs(g) for g in got) < 0.5, error_cents=got)

    # Osc3 Key Off: C4 from any key. Osc3 Lo: C8 at 2' and +12 st is C4 seven octaves down... up.
    o3 = PLAIN + ["Level 1=0", "Level 3=50", "Wave 3=0"]
    errs = []
    for n in (40, 80):
        _, x = run("o3key_%d" % n, note(n, 0, 1.4), o3 + ["Osc3 Key=0"], seconds=1.5)
        errs.append(steady_cents(x, 60, 0.2, 1.4))
    _, x = run("o3lo", note(108, 0, 2.4), o3 + ["Osc3 Lo=1", "Octave 3=2'", "Semi 3=12"], seconds=2.5)
    lo = steady_cents(x, 60, 0.2, 2.4)
    report("osc3_key_off_and_lo", max(abs(e) for e in errs) < 0.5 and abs(lo) < 1.0, key_off_cents=errs,
           lo_c8_at_2ft_plus12_cents_from_c4=lo)


def check_waves():
    ideal = {
        "Sine": [1.0, 0.0, 0.0, 0.0, 0.0, 0.0],
        "Tri": [1.0, 0.0, 1 / 9.0, 0.0, 1 / 25.0, 0.0],
        "Saw": [1.0, 1 / 2.0, 1 / 3.0, 1 / 4.0, 1 / 5.0, 1 / 6.0],
        "Pulse": [1.0, 0.0, 1 / 3.0, 0.0, 1 / 5.0, 0.0],
    }
    rows = {}
    for name, pos in WAVES.items():
        _, x = run("wave_" + name, note(48, 0, 1.4), PLAIN + ["Level 1=25", "Wave 1=%g" % pos], seconds=1.5)
        y = seg(mono(x), 0.2, 1.4)
        h = harmonics(y, hz(48), 6)
        h = h / h[0]
        dev = 0.0
        for k in range(1, 6):
            if ideal[name][k] > 0:
                dev = max(dev, abs(db(h[k]) - db(ideal[name][k])))
            else:
                dev = max(dev, db(h[k]) + 40.0)        # an absent harmonic: under -40 dB
        rows[name] = (dev, rms(y))
    report("wave_anchor_harmonics", all(r[0] < 0.5 for r in rows.values()),
           worst_dev_db=[round(rows[n][0], 2) for n in WAVES])

    _, x = run("wave_pw25", note(48, 0, 1.4), PLAIN + ["Level 1=25", "Wave 1=100", "PW 1=25"], seconds=1.5)
    h = harmonics(seg(mono(x), 0.2, 1.4), hz(48), 4)
    want = [db(abs(np.sin(np.pi * k * 0.25) / k) / np.sin(np.pi * 0.25)) for k in (2, 3)]
    got = [db(h[1] / h[0]), db(h[2] / h[0])]
    report("pulse_width_25", max(abs(g - w) for g, w in zip(got, want)) < 0.5 and db(h[3] / h[0]) < -30,
           h2_h3_db=got, want=want, h4_db=db(h[3] / h[0]))

    # The morph: eleven positions, RMS against the saw's, and the fundamental never cancelled.
    saw = rows["Saw"][1]
    lv, fund = [], []
    for pos in np.linspace(0, 100, 21):
        _, x = run("morph_%g" % pos, note(48, 0, 0.8), PLAIN + ["Level 1=25", "Wave 1=%g" % pos], seconds=0.9)
        y = seg(mono(x), 0.2, 0.8)
        lv.append(db(rms(y) / saw))
        fund.append(db(harmonics(y, hz(48), 1)[0] / (0.25 * 0.5 * 2 / np.pi * np.sqrt(2) / np.sqrt(2))))
    report("wave_morph_level", max(abs(v) for v in lv) < 1.0 and max(fund) - min(fund) < 3.0,
           rms_re_saw_db=[round(min(lv), 2), round(max(lv), 2)], fundamental_range_db=max(fund) - min(fund))


def check_alias():
    open_ = PLAIN + ["Level 1=40"]
    rows = []
    for name, sets in (("saw", ["Wave 1=%g" % WAVES["Saw"]]), ("square", ["Wave 1=100"]),
                       ("sync", ["Level 1=0", "Level 2=40", "Wave 2=%g" % WAVES["Saw"], "Sync 2>1=1", "Semi 2=7",
                                 "Fine 2=31"])):
        floors = []
        for n in (36, 48, 60, 72, 84, 96):
            _, x = run("alias_%s_%d" % (name, n), note(n, 0, 1.2), open_ + sets, seconds=1.3)
            floors.append(round(inharmonic_floor(seg(mono(x), 0.2, 1.2), hz(n)), 1))
        rows.append((name, floors))
    ok = all(max(f[:5]) < -55 and f[5] < -50 for _, f in rows)
    report("alias_c2_to_c7", ok, **{n + "_db": f for n, f in rows})


def check_sync():
    base = PLAIN + ["Level 1=0", "Level 2=40", "Wave 2=%g" % WAVES["Saw"]]
    floors, free = [], []
    for semi, fine in ((3, 0), (7, 31), (12, -17), (-5, 44)):
        sets = base + ["Semi 2=%d" % semi, "Fine 2=%g" % fine]
        _, x = run("sync_%d_%g" % (semi, fine), note(48, 0, 1.2), sets + ["Sync 2>1=1"], seconds=1.3)
        floors.append(inharmonic_floor(seg(mono(x), 0.2, 1.2), hz(48)))
        _, x = run("nosync_%d_%g" % (semi, fine), note(48, 0, 1.2), sets, seconds=1.3)
        free.append(inharmonic_floor(seg(mono(x), 0.2, 1.2), hz(48)))
    report("sync_periodic_at_osc1", max(floors) < -50 and min(free) > -20, synced_floor_db=floors,
           unsynced_floor_db=free)

    # Env>Pitch 2 at F Sustain 100: Osc 2 alone moves by its value; Osc 1 does not move.
    env = ["F Attack=0.5", "F Decay=5", "F Sustain=100"]
    got = []
    for o, amt, want in ((2, 12, 1200.0), (2, -7, -700.0), (1, 12, 0.0)):
        sets = PLAIN + env + ["Level 1=%d" % (50 if o == 1 else 0), "Level 2=%d" % (50 if o == 2 else 0),
                              "Wave 2=0", "Env>Pitch 2=%d" % amt]
        _, x = run("envp2_%d_%d" % (o, amt), note(57, 0, 1.4), sets, seconds=1.5)
        got.append(steady_cents(x, 57, 0.2, 1.4) - want)
    # The sweep: Osc 2 synced, swept 24 st down over a 600 ms filter decay (an RC curve: most
    # of it in the first 300 ms). The pitch stays on Osc 1 while the strongest of harmonics 2 to 8,
    # against the fundamental, falls from over it to under it.
    sets = base + ["Sync 2>1=1", "Env>Pitch 2=24", "F Attack=0.5", "F Decay=600", "F Sustain=0"]
    _, x = run("sync_sweep", note(45, 0, 1.4), sets, seconds=1.5)
    y = mono(x)
    pitch = steady_cents(x, 45, 0.05, 1.4, 60, 160)
    tops = []
    for t in (0.02, 0.1, 1.1):
        h = harmonics(seg(y, t, t + 0.05), hz(45), 8)
        tops.append(round(db(h[1:].max() / h[0]), 1))
    report("env_pitch_2_and_sync_sweep", max(abs(g) for g in got) < 1.0 and abs(pitch) < 5 and tops[0] > 6 and
           tops[0] - tops[-1] > 10, error_cents=[round(g, 2) for g in got], sweep_pitch_cents=pitch,
           strongest_h2_h8_db=tops)


def check_fm():
    base = PLAIN + ["Wave 3=0", "Level 3=0"]
    out = {}
    for amt in (0, 50, 100):
        _, x = run("fm_%d" % amt, note(57, 0, 1.4), base + ["FM 3>1=%d" % amt], seconds=1.5)
        y = seg(mono(x), 0.2, 1.4)
        h = harmonics(y, hz(57), 3)
        out[amt] = (db(h[1] / h[0]), cents(peak_freq(y, 100, 400), hz(57)), inharmonic_floor(y, hz(57)))
    ok = out[0][0] < -40 and out[50][0] > -20 and out[100][0] > out[50][0] and \
        all(abs(out[a][1]) < 1.0 and out[a][2] < -50 for a in out)
    report("fm_3_to_1", ok, h2_db=[round(out[a][0], 1) for a in out], pitch_cents=[round(out[a][1], 2) for a in out],
           inharmonic_db=[round(out[a][2], 1) for a in out])


def check_osc3():
    lo = ["Osc3 Lo=1", "Wave 3=100", "Level 3=0"]
    _, x = run("o3_pitch", note(69, 0, 3.0), PLAIN + lo + ["Osc3>Pitch=12"], seconds=3.0)
    d = dev_cents(x, 440.0, 0.3, 2.9)
    lo10, hi90 = float(np.percentile(d, 10)), float(np.percentile(d, 90))
    report("osc3_lo_square_into_pitch_12st", abs(lo10 + 1200) < 10 and abs(hi90 - 1200) < 10,
           low_cents=lo10, high_cents=hi90)

    # Into Cutoff (a saw through the Ladder at 400 Hz) and into Wave (Tri to Saw and back):
    # the sound above 1.5 kHz swings at Osc 3's rate (3.4 Hz at A4).
    saw = PLAIN + ["Wave 1=%g" % WAVES["Saw"], "Cutoff=400"]
    tri = PLAIN + ["Wave 1=%g" % WAVES["Tri"]]
    hp = butter(4, 1500, "hp", fs=SR, output="sos")
    swing = {}
    for name, sets in (("cutoff_off", saw), ("cutoff_on", saw + lo[:2] + ["Wave 3=0", "Osc3>Cutoff=60"]),
                       ("wave_off", tri), ("wave_on", tri + lo[:2] + ["Wave 3=0", "Osc3>Wave=60"])):
        _, x = run("o3_" + name, note(69, 0, 3.0), sets, seconds=3.0)
        r = frame_db(sosfilt(hp, seg(mono(x), 0.3, 2.9)))
        swing[name] = float(np.percentile(r, 95) - np.percentile(r, 5))
    report("osc3_into_cutoff_and_wave", swing["cutoff_on"] > 15 and swing["wave_on"] > 10 and
           swing["cutoff_off"] < 1 and swing["wave_off"] < 1, hf_swing_db=[round(swing[k], 1) for k in swing])


def check_noise():
    base = PLAIN + ["Level 1=0", "Noise=50"]
    out = {}
    for c in ("White", "Pink"):
        _, x = run("noise_" + c, note(60, 0, 6.0), base + ["Noise Color=" + c], seconds=6.0)
        y = seg(x[:, 0], 0.3, 5.9)
        f, p = welch(y, 8192)
        out[c] = (band_db(f, p, 100, 200) - band_db(f, p, 3200, 6400), rms(y))
    rel = db(out["Pink"][1] / out["White"][1])
    report("noise_white_flat_pink_minus3_per_octave", abs(out["White"][0]) < 1.5 and abs(out["Pink"][0] - 15.0) < 2.0
           and abs(rel) < 1.5, white_100hz_re_5khz_db=out["White"][0], pink_db=out["Pink"][0], want_pink=15.0,
           pink_rms_re_white_db=rel)


# ------------------------------------------------------------------------------------ filter

NOISE = PLAIN + ["Level 1=0", "Noise=50"]


def noise_response(name, sets, n=60, seconds=6.0, ref=None, vel=100, events=None):
    """|H|^2 in dB of the filter on white noise, against the open render."""
    _, x = run(name, events or note(n, 0, seconds, vel), NOISE + sets, seconds=seconds)
    f, p = welch(seg(x[:, 0], 0.3, seconds - 0.1), 8192)
    return f, 10 * np.log10(p / ref)


def crossing(f, h, level):
    """The lowest frequency above 40 Hz where h falls through `level` dB (interpolated)."""
    i = np.where((f > 40) & (h < level))[0][0]
    return float(np.interp(level, [h[i], h[i - 1]], [f[i], f[i - 1]]))


# The open reference: the Ladder pushed by the filter envelope (+5 octaves) to its ceiling,
# 0.45 x 88.2 kHz, where it is within 0.7 dB of flat to 8 kHz (at Cutoff 20 kHz it is 2.6 dB down).
OPEN = ["Env Amt=100", "F Attack=0.5", "F Decay=5", "F Sustain=100"]


def check_filter():
    _, x = run("filt_ref", note(60, 0, 6.0), NOISE + OPEN, seconds=6.0)
    f, ref = welch(seg(x[:, 0], 0.3, 5.9), 8192)
    for model, level, slope in (("Ladder", -12.0, 24.0), ("SVF", -6.0, 12.0), ("Scream", -6.0, 12.0)):
        ff, h = noise_response("filt_" + model, ["Filter=" + model, "Cutoff=1000"], ref=ref)
        fc = crossing(ff, h, level)
        fall = float(np.interp(2000, ff, h) - np.interp(8000, ff, h)) / 2.0
        report("filter_%s" % model.lower(), abs(fc / 1000 - 1) < 0.05 and abs(fall / slope - 1) < 0.15,
               cutoff_hz=fc, crossing_db=level, db_per_octave_2k_8k=fall, want=slope)

    lp = ["Filter=SVF", "Cutoff=500"]
    for kt, want in ((100, 4.0), (50, 2.0), (0, 1.0)):
        a = crossing(*noise_response("kt_%d_60" % kt, lp + ["Key Track=%d" % kt], n=60, ref=ref), -6.0)
        b = crossing(*noise_response("kt_%d_84" % kt, lp + ["Key Track=%d" % kt], n=84, ref=ref), -6.0)
        report("key_track_%d" % kt, abs(b / a / want - 1) < 0.03, cutoff_ratio_2_octaves=b / a, want=want)

    env = lp + ["F Attack=0.5", "F Decay=5", "F Sustain=100"]
    base = crossing(*noise_response("env_0", lp, ref=ref), -6.0)
    for amt, vf, vel, want in ((20, 0, 100, 2.0), (-20, 0, 100, 0.5), (40, 100, 64, 2 ** (2 * 64 / 127.0))):
        got = crossing(*noise_response("env_%d_%d_%d" % (amt, vf, vel), env + ["Env Amt=%d" % amt, "Vel>Filter=%d" % vf],
                                       ref=ref, vel=vel), -6.0) / base
        report("env_amt_%+d_velf%d_vel%d" % (amt, vf, vel), abs(got / want - 1) < 0.03, cutoff_ratio=got, want=want)

    # The wheel into Cutoff: +4 octaves at full (Amt 100), +2 at half the wheel.
    low = ["Filter=SVF", "Cutoff=200"]
    base = crossing(*noise_response("wheel_cut_0", low, ref=ref), -6.0)
    for val, want in ((127, 16.0), (64, 2 ** (4 * 64 / 127.0))):
        ev = note(60, 0, 6.0) + ["0:cc:1:%d" % val]
        got = crossing(*noise_response("wheel_cut_%d" % val, low + ["Wheel Dest=Cutoff", "Wheel Amt=100"], ref=ref,
                                       events=ev), -6.0) / base
        report("wheel_to_cutoff_%d" % val, abs(got / want - 1) < 0.04, cutoff_ratio=got, want=want)

    # Drive: harmonics grow and the make-up gain holds the level within 4 dB.
    for model in ("Ladder", "SVF", "Scream"):
        out = {}
        for d in (0, 50, 100):
            _, x = run("drive_%s_%d" % (model, d), note(45, 0, 1.4), PLAIN + ["Filter=" + model, "Level 1=80",
                                                                              "Drive=%d" % d], seconds=1.5)
            y = seg(mono(x), 0.2, 1.4)
            h = harmonics(y, hz(45), 5)
            out[d] = (db(np.sqrt(h[1] ** 2 + h[2] ** 2) / h[0]), db(rms(y)))
        lvl = out[100][1] - out[0][1]
        report("drive_%s" % model.lower(), out[0][0] < out[50][0] < out[100][0] and out[100][0] > -30 and abs(lvl) < 4,
               h2_h3_db=[round(out[d][0], 1) for d in (0, 50, 100)], level_change_db=lvl)


# ------------------------------------------------------------------------------------ envelopes

def check_envelopes():
    sets = PLAIN + ["Attack=200", "Decay=300", "Sustain=50", "Release=400"]
    _, x = run("env_amp", note(69, 0, 1.5), sets, seconds=2.5)
    e = amp_env(mono(x))
    top = e[: int(0.6 * SR)].max()
    t_peak = np.argmax(e[: int(0.6 * SR)]) / SR
    sus = np.median(e[int(1.0 * SR):int(1.4 * SR)])
    rel_from = np.median(e[int(1.4 * SR):int(1.5 * SR)])
    after = e[int(1.5 * SR):]
    t60 = np.where(after < rel_from * 1e-3)[0][0] / SR
    ok = abs(t_peak - 0.2) < 0.01 and abs(db(sus / top) + 6.02) < 0.2 and abs(t60 / (0.745 * 0.4) - 1) < 0.06
    report("amp_envelope", ok, attack_s=t_peak, sustain_db=db(sus / top), release_minus60_s=t60,
           release_want_s=0.745 * 0.4)

    # A retrigger restarts the attack from the level it is at: from the sustain (-6 dB) up to the
    # top, never through a dip. Legato holds the level.
    adsr = PLAIN + ["Attack=20", "Decay=200", "Sustain=50"]
    ev = note(60, 0, 2.0) + note(64, 1.0, 2.0)
    rise, dip = {}, {}
    for legato in (0, 1):
        _, x = run("env_retrig_%d" % legato, ev, adsr + ["Legato=%d" % legato], seconds=2.0)
        e = amp_env(mono(x), 3.0)
        before = np.median(e[int(0.85 * SR):int(0.98 * SR)])
        rise[legato] = db(e[int(1.0 * SR):int(1.25 * SR)].max() / before)
        dip[legato] = db(e[int(1.0 * SR):int(1.03 * SR)].min() / before)
    report("retrigger_from_current_legato_holds", abs(rise[0] - 6.02) < 0.6 and dip[0] > -0.5 and abs(rise[1]) < 0.3,
           retrigger_rise_db=rise[0], retrigger_dip_db=dip[0], legato_rise_db=rise[1])

    # Filter envelope: the cutoff climbs for F Attack and peaks then (noise through the Ladder).
    _, x = run("env_filter", note(60, 0, 1.5), NOISE + ["Cutoff=100", "Env Amt=100", "F Attack=300",
                                                       "F Decay=2000", "F Sustain=0"], seconds=1.5)
    r = frame_db(sosfilt(butter(4, 2000, "hp", fs=SR, output="sos"), x[:, 0]))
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


# ------------------------------------------------------------------------------------ play

def semis_at(x, t, ref=440.0):
    d = dev_cents(x, ref, t - 0.002, t + 0.002)
    return 69 + float(np.median(d)) / 100.0


def check_play():
    ev = note(60, 0, 2.0) + note(67, 0.4, 2.0) + note(64, 0.8, 1.2)
    want = {"Last": (60, 67, 64, 67), "Low": (60, 60, 60, 60), "High": (60, 67, 67, 67)}
    for prio, notes in want.items():
        _, x = run("prio_" + prio, ev, PLAIN + ["Priority=" + prio], seconds=2.0)
        got = [steady_cents(x, n, a, b) for n, (a, b) in zip(notes, ((0.1, 0.35), (0.5, 0.75), (0.9, 1.15),
                                                                      (1.3, 1.9)))]
        report("priority_" + prio.lower(), max(abs(g) for g in got) < 2.0, cents_off=[round(g, 2) for g in got],
               notes=list(notes))

    # Glide 300 ms between overlapping notes: 1 - e^-1 of the way at T/3, 95 % at T.
    _, x = run("glide", note(60, 0, 2.0) + note(72, 1.0, 2.0), PLAIN + ["Legato=1", "Glide=300"], seconds=2.0)
    got = (semis_at(x, 1.1), semis_at(x, 1.3))
    want = (60 + 12 * (1 - np.exp(-1)), 60 + 12 * 0.95)
    report("glide_300ms", max(abs(g - w) for g, w in zip(got, want)) < 0.15, semis_at_t3_t=got, want=want)

    # Glide Auto: a detached note jumps; an overlapping one glides. Without Auto both glide.
    for auto in (1, 0):
        ev = note(60, 0, 0.5) + note(72, 0.6, 1.2) + note(60, 1.1, 2.0)
        _, x = run("glide_auto_%d" % auto, ev, PLAIN + ["Glide=300", "Glide Auto=%d" % auto], seconds=2.0)
        detached = semis_at(x, 0.65)            # 50 ms after a note that followed a release
        legato = semis_at(x, 1.15)              # 50 ms after a note that overlapped
        if auto:
            ok = abs(detached - 72) < 0.1 and legato > 62
        else:
            ok = detached < 70 and legato > 62
        report("glide_auto_%s" % ("on" if auto else "off"), ok, detached_semis_at_50ms=detached,
               overlapping_semis_at_50ms=legato)

    for rng, v, want in ((2, 8191, 200 * 8191 / 8192), (2, -8192, -200.0), (12, -8192, -1200.0), (0, 8191, 0.0)):
        _, x = run("bend_%d_%d" % (rng, v), ["0:bend:%d" % v] + note(69, 0, 1.4), PLAIN + ["Bend=%d" % rng],
                   seconds=1.4)
        got = steady_cents(x, 69)
        report("bend_%d_%s" % (rng, "up" if v > 0 else "down"), abs(got - want) < 1.0, cents=got, want=want)

    # The wheel into vibrato: 5.5 Hz, +-100 ct at full wheel and Amt 100.
    _, x = run("wheel_vib", note(69, 0, 3.0) + ["0:cc:1:127"], PLAIN + ["Wheel Amt=100"], seconds=3.0)
    best = max((fit_sine(dev_cents(x, 440.0, 0.5, 2.9), r, times(0.5, 2.9))[0], r) for r in np.arange(5.0, 6.01, 0.05))
    report("wheel_vibrato", abs(best[0] / 100 - 1) < 0.05 and abs(best[1] - 5.5) < 0.1, depth_cents=best[0],
           rate_hz=best[1])

    # Sustain pedal holds a released key; All Notes Off releases (Release 50 ms); All Sound Off cuts.
    ev = note(69, 0, 0.3) + ["0.1:cc:64:127", "1.0:cc:64:0"]
    _, x = run("pedal", ev, PLAIN + ["Release=50"], seconds=1.5)
    y = mono(x)
    hold = db(rms(seg(y, 0.6, 0.9)) / rms(seg(y, 0.1, 0.25)))
    after = db(rms(seg(y, 1.4, 1.5)) / rms(seg(y, 0.1, 0.25)))
    report("sustain_pedal", abs(hold) < 0.1 and after < -60, held_db=hold, after_release_db=after)
    for cc, by, name in ((123, 0.4, "all_notes_off"), (120, 0.012, "all_sound_off")):
        _, x = run(name, note(69, 0, 2.0) + ["0.5:cc:%d:0" % cc], PLAIN + ["Release=200"], seconds=1.2)
        y = mono(x)
        left = db(rms(seg(y, 0.5 + by, 0.5 + by + 0.05)) / rms(seg(y, 0.2, 0.45)))
        report(name, left < -60, after_s=by, left_db=left)


def check_accent():
    base = PLAIN + ["Wave 1=%g" % WAVES["Saw"], "Cutoff=400", "Accent Vel=100"]
    hp = butter(4, 2000, "hp", fs=SR, output="sos")

    def play(acc, vel):
        _, x = run("accent_%d_%d" % (acc, vel), note(48, 0, 1.5, vel), base + ["Accent=%d" % acc], seconds=1.5)
        y = mono(x)
        r = frame_db(sosfilt(hp, y))
        return rms(seg(y, 1.0, 1.4)), float(np.median(r[3:15]) - np.median(r[100:140]))
    a99, s99 = play(100, 99)
    a100, s100 = play(100, 100)
    o99, _ = play(0, 99)
    o100, os100 = play(0, 100)
    lvl = db(a100 / a99)
    report("accent", abs(lvl - db(1.6)) < 0.2 and abs(db(o100 / o99)) < 0.05 and s100 > 10 and abs(s99) < 1 and
           abs(os100) < 1, accented_level_db=lvl, want=db(1.6), sweep_db=s100, unaccented_sweep_db=s99,
           accent0_sweep_db=os100, accent0_level_db=db(o100 / o99))


def check_instability():
    _, x = run("drift_0", note(69, 0, 3.0), PLAIN + ["Drift=0"], seconds=3.0)
    w = [steady_cents(x, 69, t, t + 0.5) for t in np.arange(0.3, 2.4, 0.25)]
    still = float(max(w) - min(w))
    tr = {}
    for o in (1, 2, 3):
        sets = PLAIN + ["Level 1=0", "Level %d=50" % o, "Wave %d=0" % o, "Drift=100"]
        _, x = run("drift_%d" % o, note(69, 0, 8.0), sets, seconds=8.0)
        tr[o] = dev_cents(x, 440.0, 0.3, 7.9)[::441]
    spans = [float(np.percentile(tr[o], 99) - np.percentile(tr[o], 1)) for o in tr]
    corr = max(abs(np.corrcoef(tr[a], tr[b])[0, 1]) for a, b in ((1, 2), (1, 3), (2, 3)))
    report("drift", still < 0.2 and all(8 < s < 80 for s in spans) and corr < 0.8, drift0_span_cents=still,
           drift100_span_cents=[round(s, 1) for s in spans], most_alike_corr=corr)

    _, x = run("wobble", note(69, 0, 8.0), PLAIN + ["Wobble=100", "Wobble Rate=2"], seconds=8.0)
    d = dev_cents(x, 440.0, 0.5, 7.9)
    best = max((fit_sine(d, r, times(0.5, 7.9))[0], r) for r in np.arange(1.4, 2.61, 0.02))
    span = float(np.percentile(d, 99) - np.percentile(d, 1)) / 2
    report("wobble", 30 < span < 75 and abs(best[1] / 2 - 1) < 0.2, half_span_cents=span, rate_hz=best[1])


def check_lfo():
    _, x = run("lfo_rate", note(69, 0, 3.0), PLAIN + ["LFO Rate=2", "LFO>Pitch=1"], seconds=3.0)
    amp, ph = fit_sine(dev_cents(x, 440.0, 0.3, 2.9), 2.0, times(0.3, 2.9))
    report("lfo_rate_and_pitch_depth", abs(amp / 100 - 1) < 0.04, depth_cents=amp, want=100.0)
    # LFO>Pitch is bipolar (-12..+12 st, as Glass and Loom): the negative half is the same depth
    # with the LFO upside down, so the fitted sine keeps its amplitude and turns over.
    _, x = run("lfo_pitch_neg", note(69, 0, 3.0), PLAIN + ["LFO Rate=2", "LFO>Pitch=-1"], seconds=3.0)
    namp, nph = fit_sine(dev_cents(x, 440.0, 0.3, 2.9), 2.0, times(0.3, 2.9))
    turn = (nph - ph) % 360.0
    report("lfo_pitch_bipolar", abs(namp / 100 - 1) < 0.04 and abs(turn - 180.0) < 12.0,
           depth_cents=namp, phase_turn_deg=turn, want_depth=100.0, want_turn_deg=180.0)
    for bpm in (120, 90):
        rate = bpm / 60.0
        _, x = run("lfo_sync_%d" % bpm, note(69, 0.37, 3.0), PLAIN + ["LFO Sync=1", "LFO Div=1/4", "LFO>Pitch=1"],
                   seconds=3.1, bpm=bpm)
        amp, ph = fit_sine(dev_cents(x, 440.0, 0.5, 2.9), rate, times(0.5, 2.9))
        report("lfo_sync_1_4_at_%d" % bpm, abs(amp / 100 - 1) < 0.04 and abs(ph) < 12, hz=rate, depth_cents=amp,
               phase_to_song_deg=ph)


# ------------------------------------------------------------------------------------ feedback

def check_feedback():
    stats, x = run("fb_alone", note(48, 0, 3.0), PLAIN + ["Level 1=0", "Feedback=100", "Resonance=60"], seconds=3.0)
    alone = db(rms(seg(x, 0.5, 3.0).ravel()))
    out = {}
    for fb in (0, 50, 100):
        _, x = run("fb_%d" % fb, note(45, 0, 1.4), PLAIN + ["Cutoff=2000", "Feedback=%d" % fb], seconds=1.5)
        y = seg(mono(x), 0.2, 1.4)
        h = harmonics(y, hz(45), 3)
        out[fb] = (db(np.sqrt(h[1] ** 2 + h[2] ** 2) / h[0]), db(rms(y)))
    report("feedback", alone < -90 and out[0][0] < out[50][0] < out[100][0], alone_dbfs=alone,
           h2_h3_db=[round(out[f][0], 1) for f in out], level_db=[round(out[f][1], 1) for f in out])


def check_bounded():
    loud = ["Level 1=100", "Level 2=100", "Level 3=100", "Wave 2=100", "Wave 3=%g" % WAVES["Saw"], "Semi 2=7",
            "Noise=100", "Feedback=100", "Resonance=100", "Drive=100", "Cutoff=800", "Sustain=100", "Vel Sens=0",
            "Accent=100", "LFO Rate=0.2", "LFO>Cutoff=60", "LFO Shape=Triangle", "FM 3>1=100"]
    for model in ("Ladder", "SVF", "Scream"):
        stats, x = run("bounded_" + model, held([36, 48], 20.0, 127), loud + ["Filter=" + model], seconds=20.0)
        grow = db(rms(seg(x, 15, 20).ravel()) / rms(seg(x, 5, 10).ravel()))
        report("bounded_res_drive_fb_100_" + model.lower(), stats["nonfinite"] == 0 and stats["peak_db"] < 0 and
               grow < 1.0, peak_dbfs=stats["peak_db"], last_5s_vs_5_to_10s_db=grow)


# ------------------------------------------------------------------------------------ recall

def params_meta():
    with open(os.path.join(ROOT, "plugins", "Ember", "build", "params.json")) as f:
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


LINE = [48, 51, 55, 60, 58, 55, 53, 48]


def line_score(seconds=2.0, vel=100, overlap=False):
    """A bass line: eight notes in eighths at 120 bpm, every third accented (vel 127)."""
    ev = []
    for k, n in enumerate(LINE):
        t0 = 0.25 * k
        t1 = t0 + (0.27 if overlap else 0.18)
        ev += note(n, t0, min(t1, seconds - 0.3), 127 if k % 3 == 0 else vel)
    return ev


def check_recall():
    meta = params_meta()
    nonviz = [p["index"] for p in meta["params"] if not is_viz(p)]
    ev = line_score() + ["0:cc:1:40"]

    def one(i, name):
        a = dump(program=i)
        sets = ["%s=@%.9g" % (a[k]["name"], a[k]["value"]) for k in nonviz]
        b = dump(sets)
        bad = [a[k]["name"] for k in nonviz if abs(a[k]["value"] - b[k]["value"]) > 1e-6]
        _, xa = run("recall_%d_prog" % i, ev, program=i, seconds=2.4)
        _, xb = run("recall_%d_set" % i, ev, sets, seconds=2.4)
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

    # A program sets the sound, not the dice: Dice Mode, set away from its default, survives a
    # change through every program, and the panel lands on the last one.
    player = ["Dice Mode=Motion"]
    ev = note(60, 0, 1.5) + ["%.3f:prog:%d" % (0.2 + 0.005 * i, i) for i in range(len(names))]
    stats, _ = run("program_change_keeps_player", ev, player, seconds=1.6, dump_end=True)
    end, start, last = stats["params"], dump(player), dump(program=len(names) - 1)
    kept = end[[k for k in nonviz if end[k]["name"] == "Dice Mode"][0]]["value"] == start[nonviz[-1]]["value"]
    panel = [end[k]["name"] for k in nonviz if end[k]["name"] not in ("Dice", "Dice Mode") and
             abs(end[k]["value"] - last[k]["value"]) > 1e-6]
    report("program_change_keeps_dice_mode", kept and not panel, changes=len(names),
           panel_not_on_last_program=panel[:4] or 0)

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
    """Where nothing moves: each 1 ms frame of a 9 kHz high pass against the 90th percentile of
    the frames within +-250 ms; frames 70 dB under the signal RMS are ignored."""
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
    400 ms after), floored 70 dB under the signal RMS. A move clicks only if it makes something
    louder than either sound it moves between. Returns (worst ratio, its time)."""
    f = hf_frames(x)
    floor = rms(x.ravel()) * 10 ** (-70 / 20)
    worst = (0.0, at[0])
    for t in at:
        during = f[fr(t - 0.005):fr(t + settle)].max()
        ref = max(f[fr(t - 0.3):fr(t - 0.02)].max(), f[fr(t + settle):fr(t + 0.4)].max(), floor)
        if during / ref > worst[0]:
            worst = (float(during / ref), t)
    return worst


# The click bases: a dark two-oscillator patch (the 9 kHz detector hears a click there best),
# and a busy one with everything running.
SMOOTH = ["Level 2=50", "Fine 2=7", "Cutoff=900", "Resonance=30", "Drift=20"]
BUSY = SMOOTH + ["Level 3=40", "Wave 3=%g" % WAVES["Saw"], "Octave 3=4'", "FM 3>1=15", "Noise=10",
                 "Feedback=40", "Drive=30", "Osc3>Cutoff=10", "Wobble=20", "LFO>Cutoff=20", "LFO>PW=30",
                 "Wave 1=85", "Cutoff=3000", "Detune=8"]
GROUPS = [("output_osc1", list(range(0, 7))), ("osc2", list(range(7, 13))), ("osc3", list(range(13, 19))),
          ("mixer_osc3_routes", list(range(19, 30))), ("instability", list(range(30, 34))),
          ("filter", list(range(34, 41))), ("filter_env", list(range(41, 45))), ("amp", list(range(45, 52))),
          ("play", list(range(52, 59))), ("lfo", list(range(59, 66)))]


def far_move(p, value):
    """Where a move takes parameter p from its normalized value: the far end of its range, or a
    choice half the list away."""
    if p["kind"] in ("choice", "bool"):
        n = max(len(p["choices"]), 2)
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
            ev, at, t = [], [], 1.5
            for i in idx:
                p = params[i]
                ev += ["%.3f:set:%s=%s" % (t, p["name"], far_move(p, now[i])),
                       "%.3f:set:%s=@%.9g" % (t + dt, p["name"], now[i])]
                at += [t, t + dt]
                t += 2 * dt
            secs = t + 0.5
            _, x = run("clicks_%s_%s" % (base_name, gname), note(48, 0, secs), base, seconds=secs)
            r, tt = move_clicks(x, at)
            who = params[idx[min(int((tt - 1.5) // (2 * dt)), len(idx) - 1)]]["name"]
            report("clicks_%s_%s" % (base_name, gname), r < 4.0, moves=len(at), worst_ratio=r, at_s=tt, param=who)

    # Switches with sound on both sides: each filter model to each, Sync, Osc 3's Lo and Key.
    moves = [("Filter", m) for m in ("SVF", "Scream", "Ladder", "Scream", "SVF", "Ladder")] + \
        [("Sync 2>1", v) for v in ("1", "0")] + [("Osc3 Lo", v) for v in ("1", "0")] + \
        [("Osc3 Key", v) for v in ("0", "1")] + [("Noise Color", v) for v in ("Pink", "White")] + \
        [("LFO Shape", v) for v in ("Square", "S&H", "Sine")]
    ev = ["%.3f:set:%s=%s" % (1.5 + 0.5 * k, n, v) for k, (n, v) in enumerate(moves)]
    secs = 1.5 + 0.5 * len(moves) + 0.5
    _, x = run("clicks_switches", note(48, 0, secs) + ev, BUSY + ["Osc3>Pitch=0.3"], seconds=secs)
    r, tt = move_clicks(x, [1.5 + 0.5 * k for k in range(len(moves))])
    report("clicks_switches", r < 4.0, moves=len(moves), worst_ratio=r, at_s=tt,
           move=moves[min(int(round((tt - 1.5) / 0.5)), len(moves) - 1)][0])

    # Retriggers (Legato off, a 5 ms attack from a 30 % sustain) and glides, as a played line.
    for name, sets in (("retrigger", SMOOTH + ["Attack=5", "Decay=150", "Sustain=30", "Release=80"]),
                       ("glide", SMOOTH + ["Glide=120", "Legato=1"])):
        ev = []
        at = []
        for k in range(12):
            t0 = 1.0 + 0.4 * k
            ev += note(LINE[k % 8], t0, t0 + 0.45)
            at.append(t0)
        _, x = run("clicks_" + name, note(36, 0, 0.5) + ev, sets, seconds=6.5)
        r, tt = move_clicks(x, at[1:], settle=0.05)
        report("clicks_" + name, r < 4.0, notes=len(at), worst_ratio=r, at_s=tt)

    # Program changes: six while a key is held (the change cuts a sounding note), then every
    # consecutive change through the bank, each in the previous program's release tail (a key
    # played 0.4 s after the change before, released 0.2 s before this one).
    names = meta["programs"]
    if len(names) > 8:
        ev = note(48, 0, 8.0)
        t, changes = 1.5, []
        for prog in names[1:len(names):max(1, len(names) // 6)][:6]:
            ev += ["%.2f:prog:%d" % (t, names.index(prog)), "%.2f:on:48:100" % (t + 0.4)]
            changes.append(t)
            t += 1.2
        _, x = run("clicks_program_change", ev, seconds=t + 0.5, program=0)
        r, tt = move_clicks(x, changes, settle=0.05)
        report("clicks_program_change", r < 4.0, changes=len(changes), worst_ratio=r, at_s=tt)

        def chunk(c):
            progs = list(range(1 + 16 * c, min(len(names), 17 + 16 * c)))
            ev, t, at = note(48, 0, 0.9), 1.5, []
            for p in progs:
                ev += ["%.2f:prog:%d" % (t, p)] + note(48, t + 0.4, t + 1.0)
                at.append((t, p))
                t += 1.2
            _, x = run("clicks_bank_%d" % c, ev, seconds=t + 0.5, program=progs[0] - 1)
            return [(move_clicks(x, [tt], settle=0.05)[0], p) for tt, p in at]
        with ThreadPoolExecutor(8) as ex:
            rows = [r for rs in ex.map(chunk, range((len(names) + 14) // 16)) for r in rs]
        r, p = max(rows)
        report("clicks_program_change_bank", r < 4.0, changes=len(rows), worst_ratio=r,
               into="%s from %s" % (names[p], names[p - 1]))

    # Nothing moves: the floor, and the positive controls planted in it.
    _, idle = run("clicks_idle", note(48, 0, 8.0), SMOOTH, seconds=8.0)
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


# ------------------------------------------------------------------------------------ programs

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
    """The loudest 400 ms of the K-weighted output (both channels' power summed), in dB."""
    n = int(0.4 * SR)
    e = np.convolve(np.sum(kweight(x) ** 2, axis=1), np.ones(n) / n, mode="valid")
    return 10 * np.log10(max(float(e.max()), 1e-24))


LOUDNESS_WINDOW_DB = 6.0


def program_loudness(i):
    """A program's loudness: the louder of the bass line (C3 up) and a held C3, so a slow drone
    and a plucked bass are both heard as they are played."""
    _, a = run("loud_line_%d" % i, line_score(2.6), program=i, seconds=2.6)
    _, b = run("loud_held_%d" % i, note(48, 0, 3.0), program=i, seconds=3.5)
    return max(loudness(a), loudness(b))


def check_programs():
    def one(i, name):
        blocks = (32, 128, 512) if i == 0 else (128,)
        worst, nonfinite, dc, quiet = -240.0, 0, -240.0, 0.0
        for block in blocks:
            for vel in (100, 127):
                for kind in ("held", "line"):
                    ev = note(48, 0, 3.0, vel) if kind == "held" else line_score(3.0, vel, overlap=True)
                    stats, x = run("prog_%d_%d_%d_%s" % (i, block, vel, kind), ev, program=i, seconds=3.5, block=block)
                    worst = max(worst, stats["peak_db"])
                    nonfinite += stats["nonfinite"]
                    dc = max(dc, db(np.abs(x.mean(axis=0)).max()))
                    quiet = min(quiet, db(rms(seg(x, 0.0, 1.9).ravel())))   # from the note-on: a hit is over by 0.2 s
        return dict(name=name, ok=nonfinite == 0 and worst < 0.0 and dc < -40 and quiet > -60, peak=worst,
                    nonfinite=nonfinite, dc=dc, quiet=quiet, loud=program_loudness(i), renders=4 * len(blocks))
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
        stats, x = run("random_%d" % k, line_score(2.0, 127, overlap=True), sets, seconds=2.5)
        worst = max(worst, stats["peak_db"])
        nonfinite += stats["nonfinite"]
    report("random_patches_40", nonfinite == 0 and worst < 0.0, nonfinite=nonfinite, worst_peak_dbfs=worst)


# ------------------------------------------------------------------------------------ dice

# What a roll never touches: how loud the plugin is and how it is played.
DICE_KEEP = ("Output", "Priority", "Legato", "Bend", "Glide Auto", "Wheel Dest", "Wheel Amt", "Accent Vel",
             "Dice Mode")
MOTION = ("Osc3>Pitch", "Osc3>Cutoff", "Osc3>Wave", "Drift", "Detune", "Wobble", "Wobble Rate", "Glide",
          "LFO Sync", "LFO Rate", "LFO Div", "LFO Shape", "LFO>Pitch", "LFO>Cutoff", "LFO>PW")


def check_dice():
    """Dice pressed while nothing plays, then a line: in every mode the patch changes where the
    mode says and nowhere else, the button springs back, and the result sounds, finite and under
    0 dBFS. Each roll lands at a different sample, so each draws a different patch."""
    meta = params_meta()
    params = [p for p in meta["params"] if not is_viz(p)]
    ev = [e for e in line_score(2.3)]
    ev = ["%.3f%s" % (float(e.split(":", 1)[0]) + 0.3, ":" + e.split(":", 1)[1]) for e in ev]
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
            quiet = min(quiet, db(rms(seg(x, 0.4, 2.4).ravel())))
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
        ok = nonfinite == 0 and worst < 0.0 and quiet > -50 and not kept and not wrong and not spring and \
            len(patches) == 8 and min(moved) >= (3 if mode == "Nudge" else 6)
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, quietest_rms_dbfs=quiet, nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches), kept_moved=sorted(set(kept)) or 0,
               outside_mode=sorted(set(wrong))[:6] or 0,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))


# ------------------------------------------------------------------------------------ cpu

EIGHT = [48, 52, 55, 59, 60, 64, 67, 71]


def cpu_of(sets=(), program=None, runs=3, seconds=10.0):
    """The render harness's CPU figure (process time over audio time) for an 8-note chord (one
    voice sounds), the best of `runs` (the least disturbed by whatever else the machine does)."""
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


# Everything on: three oscillators (Osc 2 synced), every Osc 3 routing at audio rate, noise,
# feedback, drive, resonance, the LFO on three targets, drift and wobble.
WORST = ["Level 2=70", "Level 3=60", "Wave 1=50", "Wave 2=83", "Wave 3=20", "Sync 2>1=1", "FM 3>1=50", "Env>Pitch 2=12",
         "Osc3>Pitch=0.5", "Osc3>Cutoff=40", "Osc3>Wave=50", "Noise=30", "Noise Color=Pink", "Feedback=80",
         "Drive=80", "Resonance=80", "Drift=60", "Wobble=50", "Detune=10", "LFO>Pitch=0.3", "LFO>Cutoff=40",
         "LFO>PW=40", "LFO Shape=Drift"]


def check_cpu():
    typical = cpu_of(program=0)
    report("cpu_default_program_init_8_notes", typical < 0.3, cpu_pct=typical, budget=0.3)
    names = params_meta()["programs"]
    rank = sorted((cpu_of(program=i, runs=1), i) for i in range(len(names)))[-3:]
    top = max((cpu_of(program=i), names[i]) for _, i in rank)
    report("cpu_costliest_program_8_notes", top[0] < 0.6, cpu_pct=top[0], budget=0.6, program=top[1])
    worst = max(cpu_of(WORST + ["Filter=" + m]) for m in ("Ladder", "SVF", "Scream"))
    report("cpu_worst_case", worst < 0.6, cpu_pct=worst, budget=0.6,
           settings="everything on, each filter model")


CHECKS = {
    "tuning": check_tuning,
    "waves": check_waves,
    "alias": check_alias,
    "sync": check_sync,
    "fm": check_fm,
    "osc3": check_osc3,
    "noise": check_noise,
    "filter": check_filter,
    "envelopes": check_envelopes,
    "play": check_play,
    "accent": check_accent,
    "instability": check_instability,
    "lfo": check_lfo,
    "feedback": check_feedback,
    "bounded": check_bounded,
    "recall": check_recall,
    "distinct": check_distinct,
    "clicks": check_clicks,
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
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="ember_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    if not os.path.exists(LIB):
        print("Build the plugin first: python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Ember")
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
