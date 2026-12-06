#!/usr/bin/env python3
"""Plume's checks in one run against the native build: the three harnesses, then Drift.

    .venv/bin/python -I plugins/Plume/tests/check.py [--only name,name] [--keep DIR]

Build Plume first (vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Plume). Each check prints
one line: name, PASS/FAIL, the numbers (the harnesses print their own lines above theirs). Exit
code 1 if any check fails.

  bank        tests/bank_check.py: Init, recall, every program, loudness, block sizes, CPU, Dice in
              every mode (Drift is in Motion; a program change keeps Drift).
  play        tests/play_check.py: the sample region, the loop, voice stealing.
  browser     tests/browser_check.py: the sample browser and its saved state.
  drift       tests/drift_check.cpp renders grains that never overlap (60 ms, 8 a second), so each
              grain's pitch and level can be read on its own, and checks the rest:
                - Drift 0 is exactly in tune and in place;
                - at 25, 50 and 100 % a voice's pitch wanders 2.5, 5 and 10 ct RMS (the set's
                  Drift: 25 ct peak at 100 %), in proportion;
                - at 100 % its grains' place wanders about 60 ms RMS of source, 150 ms at most
                  (a sine whose level rises along the file: a grain's level says where it was read);
                - two voices wander on their own paths, in pitch and in place (correlation under 0.5);
                - Drift jumping under a held chord does not click; program changes keep Drift;
                - a 1.0.0 state loads with every value as it was and Drift at 0, and plays what
                  1.0.0 plays, sample for sample.
  v100        Plume at Drift 0 is Plume 1.0.0 (commit 7c6e7f2, plugins/Plume and shared/ taken with
              git archive into build/v1.0.0 and built there): every program, a 4-note chord at block
              128 and 8 notes at full velocity at block 512, the same sample for sample. A positive
              control: Drift 1 % changes the render.
  drift_100   Every program at Drift 100 %: finite, under 0 dBFS, sounding, within the CPU budget.
  cpu         Init with the 4-note chord tools/verify_all.py plays, at Drift 0 and 100 %, within
              0.30 % (the lowest of three renders on a busy computer).
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

import numpy as np
from scipy.io import wavfile
from scipy.signal import butter, hilbert, sosfiltfilt

HERE = os.path.dirname(os.path.abspath(__file__))
PLUME = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(PLUME))
FRAMEWORK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk", "framework")
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(PLUME, "build", "native", "plume" + (".dylib" if sys.platform == "darwin" else ".so"))
V100_COMMIT = "7c6e7f2"
V100_DIR = os.path.join(PLUME, "build", "v1.0.0")
SR = 44100
CHORD = ["--notes", "48,55,60,64"]
CPU_TYPICAL, CPU_WORST = 0.30, 0.60

OUT_DIR = ""
KEEP = False
results = []


def report(name, ok, **numbers):
    results.append((name, ok, numbers))
    fmt = ", ".join("%s=%s" % (k, ("%.4g" % v) if isinstance(v, float) else v) for k, v in numbers.items())
    print("%-34s %s  %s" % (name, "PASS" if ok else "FAIL", fmt), flush=True)


# ---- the harnesses ------------------------------------------------------------------------------

def harness(script):
    p = subprocess.run([sys.executable, "-I", os.path.join(HERE, script), LIB], stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True)
    print(p.stdout, end="", flush=True)
    m = re.search(r"(\d+) passed, (\d+) failed", p.stdout)
    passed, failed = (int(m.group(1)), int(m.group(2))) if m else (0, -1)
    return p.returncode == 0 and failed == 0, passed, failed


def check_bank():
    ok, passed, failed = harness("bank_check.py")
    report("bank_check", ok, passed=passed, failed=failed)


def check_play():
    ok, passed, failed = harness("play_check.py")
    report("play_check", ok, passed=passed, failed=failed)


def check_browser():
    ok, passed, failed = harness("browser_check.py")
    report("browser_check", ok, passed=passed, failed=failed)


# ---- 1.0.0 --------------------------------------------------------------------------------------

def v100_lib():
    """Plume as 1.0.0 shipped it: plugins/Plume and shared/ at V100_COMMIT, taken with git archive
    (the working tree and the index are not touched) into build/v1.0.0 and built natively once."""
    lib = os.path.join(V100_DIR, "plugins", "Plume", "build", "native", os.path.basename(LIB))
    if not os.path.isfile(lib):
        shutil.rmtree(V100_DIR, ignore_errors=True)
        os.makedirs(V100_DIR)
        tar = subprocess.run(["git", "-C", ROOT, "archive", V100_COMMIT, "plugins/Plume", "shared"],
                             stdout=subprocess.PIPE, check=True).stdout
        subprocess.run(["tar", "-x", "-C", V100_DIR], input=tar, check=True)
        subprocess.run([sys.executable, os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk", "tools", "build.py"),
                        os.path.join(V100_DIR, "plugins", "Plume"), "--target", "native", "--no-ui", "--no-validate"],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=True)
    return lib


def render_with(lib, name, args):
    """tools/render on a given build: (stereo samples exactly as written, the harness's figures)."""
    path = os.path.join(OUT_DIR, name + ".wav")
    p = subprocess.run([RENDER, lib, "--out", path] + list(args), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("render failed: %s" % p.stderr)
    x = wavfile.read(path)[1]
    if not KEEP:
        os.remove(path)
    return x, json.loads(p.stdout.strip().splitlines()[-1])


def programs_of(lib):
    with open(os.path.join(os.path.dirname(os.path.dirname(lib)), "params.json")) as f:
        return json.load(f)["programs"]


def check_v100():
    old = v100_lib()
    old_programs, names = programs_of(old), programs_of(LIB)
    plays = {"chord_block128": CHORD + ["--seconds", "4", "--note-len", "2.5", "--block", "128"],
             "8notes_vel127_block512": ["--notes", "36,43,48,55,60,64,67,72", "--velocity", "127", "--seconds", "3",
                                        "--note-len", "2", "--block", "512"]}
    worst, differ, compared = 0.0, [], 0
    for i in range(len(old_programs)):
        for label, args in plays.items():
            a = render_with(old, "v100_old_%d_%s" % (i, label), ["--program", str(i)] + args)[0]
            b = render_with(LIB, "v100_new_%d_%s" % (i, label), ["--program", str(i)] + args)[0]
            d = float(np.abs(a.astype(np.float64) - b).max()) if a.shape == b.shape else float("inf")
            worst, compared = max(worst, d), compared + 1
            if d != 0.0:
                differ.append("%s/%s" % (old_programs[i], label))
    # One program has a new name since 1.0.0 (75, BASS Metal Tread); its sound is the same.
    same_names = len(old_programs) == len(names) and all(
        a == b or i == 75 for i, (a, b) in enumerate(zip(old_programs, names)))
    report("v100_programs_bit_identical", not differ and same_names, programs=len(old_programs),
           renders_compared=compared, max_abs_difference=worst, same_names=same_names,
           differ=";".join(differ[:4]) or "-")
    # Positive control: the comparison sees Drift at 1 %.
    args = ["--program", "1"] + plays["chord_block128"]
    a = render_with(old, "v100_control_old", args)[0]
    b = render_with(LIB, "v100_control_new", args + ["--set", "Drift=1"])[0]
    d = float(np.abs(a.astype(np.float64) - b).max())
    report("v100_control_drift_1_differs", d > 0.0, max_abs_difference=d)


# ---- Drift --------------------------------------------------------------------------------------

def load_f32(path):
    return np.fromfile(path, dtype=np.float32).reshape(-1, 2).astype(np.float64).sum(axis=1)


def grains(x, f, skip=1.0):
    """The grains around f Hz (band-pass +-1.5 semitones, so another voice a fifth away is out):
    per grain its middle (s), its pitch against f (cents, the instantaneous frequency weighted by
    the level squared) and its peak level. Grains are where the level is over 30 % of its top."""
    sos = butter(4, [f * 2 ** (-1.5 / 12), f * 2 ** (1.5 / 12)], "bandpass", fs=SR, output="sos")
    a = hilbert(sosfiltfilt(sos, x))
    env = np.abs(a)
    fi = np.diff(np.unwrap(np.angle(a))) * SR / (2 * np.pi)
    on = env[:-1] > 0.3 * np.percentile(env, 99.5)
    edges = np.flatnonzero(np.diff(on.astype(np.int8))) + 1
    starts, ends = (edges[::2], edges[1::2]) if not on[0] else (np.r_[0, edges[1::2]], edges[::2])
    out = []
    for s, e in zip(starts, ends):
        if e - s < 0.02 * SR or s < skip * SR:
            continue
        w = env[s:e] ** 2
        hz = float((fi[s:e] * w).sum() / w.sum())
        out.append(((s + e) / 2 / SR, 1200 * np.log2(hz / f), float(env[s:e].max())))
    return np.array(out)


def on_grid(g, col):
    t = np.arange(1.5, 29.0, 0.05)
    return np.interp(t, g[:, 0], g[:, col])


def check_drift():
    old = v100_lib()
    exe = os.path.join(OUT_DIR, "drift_check")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-I" + FRAMEWORK,
                    os.path.join(HERE, "drift_check.cpp"), "-o", exe], check=True)
    work = os.path.join(OUT_DIR, "drift")
    os.makedirs(work, exist_ok=True)
    env = dict(os.environ, MPC_PLUGIN_FOLDER=PLUME)   # the factory sources in Content/
    p = subprocess.run([exe, LIB, old, work], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(p.stdout, end="", flush=True)
    m = re.search(r"(\d+) passed, (\d+) failed", p.stdout)
    passed, failed = (int(m.group(1)), int(m.group(2))) if m else (0, -1)
    report("drift_harness", p.returncode == 0 and failed == 0, passed=passed, failed=failed)
    if not os.path.isfile(os.path.join(work, "place_two.f32")):
        report("drift_renders", False, missing=work)
        return

    a440, g4 = 440.0, 440.0 * 2 ** (7 / 12)
    pitch = {k: grains(load_f32(os.path.join(work, "pitch_%d.f32" % k)), a440) for k in (0, 25, 50, 100)}
    rms = {k: float(np.sqrt((g[:, 1] ** 2).mean())) for k, g in pitch.items()}
    peak = {k: float(np.abs(g[:, 1]).max()) for k, g in pitch.items()}
    place0 = grains(load_f32(os.path.join(work, "place_0.f32")), a440)
    level0 = float(np.median(place0[:, 2]))
    # ramp.wav's level is 0.1 + 0.2 t: at the middle (2 s, 0.5) one level step of 1 % is 25 ms.
    ms0 = (place0[:, 2] / level0 - 1) * 2500
    report("drift_0_in_tune_and_in_place", peak[0] < 0.2 and np.abs(ms0).max() < 1.0, peak_ct=peak[0],
           place_spread_ms=float(np.abs(ms0).max()), grains=len(pitch[0]))
    report("drift_cents_rms", 7.0 < rms[100] < 13.0 and peak[100] < 26.0 and abs(rms[50] / rms[100] - 0.5) < 0.05
           and abs(rms[25] / rms[100] - 0.25) < 0.05, rms_ct_25=rms[25], rms_ct_50=rms[50], rms_ct_100=rms[100],
           peak_ct_100=peak[100], grains=len(pitch[100]))
    place = grains(load_f32(os.path.join(work, "place_100.f32")), a440)
    ms = (place[:, 2] / level0 - 1) * 2500
    place_rms, place_peak = float(np.sqrt((ms ** 2).mean())), float(np.abs(ms).max())
    report("drift_place_wanders", 30.0 < place_rms < 100.0 and place_peak < 160.0, rms_ms=place_rms,
           peak_ms=place_peak, grains=len(place))
    two = load_f32(os.path.join(work, "pitch_two.f32"))
    c1, c2 = on_grid(grains(two, a440), 1), on_grid(grains(two, g4), 1)
    r_pitch = float(np.corrcoef(c1, c2)[0, 1])
    two = load_f32(os.path.join(work, "place_two.f32"))
    l1, l2 = on_grid(grains(two, a440), 2), on_grid(grains(two, g4), 2)
    m1, m2 = (l1 / np.median(l1) - 1) * 2500, (l2 / np.median(l2) - 1) * 2500
    r_place = float(np.corrcoef(m1, m2)[0, 1])
    report("drift_voices_on_their_own", abs(r_pitch) < 0.5 and abs(r_place) < 0.5 and min(c1.std(), c2.std()) > 5.0
           and min(m1.std(), m2.std()) > 25.0, pitch_correlation=r_pitch, place_correlation=r_place,
           pitch_std_ct="%.1f %.1f" % (c1.std(), c2.std()), place_std_ms="%.0f %.0f" % (m1.std(), m2.std()))


def check_drift_100():
    names = programs_of(LIB)
    failed, loudest, worst_cpu, worst_name = [], -200.0, 0.0, ""
    for i, name in enumerate(names):
        args = ["--program", str(i), "--seconds", "4", "--note-len", "2.5", "--set", "Drift=100"] + CHORD
        x, st = render_with(LIB, "drift100_%d" % i, args)
        for _ in range(2):   # one figure is noisy on a busy computer: over budget, keep the lowest of three
            if st["cpu_pct"] <= CPU_WORST:
                break
            again = render_with(LIB, "drift100_%d" % i, args)[1]
            if again["cpu_pct"] < st["cpu_pct"]:
                st = again
        y = x.astype(np.float64)
        pk = 20 * np.log10(max(np.abs(y).max(), 1e-12))
        rms = 10 * np.log10(np.mean(y ** 2) + 1e-30)
        loudest = max(loudest, pk)
        if not np.all(np.isfinite(y)) or pk >= 0.0 or rms < -60.0:
            failed.append(name)
        if st["cpu_pct"] > worst_cpu:
            worst_cpu, worst_name = st["cpu_pct"], name
    report("drift_100_every_program", not failed and worst_cpu <= CPU_WORST, programs=len(names),
           loudest_peak_db=loudest, worst_cpu_pct=worst_cpu, costliest=worst_name, failed=";".join(failed[:4]) or "-")


def check_cpu():
    for drift in (0, 100):
        best = min(render_with(LIB, "cpu_init_%d" % drift, ["--program", "0", "--seconds", "8", "--note-len", "5",
                                                             "--set", "Drift=%d" % drift] + CHORD)[1]["cpu_pct"]
                   for _ in range(3))
        report("cpu_init_drift_%d" % drift, best <= CPU_TYPICAL, cpu_pct=best, budget=CPU_TYPICAL)


CHECKS = {
    "bank": check_bank,
    "play": check_play,
    "browser": check_browser,
    "drift": check_drift,
    "v100": check_v100,
    "drift_100": check_drift_100,
    "cpu": check_cpu,
}


def main():
    global OUT_DIR, KEEP
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--keep", default="")
    a = ap.parse_args()
    if not os.path.isfile(LIB):
        sys.exit("no native build at %s: run tools/build.py on plugins/Plume first" % LIB)
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="plume_check_")
    KEEP = bool(a.keep)
    os.makedirs(OUT_DIR, exist_ok=True)
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Renders in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
