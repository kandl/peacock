#!/usr/bin/env python3
"""Felt sound checks: plays scores through tests/felt_host.cpp (and tools/render for the CPU
figures) and measures the output.

Run from anywhere with the workspace venv, after building the plugin:
    .venv/bin/python -I plugins/Felt/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

The checks, and what each one is really asking:

  tuning      Every model's note (partial 1) on C1, C3, C5 and C7, within 1 cent. A piano's
              stiffness pushes its partials sharp; a tuner tunes the first one, so the key must
              land on the key whatever the stiffness is.
  partials    The partials sit where the model's table says (2 ct). Stretch 0 % puts them on the
              harmonics, 50 % on the instrument's own series, 100 % twice as far out; Felt's own
              series is the stiff string's, computed from the key.
  decay       Decay is the T60 of the note's partial at middle C, scaled per model (5 %); a
              partial's decay follows rate = ratio^alpha (10 %); a higher key rings shorter by
              the model's law; Damper 100 % ends a released note, Damper 0 % lets it ring, and a
              fast release damps harder than a slow one.
  hammer      Hardness and velocity brighten the strike and velocity sets the level; the contact
              is short enough to be a hammer, not a click; Attack turns the strike into a swell.
  unison      String Beat beats the note's own partial at f0 (2^(ct/1200) - 1) Hz, within 4 %, and
              swings it deeper as it widens; at 0 ct the partial is steady.
  wear        Drift wanders the pitch, Detune spreads the keys by the control (peak over 24
              keys within 10 %), Seed changes which key is where but not the spread, Wow turns
              at its rate and reaches 34 ct at 100 %, Flutter is faster and smaller, Age cuts the
              top, adds hiss and drops out.
  bark        The pickup's own products (the 5th and 7th of the note, which no table holds) grow
              with Bark and with velocity; Felt and Toy at Bark 100 % stay clean of the even
              ones; Tone tilts the balance.
  mech        Mechanics adds the key's thump under the note and the felt's noise over it, and
              the damper's thud when the key lifts; Body adds the soundboard under the note.
  motion      Tremolo swings the level by its depth, Trem Pan turns that into movement (the
              channels in antiphase, the sum steady), Width 0 % is mono sample for sample.
  tremsync    The tremolo synced to 1/8 turns at the division at 120 and 90 bpm and follows the
              transport's phase.
  voicing     Mono strikes again on a new key, Legato only moves the pitch; last-note priority;
              Glide reaches 95 % in its time.
  pedal       The sustain pedal holds released notes until it lifts, Poly and Mono.
  steal       Eight held keys and a ninth: Released drops the ninth, Oldest, Newest, Quietest,
              Lowest and Highest each silence the key they name and nothing else; Poly 2 plays a
              repeated key on its own voice; a held chord under a fast line keeps every note.
  bend        Pitch bend reaches +-Bend semitones.
  controllers The mod wheel and channel pressure add to Bark: a tine note with the wheel up
              sounds as one with Bark 45 points higher.
  recall      Every program, traced out of the plugin and set again by name, gives the same
              parameters and the same sound, sample for sample. Program 0 is Init and equals the
              defaults; the names are "TAG Name" in 24 characters, one block per tag; a program
              change keeps Steal and Dice Mode.
  distinct    Every two programs differ in at least two parameters.
  clicks      No knob move or program change clicks, on a held felt chord and a busy worn one; a
              planted click of -60 dB is found.
  bounded     Every model at full velocity with the pickup, the body, the mechanics and the tape
              at their tops: finite, bounded, no growth.
  programs    Every program with 4 and 8 notes at velocity 100 and 127: finite, under 0 dBFS,
              not silent, no DC; every program within 6 dB of the bank's median loudness; 40
              random patches at Output -6 dB finite and under 0 dBFS.
  dice        Dice in each mode, eight rolls: only what the mode names moves, Output, Mode,
              Glide, Transpose, Bend, Steal and Dice Mode never move, the button springs back,
              every roll sounds, finite and under 0 dBFS.
  cpu         Init with an 8-note chord within 0.3 %; the costliest program and the worst case
              (the reed through the pickup with every kind of motion at once) within 0.6 %.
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
LIB = os.path.join(ROOT, "plugins", "Felt", "build", "native",
                   "felt.dylib" if sys.platform == "darwin" else "felt.so")
SR = 44100

OUT_DIR = None
HOST = None
OUT_KEEP = False
results = []

# One plain string: a felt piano with nothing moving, no body, no mechanics, no tape, mono.
PLAIN = ["Model=Felt", "Hardness=45", "String Beat=0", "Bark=0", "Body=0", "Mechanics=0", "Decay=30000",
         "Damper=0", "Stretch=50", "Tone=0", "Attack=0.5", "Vel Sens=0", "Drift=0", "Detune=0",
         "Wow=0", "Flutter=0", "Age=0", "Tremolo=0", "Trem Pan=0", "Width=0", "Mode=Poly", "Glide=0"]

# The model tables (felt_engine.h). Felt computes its own series from the key's stiffness.
MODELS = {
    "Felt": dict(alpha=0.62, key_rate=0.62, dscale=1.00, ratios=None),
    "Tine": dict(alpha=0.42, key_rate=0.34, dscale=1.35,
                 ratios=[1.000, 2.000, 3.010, 4.020, 6.270, 8.200, 11.40, 14.90]),
    "Reed": dict(alpha=0.78, key_rate=0.46, dscale=0.85,
                 ratios=[1.000, 2.010, 3.000, 4.030, 5.000, 6.200, 7.000, 9.000]),
    "Toy": dict(alpha=0.50, key_rate=0.52, dscale=0.34,
                ratios=[1.000, 2.7565, 5.4039, 8.9330, 13.3443, 18.6379, 24.8135, 31.8712]),
}


def stiffness(key):
    """felt_engine.h: the string's stiffness against the key."""
    return 6.0e-5 * (1.0 + 2.0 ** ((key - 64.0) / 12.0))


def felt_ratio(key, k):
    """Partial k (1-based) of the stiff string, with partial 1 brought back into tune."""
    b = stiffness(key)
    return k * np.sqrt(1.0 + b * k * k) / np.sqrt(1.0 + b)


def ratios_of(model, key, partials):
    if MODELS[model]["ratios"] is None:
        return [felt_ratio(key, k) for k in partials]
    return [MODELS[model]["ratios"][k - 1] for k in partials]


def stretched(model, key, partials, stretch):
    """Where Stretch (0..1) puts those partials: the harmonic the table aims at, moved 2x
    stretch of the way to the model's own ratio."""
    out = []
    for r, k in zip(ratios_of(model, key, partials), partials):
        lh = np.log2(max(1.0, round(r)))
        out.append(2.0 ** (lh + 2.0 * stretch * (np.log2(r) - lh)))
    return out


def build():
    global HOST
    HOST = os.path.join(OUT_DIR, "felt_host")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(SDK, "framework"),
                    os.path.join(HERE, "felt_host.cpp"), "-o", HOST], check=True)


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
        raise RuntimeError("felt_host failed: %s\n%s" % (" ".join(cmd), p.stderr))
    lines = p.stdout.strip().splitlines()
    stats = json.loads(lines[-1])
    if dump_end:
        stats["params"] = json.loads(lines[-2])
    x = np.fromfile(path, dtype=np.float32).astype(np.float64).reshape(-1, 2)
    if not OUT_KEEP:
        os.remove(path)
    return stats, x


def note(n, t0=0.0, t1=None, vel=100, rel=None):
    ev = ["%g:on:%d:%d" % (t0, n, vel)]
    if t1 is not None:
        ev.append("%g:offv:%d:%d" % (t1, n, rel) if rel is not None else "%g:off:%d" % (t1, n))
    return ev


def held(notes, seconds, vel=100):
    ev = []
    for n in notes:
        ev += note(n, 0, seconds, vel)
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


def cents(f, ref):
    return 1200.0 * np.log2(f / ref)


def spectrum(y):
    """Power spectrum with a Blackman-Harris window (side lobes -92 dB)."""
    w = blackmanharris(len(y))
    p = np.abs(np.fft.rfft(y * w)) ** 2
    return np.fft.rfftfreq(len(y), 1.0 / SR), p / (np.sum(w) ** 2 / 4.0)


def line_db(y, at, half_ct=40.0):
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


def line_freq(y, at, half_ct=60.0):
    return peak_freq(y, at * 2 ** (-half_ct / 1200), at * 2 ** (half_ct / 1200))


def steady_cents(x, n, t0=0.3, t1=1.3):
    """The pitch of the note's own partial (the strongest line within 60 ct of the key)."""
    return cents(line_freq(seg(mono(x), t0, t1), hz(n)), hz(n))


def band(y, f0, width_oct=0.5):
    sos = butter(4, [f0 * 2 ** -width_oct, min(f0 * 2 ** width_oct, 0.45 * SR)], "bandpass", fs=SR, output="sos")
    return sosfilt(sos, y)


def env_db(y, frame_ms=10.0):
    n = int(frame_ms * 1e-3 * SR)
    m = len(y) // n
    r = np.sqrt(np.mean(np.square(y[: m * n].reshape(m, n)), axis=1))
    return 20 * np.log10(np.maximum(r, 1e-12))


def line_env_db(y, f0, frame_ms=20.0):
    """The level of the partial near f0 over time (a third-octave band), dB per frame."""
    return env_db(band(y, f0, 1.0 / 6.0), frame_ms)


def t60_of(y, f0, t0, t1, frame_ms=20.0):
    e = line_env_db(y, f0, frame_ms)
    t = (np.arange(len(e)) + 0.5) * frame_ms * 1e-3
    m = (t >= t0) & (t <= t1)
    slope = np.polyfit(t[m], e[m], 1)[0]
    return -60.0 / slope if slope < 0 else float("inf")


def centroid(y):
    f, p = spectrum(y)
    return float(np.sum(f * p) / max(np.sum(p), 1e-30))


def energy_db(y, lo, hi):
    """The energy in a band, dB."""
    f, p = spectrum(y)
    m = (f >= lo) & (f <= hi)
    return 10 * np.log10(max(float(p[m].sum()), 1e-30))


def track_cents(x, ref_hz, t0, t1, win_ms=120.0, hop_ms=40.0):
    """The pitch of the line near ref_hz, cents against it, window by window. An FFT peak, not
    an instantaneous frequency: a neighbouring partial leaking into a band swings the phase of
    the analytic signal and would read as drift that is not there."""
    y = band(mono(x), ref_hz, 0.45)
    n, h = int(win_ms * 1e-3 * SR), int(hop_ms * 1e-3 * SR)
    out = []
    for i in range(int(t0 * SR), int(t1 * SR) - n, h):
        out.append(cents(peak_freq(y[i:i + n], ref_hz * 2 ** -0.5, ref_hz * 2 ** 0.5), ref_hz))
    return np.array(out)


def times(t0, t1):
    return np.arange(int(t0 * SR), int(t1 * SR)) / SR


def fit_sine(y, f, t):
    m = np.column_stack([np.sin(2 * np.pi * f * t), np.cos(2 * np.pi * f * t), np.ones_like(t)])
    c = np.linalg.lstsq(m, y, rcond=None)[0]
    return float(np.hypot(c[0], c[1])), float(np.degrees(np.arctan2(c[1], c[0])))


# ------------------------------------------------------------------------------------ tuning

def check_tuning():
    jobs = [(m, n) for m in MODELS for n in (24, 48, 72, 96)]

    def one(job):
        m, n = job
        secs = 2.5 if n < 40 else 1.6
        _, x = run("tune_%s_%d" % (m, n), note(n, 0, secs), PLAIN + ["Model=" + m], seconds=secs)
        return m, n, steady_cents(x, n, 0.2, secs - 0.1)
    with ThreadPoolExecutor(8) as ex:
        got = list(ex.map(one, jobs))
    per, worst, rows = {}, 0.0, []
    for m, n, c in got:
        per.setdefault(m, []).append(c)
    for m in MODELS:
        e = max(abs(c) for c in per[m])
        worst = max(worst, e)
        rows.append("%s:%.2f" % (m, e))
    report("tuning_c1_to_c7", worst < 1.0, worst_cents=worst, per_model=" ".join(rows))


# ------------------------------------------------------------------------------------ partials

def partial_cents(sets, n, want, name, t0=0.2, t1=1.9):
    _, x = run(name, note(n, 0, t1 + 0.1), PLAIN + sets, seconds=t1 + 0.1)
    y = seg(mono(x), t0, t1)
    return [cents(line_freq(y, hz(n) * r, 45.0), hz(n) * r) for r in want]


def check_partials():
    # Felt's stiffness only shows high up the series, so it is judged on partials 10 to 12 as
    # well; the other models' tables are plainly inharmonic from partial 2.
    picks = {"Felt": (72, [2, 3, 4, 5, 10, 11, 12]), "Tine": (48, [2, 3, 4, 5, 6]),
             "Reed": (48, [2, 3, 5, 7]), "Toy": (48, [2, 3, 4])}
    worst, rows = 0.0, []
    for m, (n, ks) in picks.items():
        c = partial_cents(["Model=" + m], n, stretched(m, n, ks, 0.5), "part_" + m)
        e = max(abs(v) for v in c)
        worst = max(worst, e)
        rows.append("%s:%.2f" % (m, e))
    report("partials_at_table_ratios", worst < 2.0, worst_cents=worst, per_model=" ".join(rows))

    # Stretch 0 % harmonic, 100 % twice as far out as the instrument's own series.
    worst, rows = 0.0, []
    for m, (n, ks) in picks.items():
        for s, label in ((0.0, "0"), (1.0, "100")):
            c = partial_cents(["Model=" + m, "Stretch=%d" % (100 * s)], n, stretched(m, n, ks, s),
                              "stretch_%s_%s" % (m, label))
            e = max(abs(v) for v in c)
            worst = max(worst, e)
            rows.append("%s/%s:%.2f" % (m, label, e))
    report("stretch_0_harmonic_100_twice", worst < 2.5, worst_cents=worst, per_model=" ".join(rows))


# ------------------------------------------------------------------------------------ decay

def check_decay():
    rows, ok = [], True
    for m in MODELS:
        want = 2.0 * MODELS[m]["dscale"]
        secs = min(6.0, 0.3 + 0.9 * want)
        _, x = run("decay_" + m, note(60, 0, 6.0), PLAIN + ["Model=" + m, "Decay=2000"], seconds=secs)
        got = t60_of(mono(x), hz(60), 0.08, 0.08 + 0.3 * want)
        rows.append("%s:%.2f/%.2f" % (m, got, want))
        ok = ok and abs(got / want - 1) < 0.05
    report("decay_is_t60_at_middle_c", ok, t60_s_over_want=" ".join(rows))

    # A partial's decay rate goes as its ratio to the power alpha.
    rows, ok = [], True
    for m, k in (("Felt", 4), ("Tine", 5), ("Reed", 3), ("Toy", 2)):
        r = ratios_of(m, 60, [k])[0]
        want = r ** -MODELS[m]["alpha"]
        _, x = run("alpha_" + m, note(60, 0, 6.0), PLAIN + ["Model=" + m, "Decay=4000"], seconds=3.0)
        y = mono(x)
        got = t60_of(y, hz(60) * r, 0.1, 1.2) / t60_of(y, hz(60), 0.1, 1.2)
        rows.append("%s p%d:%.3f/%.3f" % (m, k, got, want))
        ok = ok and abs(got / want - 1) < 0.1
    report("damping_law_ratio_to_alpha", ok, t60_ratio_over_want=" ".join(rows))

    # A higher key rings shorter, by the model's own law.
    rows, ok = [], True
    for m in MODELS:
        want = 2.0 ** (-MODELS[m]["key_rate"] * 24.0 / 12.0)
        got = []
        for n in (60, 84):
            _, x = run("keyrate_%s_%d" % (m, n), note(n, 0, 6.0), PLAIN + ["Model=" + m, "Decay=4000"], seconds=3.0)
            got.append(t60_of(mono(x), hz(n), 0.08, 0.08 + 1.0 * MODELS[m]["dscale"]))
        r = got[1] / got[0]
        rows.append("%s:%.3f/%.3f" % (m, r, want))
        ok = ok and abs(r / want - 1) < 0.12
    report("decay_against_the_key", ok, c7_over_c5_over_want=" ".join(rows))

    # The damper, and the release velocity that drives it.
    _, x = run("damper_100", note(60, 0, 0.5), PLAIN + ["Damper=100", "Decay=8000"], seconds=1.6)
    e = env_db(mono(x), 5.0)
    ref = np.median(e[60:95])
    below = np.where(e[101:] < ref - 60)[0]
    t_end = (below[0] * 5.0 / 1000.0) if len(below) else 9.0
    _, x0 = run("damper_0", note(60, 0, 0.5), PLAIN + ["Damper=0", "Decay=8000"], seconds=1.5)
    e0 = line_env_db(mono(x0), hz(60), 50.0)
    keep = float(np.mean(e0[24:28]) - np.mean(e0[6:9]))
    report("damper", t_end < 0.35 and keep > -8.0, damper100_minus60dB_after_s=t_end,
           damper0_level_after_1s_db=keep)

    tails = []
    for rel in (1, 40, 127):
        _, x = run("relvel_%d" % rel, note(60, 0, 0.5, 100, rel), PLAIN + ["Damper=70", "Decay=8000"], seconds=1.2)
        tails.append(db(rms(seg(mono(x), 0.8, 1.1))))
    report("release_velocity_damps_harder", tails[0] > tails[1] > tails[2] and tails[0] - tails[2] > 12,
           tail_db_rel_1_40_127=tails)


# ------------------------------------------------------------------------------------ hammer

def check_hammer():
    cs = []
    for h in (10, 50, 90):
        _, x = run("hard_%d" % h, note(60, 0, 1.0), PLAIN + ["Hardness=%d" % h], seconds=0.5)
        cs.append(centroid(seg(mono(x), 0.0, 0.4)))
    vs = []
    for v in (20, 60, 100, 127):
        _, x = run("hvel_%d" % v, note(60, 0, 1.0, v), PLAIN + ["Vel Sens=60"], seconds=0.5)
        y = seg(mono(x), 0.0, 0.4)
        vs.append((centroid(y), db(rms(y))))
    bright = all(vs[i][0] < vs[i + 1][0] for i in range(3))
    louder = all(vs[i][1] < vs[i + 1][1] for i in range(3))
    report("hardness_and_velocity_brighten", cs[0] < cs[1] < cs[2] and bright and louder and
           vs[3][1] - vs[0][1] > 8 and vs[3][0] / vs[0][0] > 1.2,
           centroid_hz_h10_50_90=[round(c) for c in cs],
           centroid_hz_by_vel=[round(v[0]) for v in vs], level_db_by_vel=[round(v[1], 1) for v in vs])

    # Vel Sens 0 takes velocity off the gain and leaves it on the hammer: the timbre still moves,
    # and the level with it, since a short contact puts more energy into the upper partials (a
    # third of what Vel Sens 60 does, 8.7 dB above).
    flat = []
    for v in (20, 127):
        _, x = run("velsens0_%d" % v, note(60, 0, 1.0, v), PLAIN + ["Vel Sens=0"], seconds=0.5)
        y = seg(mono(x), 0.0, 0.4)
        flat.append((db(rms(y)), centroid(y)))
    report("vel_sens_0_level_flat_timbre_not", abs(flat[1][0] - flat[0][0]) < 3.5 and
           flat[1][1] / flat[0][1] > 1.2, level_db_vel_20_127=[round(f[0], 2) for f in flat],
           centroid_hz=[round(f[1]) for f in flat])

    # Attack turns the strike into a swell: the loudest frame moves out past 150 ms.
    peaks = []
    for a in (0.5, 400):
        _, x = run("attack_%g" % a, note(60, 0, 2.0), PLAIN + ["Attack=%g" % a], seconds=1.2)
        e = env_db(mono(x), 10.0)
        peaks.append(float(np.argmax(e) * 0.01))
    report("attack_swells", peaks[0] < 0.03 and peaks[1] > 0.15, peak_at_s_atk_0_5_400=peaks)


# ------------------------------------------------------------------------------------ unison

def check_unison():
    rows, ok = [], True
    for u in (0, 12, 25, 50):
        _, x = run("uni_%d" % u, note(60, 0, 6.0), PLAIN + ["String Beat=%d" % u], seconds=6.0)
        y = band(mono(x), hz(60), 0.4)
        e = 20 * np.log10(np.maximum(np.abs(hilbert(seg(y, 0.5, 5.5))), 1e-12))
        t = np.arange(len(e)) / SR
        e = e - np.polyval(np.polyfit(t, e, 2), t)      # take the decay out, leave the beating
        f, p = spectrum(e)
        m = (f > 0.15) & (f < 25)
        rate = float(f[m][int(np.argmax(p[m]))])
        swing = float(np.percentile(e, 98) - np.percentile(e, 2))
        want = hz(60) * (2 ** (u / 1200.0) - 1)
        rows.append("%dct:%.2f/%.2fHz %.1fdB" % (u, rate, want, swing))
        ok = ok and (swing < 1.0 if u == 0 else (abs(rate / want - 1) < 0.04 and swing > 8.0))
    report("unison_beats_at_its_rate", ok, rate_over_want_and_swing=" ".join(rows))


# ------------------------------------------------------------------------------------ wear

def check_wear():
    span = []
    for d in (0, 100):
        _, x = run("drift_%d" % d, note(69, 0, 5.0), PLAIN + ["Drift=%d" % d], seconds=5.0)
        c = track_cents(x, 440.0, 0.2, 4.8)
        span.append(float(np.percentile(c, 97) - np.percentile(c, 3)))
    report("drift_wanders", span[0] < 0.5 and span[1] > 10.0, cents_3_to_97pct_drift_0_100=span)

    # Detune spreads the keys. The control is the widest a key can be out; over two octaves the
    # worst key reaches about 0.7 of it (the shaping leaves the far corner for the rest of the
    # keyboard), so what is judged is that it never passes the control, that it grows with it in
    # proportion, and that Seed moves which key is where without changing the spread.
    def spread(det, seed):
        def one(n):
            _, x = run("det_%d_%d_%d" % (det, seed, n), note(n, 0, 1.2),
                       PLAIN + ["Detune=%d" % det, "Seed=%d" % seed], seconds=1.2)
            return steady_cents(x, n, 0.2, 1.1)
        with ThreadPoolExecutor(8) as ex:
            return np.array(list(ex.map(one, range(48, 72))))
    base = spread(0, 7)
    half = spread(30, 7) - base
    wide = spread(60, 7) - base
    other = spread(60, 31) - base
    peak = [float(np.abs(v).max()) for v in (half, wide, other)]
    rmsc = [float(np.sqrt(np.mean(v * v))) for v in (half, wide, other)]
    moved = float(np.abs(wide - other).max())
    report("detune_spreads_the_keys", float(np.abs(base).max()) < 0.5 and max(peak[1], peak[2]) < 60.0 and
           min(peak[1], peak[2]) > 30.0 and abs(peak[1] / peak[0] - 2.0) < 0.2 and
           abs(rmsc[1] / 60.0 - 0.33) < 0.1 and moved > 10.0,
           detune_0_peak_cents=float(np.abs(base).max()), peak_cents_30_60_60seed31=[round(p, 1) for p in peak],
           rms_cents=[round(r, 1) for r in rmsc], seeds_differ_cents=moved)

    # Wow: a slow sine at Wow Rate, 34 cents at 100 %. Flutter: faster and smaller.
    _, x = run("wow_100", note(69, 0, 6.0), PLAIN + ["Wow=100", "Wow Rate=0.5"], seconds=6.0)
    c = track_cents(x, 440.0, 0.3, 5.8)
    amp, _ = fit_sine(c, 0.5, np.arange(len(c)) * 0.04)
    peak = float(np.percentile(c, 98) - np.percentile(c, 2)) / 2.0
    _, x0 = run("wow_0", note(69, 0, 3.0), PLAIN, seconds=3.0)
    still = float(np.abs(track_cents(x0, 440.0, 0.3, 2.8)).max())
    report("wow_turns_at_its_rate", abs(peak / 34.0 - 1) < 0.15 and amp > 20.0 and still < 0.5,
           peak_cents=peak, sine_at_0_5hz_cents=amp, wow_0_cents=still)

    rows = []
    for fl in (50, 100):
        _, x = run("flutter_%d" % fl, note(69, 0, 5.0), PLAIN + ["Flutter=%d" % fl], seconds=5.0)
        c = track_cents(x, 440.0, 0.3, 4.8)
        rows.append(float(np.percentile(c, 98) - np.percentile(c, 2)) / 2.0)
    report("flutter_is_small_and_fast", 0.5 < rows[0] < 6.0 and rows[0] < rows[1] < 12.0,
           peak_cents_flutter_50_100=rows)

    # Age: the top goes, hiss comes, and the tape drops out. The hiss is broadband, so the note's
    # own top is what is left after the hiss measured in the same render's silence is taken off.
    tops, hiss, dips = [], [], []
    for a in (0, 100):
        _, x = run("age_%d" % a, note(60, 1.0, 7.0),
                   PLAIN + ["Model=Tine", "Age=%d" % a, "Hardness=90", "Decay=12000"], seconds=7.0)
        y = mono(x)
        floor = energy_db(seg(y, 0.3, 0.9), 5000, 16000)
        both = energy_db(seg(y, 1.0, 1.6), 5000, 16000)
        tops.append(10 * np.log10(max(10 ** (both / 10) - 10 ** (floor / 10), 1e-30)) -
                    energy_db(seg(y, 1.0, 1.6), 200, 2000))
        hiss.append(db(rms(seg(y, 0.3, 0.9))))
        e = env_db(band(seg(y, 1.6, 6.9), hz(60), 1.0 / 6.0), 20.0)
        k = np.arange(len(e))
        dips.append(float(-np.percentile(e - np.polyval(np.polyfit(k, e, 2), k), 1)))
    report("age_dulls_hisses_and_drops", tops[1] - tops[0] < -14 and hiss[1] - hiss[0] > 20 and
           dips[0] < 1.0 and dips[1] > 2.0, note_top_over_mid_db_age_0_100=[round(t, 1) for t in tops],
           silence_db_age_0_100=[round(h, 1) for h in hiss], deepest_dip_db_age_0_100=[round(d, 2) for d in dips])


# ------------------------------------------------------------------------------------ bark, tone

def check_bark():
    # Harmonics that no model's table holds, so what lands there is the pickup's own product:
    # the 5th and 7th over a tine (its table jumps 4.02 to 6.27), the 27th and 29th over a reed
    # (its table stops at the 25th). They grow with Bark and with how hard the key is struck.
    rows, ok = [], True
    for m, ks in (("Tine", (5, 7)), ("Reed", (27, 29))):
        got = []
        for bk, vel in ((0, 127), (30, 127), (100, 20), (100, 127)):
            _, x = run("bark_%s_%d_%d" % (m, bk, vel), note(48, 0, 1.5, vel),
                       PLAIN + ["Model=" + m, "Bark=%d" % bk, "Vel Sens=0"], seconds=1.5)
            y = seg(mono(x), 0.02, 0.6)
            f0 = hz(48)
            got.append(max(line_db(y, f0 * k) for k in ks) - line_db(y, f0))
        rows.append("%s:%s" % (m, " ".join("%.0f" % g for g in got)))
        ok = ok and got[0] < -90 and got[1] > got[0] + 40 and got[3] > got[1] + 3 and got[3] > got[2] + 4
    report("bark_grows_with_bark_and_velocity", ok, products_db_off_30_100at20_100at127=" ".join(rows))

    # The felt piano has no pickup at all: Bark leaves it alone, sample for sample.
    same = []
    for bk in (0, 100):
        _, x = run("bark_felt_%d" % bk, note(48, 0, 1.0, 127), PLAIN + ["Bark=%d" % bk], seconds=1.0)
        same.append(x)
    report("felt_has_no_pickup", float(np.abs(same[0] - same[1]).max()) == 0.0,
           max_sample_diff=float(np.abs(same[0] - same[1]).max()))

    # Tone tilts the balance either way.
    tilt = []
    for t in (-100, 0, 100):
        _, x = run("tone_%d" % t, note(48, 0, 1.5), PLAIN + ["Tone=%d" % t, "Hardness=70"], seconds=1.0)
        y = seg(mono(x), 0.05, 0.9)
        tilt.append(energy_db(y, 1500, 12000) - energy_db(y, 60, 500))
    report("tone_tilts", tilt[0] < tilt[1] - 4 < tilt[2] - 8, hf_over_lf_db_tone_minus100_0_100=
           [round(t, 1) for t in tilt])


# ------------------------------------------------------------------------------------ mechanics

def check_mech():
    # At C5 the string's partials start at 523 Hz, so the key's thump (86 Hz) and the body
    # (118 and 396 Hz) sound under it on their own.
    thump = []
    for mech in (0, 100):
        _, x = run("mech_%d" % mech, note(72, 0, 1.0), PLAIN + ["Mechanics=%d" % mech], seconds=0.5)
        y = seg(mono(x), 0.0, 0.3)
        thump.append((energy_db(y, 55, 130), energy_db(y, 9000, 18000)))
    report("mechanics_thump_and_felt", thump[1][0] - thump[0][0] > 20 and thump[1][1] - thump[0][1] > 10,
           thump_db_mech_0_100=[round(t[0], 1) for t in thump],
           felt_noise_db_mech_0_100=[round(t[1], 1) for t in thump])

    # The damper's thud as the key lifts, at 0.5 s.
    thud = []
    for mech in (0, 100):
        _, x = run("damperthud_%d" % mech, note(72, 0, 0.5, 100, 110),
                   PLAIN + ["Mechanics=%d" % mech, "Damper=80"], seconds=1.0)
        thud.append(energy_db(seg(mono(x), 0.5, 0.65), 55, 200))
    report("damper_thud_on_release", thud[1] - thud[0] > 12, thud_db_mech_0_100=[round(t, 1) for t in thud])

    bodyl = []
    for b in (0, 100):
        _, x = run("body_%d" % b, note(72, 0, 1.5), PLAIN + ["Body=%d" % b], seconds=1.0)
        y = seg(mono(x), 0.0, 0.9)
        bodyl.append(energy_db(y, 95, 150) + energy_db(y, 330, 460))
    report("body_adds_the_soundboard", bodyl[1] - bodyl[0] > 15, body_bands_db_0_100=[round(b, 1) for b in bodyl])


# ------------------------------------------------------------------------------------ motion

def swing_of(x, f0, t0, t1):
    """The level swing of the note's partial over time, dB, with the decay taken out."""
    e = 20 * np.log10(np.maximum(np.abs(hilbert(seg(band(x, f0, 0.4), t0, t1))), 1e-12))
    t = np.arange(len(e)) / SR
    return e - np.polyval(np.polyfit(t, e, 2), t)


def check_motion():
    swing = []
    for t in (0, 50, 100):
        _, x = run("trem_%d" % t, note(60, 0, 4.0), PLAIN + ["Tremolo=%d" % t, "Trem Rate=4"], seconds=4.0)
        e = swing_of(mono(x), hz(60), 0.4, 3.9)
        swing.append(float(np.percentile(e, 99) - np.percentile(e, 1)))
    report("tremolo_swings_the_level", swing[0] < 0.5 and 4.0 < swing[1] < 9.0 and swing[2] > 20.0,
           swing_db_trem_0_50_100=[round(s, 1) for s in swing])

    # Trem Pan turns the swing into movement: the sound crosses the field while the sum holds.
    _, x = run("trempan", note(60, 0, 4.0), PLAIN + ["Tremolo=100", "Trem Pan=100", "Trem Rate=2", "Width=0"],
               seconds=4.0)
    el = np.abs(hilbert(seg(band(x[:, 0], hz(60), 0.4), 0.4, 3.9)))
    er = np.abs(hilbert(seg(band(x[:, 1], hz(60), 0.4), 0.4, 3.9)))
    place = el / np.maximum(el + er, 1e-12)
    travel = float(np.percentile(place, 99) - np.percentile(place, 1))
    steady = float(np.percentile(swing_of(mono(x), hz(60), 0.4, 3.9), 99) -
                   np.percentile(swing_of(mono(x), hz(60), 0.4, 3.9), 1))
    report("trem_pan_moves_and_keeps_the_sum", travel > 0.8 and steady < 1.5, left_share_swing=travel,
           sum_swing_db=steady)

    # Width spreads the keys across the field, so the test needs keys far apart on it.
    wide = [36, 48, 72, 84]
    _, x0 = run("width0", held(wide, 2.0), PLAIN + ["Width=0", "String Beat=20", "Drift=40"], seconds=2.0)
    _, x1 = run("width100", held(wide, 2.0), PLAIN + ["Width=100", "String Beat=20", "Drift=40"], seconds=2.0)
    y = seg(x1, 0.2, 1.9)
    corr = float(np.corrcoef(y[:, 0], y[:, 1])[0, 1])
    report("width", float(np.abs(x0[:, 0] - x0[:, 1]).max()) == 0.0 and corr < 0.9,
           width0_max_lr_diff=float(np.abs(x0[:, 0] - x0[:, 1]).max()), width100_corr=corr)


def check_tremsync():
    # The tremolo locked to the transport: a sine at the division's rate, starting where the bar
    # does. The rate is proved against a fit half as fast and one half times as fast, which the
    # length of the window could not tell apart by an FFT bin.
    for bpm in (120, 90):
        rate = bpm / 60.0 * 2
        _, x = run("tsync_%d" % bpm, note(60, 0.0, 4.0),
                   PLAIN + ["Tremolo=60", "Trem Sync=1", "Trem Div=1/8", "Decay=30000"], seconds=4.0, bpm=bpm)
        e = swing_of(mono(x), hz(60), 0.3, 3.8)
        t = times(0.3, 3.8) - 0.3
        amp, ph = fit_sine(e, rate, t)
        lo, _ = fit_sine(e, rate / 1.5, t)
        hi, _ = fit_sine(e, rate * 1.5, t)
        # the transport runs from sample 0, so by the start of the window the tremolo is this far
        # into its cycle; the filter and the envelope put the reading about 10 degrees behind
        want = (360.0 * rate * 0.3 + 180.0) % 360.0 - 180.0
        off = (ph - want + 180.0) % 360.0 - 180.0
        report("trem_sync_1_8_at_%d" % bpm, amp > 1.0 and amp > 2.5 * max(lo, hi) and abs(off) < 25.0,
               hz=rate, depth_db=amp, off_rate_db=[round(lo, 2), round(hi, 2)], phase_deg=ph,
               phase_wanted=want)


# ------------------------------------------------------------------------------------ voicing

def check_voicing():
    ev = note(60, 0, 2.0) + note(64, 1.0, 2.0)
    rise = {}
    for mode in ("Mono", "Legato"):
        _, x = run("voice_retrig_%s" % mode, ev, PLAIN + ["Mode=" + mode, "Decay=4000"], seconds=2.0)
        e = env_db(mono(x), 5.0)
        rise[mode] = float(e[200:230].max() - e[185:199].max())
    report("mono_strikes_legato_not", rise["Mono"] > 3.0 and rise["Legato"] < 1.0, mono_rise_db=rise["Mono"],
           legato_rise_db=rise["Legato"])

    ev = note(60, 0, 2.0) + note(64, 0.5, 1.0)
    for mode in ("Mono", "Legato"):
        _, x = run("voice_last_%s" % mode, ev, PLAIN + ["Mode=" + mode], seconds=2.0)
        got = [steady_cents(x, n, a, b) for n, a, b in ((60, 0.2, 0.45), (64, 0.7, 0.95), (60, 1.3, 1.9))]
        report("last_note_priority_%s" % mode.lower(), max(abs(g) for g in got) < 2.0, cents_off=got)

    _, x = run("glide", note(69, 0, 1.5) + note(76, 0.5, 1.5), PLAIN + ["Mode=Legato", "Glide=200"], seconds=1.5)
    c = track_cents(x, 440.0 * 2 ** 0.25, 0.5, 1.4, 40.0, 5.0)
    want = 700.0 - 300.0
    i = np.where(c > want - 0.05 * 700.0)[0]
    t95 = (0.5 + (i[0] + 0.5) * 0.005 + 0.02) - 0.5 if len(i) else 9.0
    report("glide_95pct_in_its_time", abs(t95 - 0.2) < 0.05, t95_s=t95)


def check_pedal():
    for mode in ("Poly", "Mono"):
        ev = note(69, 0, 0.3) + ["0.1:cc:64:127", "1.0:cc:64:0"]
        sets = PLAIN + ["Mode=" + mode, "Damper=100", "Decay=8000"]
        _, x = run("pedal_%s" % mode, ev, sets, seconds=2.0)
        _, k = run("pedal_key_%s" % mode, note(69, 0, 2.0), sets, seconds=2.0)
        y, yk = mono(x), mono(k)
        heldl = db(rms(seg(y, 0.6, 0.9)) / rms(seg(yk, 0.6, 0.9)))
        after = db(rms(seg(y, 1.7, 2.0)) / rms(seg(yk, 1.7, 2.0)))
        report("sustain_pedal_%s" % mode.lower(), abs(heldl) < 0.1 and after < -40, held_vs_key_held_db=heldl,
               after_lift_vs_key_held_db=after)


def check_steal():
    # Sixteen keys, the polyphony, then a seventeenth: one of them has to go. A key's partials
    # land on the keys an octave, a fifth and a third above it, so the keys this watches were
    # chosen to have no other key of the score at any such interval below them, and each is
    # judged against a render of the same score without it: present is loud over that, stolen is
    # level with it.
    order = [76, 62, 81, 71, 83, 91, 54, 87, 82, 86, 88, 66, 78, 73, 44, 77]
    intruder = 69
    vels = {62: 5}
    base = PLAIN + ["Vel Sens=100", "Decay=30000"]
    expect = {"Released": intruder, "Oldest": 76, "Newest": 77, "Quietest": 62, "Lowest": 44, "Highest": 91}
    watch = sorted(set(expect.values()))

    def score(keys, extra):
        ev = []
        for i, n in enumerate(order):
            if n in keys:
                ev += note(n, 0.02 * i, 2.5, vels.get(n, 110))
        return ev + extra

    def level(x, n):
        return line_db(seg(mono(x), 1.3, 2.3), hz(n), 25.0)

    def without(n):
        keys = [k for k in order if k != n]
        extra = note(intruder, 1.0, 2.5, 110) if n != intruder else []
        _, x = run("steal_ref_%d" % n, score(keys, extra), base, seconds=2.5)
        return level(x, n)
    with ThreadPoolExecutor(6) as ex:
        floor = dict(zip(watch, ex.map(without, watch)))

    for mode, gone in expect.items():
        _, x = run("steal_" + mode, score(order, note(intruder, 1.0, 2.5, 110)), base + ["Steal=" + mode],
                   seconds=2.5)
        over = {n: level(x, n) - floor[n] for n in watch}
        silent = sorted(n for n in watch if over[n] < 6.0)
        report("steal_" + mode.lower(), silent == [gone], silent=silent, expected=gone,
               db_over_absent=[round(over[n], 1) for n in watch])

    for mode, cut in (("Poly 2", False), ("Poly", True)):
        _, x = run("steal_repeat_" + mode, score(order, note(order[1], 1.0, 2.5, 110)),
                   base + ["Steal=Oldest", "Mode=" + mode], seconds=2.5)
        over = level(x, 76) - floor[76]
        report("steal_repeat_" + mode.replace(" ", "").lower(), (over < 6.0) == cut, oldest_db_over_absent=over)

    chord = [48, 55, 60, 64]
    ev = []
    for n in chord:
        ev += note(n, 0.0, 3.0)
    for k in range(16):
        ev += note(72 + (k % 5) * 2, 0.2 + 0.1 * k, 0.25 + 0.1 * k)
    _, x = run("steal_overdub", ev, base, seconds=3.0)
    _, alone = run("steal_overdub_chord", ev[:2 * len(chord)], base, seconds=3.0)
    y = seg(mono(x), 2.2, 2.7) * np.hanning(int(0.5 * SR))
    ya = seg(mono(alone), 2.2, 2.7) * np.hanning(int(0.5 * SR))
    spec, sa = np.abs(np.fft.rfft(y)), np.abs(np.fft.rfft(ya))
    f = np.fft.rfftfreq(len(y), 1.0 / SR)
    worst = min(db(spec[np.argmin(np.abs(f - hz(n)))] / sa[np.argmin(np.abs(f - hz(n)))]) for n in chord)
    report("steal_overdub_keeps_chord", worst > -1.0, worst_chord_note_db=worst)


def check_bend():
    for rng, v, want in ((2, 8191, 200 * 8191 / 8192), (2, -8192, -200.0), (12, 8191, 1200 * 8191 / 8192),
                         (12, -8192, -1200.0), (0, 8191, 0.0)):
        _, x = run("bend_%d_%d" % (rng, v), ["0:bend:%d" % v] + note(69, 0, 1.4), PLAIN + ["Bend=%d" % rng],
                   seconds=1.4)
        got = cents(line_freq(seg(mono(x), 0.3, 1.3), hz(69) * 2 ** (want / 1200)), hz(69))
        report("bend_%d_%s" % (rng, "up" if v > 0 else "down"), abs(got - want) < 1.0, cents=got, want=want)


def check_controllers():
    # The wheel and channel pressure add 45 points to Bark.
    def products(x):
        y = seg(mono(x), 0.02, 0.6)
        f0 = hz(48)
        return max(line_db(y, f0 * 5), line_db(y, f0 * 7)) - line_db(y, f0)
    base = PLAIN + ["Model=Tine", "Bark=20"]
    low = products(run("ctl_low", note(48, 0, 1.0), base, seconds=1.0)[1])
    ref = products(run("ctl_ref", note(48, 0, 1.0), PLAIN + ["Model=Tine", "Bark=65"], seconds=1.0)[1])
    rows = []
    for label, ev in (("wheel", ["0:cc:1:127"]), ("channel", ["0:cp:127"])):
        got = products(run("ctl_" + label, ev + note(48, 0, 1.0), base, seconds=1.0)[1])
        rows.append((label, got - ref))
    report("wheel_and_pressure_add_to_bark", all(abs(d) < 1.0 for _, d in rows) and ref - low > 5.0,
           vs_bark_65_db=[(r[0], round(r[1], 2)) for r in rows], bark_20_vs_65_db=round(low - ref, 2))


# ------------------------------------------------------------------------------------ recall

def params_meta():
    with open(os.path.join(ROOT, "plugins", "Felt", "build", "params.json")) as f:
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
    bad = [n for n in names[1:] if not re.fullmatch(r"[A-Z]{2,6} [A-Z0-9][A-Za-z0-9 '\-]+", n)]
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


# ------------------------------------------------------------------------------------ clicks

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
# A felt piano ringing long, mechanics and body in: where a step in any gain shows at once.
SMOOTH = PLAIN + ["Decay=30000", "Body=50", "Mechanics=40", "String Beat=8", "Width=50", "Damper=30"]
# A worn tine with everything moving: the pickup, both tapes, the tremolo and the auto-pan.
BUSY = PLAIN + ["Model=Tine", "Decay=20000", "Bark=50", "Body=60", "Mechanics=50", "String Beat=16", "Drift=40",
                "Wow=40", "Flutter=40", "Age=40", "Tremolo=40", "Trem Pan=40", "Width=70", "Tone=30"]
GROUPS = [("hammer", [1, 2, 3, 4]), ("body", [5, 6, 9, 10]), ("ring", [7, 8, 11, 12]),
          ("wear", [13, 14, 15, 16, 17, 18, 19]), ("motion", [20, 21, 22, 23, 24, 25]),
          # Mode is left out on purpose: changing it lets every key go, and the dampers landing on
          # the strings is a sound the instrument is meant to make, which this check would read as
          # a click. check_voicing is what judges the modes.
          ("play", [0, 27, 28, 29])]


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
            who = params[idx[min(len(idx) - 1, int((tt - 1.5) // (2 * dt)))]]["name"]
            report("clicks_%s_%s" % (base_name, gname), r < 4.0, moves=len(at), worst_ratio=r, at_s=tt, param=who)

    # Program changes while a chord sounds: the old voices fade, the new program's notes come
    # 0.4 s later, outside the judged window.
    names = meta["programs"]
    picks = names[1:7] if len(names) > 7 else names[:1]
    ev = chord(1.0 + 1.2 * len(picks) + 1.0)
    t, changes = 1.5, []
    for prog in picks:
        ev += ["%.2f:prog:%d" % (t, names.index(prog)), "%.2f:on:48:100" % (t + 0.4), "%.2f:on:55:100" % (t + 0.4)]
        changes.append(t)
        t += 1.2
    _, x = run("clicks_program_change", ev, seconds=t + 0.5, program=names.index(picks[-1]))
    r, tt = move_clicks(x, changes, settle=0.05)
    report("clicks_program_change", r < 4.0, changes=len(changes), worst_ratio=r, at_s=tt)

    _, idle = run("clicks_idle", chord(8.0), SMOOTH, seconds=8.0)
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

EIGHT = [48, 52, 55, 59, 60, 64, 67, 71]
FOUR = [48, 55, 60, 64]


def check_bounded():
    for m in MODELS:
        sets = PLAIN + ["Model=" + m, "Decay=30000", "Hardness=100", "Bark=100", "Body=100", "Mechanics=100",
                        "String Beat=50", "Drift=100", "Detune=100", "Wow=100", "Flutter=100", "Age=100",
                        "Tremolo=100", "Trem Pan=50", "Width=100", "Tone=100", "Vel Sens=100", "Output=-12"]
        # (eight voices at full velocity with every gain at its top run into the safety clip at
        # 0 dB, as the set's other instruments do: -12 dB judges that nothing grows.)
        stats, x = run("bounded_" + m, held(EIGHT, 20.0, 127), sets, seconds=20.0)
        grow = db(rms(seg(x, 15, 20).ravel()) / rms(seg(x, 5, 10).ravel()))
        report("bounded_" + m.lower(), stats["nonfinite"] == 0 and stats["peak_db"] < 0 and grow < 1.0,
               peak_dbfs=stats["peak_db"], last_5s_vs_5_to_10s_db=grow)


def kweight(x):
    w0 = 2 * np.pi * 1500.0 / SR
    a, c = 10 ** (4.0 / 40), np.cos(w0)
    sa = 2 * np.sqrt(a) * np.sin(w0) / 2 * np.sqrt(2)
    x = lfilter([a * ((a + 1) + (a - 1) * c + sa), -2 * a * ((a - 1) + (a + 1) * c), a * ((a + 1) + (a - 1) * c - sa)],
                [(a + 1) - (a - 1) * c + sa, 2 * ((a - 1) - (a + 1) * c), (a + 1) - (a - 1) * c - sa], x, axis=0)
    w0 = 2 * np.pi * 38.0 / SR
    al, c = np.sin(w0), np.cos(w0)
    return lfilter([(1 + c) / 2, -(1 + c), (1 + c) / 2], [1 + al, -2 * c, 1 - al], x, axis=0)


def loudness(x):
    n = SR // 10
    e = np.convolve(np.sum(kweight(x) ** 2, axis=1), np.ones(n) / n, mode="valid")
    return 10 * np.log10(max(float(e.max()), 1e-24))


LOUDNESS_WINDOW_DB = 6.0


def check_programs():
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
                    quiet = min(quiet, loudness(x))
                    if block == 128 and notes is FOUR and vel == 100:
                        loud = loudness(x)
        return dict(name=name, ok=nonfinite == 0 and worst < 0.0 and dc < -40 and quiet > -40, peak=worst,
                    nonfinite=nonfinite, dc=dc, quiet=quiet, loud=loud, renders=4 * len(blocks))
    rows = each_program(one)
    top = max(rows, key=lambda r: r["peak"])
    low = min(rows, key=lambda r: r["quiet"])
    report("programs_play", all(r["ok"] for r in rows), programs=len(rows), renders=sum(r["renders"] for r in rows),
           nonfinite=sum(r["nonfinite"] for r in rows), worst_peak_dbfs="%.2f %s" % (top["peak"], top["name"]),
           worst_dc_dbfs=max(r["dc"] for r in rows), quietest_loudness_db="%.1f %s" % (low["quiet"], low["name"]),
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
        sets = ["%s=@%.6f" % (p["name"], rng.random()) for p in meta["params"] if not is_viz(p)] + ["Output=-6"]
        stats, x = run("random_%d" % k, held(FOUR, 1.5, 127), sets, seconds=2.0)
        worst = max(worst, stats["peak_db"])
        nonfinite += stats["nonfinite"]
    report("random_patches_40_output_minus6", nonfinite == 0 and worst < 0.0, nonfinite=nonfinite, worst_peak_dbfs=worst)


# ------------------------------------------------------------------------------------ dice

DICE_KEEP = ("Output", "Mode", "Glide", "Transpose", "Bend", "Steal", "Dice Mode")
MOTION = ("Drift", "Detune", "Seed", "Wow", "Wow Rate", "Flutter", "Tremolo", "Trem Sync", "Trem Rate",
          "Trem Div", "Trem Pan")


def check_dice():
    meta = params_meta()
    params = [p for p in meta["params"] if not is_viz(p)]
    ev = [e for n in FOUR for e in note(n, 0.3, 2.3)]
    least = {"All": 10, "Sound": 8, "Motion": 4, "Nudge": 3}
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
            quiet = min(quiet, loudness(x))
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
        ok = nonfinite == 0 and worst < 0.0 and quiet > -40 and not kept and not wrong and not spring and \
            len(patches) == 8 and min(moved) >= least[mode]
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, quietest_loudness_db=quiet, nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches), kept_moved=sorted(set(kept)) or 0,
               outside_mode=sorted(set(wrong))[:6] or 0,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))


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


# Every costly path at once: the reed's sixteen partials through the pickup, the strings beating,
# the drift and both tapes moving every partial, the body, the mechanics and the auto-pan.
WORST = ["Model=Reed", "Decay=30000", "Bark=80", "Body=80", "Mechanics=80", "String Beat=30", "Drift=60", "Detune=40",
         "Wow=60", "Flutter=60", "Age=60", "Tremolo=50", "Trem Pan=50", "Width=80", "Tone=50"]


def check_cpu():
    typical = cpu_of(program=0)
    report("cpu_default_program_init_8_notes", typical < 0.3, cpu_pct=typical, budget=0.3)
    held_long = cpu_of(["Decay=30000"])
    report("cpu_init_8_notes_ringing_30s", held_long < 0.3, cpu_pct=held_long, budget=0.3)
    names = params_meta()["programs"]
    rank = sorted((cpu_of(program=i, runs=1), i) for i in range(len(names)))[-3:]
    top = max((cpu_of(program=i), names[i]) for _, i in rank)
    report("cpu_costliest_program_8_notes", top[0] < 0.6, cpu_pct=top[0], budget=0.6, program=top[1])
    worst = cpu_of(WORST)
    report("cpu_worst_case", worst < 0.6, cpu_pct=worst, budget=0.6,
           settings="Reed through the pickup, String Beat, Drift, Wow, Flutter, Age, tremolo and pan, 8 notes")


CHECKS = {
    "tuning": check_tuning,
    "partials": check_partials,
    "decay": check_decay,
    "hammer": check_hammer,
    "unison": check_unison,
    "wear": check_wear,
    "bark": check_bark,
    "mech": check_mech,
    "motion": check_motion,
    "tremsync": check_tremsync,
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
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="felt_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    if not os.path.exists(LIB):
        print("Build the plugin first: python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Felt")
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
