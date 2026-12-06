#!/usr/bin/env python3
"""Glass sound checks: plays scores through tests/glass_host.cpp (and tools/render for the CPU
figures) and measures the output.

Run from anywhere with the workspace venv, after building the plugin:
    .venv/bin/python -I plugins/Glass/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

The checks, and what each one is really asking:

  tuning      Every material's own partial (the note) on C1, C3, C5 and C7 struck, and C2 to C6
              bowed: the cents error per material (struck within 1 ct, bowed within 12 ct).
  partials    Partials 2 to 4 of every material sit at the ratios of its table (2 ct); Inharm 0
              puts them on the harmonics the table names, 100 % twice as far from them; Material
              halfway between Glass and Metal puts them at the geometric mean.
  decay       Decay is the T60 of the note's partial at middle C (5 %); Damping 0 % gives every
              partial that decay, 50 % the material's law; Damper 100 % ends a released note
              within 80 ms, Damper 0 % lets it ring.
  exciters    Hardness and velocity brighten a strike; Pressure under 50 % bounces the mallet
              (more hits), over 50 % chokes the ring; Bow and Blow sustain while held and stop
              after release; Pluck starts sharp and settles within 60 ms.
  motion      Beat makes the partials beat (an envelope swing over 6 dB; none at 0 %); Drift
              wanders their pitch (none at 0 %); Sag starts the pitch Sag semitones off and
              settles; Width 0 % is mono, sample for sample; Width 100 % spreads.
  tube        Tube 100 % at Tube Tune 0 on harmonic partials keeps the odd harmonics and cuts
              the even ones by 15 dB; its resonance is in tune.
  lfosync     The LFO synced to 1/8 restarts with each note and turns at the division, at 120
              and 90 bpm; LFO>Pitch is in semitones.
  voicing     Mono strikes again on a new key, Legato only moves the pitch; last-note priority;
              Glide reaches 95 % in its time.
  pedal       The sustain pedal holds released notes until it lifts, Poly and Mono.
  steal       Eight held keys and a ninth: Released drops the ninth, Oldest, Newest, Quietest,
              Lowest and Highest each silence the key they name and nothing else; Poly 2 plays
              a repeated key on its own voice; a held chord under a fast line keeps every note.
  bend        Pitch bend reaches +-Bend semitones.
  controllers The mod wheel and pressure add to Pressure: a bowed note with the wheel up sounds
              as one with Pressure 50 points higher.
  recall      Every program, traced out of the plugin and set again by name, gives the same
              parameters and the same sound, sample for sample. Program 0 is Init and equals the
              defaults; the names are "TAG Name" in 24 characters, one block per tag; a program
              change keeps Steal and Dice Mode.
  distinct    Every two programs differ in at least two parameters.
  clicks      No knob move or program change clicks, on a bowed chord and a busy struck one; a
              planted click of -60 dB is found.
  bounded     Bow at full pressure through the tube at 100 % into a resonant filter, and a
              loud struck stack: finite, bounded, no growth.
  programs    Every program with 4 and 8 notes at velocity 100 and 127: finite, under 0 dBFS,
              not silent (its loudest 100 ms over -40 dB: a wood block is short), no DC; every
              program after Init within 6 dB of the bank's median loudness; Init on the set's
              shared phrase within 1 LU of the set's Init (-18.2 LUFS), its peak at or under
              -1 dBFS; 40 random patches at Output -6 dB finite and under 0 dBFS (the corners of
              the panel do not run away; at 0 dB a blown note into 92 % resonance reaches the
              safety clipper, which is its job).
  dice        Dice in each mode, eight rolls: only what the mode names moves, Output, Mode,
              Glide, Transpose, Bend, Steal and Dice Mode never move, the button springs back,
              every roll sounds (its loudest 100 ms, K-weighted, over -40 dB: a struck roll may
              be short), finite and under 0 dBFS.
  cpu         Init with an 8-note chord within 0.3 %; the costliest program and the worst case
              (every exciter's dearest path at once) within 0.6 %.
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
LIB = os.path.join(ROOT, "plugins", "Glass", "build", "native",
                   "glass.dylib" if sys.platform == "darwin" else "glass.so")
SR = 44100

OUT_DIR = None
HOST = None
OUT_KEEP = False
results = []

# A plain ringing object: a glass bar struck once, ringing 30 s, nothing moving, no noise, mono.
PLAIN = ["Exciter=Strike", "Hardness=55", "Pressure=50", "Noise=0", "Material=60", "Inharm=50", "Position=30",
         "Decay=30000", "Damping=50", "Damper=0", "Drift=0", "Beat=0", "Sag=0", "Width=0", "Tube=0",
         "Cutoff=20000", "Resonance=0", "Filter=LP", "Attack=0.5", "Vel Sens=0", "LFO>Pos=0", "LFO>Matl=0",
         "LFO>Pitch=0", "Glide=0", "Mode=Poly"]
BOWED = PLAIN + ["Exciter=Bow"]

# The material tables (glass_engine.h), for the partials check.
MATERIALS = {
    0: ("Skin", [1.000, 1.594, 2.136, 2.296], [1, 2, 3, 4]),
    20: ("Wood", [1.000, 2.570, 3.932, 5.360], [1, 3, 4, 5]),
    40: ("Stone", [1.000, 1.620, 2.450, 3.180], [1, 2, 3, 4]),
    60: ("Glass", [1.000, 2.7565, 3.910, 5.4039], [1, 3, 4, 5]),
    80: ("Metal", [1.000, 1.350, 1.670, 2.150], [1, 2, 3, 4]),
    100: ("Bell", [1.000, 0.500, 1.190, 1.510], [1, 0.5, 1, 1.5]),
}


def build():
    global HOST
    HOST = os.path.join(OUT_DIR, "glass_host")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(SDK, "framework"),
                    os.path.join(HERE, "glass_host.cpp"), "-o", HOST], check=True)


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
        raise RuntimeError("glass_host failed: %s\n%s" % (" ".join(cmd), p.stderr))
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


def inst_freq(y, smooth_ms=3.0):
    ph = np.unwrap(np.angle(hilbert(y)))
    f = np.diff(ph) * SR / (2 * np.pi)
    k = max(1, int(smooth_ms * 1e-3 * SR))
    return np.convolve(f, np.ones(k) / k, mode="same")


def dev_cents(x, ref_hz, t0, t1, width_oct=0.5):
    """The pitch of the partial near ref_hz, cents against it, sample by sample from t0 to t1."""
    y = band(mono(x), ref_hz, width_oct)
    return cents(np.maximum(seg(inst_freq(y), t0, t1), 1.0), ref_hz)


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


def times(t0, t1):
    return np.arange(int(t0 * SR), int(t1 * SR)) / SR


def fit_sine(y, f, t):
    m = np.column_stack([np.sin(2 * np.pi * f * t), np.cos(2 * np.pi * f * t), np.ones_like(t)])
    c = np.linalg.lstsq(m, y, rcond=None)[0]
    return float(np.hypot(c[0], c[1])), float(np.degrees(np.arctan2(c[1], c[0])))


# ------------------------------------------------------------------------------------ tuning

def check_tuning():
    rows, worst = [], 0.0
    jobs = [(m, n) for m in MATERIALS for n in (24, 48, 72, 96)]

    def one(job):
        m, n = job
        secs = 3.0 if n < 40 else 1.6
        _, x = run("tune_%d_%d" % (m, n), note(n, 0, secs), PLAIN + ["Material=%d" % m], seconds=secs)
        return m, n, steady_cents(x, n, 0.3, secs - 0.1)
    with ThreadPoolExecutor(8) as ex:
        got = list(ex.map(one, jobs))
    per = {}
    for m, n, c in got:
        per.setdefault(m, []).append(c)
    for m in MATERIALS:
        e = max(abs(c) for c in per[m])
        worst = max(worst, e)
        rows.append("%s:%.2f" % (MATERIALS[m][0], e))
    report("tuning_struck_c1_to_c7", worst < 1.0, worst_cents=worst, per_material=" ".join(rows))

    jobs = [(m, n) for m in MATERIALS for n in (36, 48, 60, 72, 84)]

    def bowed(job):
        m, n = job
        _, x = run("tuneb_%d_%d" % (m, n), note(n, 0, 3.0), BOWED + ["Material=%d" % m], seconds=3.0)
        return m, n, steady_cents(x, n, 1.0, 2.9)
    with ThreadPoolExecutor(8) as ex:
        got = list(ex.map(bowed, jobs))
    per, rows, worst = {}, [], 0.0
    for m, n, c in got:
        per.setdefault(m, []).append(c)
    for m in MATERIALS:
        e = max(abs(c) for c in per[m])
        worst = max(worst, e)
        rows.append("%s:%.1f" % (MATERIALS[m][0], e))
    report("tuning_bowed_c2_to_c6", worst < 12.0, worst_cents=worst, per_material=" ".join(rows))


# ------------------------------------------------------------------------------------ partials

def partial_cents(sets, n, ratios, name):
    _, x = run(name, note(n, 0, 2.0), PLAIN + sets, seconds=2.0)
    y = seg(mono(x), 0.2, 1.9)
    return [cents(line_freq(y, hz(n) * r, 40.0), hz(n) * r) for r in ratios]


def check_partials():
    worst, rows = 0.0, []
    for m, (name, ratios, _) in MATERIALS.items():
        c = partial_cents(["Material=%d" % m, "Position=17"], 48, ratios[1:], "part_%d" % m)
        e = max(abs(v) for v in c)
        worst = max(worst, e)
        rows.append("%s:%.2f" % (name, e))
    report("partials_at_table_ratios", worst < 2.0, worst_cents=worst, per_material=" ".join(rows))

    # Glass: Inharm 0 puts 2.7565, 3.91, 5.4039 on 3, 4, 5; 100 % on h (m / h)^2.
    nat = np.array(MATERIALS[60][1][1:])
    har = np.array(MATERIALS[60][2][1:], float)
    c0 = partial_cents(["Inharm=0", "Position=17"], 48, har, "part_inh0")
    c1 = partial_cents(["Inharm=100", "Position=17"], 48, har * (nat / har) ** 2, "part_inh100")
    report("inharm_0_harmonic_100_twice_as_far", max(map(abs, c0 + c1)) < 2.0, inharm0_cents=c0, inharm100_cents=c1)

    # Material 70: halfway from Glass to Metal, the partials at the geometric mean of the two.
    mid = np.sqrt(np.array(MATERIALS[60][1][1:]) * np.array(MATERIALS[80][1][1:]))
    c = partial_cents(["Material=70", "Position=17"], 48, mid, "part_morph")
    report("material_morph_geometric_mean", max(map(abs, c)) < 2.0, cents=c)


# ------------------------------------------------------------------------------------ decay

def check_decay():
    got = []
    for d in (1000, 5000):
        _, x = run("decay_%d" % d, note(60, 0, 6.0), PLAIN + ["Decay=%d" % d, "Material=60", "Position=50"],
                   seconds=min(6.0, 0.4 + d / 1000.0))
        got.append(t60_of(mono(x), hz(60), 0.1, 0.1 + 0.25 * d / 1000.0) * 1000.0 / d)
    report("decay_is_t60_at_middle_c", all(abs(g - 1) < 0.05 for g in got), measured_over_set=got)

    # Glass partial 2 (2.7565) against partial 1: Damping 0 equal, 50 the law ratio^0.8.
    ratios = []
    for damp, want in ((0, 1.0), (50, 2.7565 ** 0.8)):
        _, x = run("damping_%d" % damp, note(60, 0, 3.0), PLAIN + ["Decay=2000", "Damping=%d" % damp], seconds=3.0)
        y = mono(x)
        a, b = t60_of(y, hz(60), 0.1, 1.0), t60_of(y, hz(60) * 2.7565, 0.1, 1.0)
        ratios.append((a / b, want))
    report("damping_law", all(abs(r / w - 1) < 0.1 for r, w in ratios), t60_ratio_vs_want=ratios)

    # Damper: released at 0.5 s.
    _, x = run("damper_100", note(60, 0, 0.5), PLAIN + ["Damper=100"], seconds=1.0)
    e = env_db(mono(x), 5.0)
    ref = np.median(e[60:95])
    below = np.where(e[100:] < ref - 60)[0]
    t_end = (below[0] * 5.0 / 1000.0) if len(below) else 9.0
    _, x0 = run("damper_0", note(60, 0, 0.5), PLAIN + ["Damper=0"], seconds=1.5)
    e0 = line_env_db(mono(x0), hz(60), 50.0)
    keep = float(np.mean(e0[24:28]) - np.mean(e0[6:9]))
    report("damper", t_end < 0.08 and keep > -3.0, damper100_minus60dB_after_s=t_end, damper0_level_after_1s_db=keep)


# ------------------------------------------------------------------------------------ exciters

def check_exciters():
    cs = []
    for h in (10, 50, 90):
        _, x = run("hard_%d" % h, note(60, 0, 1.0), PLAIN + ["Hardness=%d" % h, "Material=80"], seconds=0.4)
        cs.append(centroid(seg(mono(x), 0.0, 0.3)))
    vs = []
    for v in (40, 127):
        _, x = run("vel_%d" % v, note(60, 0, 1.0, v), PLAIN + ["Vel Sens=100", "Material=80"], seconds=0.4)
        y = seg(mono(x), 0.0, 0.3)
        vs.append((centroid(y), db(rms(y))))
    report("hardness_and_velocity_brighten", cs[0] < cs[1] < cs[2] and vs[0][0] < vs[1][0] and vs[0][1] < vs[1][1] - 6,
           centroid_hz_h10_50_90=cs, vel40_vs_127=vs)

    # Pressure: a loose grip bounces (more onsets), a heavy one chokes.
    # A hard mallet on skin (partials under 1.4 kHz at C4): above 4 kHz only the contacts sound.
    def onsets(x):
        e = env_db(sosfilt(butter(4, 4000, "hp", fs=SR, output="sos"), mono(x)), 1.0)
        on = np.where(e > e.max() - 30.0)[0]
        return int(1 + np.sum(np.diff(on) > 3)) if len(on) else 0
    short = ["Material=0", "Hardness=100"]
    _, xb = run("bounce", note(60, 0, 1.0), PLAIN + short + ["Pressure=0"], seconds=1.0)
    _, xc = run("clean", note(60, 0, 1.0), PLAIN + short + ["Pressure=50"], seconds=1.0)
    _, xl = run("ring", note(60, 0, 1.0), PLAIN + ["Pressure=50"], seconds=1.0)
    _, xk = run("choke", note(60, 0, 1.0), PLAIN + ["Pressure=100"], seconds=1.0)
    choke = db(rms(seg(mono(xk), 0.5, 0.9)) / rms(seg(mono(xl), 0.5, 0.9)))
    report("pressure_bounce_and_choke", onsets(xb) >= 3 and onsets(xc) == 1 and choke < -30,
           onsets_p0=onsets(xb), onsets_p50=onsets(xc), choke_p100_db=choke)

    # Bow and Blow sustain while held (the second half of the hold as loud as the first: a breath
    # through narrow partials swells and ebbs at random, so four notes, short decays, and halves,
    # not frames), and stop after release (Damper 60 %).
    for exc in ("Bow", "Blow"):
        _, x = run("sustain_" + exc, held(FOUR, 4.0), PLAIN + ["Exciter=" + exc, "Damper=60", "Decay=400"],
                   seconds=5.5)
        y = mono(x)
        halves = db(rms(seg(y, 2.5, 3.9)) / rms(seg(y, 1.0, 2.4)))
        after = db(rms(seg(y, 5.2, 5.5)) / rms(seg(y, 2.5, 3.9)))
        report("sustain_" + exc.lower(), abs(halves) < 2.0 and after < -40, second_half_vs_first_db=halves,
               after_release_db=after)

    # Pluck: the pitch starts sharp and settles within 60 ms.
    _, x = run("pluck", note(69, 0, 1.0), PLAIN + ["Exciter=Pluck", "Pressure=100"], seconds=0.6)
    d = dev_cents(x, 440.0, 0.0, 0.5, 0.3)
    early = float(np.median(d[int(0.004 * SR):int(0.012 * SR)]))
    late = float(np.median(d[int(0.1 * SR):int(0.4 * SR)]))
    report("pluck_snap_settles", early > 15 and abs(late) < 1.0, early_cents=early, after_100ms_cents=late)


# ------------------------------------------------------------------------------------ motion

def check_motion():
    # Beat: the note's partial swings at its beat rate.
    swing = []
    for b in (0, 100):
        _, x = run("beat_%d" % b, note(60, 0, 4.0), PLAIN + ["Beat=%d" % b, "Position=50"], seconds=4.0)
        e = line_env_db(mono(x), hz(60), 20.0)[50:190]
        t = np.arange(len(e))
        e = e - np.polyval(np.polyfit(t, e, 1), t)
        swing.append(float(e.max() - e.min()))
    report("beat_swings_partials", swing[0] < 0.5 and swing[1] > 6.0, swing_db_beat0_100=swing)

    wander = []
    for d in (0, 100):
        _, x = run("drift_%d" % d, note(69, 0, 4.0), PLAIN + ["Drift=%d" % d, "Position=50"], seconds=4.0)
        c = dev_cents(x, 440.0, 0.5, 3.8, 0.3)
        wander.append(float(np.percentile(c, 95) - np.percentile(c, 5)))
    report("drift_wanders", wander[0] < 0.5 and wander[1] > 4.0, cents_5_to_95pct_drift0_100=wander)

    _, x = run("sag", note(69, 0, 4.0), PLAIN + ["Sag=2", "Decay=1500", "Position=50"], seconds=3.0)
    c = dev_cents(x, 440.0, 0.0, 2.5, 0.6)
    early = float(np.median(c[int(0.02 * SR):int(0.05 * SR)]))
    late = float(np.median(c[int(2.0 * SR):int(2.4 * SR)]))
    report("sag_starts_off_and_settles", 150 < early < 205 and abs(late) < 5.0, early_cents=early, late_cents=late)

    _, x0 = run("width0", held([48, 55, 60, 64], 2.0), PLAIN + ["Width=0", "Beat=60", "Drift=40"], seconds=2.0)
    _, x1 = run("width100", held([48, 55, 60, 64], 2.0), PLAIN + ["Width=100", "Beat=60", "Drift=40"], seconds=2.0)
    y = seg(x1, 0.2, 1.9)
    corr = float(np.corrcoef(y[:, 0], y[:, 1])[0, 1])
    report("width", float(np.abs(x0[:, 0] - x0[:, 1]).max()) == 0.0 and corr < 0.9,
           width0_max_lr_diff=float(np.abs(x0[:, 0] - x0[:, 1]).max()), width100_corr=corr)


def check_tube():
    # Skin at Inharm 0 has every harmonic; the tube (closed at one end) keeps the odd ones.
    sets = PLAIN + ["Material=0", "Inharm=0", "Position=17", "Decay=3000"]
    _, a = run("tube_off", note(48, 0, 2.0), sets, seconds=2.0)
    _, b = run("tube_on", note(48, 0, 2.0), sets + ["Tube=100"], seconds=2.0)
    ya, yb = seg(mono(a), 0.3, 1.9), seg(mono(b), 0.3, 1.9)
    f0 = hz(48)
    off = line_db(ya, 3 * f0) - line_db(ya, 2 * f0)
    on = line_db(yb, 3 * f0) - line_db(yb, 2 * f0)
    tune = cents(line_freq(yb, f0), f0)
    report("tube_odd_harmonics_in_tune", on - off > 15.0 and abs(tune) < 2.0, h3_over_h2_db_off=off, h3_over_h2_db_on=on,
           tube_f0_cents=tune)


# ------------------------------------------------------------------------------------ lfo

def check_lfosync():
    for bpm in (120, 90):
        rate = bpm / 60.0 * 2
        ev = note(69, 0.0, 0.7) + note(69, 0.83, 1.6)
        _, x = run("sync_lfo_%d" % bpm, ev, PLAIN + ["Position=50", "LFO Sync=1", "LFO Div=1/8", "LFO Shape=Sine",
                                                     "LFO>Pitch=1"], seconds=1.7, bpm=bpm)
        rows = []
        for t0, t1 in ((0.05, 0.65), (0.88, 1.55)):
            amp, ph = fit_sine(dev_cents(x, 440.0, t0, t1, 0.5), rate, times(t0, t1) - (t0 - 0.05))
            rows.append((amp, ph))
        ok = all(abs(a / 100 - 1) < 0.04 and abs(p) < 12 for a, p in rows)
        report("lfo_sync_1_8_at_%d" % bpm, ok, hz=rate, depth_cents=[r[0] for r in rows],
               phase_at_note_deg=[r[1] for r in rows])


# ------------------------------------------------------------------------------------ voicing

def check_voicing():
    ev = note(60, 0, 2.0) + note(64, 1.0, 2.0)
    rise = {}
    for mode in ("Mono", "Legato"):
        _, x = run("voice_retrig_%s" % mode, ev, PLAIN + ["Decay=3000", "Mode=" + mode, "Position=50"], seconds=2.0)
        e = env_db(mono(x), 5.0)
        rise[mode] = float(e[200:230].max() - e[185:199].max())
    report("mono_strikes_legato_not", rise["Mono"] > 3.0 and rise["Legato"] < 1.0, mono_rise_db=rise["Mono"],
           legato_rise_db=rise["Legato"])

    ev = note(60, 0, 2.0) + note(64, 0.5, 1.0)
    for mode in ("Mono", "Legato"):
        _, x = run("voice_last_%s" % mode, ev, PLAIN + ["Mode=" + mode, "Position=50"], seconds=2.0)
        got = [steady_cents(x, n, a, b) for n, a, b in ((60, 0.2, 0.45), (64, 0.7, 0.95), (60, 1.3, 1.9))]
        report("last_note_priority_%s" % mode.lower(), max(abs(g) for g in got) < 2.0, cents_off=got)

    # Glide 200 ms: 95 % of a fifth in 200 ms (Legato, from A4 to E5).
    _, x = run("glide", note(69, 0, 1.5) + note(76, 0.5, 1.5), PLAIN + ["Mode=Legato", "Glide=200", "Position=50"],
               seconds=1.5)
    c = dev_cents(x, 440.0, 0.3, 1.4, 1.0)
    target = 700.0
    i95 = np.where(c[int(0.2 * SR):] > 0.95 * target)[0]
    t95 = i95[0] / SR if len(i95) else 9.0
    report("glide_95pct_in_its_time", abs(t95 - 0.2) < 0.02, t95_s=t95)


def check_pedal():
    for mode in ("Poly", "Mono"):
        ev = note(69, 0, 0.3) + ["0.1:cc:64:127", "1.0:cc:64:0"]
        sets = PLAIN + ["Mode=" + mode, "Damper=100"]
        _, x = run("pedal_%s" % mode, ev, sets, seconds=1.5)
        _, k = run("pedal_key_%s" % mode, note(69, 0, 1.5), sets, seconds=1.5)
        y, yk = mono(x), mono(k)
        heldl = db(rms(seg(y, 0.6, 0.9)) / rms(seg(yk, 0.6, 0.9)))
        after = db(rms(seg(y, 1.3, 1.5)) / rms(seg(yk, 1.3, 1.5)))
        report("sustain_pedal_%s" % mode.lower(), abs(heldl) < 0.1 and after < -60, held_vs_key_held_db=heldl,
               after_lift_vs_key_held_db=after)


def check_steal():
    order = [53, 48, 60, 55, 50, 59, 52, 57]
    vels = {55: 30}
    base = PLAIN + ["Vel Sens=100", "Position=50"]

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

    for mode, cut in (("Poly 2", False), ("Poly", True)):
        _, x = run("steal_repeat_" + mode, score(note(55, 1.0, 2.0)), base + ["Steal=Oldest", "Mode=" + mode], seconds=2.0)
        lv = present(x, [53])
        report("steal_repeat_" + mode.replace(" ", "").lower(), (lv[53] < -40.0) == cut, oldest_db=lv[53])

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
    def look(x):
        y = seg(mono(x), 1.0, 2.4)
        return db(rms(y)), centroid(y)
    ref = look(run("ctl_ref", note(60, 0, 2.5), BOWED + ["Pressure=75"], seconds=2.5)[1])
    rows = []
    for label, ev in (("wheel", ["0:cc:1:127"]), ("channel", ["0:cp:127"]), ("poly", ["0.001:pp:60:127"])):
        got = look(run("ctl_" + label, ev + note(60, 0, 2.5), BOWED + ["Pressure=25"], seconds=2.5)[1])
        rows.append((label, got[0] - ref[0], got[1] / ref[1] - 1))
    low = look(run("ctl_low", note(60, 0, 2.5), BOWED + ["Pressure=25"], seconds=2.5)[1])
    ok = all(abs(d) < 0.5 and abs(c) < 0.03 for _, d, c in rows) and abs(low[1] / ref[1] - 1) > 0.03 or \
        all(abs(d) < 0.5 and abs(c) < 0.03 for _, d, c in rows) and abs(low[0] - ref[0]) > 1.0
    report("wheel_and_pressure_add_to_pressure", ok, vs_pressure_75=[(r[0], round(r[1], 2), round(r[2], 3)) for r in rows],
           pressure_25_alone=(round(low[0] - ref[0], 2), round(low[1] / ref[1] - 1, 3)))


# ------------------------------------------------------------------------------------ recall

def params_meta():
    with open(os.path.join(ROOT, "plugins", "Glass", "build", "params.json")) as f:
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
# Bowed and breathing, steady: where a step in any gain shows at once.
SMOOTH = BOWED + ["Noise=20", "Width=60", "Cutoff=8000", "Decay=4000", "Damper=30"]
# Struck long, everything moving: Drift, Beat, the tube, the LFO on position and material.
BUSY = PLAIN + ["Noise=30", "Damping=0", "Material=70", "Drift=40", "Beat=50", "Width=70", "Tube=40", "Tube Tune=7",
                "Cutoff=9000", "Resonance=30", "LFO Rate=0.7", "LFO>Pos=40", "LFO>Matl=20"]
GROUPS = [("exciter", [1, 2, 3, 4]), ("body", [5, 6, 7, 8, 9, 10]), ("life", [11, 12, 13, 14, 15, 16]),
          ("filter_amp", [0, 17, 18, 19, 20, 21]), ("lfo", [22, 23, 24, 25, 26, 27, 28]), ("play", [29, 30, 31, 32])]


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
    picks = [n for n in names[1:] if n.split(" ")[0] in ("BOWED", "PAD", "BOWL", "BREATH", "GLASS")][:6] or names[:1]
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
    for name, sets in (("bow_tube_res", BOWED + ["Pressure=100", "Noise=100", "Tube=100", "Resonance=100", "Cutoff=800",
                                                 "Decay=30000", "Damping=0", "Hardness=100"]),
                       ("bow_bp", BOWED + ["Pressure=0", "Noise=100", "Tube=100", "Filter=BP", "Resonance=100",
                                           "Cutoff=2000", "Decay=30000", "Material=100", "Inharm=0"]),
                       # (a breath through 30 s partials swells and ebbs by 3 dB over seconds, at
                       # random: 4 s, the tube's longest ring, lets 5 s windows compare)
                       ("blow_tube", PLAIN + ["Exciter=Blow", "Pressure=100", "Noise=100", "Tube=100", "Decay=4000",
                                              "Resonance=100", "Cutoff=400", "Hardness=100"])):
        # (eight voices at full velocity with every gain at its top run into the safety clip at
        # 0 dB, as Strata's do: -12 dB judges that nothing grows, not the headroom)
        stats, x = run("bounded_" + name, held(EIGHT, 20.0, 127), sets + ["Output=-12"], seconds=20.0)
        grow = db(rms(seg(x, 15, 20).ravel()) / rms(seg(x, 5, 10).ravel()))
        report("bounded_" + name, stats["nonfinite"] == 0 and stats["peak_db"] < 0 and grow < 1.0,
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
# Init is levelled against the set's Init, not against the bank: on the set's shared phrase
# (tools/render/phrase.txt, the render harness's BS.1770 meter, as verify_all measures it) the
# instruments' Init median is -18.2 LUFS, and the set's peak rule is -1 dBFS.
SET_INIT_LUFS, SET_INIT_WINDOW_LU, SET_PEAK_DBFS = -18.2, 1.0, -1.0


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
    bank = rows[1:]
    med = float(np.median([r["loud"] for r in bank]))
    lo = min(bank, key=lambda r: r["loud"])
    hi = max(bank, key=lambda r: r["loud"])
    report("programs_loudness", lo["loud"] - med > -LOUDNESS_WINDOW_DB and hi["loud"] - med < LOUDNESS_WINDOW_DB,
           median_db=med, quietest="%+.1f %s" % (lo["loud"] - med, lo["name"]),
           loudest="%+.1f %s" % (hi["loud"] - med, hi["name"]), window_db=LOUDNESS_WINDOW_DB)
    p = subprocess.run([RENDER, LIB, "--program", "0", "--seconds", "10", "--phrase",
                        os.path.join(ROOT, "tools", "render", "phrase.txt")],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=True)
    init = json.loads(p.stdout.strip().splitlines()[-1])
    report("init_on_the_set_phrase", abs(init["lufs"] - SET_INIT_LUFS) <= SET_INIT_WINDOW_LU and
           init["peak_db"] <= SET_PEAK_DBFS + 0.005, init_lufs=init["lufs"], set_init_lufs=SET_INIT_LUFS,
           peak_dbfs=init["peak_db"])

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
MOTION = ("Drift", "Beat", "Sag", "LFO Sync", "LFO Rate", "LFO Div", "LFO Shape", "LFO>Pos", "LFO>Matl", "LFO>Pitch")


def check_dice():
    meta = params_meta()
    params = [p for p in meta["params"] if not is_viz(p)]
    ev = [e for n in FOUR for e in note(n, 0.3, 2.3)]
    least = {"All": 10, "Sound": 8, "Motion": 2, "Nudge": 3}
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


# Every costly path at once: the bow (sample by sample), the tube, Drift and Beat on every partial,
# the LFO moving material and position (every partial recomputed), the filter resonant.
WORST = ["Exciter=Bow", "Decay=30000", "Tube=60", "Drift=60", "Beat=60", "LFO>Matl=30", "LFO>Pos=40",
         "LFO>Pitch=0.2", "Material=70", "Noise=40", "Resonance=40", "Cutoff=5000"]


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
           settings="Bow, Tube, Drift, Beat, LFO on Material and Position, 8 notes")


CHECKS = {
    "tuning": check_tuning,
    "partials": check_partials,
    "decay": check_decay,
    "exciters": check_exciters,
    "motion": check_motion,
    "tube": check_tube,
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
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="glass_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    if not os.path.exists(LIB):
        print("Build the plugin first: python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Glass")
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
