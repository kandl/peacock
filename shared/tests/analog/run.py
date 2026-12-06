#!/usr/bin/env python3
# run.py - builds probe.cpp with the plugins' flags, runs it and prints the measurements of
# shared/peacock/analog.h as Markdown tables. Needs numpy and scipy (the repository's .venv).
#
# SPDX-License-Identifier: MIT
#
#   .venv/bin/python -I shared/tests/analog/run.py           # everything (about a minute)
#   .venv/bin/python -I shared/tests/analog/run.py cpu       # only the timings
#
# Exits non-zero if a check fails. The CPU figures read high while the computer is busy.

import glob
import os
import subprocess
import sys
import tempfile

import numpy as np
from scipy.signal import windows

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SR = 44100.0
FLAGS = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror"]
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)
    return ok


def build(out):
    exe = os.path.join(out, "probe")
    subprocess.run(["c++"] + FLAGS + ["-o", exe, os.path.join(HERE, "probe.cpp")], check=True)
    # The MPC's targets, with the SDK's zig if it is there.
    zig = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk", ".sdk-tools", "zigenv", "bin", "python")
    if os.path.exists(zig):
        for target, cpu in (("arm-linux-gnueabihf.2.31", "cortex_a17"), ("aarch64-linux-gnu.2.31", "cortex_a55")):
            r = subprocess.run([zig, "-m", "ziglang", "c++", "-target", target, "-mcpu=" + cpu] + FLAGS
                               + ["-c", "-o", os.path.join(out, target + ".o"), os.path.join(HERE, "probe.cpp")],
                               capture_output=True, text=True)
            print("- compiles for %s (%s): %s" % (target, cpu, "yes" if r.returncode == 0 else "NO\n" + r.stderr[-2000:]))
            check(r.returncode == 0, "cross-compile " + target)
    else:
        print("- arm32 / arm64 compile not checked: no zig at " + zig)
    return exe


def load(out, name):
    return np.fromfile(os.path.join(out, name), dtype=np.float32).astype(np.float64)


def spectrum(y):
    w = windows.kaiser(len(y), 20.0)
    mag = np.abs(np.fft.rfft(y * w))
    return np.fft.rfftfreq(len(y), 1.0 / SR), 20.0 * np.log10(mag + 1e-30)


def worst_alias(y, f0, lo=20.0, hi=16000.0, tol=8.0):
    """Worst component in lo..hi that is not a harmonic of f0, in dB under the strongest harmonic."""
    f, db = spectrum(y)
    k = np.round(f / f0)
    harmonic = (np.abs(f - k * f0) < tol) & (k >= 1)
    ref = db[harmonic].max()
    band = (f >= lo) & (f <= hi) & ~harmonic
    i = np.argmax(np.where(band, db, -np.inf))
    return db[i] - ref, f[i]


def oscillators(out):
    print("\n### Aliasing: worst alias in 20 Hz..16 kHz, dB under the fundamental\n")
    print("| Wave | 220 Hz | 1 kHz | 2.5 kHz | 4.5 kHz | uncorrected at 1 kHz | at 4.5 kHz |")
    print("|---|---|---|---|---|---|---|")
    for wave in ("saw", "square", "pulse25", "tri"):
        row = []
        for hz in (220, 1000, 2500, 4500):
            a, _ = worst_alias(load(out, "alias_%s_%d.f32" % (wave, hz)), hz)
            row.append(a)
        naive = [worst_alias(load(out, "naive_%s_%d.f32" % (wave, hz)), hz)[0] for hz in (1000, 4500)]
        print("| %s | %s | %.1f | %.1f |" % (wave, " | ".join("%.1f" % v for v in row), naive[0], naive[1]))
        if wave in ("saw", "square"):
            check(row[1] <= -55.0, "%s alias at 1 kHz %.1f dB" % (wave, row[1]))
            check(row[3] <= -40.0, "%s alias at 4.5 kHz %.1f dB" % (wave, row[3]))

    print("\n### Hard sync: synced saw, ratio 1..8 in steps of 0.25 (29 ratios), worst alias in dB\n")
    print("| Master | corrected: worst | median | uncorrected: worst | median |")
    print("|---|---|---|---|---|")
    for master in (220, 880):
        cor, raw = [], []
        for r in range(29):
            ratio = 1.0 + 0.25 * r
            cor.append(worst_alias(load(out, "sync_%d_%.2f.f32" % (master, ratio)), master)[0])
            raw.append(worst_alias(load(out, "syncnaive_%d_%.2f.f32" % (master, ratio)), master)[0])
        print("| %d Hz | %.1f | %.1f | %.1f | %.1f |" % (master, max(cor), np.median(cor), max(raw), np.median(raw)))
        check(max(cor) < max(raw) - 15.0, "sync correction gains under 15 dB at %d Hz" % master)


def crossing(f, db, target, rising):
    """First frequency above 10 Hz where the response crosses target dB (log-interpolated)."""
    start = np.searchsorted(f, 10.0)
    for i in range(start, len(f) - 1):
        a, b = db[i], db[i + 1]
        if (not rising and a >= target > b) or (rising and a <= target < b):
            t = (target - a) / (b - a)
            return float(np.exp(np.log(f[i]) + t * (np.log(f[i + 1]) - np.log(f[i]))))
    return float("nan")


def filters(out):
    # Each model's level at its cutoff with no resonance: four poles at -3 dB each, two poles
    # at Q 0.5 (Svf, Scream: -6 dB), one pole (-3 dB).
    targets = {"ladder24": (-12.04, False), "ladder12": (-6.02, False), "svflp": (-6.02, False),
               "scream": (-6.02, False), "hpf": (-3.01, True)}
    cutoffs = (50, 100, 200, 500, 1000, 2000, 5000, 8000, 12000)
    print("\n### Cutoff accuracy at resonance 0: measured / set - 1, in %\n")
    print("| Filter | " + " | ".join("%g" % c for c in cutoffs) + " |")
    print("|---|" + "---|" * len(cutoffs))
    for name, (target, rising) in targets.items():
        row = []
        for fc in cutoffs:
            ir = load(out, "ir_%s_%d.f32" % (name, fc))
            H = np.fft.rfft(ir)
            f = np.fft.rfftfreq(len(ir), 1.0 / SR)
            fm = crossing(f, 20.0 * np.log10(np.abs(H) + 1e-30), target, rising)
            row.append(100.0 * (fm / fc - 1.0))
        print("| %s | %s |" % (name, " | ".join("%+.2f" % v for v in row)))
        check(max(abs(v) for v in row) < 5.0, "%s cutoff off by more than 5 %%" % name)

    print("\n### Ladder self-oscillation at resonance 1, no input\n")
    print("| Cutoff | drive 0: cents | level dBFS | THD dB | rise ms | drive 0.5: cents | drive 1: cents | level dBFS |")
    print("|---|---|---|---|---|---|---|---|")
    worst = 0.0
    for note in range(24, 97, 12):
        fc = 440.0 * 2 ** ((note - 69) / 12.0)
        cells = []
        for drive in (0.0, 0.5, 1.0):
            y = load(out, "selfosc_%d_%.1f.f32" % (note, drive))
            tail = y[-int(2 * SR):]
            tail = tail - tail.mean()
            zc = np.where((tail[:-1] < 0) & (tail[1:] >= 0))[0]
            xs = zc + (-tail[zc]) / (tail[zc + 1] - tail[zc])
            hz = SR * (len(xs) - 1) / (xs[-1] - xs[0]) if len(xs) > 2 else float("nan")
            cents = 1200.0 * np.log2(hz / fc)
            rms = np.sqrt(np.mean(tail ** 2))
            f, db = spectrum(tail)
            fund = db[np.abs(f - hz) < 5].max()
            harm = [db[np.abs(f - k * hz) < 5].max() for k in range(2, 8) if k * hz < SR / 2 - 10]
            thd = 10 * np.log10(np.sum(10 ** (np.array(harm) / 10)) + 1e-30) - fund if harm else float("nan")
            env = np.sqrt(np.convolve(y ** 2, np.ones(441) / 441, mode="same"))
            rise = 1000.0 * np.argmax(env >= 0.5 * rms) / SR
            if drive == 0.0:
                cells += ["%+.1f" % cents, "%.1f" % (20 * np.log10(rms + 1e-30)), "%.0f" % thd, "%.0f" % rise]
            elif drive == 0.5:
                cells += ["%+.1f" % cents]
            else:
                cells += ["%+.1f" % cents, "%.1f" % (20 * np.log10(rms + 1e-30))]
            if note <= 84:
                worst = max(worst, abs(cents))
            check(np.isfinite(cents), "no self-oscillation at note %d drive %.1f" % (note, drive))
        print("| %.1f Hz | %s |" % (fc, " | ".join(cells)))
    check(worst < 10.0, "self-oscillation pitch off by %.1f cents" % worst)


def from_results(out):
    lines = open(os.path.join(out, "results.txt")).read().splitlines()
    print("\n### Levels: passband gain of a 100 Hz sine (cutoff 2 kHz); a 110 Hz saw at 0.5 (cutoff 1 kHz)\n")
    print("| Filter | 100 Hz gain dB | saw RMS dBFS | saw peak dBFS |")
    print("|---|---|---|---|")
    for l in lines:
        if l.startswith("level "):
            print("| " + l[6:].replace("|", " | ") + " |")
    print("\n### Stability: 60 s of noise + full-scale square, every parameter re-rolled each 32 samples, cutoff FM up to 3 octaves\n")
    print("| Filter | finite | peak | worst 1 s DC | last 1 s DC |")
    print("|---|---|---|---|---|")
    for l in lines:
        if l.startswith("stability "):
            parts = l[10:].split("|")
            print("| " + " | ".join(parts) + " |")
            check(parts[1] == "yes" and float(parts[2]) < 20.0 and float(parts[4]) < 0.1, "stability " + parts[0])
    print("\n### Lanes: f8 against 8 scalar runs, max abs difference over 1 s\n")
    print("| Piece | difference |")
    print("|---|---|")
    for l in lines:
        if l.startswith("lanes "):
            name, v = l[6:].split("|")
            print("| %s | %s |" % (name, v))
            check(float(v) <= 1e-6, "lanes differ in " + name)


def cpu(exe, out):
    subprocess.run([exe, out, "cpu"], check=True)
    print("\n### CPU on this computer, ns per output sample (best of 7 runs)\n")
    print("| Case | ns / sample | % of real time at 44.1 kHz |")
    print("|---|---|---|")
    for l in open(os.path.join(out, "cpu.txt")).read().splitlines():
        if l.startswith("cpu "):
            name, ns = l[4:].split("|")
            print("| %s | %s | %.3f %% |" % (name, ns, float(ns) * SR * 1e-7))
    print("\n| Piece alone | lanes | ns / sample |")
    print("|---|---|---|")
    for l in open(os.path.join(out, "cpu.txt")).read().splitlines():
        if l.startswith("cost "):
            lanes, name, ns = l[5:].split("|")
            print("| %s | %s | %s |" % (name, lanes, ns))


def main():
    only_cpu = len(sys.argv) > 1 and sys.argv[1] == "cpu"
    with tempfile.TemporaryDirectory() as out:
        exe = build(out)
        if not only_cpu:
            subprocess.run([exe, out], check=True)
            oscillators(out)
            filters(out)
            from_results(out)
        cpu(exe, out)
    if failures:
        print("\nFAILED:\n- " + "\n- ".join(failures))
        sys.exit(1)
    print("\nAll checks pass.")


if __name__ == "__main__":
    main()
