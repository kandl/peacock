#!/usr/bin/env python3
"""Orbit sound checks: renders scenarios through tools/render/render and tests/score.cpp and
measures them.

Run from anywhere with the workspace venv, after building the plugin:
    .venv/bin/python -I plugins/Orbit/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

The checks, and what each one is really asking:

  algorithms  Does every algorithm route as its graph in docs/DESIGN.md says? Carriers are the
              operators that sound alone. An edge X->Y is a spectral line: with Y in Ring mode
              (so Y only sounds if what reaches it sounds), X and the path from Y to a carrier Z
              switched on, the line at f(Z) + f(path) + f(X) must appear, 20 dB over the same
              render without X; without the edge it must not move.
  ratios      Every Ratio and a spread of Fine values land on note x ratio x 2^(fine/1200).
  modes       FM, Ring and Fold with nothing routed in are the plain wave, sample for sample,
              for every wave; with input they differ (FM sidebands, Ring loses the carrier, Fold
              adds harmonics); Ring with its modulator turned down is silent.
  envelopes   Attack, Decay and Release arrive in their stated times; Sustain holds its level.
  velkey      Vel Sens and Key Scale give the levels their formulas promise.
  matrix      Every source moves Pitch with the right sign and scale; every destination does
              what the same amount on its own knob does (or, for Pan, Amp and the LFO rates,
              what its scaling says).
  noise       Noise into Pitch and into Cutoff is audio rate: the noise sidebands have no notch
              at the 2756 Hz control rate, where a 16-sample hold would put one.
  lfosync     LFO 1 synced restarts with the note and turns at the division; LFO 2 synced is
              locked to the song position, at two tempos.
  voicing     Mono retriggers, Legato does not, Glide is constant time, Poly does not glide an
              unstolen voice.
  pedal       Sustain pedal holds released notes until it lifts, Poly and Mono.
  bend        Pitch bend reaches +-Bend semitones.
  controllers Mod wheel; channel pressure moves every voice, poly pressure only its note, the
              most recent of the two wins.
  recall      Every program, dumped from the plugin, set again value by value on a fresh
              instance, gives the same parameters and the same render, sample for sample; the
              bank loads without a bad label in the log.
  program_0   Program 0 is Init and is the parameter defaults, as params.json and a fresh
              instance give them.
  keeps       A program change keeps Steal, Dice Mode and Drift: a program is the sound only.
  names       128 programs, unique names of at most 24 characters, "TAG Name", the tags in 5 to 9
              contiguous blocks.
  distinct    Every pair of programs differs in at least two parameters.
  clicks      No knob, algorithm, wave, mode, filter type or program change clicks.
  alias       Tine Keys (the default program before Init) keeps its carriers' alias floor low
              across the keyboard.
  bounded     Resonance 100 % with a loud chord: finite, bounded, no DC. A filter ringing down
              to silence reaches zero without samples in the denormal range.
  browse      Every program in order while a 6-note chord is held and struck again after each
              change (tools/rtcheck's drive), at blocks 32, 128 and 512: no NaN or infinity.
              1.0.0 went NaN for good from PERC FM Kick on: LP 24 came back on a second filter
              section left stale through PERC Static Kit's LP 12.
  seeds       The filter coefficients refined from the last sample stay finite where 1.0.0 let
              them go stale: LP 24 after a cutoff sweep under LP 12 on a sounding note, and a note
              whose first chunk is 1 to 8 samples long after the cutoff moved in silence.
  programs    Every program at block 128 with a 4-note chord and with 8 notes at full velocity:
              finite, under 0 dBFS, not silent, no DC; Init and the nine programs of the old bank
              at blocks 32 and 512 too. The bank's loudness spread, each program within 9 dB of
              the median.
  cpu         Init and Tine Keys with an 8-note chord within 0.3 %; the costliest program within
              0.6 %; the worst settings found in a search within 0.6 %.
  dice        Dice in each mode, 8 rolls: only the mode's group moves, the never-rolled
              parameters stay, the button springs back, every roll sounds, finite, under 0 dBFS,
              distinct and within 10 dB of Init's loudness; Nudge moves a knob 0.25 at most.
  drift       Drift 0 is exactly in tune; at 25, 50 and 100 % one operator wanders 2.5, 5 and
              10 ct RMS (the set's Drift: 25 ct peak at 100 %), in proportion; two voices, and two
              operators of one voice, wander on their own paths (correlation under 0.5); every
              program at Drift 100 stays finite and under 0 dBFS.
  v100        Orbit at Drift 0 is Orbit 1.0.0 (commit 7c6e7f2, built from git into
              build/v1.0.0): every program, a 4-note chord at block 128 and 8 notes at full
              velocity at block 512, the same sample for sample. A positive control: Drift 1 %
              changes the render.
  v100_state  A state saved by 1.0.0 (Init, a played program, every parameter moved, the last
              program) loads into this build with every 1.0.0 value as it was and Drift at 0, and
              both builds then play it the same, sample for sample.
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
from scipy.signal import butter, hilbert, lfilter, sosfilt

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Orbit", "build", "native",
                   "orbit.dylib" if sys.platform == "darwin" else "orbit.so")
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk", "framework")
SR = 44100

OUT_DIR = None
KEEP = False
SCORE = None
results = []

# Renders made once per program (hundreds of them) are deleted once read, unless --keep.
BULK = ("recall_", "prog", "cpu_prog")


def read_wav(path, name):
    sr, x = wavfile.read(path)
    assert sr == SR
    if not KEEP and name.startswith(BULK):
        os.remove(path)
    return x.astype(np.float64)


# --------------------------------------------------------------------------- harness


def build_score():
    global SCORE
    SCORE = os.path.join(OUT_DIR, "score")
    cmd = ["clang++", "-std=c++17", "-O2", "-I" + SDK, os.path.join(HERE, "score.cpp"), "-o", SCORE]
    subprocess.run(cmd, check=True)


def _sets(sets):
    out = []
    for s in sets:
        out += ["--set", s]
    return out


def render(name, *args, sets=(), seconds=3.0, block=128, notes="57", note_len=None, velocity=100):
    """tools/render with held notes; returns (stats, stereo float64 [n, 2])."""
    path = os.path.join(OUT_DIR, name + ".wav")
    cmd = [RENDER, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path,
           "--notes", str(notes), "--velocity", str(velocity)]
    cmd += ["--note-len", str(seconds if note_len is None else note_len)]
    cmd += _sets(sets) + list(args)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("render failed: %s\n%s" % (" ".join(cmd), p.stderr))
    stats = json.loads(p.stdout.strip().splitlines()[-1])
    return stats, read_wav(path, name)


def score(name, events, sets=(), seconds=3.0, block=128, program=None, bpm=None, stopped=False,
          traces=(), dump_end=False):
    """tests/score.cpp with timed events; returns (stats, stereo, trace rows {name: array}). With
    dump_end, stats["params"] holds every parameter as the render left it."""
    path = os.path.join(OUT_DIR, name + ".wav")
    cmd = [SCORE, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path]
    if dump_end:
        cmd.append("--dump-end")
    if program is not None:
        cmd += ["--program", str(program)]
    if bpm is not None:
        cmd += ["--bpm", str(bpm)]
    if stopped:
        cmd += ["--stopped"]
    cmd += _sets(sets)
    for t in traces:
        cmd += ["--trace", t]
    cmd += list(events)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("score failed: %s\n%s" % (" ".join(cmd), p.stderr))
    lines = p.stdout.strip().splitlines()
    stats = json.loads(lines[-1])
    if dump_end:
        stats["params"] = json.loads(lines[-2])
    x = read_wav(path, name)
    trace = {}
    if traces:
        lines = [l for l in p.stderr.strip().splitlines() if l and not l.startswith("score:")]
        head = lines[0].split(",")
        rows = np.array([[float(v) for v in l.split(",")] for l in lines[1:]])
        trace = {h: rows[:, i] for i, h in enumerate(head)}
    return stats, x, trace


def db(x):
    return 20.0 * np.log10(max(float(x), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


def report(name, ok, **numbers):
    results.append((name, ok, numbers))
    fmt = ", ".join("%s=%s" % (k, ("%.4g" % v) if isinstance(v, float) else v) for k, v in numbers.items())
    print("%-34s %s  %s" % (name, "PASS" if ok else "FAIL", fmt), flush=True)


def mono(x):
    return x[:, 0] + x[:, 1]


def seg(x, t0, t1):
    return x[int(t0 * SR):int(t1 * SR)]


def spectrum(y, pad=4):
    n = len(y)
    w = y * np.hanning(n)
    nfft = 1 << int(np.ceil(np.log2(n * pad)))
    sp = np.abs(np.fft.rfft(w, nfft)) / (n / 4.0)       # a full-scale sine reads about 1
    return np.fft.rfftfreq(nfft, 1.0 / SR), sp


def line_db(fr, sp, f, half=2.0):
    m = (fr > f - half) & (fr < f + half)
    return db(sp[m].max()) if m.any() else -240.0


def peak_freq(y, lo=20.0, hi=20000.0):
    """Frequency of the strongest spectral peak, parabolic interpolation on a padded FFT."""
    fr, sp = spectrum(y, pad=8)
    m = (fr >= lo) & (fr <= hi)
    idx = np.nonzero(m)[0]
    i = idx[int(np.argmax(sp[m]))]
    a, b, c = np.log(sp[i - 1] + 1e-30), np.log(sp[i] + 1e-30), np.log(sp[i + 1] + 1e-30)
    p = 0.5 * (a - c) / (a - 2 * b + c) if (a - 2 * b + c) != 0 else 0.0
    return float(fr[i] + p * (fr[1] - fr[0]))


def inst_freq(y, smooth_ms=4.0):
    """Instantaneous frequency of a single sine (Hilbert), smoothed; one value per sample."""
    ph = np.unwrap(np.angle(hilbert(y)))
    f = np.diff(ph) * SR / (2 * np.pi)
    k = max(1, int(smooth_ms * 1e-3 * SR))
    return np.convolve(f, np.ones(k) / k, mode="same")


def semis(f, ref):
    return 12.0 * np.log2(f / ref)


def amp_env(y, frame_ms=1.0):
    """Peak magnitude of the analytic signal per frame."""
    a = np.abs(hilbert(y))
    k = max(1, int(frame_ms * 1e-3 * SR))
    n = len(a) // k
    return a[:n * k].reshape(n, k).mean(axis=1)


def hz(note):
    return 440.0 * 2 ** ((note - 69) / 12.0)


# --------------------------------------------------------------------------- the bank, read back


def params_meta():
    with open(os.path.join(ROOT, "plugins", "Orbit", "build", "params.json")) as f:
        return json.load(f)


def is_viz(p):
    return not p["automatable"]          # the Viz parameters are the only ones a host cannot automate


def dump(sets=(), program=None):
    """Every parameter of a fresh instance, after the program and the sets: {name: dump row}."""
    cmd = [SCORE, LIB, "--dump"] + (["--program", str(program)] if program is not None else []) + _sets(sets)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=True)
    return {d["name"]: d for d in json.loads(p.stdout)}


_BANK = None


def bank():
    """Every program as the plugin holds it, ([{"name", "params"}], what loading it logged)."""
    global _BANK
    if _BANK is None:
        p = subprocess.run([SCORE, LIB, "--dump-programs"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                           check=True)
        _BANK = ([json.loads(l) for l in p.stdout.splitlines() if l.strip()], p.stderr)
    return _BANK


def program_index(name):
    return [p["name"] for p in bank()[0]].index(name)


def as_sets(meta, params):
    """A dumped program as --set arguments by name: a choice by its label, a switch as 0/1, a
    knob at its exact normalized value."""
    out = []
    for m, d in zip(meta["params"], params):
        if is_viz(m):
            continue
        if m["kind"] == "choice":
            out.append("%s=%s" % (m["name"], m["choices"][int(round(d["value"] * (len(m["choices"]) - 1)))]))
        elif m["kind"] == "bool":
            out.append("%s=%d" % (m["name"], d["value"] >= 0.5))
        else:
            out.append("%s=@%.9g" % (m["name"], d["value"]))
    return out


def _biquad(kind, f0, q, gain_db=0.0):
    A, w = 10 ** (gain_db / 40), 2 * np.pi * f0 / SR
    al, c = np.sin(w) / (2 * q), np.cos(w)
    if kind == "shelf":
        b = [A * ((A + 1) + (A - 1) * c + 2 * np.sqrt(A) * al), -2 * A * ((A - 1) + (A + 1) * c),
             A * ((A + 1) + (A - 1) * c - 2 * np.sqrt(A) * al)]
        a = [(A + 1) - (A - 1) * c + 2 * np.sqrt(A) * al, 2 * ((A - 1) - (A + 1) * c),
             (A + 1) - (A - 1) * c - 2 * np.sqrt(A) * al]
    else:
        b, a = [(1 + c) / 2, -(1 + c), (1 + c) / 2], [1 + al, -2 * c, 1 - al]
    return np.array(b) / a[0], np.array(a) / a[0]


K_WEIGHT = [_biquad("shelf", 1500.0, 1 / np.sqrt(2), 4.0), _biquad("hp", 38.0, 0.5)]


def loudness(x):
    """Momentary loudness at its loudest: K-weighted (BS.1770's shelf and high pass), the most
    energetic 100 ms window (25 ms hop) of both channels, in LUFS-like dB. A short percussive
    program is judged on its hit, a slow pad on its body, both as they sound."""
    y = x
    for b, a in K_WEIGHT:
        y = lfilter(b, a, y, axis=0)
    e = np.sum(y ** 2, axis=1)
    n, h = int(0.1 * SR), int(0.025 * SR)
    c = np.concatenate([[0.0], np.cumsum(e)])
    m = (c[n::h] - c[:-n:h]) / n
    return -0.691 + 10 * np.log10(max(float(m.max()), 1e-20))


# One clean sine on operator A: every other operator silent, nothing between it and the output.
CLEAN = ["Algorithm=Organ", "Spread=0", "Feedback=0", "Cutoff=20000", "Resonance=0", "Filter=LP 12",
         "Level A=100", "Level B=0", "Level C=0", "Level D=0", "Attack A=0.5", "Sustain A=100",
         "Release A=5", "Vel Sens A=0", "Key Scale A=0", "Pan A=0", "Wave A=Sine", "Mode A=FM",
         "Ratio A=x1", "Fine A=0"]


# --------------------------------------------------------------------------- algorithms

GRAPHS = {
    "Stack": ([("D", "C"), ("C", "B"), ("B", "A")], "A"),
    "Pair": ([("C", "B"), ("D", "B"), ("B", "A")], "A"),
    "Fork": ([("D", "C"), ("C", "A"), ("B", "A")], "A"),
    "Twins": ([("D", "C"), ("B", "A")], "AC"),
    "Crown": ([("D", "A"), ("D", "B"), ("D", "C")], "ABC"),
    "Trio": ([("D", "C")], "ABC"),
    "Tower": ([("D", "C"), ("C", "B")], "AB"),
    "Organ": ([], "ABCD"),
}
OPS = "ABCD"
ROUTE_RATIO = {"A": ("x1", 0), "B": ("x3", 23), "C": ("x7", -37), "D": ("x13", 51)}
ROUTE_NOTE = 36


def route_freq(op):
    r = float(ROUTE_RATIO[op][0][1:])
    return hz(ROUTE_NOTE) * r * 2 ** (ROUTE_RATIO[op][1] / 1200.0)


def route_sets(algo, on, ring=None):
    s = ["Algorithm=%s" % algo, "Spread=0", "Feedback=0", "Index=50", "Cutoff=20000", "Resonance=0",
         "Filter=LP 12"]
    for op in OPS:
        r, f = ROUTE_RATIO[op]
        s += ["Ratio %s=%s" % (op, r), "Fine %s=%d" % (op, f), "Level %s=%d" % (op, 100 if op in on else 0),
              "Wave %s=Sine" % op, "Mode %s=%s" % (op, "Ring" if op == ring else "FM"),
              "Attack %s=0.5" % op, "Sustain %s=100" % op, "Vel Sens %s=0" % op, "Key Scale %s=0" % op,
              "Pan %s=0" % op]
    return s


def path_to_carrier(edges, carriers, y):
    path = [y]
    while path[-1] not in carriers:
        nxt = [b for a, b in edges if a == path[-1]]
        path.append(nxt[0])
    return path


def check_algorithms():
    for algo, (edges, carriers) in GRAPHS.items():
        # Carriers: each operator alone.
        found = ""
        for op in OPS:
            _, x = render("algo_%s_alone_%s" % (algo, op), sets=route_sets(algo, op), notes=ROUTE_NOTE,
                          seconds=1.0)
            if db(rms(seg(mono(x), 0.3, 1.0))) > -60.0:
                found += op
        report("algorithm_%s_carriers" % algo, found == carriers, expected=carriers, found=found or "-")

        # Edges.
        bad, checked, skipped = [], 0, 0
        weakest, loudest_absent = 0.0, -240.0
        off_cache = {}
        for y in OPS:
            path = path_to_carrier(edges, carriers, y)
            for x in OPS:
                if x == y or x in path:
                    skipped += 1
                    continue
                expected = (x, y) in edges
                # X feeding the path below Y would put the same line there by intermodulation.
                if any((x, p) in edges for p in path[1:]):
                    skipped += 1
                    continue
                line = sum(route_freq(p) for p in path) + route_freq(x)
                if y not in off_cache:
                    _, xo = render("algo_%s_off_%s" % (algo, y), sets=route_sets(algo, path, ring=y),
                                   notes=ROUTE_NOTE, seconds=1.5)
                    off_cache[y] = spectrum(seg(mono(xo), 0.3, 1.5))
                _, xn = render("algo_%s_%s_to_%s" % (algo, x, y), sets=route_sets(algo, path + [x], ring=y),
                               notes=ROUTE_NOTE, seconds=1.5)
                fr, sp = spectrum(seg(mono(xn), 0.3, 1.5))
                # The line against the same render without X, and against the loudest line of
                # this render (a carrier X sounds on its own; its window leakage is no edge).
                rise = line_db(fr, sp, line) - line_db(*off_cache[y], line)
                rel = line_db(fr, sp, line) - db(sp.max())
                present = rise > 20.0 and rel > -50.0
                absent = rise < 6.0 or rel < -90.0
                checked += 1
                if (expected and not present) or (not expected and not absent):
                    bad.append("%s->%s(%+.0fdB,%.0fdB)" % (x, y, rise, rel))
                if expected:
                    weakest = min(weakest, rel)
                else:
                    loudest_absent = max(loudest_absent, rel if rise >= 6.0 else -240.0)
        report("algorithm_%s_edges" % algo, not bad, edges="".join(a + b + " " for a, b in edges).strip() or "none",
               pairs_checked=checked, pairs_skipped=skipped, weakest_edge_db=weakest if edges else "-",
               loudest_non_edge_db=loudest_absent, wrong=";".join(bad) or "-")


# --------------------------------------------------------------------------- ratios and modes

RATIOS = ["x0.25", "x0.5", "x0.75", "x1", "x1.5", "x2", "x2.5", "x3", "x3.5", "x4", "x5", "x6", "x7", "x8",
          "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16"]


def check_ratios():
    note = 57
    worst, where = 0.0, ""
    for r in RATIOS:
        _, x = render("ratio_" + r, sets=CLEAN + ["Ratio A=" + r], notes=note, seconds=1.2)
        want = hz(note) * float(r[1:])
        got = peak_freq(seg(mono(x), 0.2, 1.2))
        err = abs(got / want - 1.0)
        if err > worst:
            worst, where = err, r
    report("ratios_all_22", worst < 5e-4, worst_rel_error=worst, at=where)

    worst, where = 0.0, ""
    for op in OPS:
        for fine in (-1200, -700, -5, 0, 386, 1200):
            sets = CLEAN + ["Level A=0", "Level %s=100" % op, "Attack %s=0.5" % op, "Sustain %s=100" % op,
                            "Vel Sens %s=0" % op, "Pan %s=0" % op, "Wave %s=Sine" % op, "Ratio %s=x2" % op,
                            "Fine %s=%d" % (op, fine), "Mode %s=FM" % op]
            _, x = render("fine_%s_%d" % (op, fine), sets=sets, notes=note, seconds=1.2)
            want = hz(note) * 2 * 2 ** (fine / 1200.0)
            got = peak_freq(seg(mono(x), 0.2, 1.2))
            err = abs(1200 * np.log2(got / want))
            if err > worst:
                worst, where = err, "%s %+d ct" % (op, fine)
    report("fine_every_operator", worst < 0.5, worst_cents=worst, at=where)


WAVES = ["Sine", "Tri", "Saw", "Square", "Half", "Noise"]


def check_modes():
    # Nothing routed into A (Organ): every mode is the plain wave, sample for sample.
    worst, where = 0.0, ""
    for w in WAVES:
        ref = None
        for m in ("FM", "Ring", "Fold"):
            _, x = render("mode_plain_%s_%s" % (w, m), sets=CLEAN + ["Wave A=" + w, "Mode A=" + m],
                          notes=57, seconds=0.6)
            if ref is None:
                ref = x
                level = rms(x)
            else:
                d = np.abs(x - ref).max()
                if d > worst:
                    worst, where = d, "%s %s" % (w, m)
    report("modes_unrouted_equal_plain_wave", worst < 1e-6, worst_abs_diff=worst, at=where or "-")

    # B -> A (Twins, C and D silent): with input, each mode does its own thing to A.
    base = ["Algorithm=Twins", "Spread=0", "Feedback=0", "Index=40", "Cutoff=20000", "Resonance=0",
            "Filter=LP 12", "Level A=100", "Level B=100", "Level C=0", "Level D=0", "Ratio A=x1",
            "Ratio B=x3", "Fine B=19", "Attack A=0.5", "Attack B=0.5", "Sustain A=100", "Sustain B=100",
            "Vel Sens A=0", "Vel Sens B=0", "Pan A=0", "Wave A=Sine", "Wave B=Sine"]
    note = 45
    fa, fb = hz(note), hz(note) * 3 * 2 ** (19 / 1200.0)
    spec = {}
    for m in ("FM", "Ring", "Fold"):
        _, x = render("mode_input_" + m, sets=base + ["Mode A=" + m], notes=note, seconds=1.5)
        spec[m] = spectrum(seg(mono(x), 0.3, 1.5))
    carrier = {m: line_db(*spec[m], fa) for m in spec}
    side = {m: line_db(*spec[m], fa + fb) for m in spec}
    diff = {m: line_db(*spec[m], fb - fa) for m in spec}
    third = {m: line_db(*spec[m], 3 * fa) for m in spec}
    # FM: sidebands at fb +- fa, carrier kept. Ring: the product, so the sum and difference at
    # the same level and no carrier. Fold: the sum folded back adds odd harmonics of the carrier.
    ok = (side["FM"] - carrier["FM"] > -25.0 and carrier["Ring"] < side["Ring"] - 40.0
          and abs(side["Ring"] - diff["Ring"]) < 0.5 and third["Fold"] > third["FM"] + 10.0)
    report("modes_with_input_differ", ok, fm_sideband_db=side["FM"] - carrier["FM"],
           ring_carrier_vs_side_db=carrier["Ring"] - side["Ring"], ring_sum_vs_diff_db=side["Ring"] - diff["Ring"],
           fold_3rd_vs_fm_db=third["Fold"] - third["FM"])

    # Ring with its modulator routed but turned down: the product of a wave and nothing.
    _, x = render("mode_ring_silent", sets=base + ["Mode A=Ring", "Level B=0"], notes=note, seconds=1.0)
    level = db(rms(seg(mono(x), 0.2, 1.0)))
    report("mode_ring_without_modulator_silent", level < -120.0, rms_db=level)


# --------------------------------------------------------------------------- envelopes and levels


def first_time(env, level, start=0):
    idx = np.nonzero(env[start:] >= level)[0]
    return (start + idx[0]) if len(idx) else -1


def check_envelopes():
    # Attack 200 ms: full level (1.0) after 200 ms; Decay 400 ms to Sustain 40 %; Release 300 ms
    # from full level (Sustain 100) to nothing.
    sets = CLEAN + ["Attack A=200", "Decay A=400", "Sustain A=40", "Release A=300"]
    _, x = render("env_adsr", sets=sets, notes=69, seconds=2.0, note_len=1.2)
    e = amp_env(mono(x))          # 1 ms frames
    peak = e[150:300].max()
    t_attack = first_time(e, 0.995 * peak)
    sus = np.median(e[800:1150])
    t_decay = first_time(-e, -(sus * 1.005), start=t_attack)
    ok = abs(t_attack - 200) <= 4 and abs(sus / peak - 0.40) < 0.01 and abs(t_decay - 600) <= 10
    report("envelope_attack_decay_sustain", ok, attack_ms=float(t_attack), sustain_ratio=float(sus / peak),
           decay_reached_ms=float(t_decay))

    sets = CLEAN + ["Attack A=0.5", "Sustain A=100", "Release A=300"]
    _, x = render("env_release", sets=sets, notes=69, seconds=1.8, note_len=1.0)
    e = amp_env(mono(x))
    full = np.median(e[500:950])
    after = e[1000:]
    gone = np.nonzero(after < full * 1e-3)[0]
    t_rel = float(gone[0]) if len(gone) else -1.0
    half = float(np.nonzero(after < full * 0.5)[0][0])
    ok = 285 <= t_rel <= 305
    report("envelope_release", ok, to_minus60db_ms=t_rel, to_half_ms=half)


def level_of(name, sets, note, velocity=100):
    _, x = render(name, sets=sets, notes=note, seconds=0.8, velocity=velocity)
    return db(rms(seg(mono(x), 0.3, 0.8)))


def check_velkey():
    errs = []
    full = level_of("vel_127", CLEAN + ["Vel Sens A=100"], 69, 127)
    for vs, vel in ((100, 64), (100, 1), (50, 64), (0, 20)):
        got = level_of("vel_%d_%d" % (vs, vel), CLEAN + ["Vel Sens A=%d" % vs], 69, vel) - full
        want = db(1 - vs / 100.0 * (1 - vel / 127.0))
        errs.append(abs(got - want))
    report("vel_sens_levels", max(errs) < 0.1, worst_db_error=max(errs))

    errs = []
    ref = level_of("key_60", CLEAN + ["Key Scale A=100"], 60)
    for ks, note, want in ((100, 72, 6.0), (100, 84, 12.0), (100, 96, 12.0), (-100, 72, -6.0),
                           (-100, 48, 6.0), (50, 72, 3.0), (0, 84, 0.0)):
        got = level_of("key_%d_%d" % (ks, note), CLEAN + ["Key Scale A=%d" % ks], note) - \
            level_of("key_ref_%d" % note, CLEAN, note)
        errs.append(abs(got - want))
    report("key_scale_levels", max(errs) < 0.15, worst_db_error=max(errs), ref_note60_db=ref)


# --------------------------------------------------------------------------- matrix


def mod_sets(k, src, dst, amt):
    return ["Mod %d Src=%s" % (k, src), "Mod %d Dst=%s" % (k, dst), "Mod %d Amt=%s" % (k, amt)]


def pitch_st(x, t0, t1, ref):
    return semis(peak_freq(seg(mono(x), t0, t1)), ref)


def check_matrix():
    f69 = hz(69)
    # Sources, each into Pitch (24 st at 100 %).
    rows = []
    _, x = render("src_velocity", sets=CLEAN + mod_sets(1, "Velocity", "Pitch", 50), notes=69, velocity=64, seconds=1.0)
    rows.append(("Velocity", pitch_st(x, 0.3, 1.0, f69), 12 * 64 / 127.0))
    _, x = render("src_key_up", sets=CLEAN + mod_sets(1, "Key", "Pitch", 50), notes=84, seconds=1.0)
    rows.append(("Key(+)", pitch_st(x, 0.3, 1.0, hz(84)), 12 * 0.5))
    _, x = render("src_key_down", sets=CLEAN + mod_sets(1, "Key", "Pitch", 50), notes=36, seconds=1.0)
    rows.append(("Key(-)", pitch_st(x, 0.3, 1.0, hz(36)), -12 * 0.5))
    _, x, _ = score("src_wheel", ["0:cc:1:64", "0:on:69:100"], sets=CLEAN + mod_sets(1, "Wheel", "Pitch", 50), seconds=1.0)
    rows.append(("Wheel", pitch_st(x, 0.3, 1.0, f69), 12 * 64 / 127.0))
    _, x, _ = score("src_pressure", ["0:cp:127", "0:on:69:100"], sets=CLEAN + mod_sets(1, "Pressure", "Pitch", 25), seconds=1.0)
    rows.append(("Pressure", pitch_st(x, 0.3, 1.0, f69), 6.0))
    _, x = render("src_modenv", sets=CLEAN + mod_sets(1, "Mod Env", "Pitch", 50) +
                  ["Mod Attack=0.5", "Mod Decay=5", "Mod Sustain=50"], notes=69, seconds=1.0)
    rows.append(("Mod Env", pitch_st(x, 0.3, 1.0, f69), 12 * 0.5))
    _, x = render("src_off", sets=CLEAN + mod_sets(1, "Off", "Pitch", 100), notes=69, seconds=1.0)
    rows.append(("Off", pitch_st(x, 0.3, 1.0, f69), 0.0))
    for lfo in (1, 2):
        sets = CLEAN + mod_sets(1, "LFO %d" % lfo, "Pitch", 25) + ["LFO%d Sync=0" % lfo, "LFO%d Rate=1" % lfo,
                                                                    "LFO%d Shape=Square" % lfo]
        _, x = render("src_lfo%d" % lfo, sets=sets, notes=69, seconds=1.0)
        rows.append(("LFO %d (1st half)" % lfo, pitch_st(x, 0.05, 0.45, f69), 6.0))
        rows.append(("LFO %d (2nd half)" % lfo, pitch_st(x, 0.55, 0.95, f69), -6.0))
    bad = [(n, g, w) for n, g, w in rows if abs(g - w) > 0.03]
    report("matrix_sources_into_pitch", not bad, sources=len(rows),
           worst_st_error=max(abs(g - w) for _, g, w in rows), wrong=";".join("%s %.2f/%.2f" % b for b in bad) or "-")

    # Random: a new value in 0..1 per note on, so 0..+6 st at 25 %, different per note.
    _, x, _ = score("src_random", ["0:on:69:100", "0.5:off:69", "0.6:on:69:100", "1.1:off:69", "1.2:on:69:100"],
                    sets=CLEAN + mod_sets(1, "Random", "Pitch", 25), seconds=1.7)
    st = [pitch_st(x, a, a + 0.35, f69) for a in (0.1, 0.7, 1.3)]
    ok = all(-0.02 < s < 6.02 for s in st) and len(set(round(s, 2) for s in st)) == 3
    report("matrix_source_random", ok, notes_st=" ".join("%.2f" % s for s in st))

    # Destinations: Velocity 127 (exactly 1.0) through the matrix against the same amount on
    # the destination's own knob. After the 2 ms matrix smoother and the knobs' own smoothing
    # have settled, the two renders must be the same signal.
    def same(name, base, mod, knob, notes=57, t0=0.3, tol=-50.0):
        _, a = render("dst_%s_matrix" % name, sets=base + mod, notes=notes, velocity=127, seconds=1.0)
        _, b = render("dst_%s_knob" % name, sets=base + knob, notes=notes, velocity=127, seconds=1.0)
        sa, sb = seg(a, t0, 1.0), seg(b, t0, 1.0)
        return db(rms(sa - sb)) - db(rms(sb)), db(rms(sb))

    twins = ["Algorithm=Twins", "Spread=0", "Feedback=0", "Cutoff=20000", "Resonance=0", "Filter=LP 12",
             "Level A=100", "Level B=60", "Level C=0", "Level D=0", "Ratio B=x2", "Attack A=0.5", "Attack B=0.5",
             "Sustain A=100", "Sustain B=100", "Vel Sens A=0", "Vel Sens B=0", "Pan A=0"]
    rows = []
    rows.append(("Index", *same("index", twins + ["Index=50"], mod_sets(1, "Velocity", "Index", 50), ["Index=100"])))
    rows.append(("Index(-)", *same("index_neg", twins + ["Index=150"], mod_sets(1, "Velocity", "Index", -50), ["Index=100"])))
    dsets = CLEAN + ["Level A=0", "Level D=100", "Attack D=0.5", "Sustain D=100", "Vel Sens D=0", "Pan D=0",
                     "Wave D=Sine"]
    rows.append(("Feedback", *same("feedback", dsets + ["Feedback=0"], mod_sets(1, "Velocity", "Feedback", 60), ["Feedback=60"])))
    for op in "BCD":
        s = CLEAN + ["Level A=0", "Level %s=0" % op, "Attack %s=0.5" % op, "Sustain %s=100" % op,
                     "Vel Sens %s=0" % op, "Pan %s=0" % op, "Wave %s=Sine" % op, "Ratio %s=x1" % op]
        rows.append(("Level " + op, *same("level_" + op, s, mod_sets(1, "Velocity", "Level " + op, 60), ["Level %s=60" % op])))
    rows.append(("Level A", *same("level_A", CLEAN + ["Level A=100"], mod_sets(1, "Velocity", "Level A", -40), ["Level A=60"])))
    saw = CLEAN + ["Wave A=Saw", "Filter=LP 12", "Resonance=30"]
    rows.append(("Cutoff", *same("cutoff", saw + ["Cutoff=500"], mod_sets(1, "Velocity", "Cutoff", 20), ["Cutoff=1000"], notes=45)))
    rows.append(("Cutoff(-)", *same("cutoff_neg", saw + ["Cutoff=4000"], mod_sets(1, "Velocity", "Cutoff", -40), ["Cutoff=1000"], notes=45)))
    rows.append(("Reso", *same("reso", saw + ["Cutoff=1000", "Resonance=0"], mod_sets(1, "Velocity", "Reso", 70), ["Cutoff=1000", "Resonance=70"], notes=45)))
    bad = [r for r in rows if r[1] > -50.0]
    report("matrix_destinations_match_knobs", not bad, destinations=len(rows),
           worst_diff_db=max(r[1] for r in rows), wrong=";".join("%s %.1f" % r[:2] for r in bad) or "-")

    # Pitch: +25 % = +6 st; Pan +-100 % = one side; Amp +100 % = +6.02 dB, -100 % = silence.
    _, x = render("dst_pitch", sets=CLEAN + mod_sets(1, "Velocity", "Pitch", 25), notes=69, velocity=127, seconds=1.0)
    p = pitch_st(x, 0.3, 1.0, f69)
    _, xr = render("dst_pan_right", sets=CLEAN + mod_sets(1, "Velocity", "Pan", 100), notes=69, velocity=127, seconds=1.0)
    _, xl = render("dst_pan_left", sets=CLEAN + mod_sets(1, "Velocity", "Pan", -100), notes=69, velocity=127, seconds=1.0)
    _, xh = render("dst_pan_half", sets=CLEAN + mod_sets(1, "Velocity", "Pan", 50), notes=69, velocity=127, seconds=1.0)
    _, x0 = render("dst_amp_ref", sets=CLEAN, notes=69, velocity=127, seconds=1.0)
    _, xa = render("dst_amp_up", sets=CLEAN + mod_sets(1, "Velocity", "Amp", 100), notes=69, velocity=127, seconds=1.0)
    _, xs = render("dst_amp_off", sets=CLEAN + mod_sets(1, "Velocity", "Amp", -100), notes=69, velocity=127, seconds=1.0)
    w = lambda x, c: db(rms(seg(x[:, c], 0.3, 1.0)))
    right_vs_left = w(xr, 1) - w(xr, 0)
    left_vs_right = w(xl, 0) - w(xl, 1)
    half = w(xh, 0) - w(x0, 0)
    amp_up = w(xa, 0) - w(x0, 0)
    amp_off = w(xs, 0)
    ok = (abs(p - 6.0) < 0.03 and right_vs_left > 100 and left_vs_right > 100 and abs(half - db(0.5)) < 0.05
          and abs(amp_up - db(2.0)) < 0.05 and amp_off < -120)
    report("matrix_pitch_pan_amp", ok, pitch_st=p, pan_right_r_minus_l_db=min(right_vs_left, 240.0),
           pan_left_l_minus_r_db=min(left_vs_right, 240.0), pan_half_left_db=half, amp_up_db=amp_up, amp_off_db=amp_off)

    # LFO rates: +100 % = x8. LFO square 0.5 Hz into Pitch: the pitch flips every 1 s, at x8
    # every 125 ms.
    for lfo in (1, 2):
        sets = CLEAN + mod_sets(1, "LFO %d" % lfo, "Pitch", 25) + mod_sets(2, "Velocity", "LFO%d Rate" % lfo, 100) + \
            ["LFO%d Sync=0" % lfo, "LFO%d Rate=0.5" % lfo, "LFO%d Shape=Square" % lfo]
        _, x = render("dst_lfo%d_rate" % lfo, sets=sets, notes=69, velocity=127, seconds=2.2)
        fl = flips(x, f69)
        fl = fl[fl < 2.1]
        period = float(np.median(fl[2:] - fl[:-2])) if len(fl) > 2 else 0.0
        report("matrix_lfo%d_rate_x8" % lfo, abs(period - 0.25) < 0.004, lfo_period_s=period,
               expected_s=0.25)


# --------------------------------------------------------------------------- audio-rate noise


def notch_depth(x, fc):
    """Noise sidebands around a carrier fc: the level at fc + 2756 Hz (the control rate, where a
    16-sample hold puts a null) against the geometric mean of fc + 2067 and fc + 3445 Hz."""
    y = seg(mono(x), 0.3, 4.0)
    n = 4096
    frames = [y[i:i + n] * np.hanning(n) for i in range(0, len(y) - n, n // 2)]
    psd = np.mean([np.abs(np.fft.rfft(f)) ** 2 for f in frames], axis=0)
    fr = np.fft.rfftfreq(n, 1.0 / SR)

    def band(f):
        m = (fr > f - 120) & (fr < f + 120)
        return 10 * np.log10(np.mean(psd[m]))
    rate = SR / 16.0
    return band(fc + rate) - 0.5 * (band(fc + 0.75 * rate) + band(fc + 1.25 * rate))


def check_noise():
    note = 96                     # 2093 Hz
    fc = hz(note)
    _, x = render("noise_pitch", sets=CLEAN + mod_sets(1, "Noise", "Pitch", 3), notes=note, seconds=4.0)
    d = notch_depth(x, fc)
    report("noise_into_pitch_audio_rate", d > -3.0, level_at_control_rate_vs_neighbours_db=d)

    sets = CLEAN + ["Filter=LP 12", "Cutoff=2093", "Resonance=0"] + mod_sets(1, "Noise", "Cutoff", 6)
    _, x = render("noise_cutoff", sets=sets, notes=note, seconds=4.0)
    d = notch_depth(x, fc)
    report("noise_into_cutoff_audio_rate", d > -3.0, level_at_control_rate_vs_neighbours_db=d)

    # Positive control: the same measurement on noise held for 16 samples must find the notch.
    rng = np.random.default_rng(1)
    held = np.repeat(rng.uniform(-1, 1, int(4.0 * SR / 16) + 1), 16)[:int(4.0 * SR)]
    t = np.arange(int(4.0 * SR)) / SR
    ph = 2 * np.pi * np.cumsum(fc * 2 ** (held * 0.03 * 24 / 12.0)) / SR
    y = np.sin(ph)
    d = notch_depth(np.stack([y, y], axis=1), fc)
    report("noise_detects_16_sample_hold", d < -6.0, level_at_control_rate_vs_neighbours_db=d)


# --------------------------------------------------------------------------- LFO sync


def flips(x, ref, t0=0.0):
    """Times a +-6 st square on Pitch crosses the note's own pitch, halfway between its two
    levels, so rising and falling edges are delayed alike by the 2 ms matrix smoother:
    2 ms x ln 2 = 1.39 ms, plus up to one 16-sample control chunk (0.36 ms)."""
    f = inst_freq(mono(x))
    up = f > ref
    fl = np.nonzero(np.diff(up.astype(int)) != 0)[0] / SR
    return fl[fl > t0 + 0.02]


SMOOTHER_DELAY = 0.002 * np.log(2.0)


def check_lfosync():
    f69 = hz(69)
    for bpm, step in ((120, 0.25), (90, 1 / 3.0)):
        # LFO 1, 1/4 square: high for half a beat from the note on (key sync), then low.
        sets = CLEAN + mod_sets(1, "LFO 1", "Pitch", 25) + ["LFO1 Sync=1", "LFO1 Div=1/4", "LFO1 Shape=Square"]
        on = 0.1
        _, x, _ = score("sync_lfo1_%d" % bpm, ["%g:on:69:100" % on], sets=sets, seconds=2.0, bpm=bpm)
        fl = flips(x, f69, on)
        want = on + step * np.arange(1, len(fl) + 1) + SMOOTHER_DELAY
        err = float(np.abs(fl - want).max()) if len(fl) else 1.0
        report("lfo1_sync_div_1_4_at_%dbpm" % bpm, len(fl) >= 5 and err < 0.0006, flips=len(fl),
               worst_error_ms=err * 1000, mean_delay_ms=float(np.mean(fl - want + SMOOTHER_DELAY)) * 1000)

        # LFO 2, 1/4 square, locked to the song position: flips at multiples of half a beat
        # from the song start, whenever the note starts.
        sets = CLEAN + mod_sets(1, "LFO 2", "Pitch", 25) + ["LFO2 Sync=1", "LFO2 Div=1/4", "LFO2 Shape=Square"]
        _, x, _ = score("sync_lfo2_%d" % bpm, ["0.37:on:69:100"], sets=sets, seconds=2.4, bpm=bpm)
        fl = flips(x, f69, 0.37)
        k = np.round(fl / step)
        err = float(np.abs(fl - k * step - SMOOTHER_DELAY).max()) if len(fl) else 1.0
        report("lfo2_sync_song_position_%dbpm" % bpm, len(fl) >= 5 and err < 0.0006, flips=len(fl),
               worst_error_ms=err * 1000, mean_delay_ms=float(np.mean(fl - k * step)) * 1000)


# --------------------------------------------------------------------------- voicing, pedal, bend


def check_voicing():
    f57, f69 = hz(57), hz(69)
    sets = CLEAN + ["Attack A=0.5", "Decay A=150", "Sustain A=20", "Release A=50"]
    ev = ["0:on:57:100", "0.5:on:69:100", "1.0:off:69", "1.5:off:57"]
    levels = {}
    for mode in ("Mono", "Legato"):
        _, x, _ = score("voicing_" + mode, ev, sets=sets + ["Mode=" + mode, "Glide=0"], seconds=2.0)
        e = amp_env(mono(x))
        sus = np.median(e[350:490])
        after = e[505:520].max()            # just after the second note
        back = e[1005:1020].max()           # just after returning to the held key
        p2 = pitch_st(x, 0.6, 0.95, f69)
        p3 = pitch_st(x, 1.1, 1.45, f57)
        levels[mode] = (after / sus, back / sus, p2, p3)
    m, l = levels["Mono"], levels["Legato"]
    ok = m[0] > 3.0 and m[1] > 3.0 and l[0] < 1.2 and l[1] < 1.2 and all(abs(v) < 0.03 for v in (m[2], m[3], l[2], l[3]))
    report("mono_retriggers_legato_does_not", ok, mono_jump=m[0], mono_back_jump=m[1], legato_jump=l[0],
           legato_back_jump=l[1], pitch_errors_st="%.3f %.3f %.3f %.3f" % (m[2], m[3], l[2], l[3]))

    # Glide 300 ms, Legato, 57 -> 69: constant time, 63 % of the way after a third of it and
    # within 5 % after all of it.
    _, x, _ = score("glide_300", ["0:on:57:100", "0.5:on:69:100", "1.5:off:69", "1.5:off:57"],
                    sets=CLEAN + ["Mode=Legato", "Glide=300"], seconds=1.6)
    f = inst_freq(mono(x), smooth_ms=2.0)
    left = lambda t: 12.0 - semis(f[int(t * SR)], f57)
    a, b = left(0.5 + 0.1), left(0.5 + 0.3)
    _, x, _ = score("glide_300_far", ["0:on:45:100", "0.5:on:69:100", "1.5:off:69", "1.5:off:45"],
                    sets=CLEAN + ["Mode=Legato", "Glide=300"], seconds=1.6)
    f = inst_freq(mono(x), smooth_ms=2.0)
    c = 24.0 - semis(f[int(0.8 * SR)], hz(45))
    ok = abs(a / 12.0 - np.exp(-1.0)) < 0.03 and abs(b / 12.0 - np.exp(-3.0)) < 0.015 and abs(c / 24.0 - np.exp(-3.0)) < 0.015
    report("glide_constant_time", ok, left_after_100ms=a / 12.0, left_after_300ms=b / 12.0,
           two_octaves_left_after_300ms=c / 24.0, expected="0.368 / 0.050 / 0.050")

    # Poly with Glide: a voice that was not stolen starts on its own pitch.
    _, x, _ = score("glide_poly", ["0:on:57:100", "0.3:off:57", "0.6:on:69:100"],
                    sets=CLEAN + ["Mode=Poly", "Glide=300", "Release A=5"], seconds=1.0)
    f = inst_freq(mono(x), smooth_ms=2.0)
    start = semis(np.median(f[int(0.605 * SR):int(0.62 * SR)]), f69)
    report("glide_poly_unstolen_voice_does_not_glide", abs(start) < 0.05, start_offset_st=start)


def check_pedal():
    for mode in ("Poly", "Mono"):
        ev = ["0:on:69:100", "0.2:cc:64:127", "0.5:off:69", "1.5:cc:64:0"]
        _, x, _ = score("pedal_" + mode, ev, sets=CLEAN + ["Mode=" + mode, "Release A=100"], seconds=2.2)
        held = db(rms(seg(mono(x), 0.6, 1.45))) - db(rms(seg(mono(x), 0.1, 0.45)))
        after = db(rms(seg(mono(x), 1.75, 2.2)))
        report("sustain_pedal_" + mode.lower(), abs(held) < 0.1 and after < -100, held_db=held, after_lift_db=after)


def check_bend():
    worst = 0.0
    for rng, v, want in ((2, 8191, 2 * 8191 / 8192.0), (2, -8192, -2.0), (12, 8191, 12 * 8191 / 8192.0),
                         (7, -4096, -3.5), (0, 8191, 0.0)):
        _, x, _ = score("bend_%d_%d" % (rng, v), ["0:bend:%d" % v, "0:on:69:100"], sets=CLEAN + ["Bend=%d" % rng],
                        seconds=1.0)
        worst = max(worst, abs(pitch_st(x, 0.3, 1.0, hz(69)) - want))
    report("pitch_bend_range", worst < 0.02, worst_st_error=worst)


def check_controllers():
    f57, f69 = hz(57), hz(69)
    sets = CLEAN + mod_sets(1, "Pressure", "Pitch", 25)

    def two(name, ev):
        _, x, _ = score(name, ["0:on:57:100", "0:on:69:100"] + ev, sets=sets, seconds=1.6)
        lo = semis(peak_freq(seg(mono(x), 1.0, 1.6), 150, 330), f57)
        hi = semis(peak_freq(seg(mono(x), 1.0, 1.6), 330, 1000), f69)
        return lo, hi
    cp = two("pressure_channel", ["0.5:cp:127"])
    pp = two("pressure_poly", ["0.5:pp:69:127"])
    last = two("pressure_poly_then_channel", ["0.3:pp:69:127", "0.5:cp:0"])
    ok = (abs(cp[0] - 6) < 0.05 and abs(cp[1] - 6) < 0.05 and abs(pp[0]) < 0.05 and abs(pp[1] - 6) < 0.05
          and abs(last[0]) < 0.05 and abs(last[1]) < 0.05)
    report("pressure_channel_poly_latest_wins", ok, channel_st="%.2f %.2f" % cp, poly_on_69_st="%.2f %.2f" % pp,
           poly_then_channel0_st="%.2f %.2f" % last)

    # Mod wheel, smoothed: 10 ms after a jump it has moved most of the way, not all at once.
    _, x, _ = score("wheel_jump", ["0:on:69:100", "0.5:cc:1:127"], sets=CLEAN + mod_sets(1, "Wheel", "Pitch", 25),
                    seconds=1.0)
    f = inst_freq(mono(x), smooth_ms=1.0)
    at = lambda t: semis(f[int(t * SR)], f69)
    ok = abs(at(0.9) - 6.0) < 0.03 and 0.5 < at(0.5 + 0.005) < 5.5
    report("mod_wheel_smoothed", ok, after_5ms_st=at(0.505), settled_st=at(0.9))


# --------------------------------------------------------------------------- recall and the bank

RECALL_CHORD = ["0:on:48:100", "0:on:55:100", "0:on:60:100", "0:on:64:100",
                "1:off:48", "1:off:55", "1:off:60", "1:off:64"]


def non_viz(meta, params):
    return {d["name"]: d["value"] for m, d in zip(meta["params"], params) if not is_viz(m)}


def check_recall():
    meta = params_meta()
    progs, log = bank()
    bad = [l for l in log.splitlines() if l.strip()]
    report("recall_bank_loads_clean", len(progs) == len(meta["programs"]) == 128 and not bad, programs=len(progs),
           log_lines=len(bad), first=bad[0] if bad else "-")
    # Each program as the bank holds it, and as a person would rebuild it knob by knob on a fresh
    # instance: the same parameters after either, and the same chord, sample for sample.
    worst, worst_audio, failed = (0.0, "-"), 0.0, []
    for i, p in enumerate(progs):
        sa, a, _ = score("recall_prog%d" % i, RECALL_CHORD, program=i, seconds=1.4, dump_end=True)
        sb, b, _ = score("recall_set%d" % i, RECALL_CHORD, sets=as_sets(meta, p["params"]), seconds=1.4,
                         dump_end=True)
        want, va, vb = non_viz(meta, p["params"]), non_viz(meta, sa["params"]), non_viz(meta, sb["params"])
        d = max(max((abs(want[n] - va[n]), n) for n in want), max((abs(want[n] - vb[n]), n) for n in want))
        worst = max(worst, d)
        da = float(np.abs(a - b).max())
        worst_audio = max(worst_audio, da)
        if d[0] > 1e-6 or da != 0.0 or rms(a) == 0.0:
            failed.append(p["name"])
    report("recall_every_program_by_name", not failed, programs=len(progs), params_each=len(want),
           worst_param_delta=worst[0], on=worst[1] if worst[0] else "-", worst_sample_delta=worst_audio,
           failed=";".join(failed[:4]) or "-")


def check_program_0():
    meta = params_meta()
    progs, _ = bank()
    fresh = non_viz(meta, [dump()[m["name"]] for m in meta["params"]])
    defaults = {m["name"]: m["default"] for m in meta["params"] if not is_viz(m)}
    init = non_viz(meta, progs[0]["params"])
    d_fresh = max((abs(init[n] - fresh[n]), n) for n in init)
    d_json = max((abs(init[n] - defaults[n]), n) for n in init)          # params.json rounds to 6 places
    report("program_0_is_init", progs[0]["name"] == "Init" and meta["programs"][0] == "Init", program_0=progs[0]["name"])
    report("program_0_equals_defaults", d_fresh[0] == 0.0 and d_json[0] < 1e-5, vs_fresh_instance=d_fresh[0],
           vs_params_json=d_json[0], worst_on=max(d_fresh, d_json)[1] if max(d_fresh, d_json)[0] else "-")


def check_keeps():
    """A program is the sound only. Steal, Dice Mode and Drift set away from their defaults keep
    their values through program changes (to Init, to a Mono program, to the last one), while the
    sound does load."""
    progs, _ = bank()
    targets = [0, program_index("BASS Rubber Bass"), len(progs) - 1]
    ev = ["%.2f:prog:%d" % (0.1 + 0.1 * k, p) for k, p in enumerate(targets)]
    played = {"Steal": "Oldest", "Dice Mode": "Motion", "Drift": "40%"}
    st, _, _ = score("keeps_player", ev, sets=["%s=%s" % kv for kv in played.items()], seconds=0.5, dump_end=True)
    after = {d["name"]: d for d in st["params"]}
    kept = {n: after[n]["display"] for n in played}
    meta = params_meta()
    want = non_viz(meta, progs[targets[-1]]["params"])
    loaded = all(abs(after[n]["value"] - v) < 1e-6 for n, v in want.items() if n not in played)
    report("program_change_keeps_steal_dice_mode_and_drift", kept == played and loaded,
           after_changes=" ".join("%s=%s" % kv for kv in kept.items()), last_program_loaded=loaded)


TAGGED = re.compile(r"^([A-Z]+) [A-Z0-9][A-Za-z0-9' -]*$")


def check_names():
    names = [p["name"] for p in bank()[0]]
    tags = [TAGGED.match(n).group(1) if TAGGED.match(n) else None for n in names[1:]]
    blocks = [t for k, t in enumerate(tags) if k == 0 or t != tags[k - 1]]
    counts = {t: tags.count(t) for t in blocks}
    ok = (len(names) == 128 and names[0] == "Init" and len(set(names)) == len(names) and
          max(map(len, names)) <= 24 and None not in tags and len(blocks) == len(set(blocks)) and 5 <= len(blocks) <= 9)
    report("program_names", ok, programs=len(names), unique=len(set(names)), longest=max(map(len, names)),
           untagged=[n for n, t in zip(names[1:], tags) if t is None][:3] or 0,
           categories=" ".join("%s:%d" % (t, counts[t]) for t in blocks))


def check_distinct():
    meta = params_meta()
    progs, _ = bank()
    vals = np.array([list(non_viz(meta, p["params"]).values()) for p in progs])
    worst = (10 ** 9, "", "")
    for i in range(len(progs)):
        d = (np.abs(vals[i + 1:] - vals[i]) > 1e-6).sum(axis=1)
        if len(d) and d.min() < worst[0]:
            j = i + 1 + int(np.argmin(d))
            worst = (int(d.min()), progs[i]["name"], progs[j]["name"])
    report("programs_distinct", worst[0] >= 2, pairs=len(progs) * (len(progs) - 1) // 2, fewest_params_apart=worst[0],
           closest="%s / %s" % worst[1:])


# --------------------------------------------------------------------------- clicks


FRAME = SR // 1000                  # 44 samples: a frame is 0.998 ms, so times go through
                                    # fr() and fr_t(), not x 1000


def fr(t):
    return int(round(t * SR / FRAME))


def fr_t(i):
    return i * FRAME / float(SR)


def hf_frames(x):
    """Frames of the 9 kHz high-passed output (peak of both channels)."""
    sos = butter(4, 9000, "hp", fs=SR, output="sos")
    hp = np.abs(sosfilt(sos, x, axis=0)).max(axis=1)
    n = len(hp) // FRAME
    return hp[: n * FRAME].reshape(n, FRAME).max(axis=1)


def click_metric(x, t_from):
    """Helix's click detector (plugins/Helix/tests/check.py), for renders where nothing moves:
    each 1 ms frame of a 9 kHz high pass against the 90th percentile of the frames within
    +-250 ms; frames 70 dB under the signal RMS are ignored. Returns (worst ratio, its time,
    its level in dB re signal RMS)."""
    i0 = fr(t_from)
    f = hf_frames(x)[i0:]
    n = len(f)
    half = 250
    window = np.lib.stride_tricks.sliding_window_view(np.pad(f, half, mode="edge"), 2 * half + 1)[:n]
    ref = np.percentile(window, 90.0, axis=1)
    sig = rms(x[int(t_from * SR):])
    floor = sig * 10 ** (-70 / 20)
    ratio = np.where(f > floor, f / np.maximum(ref, floor), 0.0)
    i = int(np.argmax(ratio))
    return float(ratio[i]), fr_t(i0 + i), db(f[i] / sig)


def move_clicks(x, times, settle=0.1):
    """For renders with moves at `times`: the loudest high-passed frame while a move happens
    (5 ms before it to `settle` after) against the loudest frame of the steady sound before it
    (300 to 20 ms before) and after it (`settle` to 400 ms after), floored 70 dB under the
    signal RMS.

    A per-move comparison rather than Helix's running percentile, because an FM patch is not a
    smooth pad: at a high index every cycle carries a short burst of upper sidebands, 1 or 2 ms
    in 12, too few to lift a 90th percentile, so the percentile flags the sound itself. Against
    the loudest frame of the sound on either side, a move clicks only if it makes something
    louder than either sound it moves between. Returns (worst ratio, its move time, its level
    in dB re signal RMS)."""
    f = hf_frames(x)
    floor = rms(x) * 10 ** (-70 / 20)
    worst = (0.0, times[0], -240.0)
    for t in times:
        during = f[fr(t - 0.005):fr(t + settle)].max()
        ref = max(f[fr(t - 0.3):fr(t - 0.02)].max(), f[fr(t + settle):fr(t + 0.4)].max(), floor)
        r = during / ref
        if r > worst[0]:
            worst = (float(r), t, db(during / rms(x)))
    return worst


# A smooth patch: Tine Keys (the default program before Init) held, Sustain 100 on every operator,
# low notes and a gentle index, so its own spectrum dies out well below 9 kHz, and the filter wide
# open, so a step made anywhere (operators, filter, output) reaches the detector.
TINE_KEYS = "KEYS Tine Keys"


def tine_keys():
    return ["--program", str(program_index(TINE_KEYS))]


SMOOTH = ["Spread=30", "Cutoff=20000", "Resonance=0", "Filter=LP 12", "Index=40", "Feedback=0"] + \
    ["Sustain %s=100" % op for op in "ABCD"]
SMOOTH_NOTES = "36,43,48"


def moves(t0, dt, pairs):
    out = []
    for i, (n, v) in enumerate(pairs):
        out += ["--at", "%.3f:%s=%s" % (t0 + i * dt, n, v)]
    return out


def check_clicks():
    groups = {
        "algorithm": [("Algorithm", a) for a in ("Stack", "Pair", "Fork", "Crown", "Trio", "Tower", "Organ", "Twins", "Stack")],
        "op_modes": [("Mode A", "Ring"), ("Mode A", "Fold"), ("Mode C", "Ring"), ("Mode B", "Fold"), ("Mode A", "FM"),
                     ("Mode C", "Fold"), ("Mode B", "FM"), ("Mode C", "FM")],
        "waves": [("Wave A", "Tri"), ("Wave B", "Square"), ("Wave D", "Saw"), ("Wave C", "Half"), ("Wave A", "Sine"),
                  ("Wave D", "Noise"), ("Wave D", "Sine"), ("Wave B", "Sine"), ("Wave C", "Sine")],
        "filter_type": [("Filter", f) for f in ("LP 12", "BP", "HP", "LP 24", "HP", "LP 12", "LP 24")],
        "core_knobs": [("Feedback", 100), ("Index", 200), ("Index", 0), ("Index", 100), ("Spread", 100), ("Spread", 0),
                       ("Cutoff", 300), ("Cutoff", 6000), ("Resonance", 100), ("Resonance", 0), ("Env Amt", 100),
                       ("Env Amt", -100), ("Transpose", 12), ("Transpose", -7), ("Output", -12), ("Output", 6)],
        "operator_knobs": [("Ratio A", "x2"), ("Ratio B", "x7"), ("Fine C", 700), ("Level B", 0), ("Level A", 30),
                           ("Level D", 100), ("Pan A", -100), ("Pan C", 100), ("Sustain A", 0), ("Sustain C", 100),
                           ("Vel Sens A", 100), ("Key Scale C", 100), ("Ratio D", "x0.5"), ("Fine A", -1200)],
        "matrix": [("Mod 1 Src", "LFO 1"), ("Mod 1 Dst", "Level A"), ("Mod 1 Amt", 100), ("LFO1 Shape", "Square"),
                   ("LFO1 Rate", 8), ("Mod 2 Src", "LFO 2"), ("Mod 2 Dst", "Pan"), ("Mod 2 Amt", -100),
                   ("Mod 1 Dst", "Cutoff"), ("Mod 1 Src", "Off"), ("Mod 2 Src", "Off")],
        "voice_mode": [("Mode", "Mono"), ("Mode", "Legato"), ("Mode", "Poly")],
        "drift": [("Drift", 100), ("Drift", 0), ("Drift", 45), ("Drift", 100), ("Drift", 0)],
    }
    # Nothing moves: the floor the moves are judged against, and the positive controls' carrier.
    _, control = render("clicks_idle", *tine_keys(), sets=SMOOTH, notes=SMOOTH_NOTES, seconds=8.0, note_len=7.8)
    r, t, lvl = click_metric(control, 1.4)
    report("clicks_idle", r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl)
    dt = 0.6
    for name, pairs in groups.items():
        secs = 1.5 + dt * len(pairs) + 1.0
        _, x = render("clicks_" + name, *moves(1.5, dt, pairs), *tine_keys(), sets=SMOOTH, notes=SMOOTH_NOTES, seconds=secs,
                      note_len=secs - 0.2)
        r, t, lvl = move_clicks(x, [1.5 + dt * i for i in range(len(pairs))])
        report("clicks_" + name, r < 4.0, moves=len(pairs), worst_ratio=r, at_s=t, level_db_re_rms=lvl)

    # Program changes while a chord sounds: the old voices fade in 8 ms on the old sound, the
    # new program waits for the next note (0.4 s later, outside the judged window). Five programs
    # of the old bank, by name.
    ev = ["0:on:36:100", "0:on:43:100", "0:on:48:100"]
    t, changes = 1.5, []
    for name in ("BRASS Brass Rise", "KEYS Drawbars", "BELL Glass Bell", "PAD Nebula Pad", TINE_KEYS):
        ev += ["%.2f:prog:%d" % (t, program_index(name)), "%.2f:on:36:100" % (t + 0.4), "%.2f:on:43:100" % (t + 0.4)]
        changes.append(t)
        t += 1.0
    _, x, _ = score("clicks_program_change", ev, sets=SMOOTH, seconds=t + 0.5, program=program_index(TINE_KEYS))
    r, tt, lvl = move_clicks(x, changes, settle=0.05)
    report("clicks_program_change", r < 4.0, changes=len(changes), worst_ratio=r, at_s=tt, level_db_re_rms=lvl)

    # Positive controls (as Helix): a 0.04 dB gain step at a peak of the idle render, and a
    # single -60 dBFS tick, must both be found by both detectors.
    a = int(5.5 * SR)
    at = a + int(np.argmax(np.abs(control[a:a + SR // 50, 0])))
    stepped = control.copy()
    stepped[at:] *= 0.995
    ticked = control.copy()
    ticked[at, 0] += 1e-3
    for label, y in (("gain_step_0.04dB", stepped), ("one_sample_1e-3", ticked)):
        r1, t1, _ = click_metric(y, 1.4)
        r2, _, _ = move_clicks(y, [at / SR])
        report("clicks_detects_" + label, r1 > 5.0 and abs(t1 - at / SR) < 0.005 and r2 > 5.0,
               running_ratio=r1, at_s=t1, per_move_ratio=r2)


# --------------------------------------------------------------------------- alias floor


def alias_floor(x, f0, t0=0.2, t1=1.2, top=16000.0):
    """Strongest spectral line below `top` that is not a harmonic of f0, against the strongest.
    A 4-term Blackman-Harris window (sidelobes -92 dB), so the harmonics' own skirts do not read
    as aliases; +-25 Hz around each harmonic is the harmonic (a decaying note widens its line)."""
    y = seg(mono(x), t0, t1)
    n = len(y)
    k = np.arange(n) / (n - 1)
    w = (0.35875 - 0.48829 * np.cos(2 * np.pi * k) + 0.14128 * np.cos(4 * np.pi * k)
         - 0.01168 * np.cos(6 * np.pi * k))
    nfft = 1 << int(np.ceil(np.log2(n * 2)))
    sp = np.abs(np.fft.rfft(y * w, nfft))
    fr = np.fft.rfftfreq(nfft, 1.0 / SR)
    m = (fr > 30) & (fr < top)
    harm = np.zeros_like(fr, dtype=bool)
    for k in range(1, int(top / f0) + 2):
        harm |= np.abs(fr - k * f0) < max(25.0, 0.004 * k * f0)
    total = db(sp[m].max())
    other = sp[m & ~harm]
    return (db(other.max()) - total) if len(other) else -240.0


def check_alias():
    worst, where, rows = -240.0, "", []
    for note in (60, 72, 84, 96, 103):
        _, x = render("alias_tine_keys_%d" % note, *tine_keys(), sets=["Spread=0"], notes=note, velocity=127,
                      seconds=1.3)
        a = alias_floor(x, hz(note))
        rows.append("%d:%.0f" % (note, a))
        if a > worst:
            worst, where = a, note
    report("alias_floor_tine_keys", worst < -60.0, worst_db=worst, at_note=where, by_note=" ".join(rows))
    worst, rows = -240.0, []
    for w in ("Saw", "Square", "Tri", "Half"):
        for note in (84, 96, 103):
            _, x = render("alias_%s_%d" % (w, note), sets=CLEAN + ["Wave A=" + w], notes=note, velocity=127, seconds=1.3)
            a = alias_floor(x, hz(note))
            worst = max(worst, a)
            rows.append("%s%d:%.0f" % (w, note, a))
    report("alias_floor_table_waves", worst < -70.0, worst_db=worst, by_wave=" ".join(rows))


# --------------------------------------------------------------------------- bounded and programs


def check_bounded():
    sets = ["Algorithm=Organ", "Wave A=Square", "Wave B=Saw", "Wave C=Square", "Wave D=Saw", "Level A=100",
            "Level B=100", "Level C=100", "Level D=100", "Resonance=100", "Filter=LP 12", "Output=-24",
            "Sustain A=100", "Sustain B=100", "Sustain C=100", "Sustain D=100"]
    sweep = moves(0.5, 0.25, [("Cutoff", c) for c in (100, 200, 400, 800, 1600, 3200, 6400, 12800, 19000, 60, 2000)])
    stats, x = render("bounded_reso100", *sweep, sets=sets, notes="36,40,43,48,52,55,60,64", velocity=127, seconds=4.0)
    peak = stats["peak_db"]
    dc = float(np.abs(np.mean(x, axis=0)).max())
    report("bounded_resonance_100", stats["nonfinite"] == 0 and peak < -3.0 and dc < 0.01, peak_db_at_output_minus24=peak,
           dc=dc)
    for ft in ("BP", "HP", "LP 24"):
        stats, _ = render("bounded_reso100_" + ft.replace(" ", ""), *sweep, sets=sets + ["Filter=" + ft],
                          notes="36,40,43,48,52,55,60,64", velocity=127, seconds=4.0)
        report("bounded_resonance_100_" + ft.replace(" ", ""), stats["nonfinite"] == 0 and stats["peak_db"] < -3.0,
               peak_db_at_output_minus24=stats["peak_db"])
    # Init's only carrier turned down under a held note: the filter rings down to exactly zero
    # and never passes through the denormal range (host_sim's sweep found this).
    _, x, _ = score("bounded_ring_down", ["0:on:60:100", "0.12:set:Level A=0", "0.55:off:60"], seconds=0.6)
    a = np.abs(x)
    tiny = int(((a > 0) & (a < 1e-30)).sum())
    report("bounded_ring_down_no_tiny_samples", tiny == 0, tiny_samples=tiny,
           smallest_nonzero=float(a[a > 0].min()) if (a > 0).any() else 0.0)


BROWSE_CHORD = (48, 55, 60, 64, 67, 72)
BROWSE_STEP = 0.12


def first_nonfinite_s(x):
    bad = ~np.isfinite(x).all(axis=1)
    return float(np.argmax(bad)) / SR if bad.any() else -1.0


def check_browse():
    """Every program in order while a chord is held, as tools/rtcheck plays them: the program
    changes, the chord is struck again 0.12 s later, the next program 0.12 s after that."""
    names = [p["name"] for p in bank()[0]]
    ev, t = ["0:on:%d:100" % n for n in BROWSE_CHORD], 0.0
    for i in range(len(names)):
        ev.append("%.4f:prog:%d" % (t, i))
        t += BROWSE_STEP
        ev += ["%.4f:off:%d" % (t, n) for n in BROWSE_CHORD]
        ev += ["%.4f:on:%d:%d" % (t, n, 40 + i % 80) for n in BROWSE_CHORD]
        t += BROWSE_STEP
    for block in (32, 128, 512):
        stats, x, _ = score("browse_b%d" % block, ev, seconds=t + 0.3, block=block)
        at = first_nonfinite_s(x)
        where = names[min(int(at / (2 * BROWSE_STEP)), len(names) - 1)] if at >= 0 else "-"
        report("browse_programs_b%d" % block, stats["nonfinite"] == 0, programs=len(names),
               nonfinite=stats["nonfinite"], first_at_s=at, first_in=where, peak_db=stats["peak_db"])


def check_filter_seeds():
    """The filter's coefficients are refined from the last sample's value: the two ways 1.0.0 let
    that value go stale stay finite. LP 24 after the cutoff moved under LP 12 (its second section
    was not kept up meanwhile), and a note landing in a short chunk after the cutoff moved in
    silence (the voices not sounding jumped the whole way in one sample)."""
    _, x, _ = score("seeds_lp12_sweep_lp24", ["0:on:60:100", "0:on:64:100", "1.0:set:Cutoff=20000",
                                              "1.5:set:Filter=LP 24"], sets=["Cutoff=200", "Filter=LP 12"],
                    seconds=2.5)
    bad = int((~np.isfinite(x)).sum())
    report("seeds_lp24_after_lp12_sweep", bad == 0, nonfinite=bad, first_at_s=first_nonfinite_s(x))
    worst = 0
    for late in (31, 28, 24):                 # the note's first chunk: 1, 4 and 8 samples long
        at = (110240 + late) / SR             # 110240 = 3445 blocks of 32
        _, x, _ = score("seeds_silent_cutoff_%d" % late, ["0:on:60:100", "0.1:off:60", "2.0:set:Cutoff=20000",
                                                         "%.7f:on:64:100" % at], sets=["Cutoff=200"], seconds=3.0,
                        block=32)
        worst = max(worst, int((~np.isfinite(x)).sum()))
    report("seeds_short_chunk_after_silent_cutoff_move", worst == 0, nonfinite_worst=worst, first_chunks="1,4,8")


# The nine programs of the bank before Init, by their new names: with Init, the ones played at
# every block size.
OLD_BANK = ("KEYS Tine Keys", "BELL Glass Bell", "BASS Rubber Bass", "BRASS Brass Rise", "BELL Mallet Drop",
            "PAD Nebula Pad", "PERC Static Kit", "KEYS Drawbars", "LEAD Solar Lead")

# The loudness window around the bank's median. A Mono or Legato program plays one note of the
# 4-note chord where a Poly one plays four (6 dB), and a hit, a pluck and a held pad measured at
# their loudest 100 ms differ by a few dB more as people hear them; past 9 dB a program would be
# heard as a level mistake next to its neighbours.
LOUDNESS_WINDOW_DB = 9.0


def check_programs():
    progs, _ = bank()
    names = [p["name"] for p in progs]
    full = {0} | {names.index(n) for n in OLD_BANK}
    loud = []
    for i, name in enumerate(names):
        peak, dc, quiet, nonfinite = -240.0, 0.0, 0.0, 0
        for block in ((32, 128, 512) if i in full else (128,)):
            stats, x = render("prog%d_b%d" % (i, block), "--program", str(i), notes="48,55,60,64", seconds=4.0,
                              note_len=2.5, block=block)
            peak, nonfinite = max(peak, stats["peak_db"]), nonfinite + stats["nonfinite"]
            dc, quiet = max(dc, abs(stats["dc"])), min(quiet, stats["rms_db"])
            if block == 128:
                loud.append(loudness(x))
        # Eight notes at full velocity must stay under 0 dBFS too.
        stats8, _ = render("prog%d_8notes" % i, "--program", str(i), notes="36,43,48,55,60,64,67,72", velocity=127,
                           seconds=3.0, note_len=2.0)
        nonfinite += stats8["nonfinite"]
        ok = nonfinite == 0 and peak < 0.0 and stats8["peak_db"] < 0.0 and dc < 0.01 and quiet > -60.0
        report("program_%03d_%s" % (i, name.replace(" ", "_")), ok, blocks=3 if i in full else 1, peak_db=peak,
               peak_8_notes_vel127_db=stats8["peak_db"], rms_db=quiet, dc=dc, loudness=loud[-1])
    med = float(np.median(loud))
    off = np.array(loud) - med
    k_lo, k_hi = int(np.argmin(off)), int(np.argmax(off))
    report("programs_loudness_window", np.abs(off).max() <= LOUDNESS_WINDOW_DB, median=med,
           window_db=LOUDNESS_WINDOW_DB, quietest="%s %+.1f" % (names[k_lo], off[k_lo]),
           loudest="%s %+.1f" % (names[k_hi], off[k_hi]), within_3_db=int((np.abs(off) <= 3.0).sum()),
           within_6_db=int((np.abs(off) <= 6.0).sum()))


# --------------------------------------------------------------------------- CPU

EIGHT = "48,52,55,59,60,64,67,71"


def cpu_of(name, sets, runs=3, seconds=10.0, args=()):
    """The render harness's CPU figure for an 8-note chord, the best of `runs` (the least disturbed
    by whatever else the machine does)."""
    best = None
    for i in range(runs):
        stats, _ = render("%s_%d" % (name, i), *args, sets=sets, notes=EIGHT, seconds=seconds, note_len=seconds)
        best = stats["cpu_pct"] if best is None else min(best, stats["cpu_pct"])
    return best


def check_cpu():
    init = cpu_of("cpu_init", [])
    report("cpu_init_8_notes", init < 0.3, cpu_pct=init, budget=0.3)
    tine = cpu_of("cpu_tine_keys", [], args=tine_keys())
    report("cpu_tine_keys_8_notes", tine < 0.3, cpu_pct=tine, budget=0.3)
    drift = cpu_of("cpu_init_drift", ["Drift=100"])
    report("cpu_init_drift_100_8_notes", drift < 0.3, cpu_pct=drift, budget=0.3)

    # Every program once, then the five costliest again, best of three.
    names = [p["name"] for p in bank()[0]]
    once = [(cpu_of("cpu_prog%d" % i, [], runs=1, seconds=4.0, args=["--program", str(i)]), i)
            for i in range(len(names))]
    top = sorted(once, reverse=True)[:5]
    costs = sorted(((cpu_of("cpu_prog%d_best" % i, [], args=["--program", str(i)]), i) for _, i in top), reverse=True)
    c, i = costs[0]
    report("cpu_costliest_program_8_notes", c < 0.6, cpu_pct=c, budget=0.6, program=names[i],
           next=" ".join("%s:%.3f" % (names[j].replace(" ", "_"), cj) for cj, j in costs[1:]),
           bank_median=float(np.median([o for o, _ in once])))

    # The search over Tine Keys, all four operators sounding, as it was written on the default
    # program before Init.
    noise = mod_sets(1, "Noise", "Cutoff", 50) + mod_sets(2, "Noise", "Pitch", 50)
    worst, where = 0.0, ""
    # The three cost classes of wave: polynomial sine, table (Saw, Square, Tri, Half alike),
    # noise; every algorithm.
    for algo in GRAPHS:
        for w in ("Sine", "Saw", "Noise"):
            sets = ["Algorithm=" + algo] + ["Wave %s=%s" % (op, w) for op in OPS] + noise
            c = cpu_of("cpu_%s_%s" % (algo, w), sets, runs=1, seconds=4.0, args=tine_keys())
            if c > worst:
                worst, where = c, "%s %s" % (algo, w)
    algo, w = where.split()
    # The candidate, then everything else that can be added on top of it.
    heavy = (["Algorithm=" + algo] + ["Wave %s=%s" % (op, w) for op in OPS] + noise +
             mod_sets(3, "Noise", "Reso", 50) + mod_sets(4, "Noise", "Index", 50) + mod_sets(5, "Noise", "Level A", 50) +
             mod_sets(6, "Noise", "Pan", 50) + mod_sets(7, "Noise", "Feedback", 50) + mod_sets(8, "LFO 1", "Amp", 50) +
             ["Mode B=Fold", "Mode A=Ring", "Filter=LP 24", "Drift=100"])
    worst_all = cpu_of("cpu_worst", heavy, args=tine_keys())
    report("cpu_worst_case", worst_all < 0.6, cpu_pct=worst_all, budget=0.6,
           settings="%s, %s waves, Noise into Cutoff Pitch Reso Index Level Pan Feedback, Ring/Fold, LP 24, Drift 100" %
           (algo, w),
           grid_worst=worst)


def check_steal():
    """Eight held keys and a ninth: Released drops the ninth; Oldest, Newest, Quietest, Lowest and
    Highest each silence the key they name; Poly 2 plays a repeated key on its own voice."""
    order = [53, 48, 60, 55, 50, 59, 52, 57]
    vels = {55: 30}
    base = CLEAN + ["Level A=40", "Vel Sens A=100"]

    def present(x, notes):
        y = seg(mono(x), 1.3, 1.8) * np.hanning(int(0.5 * SR))
        sp = np.abs(np.fft.rfft(y))
        f = np.fft.rfftfreq(len(y), 1.0 / SR)
        return {n: db(sp[np.argmin(np.abs(f - hz(n)))] / sp.max()) for n in notes}

    def held(extra):
        ev = []
        for i, n in enumerate(order):
            ev += ["%g:on:%d:%d" % (0.02 * i, n, vels.get(n, 100)), "2:off:%d" % n]
        return ev + extra

    expect = {"Released": 72, "Oldest": 53, "Newest": 57, "Quietest": 55, "Lowest": 48, "Highest": 60}
    for mode, gone in expect.items():
        _, x, _ = score("steal_" + mode, held(["1:on:72:100", "2:off:72"]), sets=base + ["Steal=" + mode], seconds=2.0)
        lv = present(x, order + [72])
        silent = [n for n in lv if lv[n] < -40.0]
        report("steal_" + mode.lower(), silent == [gone], silent=silent, expected=gone)
    for mode, cut in (("Poly 2", False), ("Poly", True)):
        _, x, _ = score("steal_repeat", held(["1:on:55:100"]), sets=base + ["Steal=Oldest", "Mode=" + mode], seconds=2.0)
        lv = present(x, [53])
        report("steal_repeat_" + mode.replace(" ", "").lower(), (lv[53] < -40.0) == cut, oldest_db=lv[53])


# --------------------------------------------------------------------------- dice

# What a roll never touches: how loud the plugin is, how it is played and where it sits on the
# keyboard, and the dice's own mode.
DICE_KEEP = ("Output", "Mode", "Transpose", "Bend", "Steal", "Dice Mode")
DICE_CHORD = [e for n in (48, 55, 60, 64) for e in ("0.3:on:%d:100" % n, "2.3:off:%d" % n)]
DICE_LOUDNESS_DB = 10.0


def is_motion(name):
    return name.startswith(("LFO1 ", "LFO2 ", "Mod Attack", "Mod Decay", "Mod Sustain", "Mod Release")) or \
        name in ("Env Amt", "Drift") or re.match(r"Mod \d ", name) is not None


def check_dice():
    """Dice pressed while nothing plays, then a chord: in every mode the patch changes where the
    mode says and nowhere else, the button springs back, and the result sounds, finite, under
    0 dBFS and within 10 dB of the patch it was rolled from. Each roll lands at a different
    sample, so each draws a different patch. From Init in every mode, and from Rubber Bass
    (Output +7, Mono, Transpose -12) in All and Nudge, where keeping those is not keeping the
    defaults."""
    meta = params_meta()
    params = [m for m in meta["params"] if not is_viz(m)]
    rubber = program_index("BASS Rubber Bass")
    cases = [(m, None) for m in ("All", "Sound", "Motion", "Nudge")] + [("All", rubber), ("Nudge", rubber)]
    for mode, prog in cases:
        label = mode.lower() + ("" if prog is None else "_from_rubber_bass")
        start = dump(["Dice Mode=" + mode], program=prog)
        _, ref, _ = score("dice_%s_ref" % label, DICE_CHORD, sets=["Dice Mode=" + mode], program=prog, seconds=2.8)
        ref_loud = loudness(ref)
        worst, nonfinite, kept, wrong, spring, moved, step = -240.0, 0, [], [], [], [], (0.0, "")
        louds, patches = [], set()
        for k in range(8):
            stats, x, _ = score("dice_%s_%d" % (label, k), ["%g:set:Dice=@1" % (0.05 + 0.0113 * k)] + DICE_CHORD,
                                sets=["Dice Mode=" + mode], program=prog, seconds=2.8, dump_end=True)
            after = {d["name"]: d for d in stats["params"]}
            worst = max(worst, stats["peak_db"])
            nonfinite += stats["nonfinite"]
            louds.append(loudness(x) - ref_loud)
            changed = [m["name"] for m in params if abs(after[m["name"]]["value"] - start[m["name"]]["value"]) > 1e-6]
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
            patches.add(tuple(round(after[m["name"]]["value"], 6) for m in params))
        ok = (nonfinite == 0 and worst < 0.0 and max(abs(l) for l in louds) <= DICE_LOUDNESS_DB and not kept and
              not wrong and not spring and len(patches) == 8 and min(moved) >= (3 if mode == "Nudge" else 10))
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + label, ok, worst_peak_dbfs=worst, loudness_vs_start_db="%+.1f..%+.1f" % (min(louds), max(louds)),
               nonfinite=nonfinite, params_moved="%d..%d" % (min(moved), max(moved)), distinct=len(patches),
               kept_moved=",".join(sorted(set(kept))) or 0, outside_mode=",".join(sorted(set(wrong))[:6]) or 0,
               sprang_back=8 - len(spring), **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))


# --------------------------------------------------------------------------- drift and 1.0.0


def drift_cents(x, f, edge=1.0):
    """Cents of the partial near f, against f: band-passed +-1.5 st, Hilbert phase, smoothed over
    20 ms, `edge` seconds trimmed at both ends."""
    sos = butter(4, [f * 2 ** (-1.5 / 12), f * 2 ** (1.5 / 12)], "bandpass", fs=SR, output="sos")
    b = sosfilt(sos, sosfilt(sos, mono(x))[::-1])[::-1]
    fi = np.diff(np.unwrap(np.angle(hilbert(b)))) * SR / (2 * np.pi)
    k = int(0.02 * SR)
    fi = np.convolve(fi, np.ones(k) / k, mode="same")[int(edge * SR):-int(edge * SR)]
    return 1200.0 * np.log2(fi / f)


def check_drift():
    held = 30.0
    rms_at, peak_at = {}, {}
    for d in (0, 25, 50, 100):
        _, x = render("drift_%d" % d, sets=["Drift=%d" % d], notes="69", seconds=held, note_len=held)
        c = drift_cents(x, hz(69))
        rms_at[d], peak_at[d] = float(np.sqrt(np.mean(c ** 2))), float(np.abs(c).max())
    r100 = rms_at[100]
    report("drift_0_in_tune", peak_at[0] < 0.05, peak_ct=peak_at[0])
    report("drift_cents_rms", 7.0 < r100 < 13.0 and peak_at[100] < 26.0 and abs(rms_at[50] / r100 - 0.5) < 0.05 and
           abs(rms_at[25] / r100 - 0.25) < 0.05, rms_ct_25=rms_at[25], rms_ct_50=rms_at[50], rms_ct_100=r100,
           peak_ct_100=peak_at[100], seconds=held - 2.0)
    # Two voices of a fifth, and two operators of one voice (Organ: A x1 and B x1.5 both sounding).
    _, x = render("drift_voices", sets=["Drift=100"], notes="60,67", seconds=held, note_len=held)
    a, b = drift_cents(x, hz(60)), drift_cents(x, hz(67))
    corr = float(np.corrcoef(a, b)[0, 1])
    report("drift_voices_on_their_own", abs(corr) < 0.5 and min(np.std(a), np.std(b)) > 5.0, correlation=corr,
           std_ct="%.1f %.1f" % (np.std(a), np.std(b)))
    _, x = render("drift_operators", sets=["Drift=100", "Algorithm=Organ", "Level B=100", "Ratio B=x1.5"], notes="60",
                  seconds=held, note_len=held)
    a, b = drift_cents(x, hz(60)), drift_cents(x, 1.5 * hz(60))
    corr = float(np.corrcoef(a, b)[0, 1])
    report("drift_operators_on_their_own", abs(corr) < 0.5 and min(np.std(a), np.std(b)) > 5.0, correlation=corr,
           std_ct="%.1f %.1f" % (np.std(a), np.std(b)))
    # The whole bank at Drift 100: finite, under 0 dBFS, every program still sounding.
    worst, bad = -240.0, []
    for i, p in enumerate(bank()[0]):
        stats, _ = render("prog%d_drift100" % i, "--program", str(i), sets=["Drift=100"], notes="48,55,60,64",
                          seconds=2.5, note_len=2.0)
        worst = max(worst, stats["peak_db"])
        if stats["nonfinite"] or stats["peak_db"] >= 0.0 or stats["rms_db"] < -60.0:
            bad.append(p["name"])
    report("drift_100_every_program", not bad, programs=len(bank()[0]), loudest_peak_db=worst,
           failed=";".join(bad[:4]) or "-")


V100_COMMIT = "7c6e7f2"                       # "Peacock plugins 1.0.0"
V100_DIR = os.path.join(ROOT, "plugins", "Orbit", "build", "v1.0.0")


def v100_lib():
    """Orbit as 1.0.0 shipped it: plugins/Orbit and shared/ at V100_COMMIT, taken with git archive
    (the working tree and the index are not touched) into build/v1.0.0 and built natively once."""
    lib = os.path.join(V100_DIR, "plugins", "Orbit", "build", "native", os.path.basename(LIB))
    if not os.path.isfile(lib):
        shutil.rmtree(V100_DIR, ignore_errors=True)
        os.makedirs(V100_DIR)
        tar = subprocess.run(["git", "-C", ROOT, "archive", V100_COMMIT, "plugins/Orbit", "shared"],
                             stdout=subprocess.PIPE, check=True).stdout
        subprocess.run(["tar", "-x", "-C", V100_DIR], input=tar, check=True)
        subprocess.run([sys.executable, os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk", "tools", "build.py"),
                        os.path.join(V100_DIR, "plugins", "Orbit"), "--target", "native", "--no-ui", "--no-validate"],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=True)
    return lib


def render_with(lib, name, args):
    """tools/render on a given build; returns the stereo samples exactly as written (float32)."""
    path = os.path.join(OUT_DIR, name + ".wav")
    p = subprocess.run([RENDER, lib, "--out", path] + list(args), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("render failed: %s" % p.stderr)
    x = wavfile.read(path)[1]
    if not KEEP:
        os.remove(path)
    return x


def check_v100():
    old = v100_lib()
    with open(os.path.join(os.path.dirname(os.path.dirname(old)), "params.json")) as f:
        old_programs = json.load(f)["programs"]
    names = [p["name"] for p in bank()[0]]
    plays = {"chord_block128": ["--notes", "48,55,60,64", "--seconds", "4", "--note-len", "2.5", "--block", "128"],
             "8notes_vel127_block512": ["--notes", "36,43,48,55,60,64,67,72", "--velocity", "127", "--seconds", "3",
                                        "--note-len", "2", "--block", "512"]}
    worst, differ, compared = 0.0, [], 0
    for i in range(len(old_programs)):
        for label, args in plays.items():
            a = render_with(old, "v100_old_%d_%s" % (i, label), ["--program", str(i)] + args)
            b = render_with(LIB, "v100_new_%d_%s" % (i, label), ["--program", str(i)] + args)
            d = float(np.abs(a.astype(np.float64) - b).max()) if a.shape == b.shape else float("inf")
            worst, compared = max(worst, d), compared + 1
            if d != 0.0:
                differ.append("%s/%s" % (old_programs[i], label))
    report("v100_programs_bit_identical", not differ and old_programs == names, programs=len(old_programs),
           renders_compared=compared, max_abs_difference=worst, same_names=old_programs == names,
           differ=";".join(differ[:4]) or "-")
    # Positive control: the comparison sees Drift at 1 %.
    args = ["--program", str(program_index(TINE_KEYS))] + plays["chord_block128"]
    a = render_with(old, "v100_control_old", args)
    b = render_with(LIB, "v100_control_new", args + ["--set", "Drift=1"])
    d = float(np.abs(a.astype(np.float64) - b).max())
    report("v100_control_drift_1_differs", d > 0.0, max_abs_difference=d)


def check_v100_state():
    old = v100_lib()
    meta = params_meta()
    rng = np.random.default_rng(1)
    every = ["%s=@%.6f" % (m["name"], rng.uniform()) for m in meta["params"]
             if not is_viz(m) and m["name"] not in ("Dice", "Drift")]          # Dice would roll; Drift is new
    cases = [("init", None, []),
             ("tine_keys_played", program_index(TINE_KEYS),
              ["Steal=Oldest", "Dice Mode=Motion", "Cutoff=2345", "Mod 3 Src=LFO 2", "Mod 3 Dst=Index", "Mod 3 Amt=-37"]),
             ("every_parameter", None, every),
             ("last_program", len(bank()[0]) - 1, [])]
    failed, worst_audio = [], 0.0
    for label, prog, sets in cases:
        state = os.path.join(OUT_DIR, "v100_state_%s.bin" % label)
        args = (["--program", str(prog)] if prog is not None else []) + _sets(sets)
        p_old = subprocess.run([SCORE, old, "--dump", "--save-state", state] + args, stdout=subprocess.PIPE,
                               text=True, check=True)
        p_new = subprocess.run([SCORE, LIB, "--dump", "--load-state", state], stdout=subprocess.PIPE, text=True,
                               check=True)
        was = {d["name"]: d["value"] for d in json.loads(p_old.stdout)}
        now = {d["name"]: d["value"] for d in json.loads(p_new.stdout)}
        lost = [n for n in was if not is_viz(meta["params"][[m["name"] for m in meta["params"]].index(n)])
                and now.get(n) != was[n]]
        wav = []
        for tag, lib in (("old", old), ("new", LIB)):
            path = os.path.join(OUT_DIR, "v100_state_%s_%s.wav" % (label, tag))
            subprocess.run([SCORE, lib, "--load-state", state, "--seconds", "1.4", "--out", path] + RECALL_CHORD,
                           stdout=subprocess.PIPE, check=True)
            wav.append(wavfile.read(path)[1].astype(np.float64))
        da = float(np.abs(wav[0] - wav[1]).max())
        worst_audio = max(worst_audio, da)
        if lost or now.get("Drift") != 0.0 or da != 0.0 or rms(wav[0]) == 0.0:
            failed.append("%s(%s)" % (label, ",".join(lost[:3]) or "audio"))
    report("v100_state_loads", not failed, states=len(cases), every_parameter_moved=len(every),
           worst_sample_delta=worst_audio, failed=";".join(failed) or "-")


CHECKS = {
    "steal": check_steal,
    "algorithms": check_algorithms,
    "ratios": check_ratios,
    "modes": check_modes,
    "envelopes": check_envelopes,
    "velkey": check_velkey,
    "matrix": check_matrix,
    "noise": check_noise,
    "lfosync": check_lfosync,
    "voicing": check_voicing,
    "pedal": check_pedal,
    "bend": check_bend,
    "controllers": check_controllers,
    "recall": check_recall,
    "program_0": check_program_0,
    "keeps": check_keeps,
    "names": check_names,
    "distinct": check_distinct,
    "clicks": check_clicks,
    "alias": check_alias,
    "bounded": check_bounded,
    "browse": check_browse,
    "seeds": check_filter_seeds,
    "programs": check_programs,
    "cpu": check_cpu,
    "dice": check_dice,
    "drift": check_drift,
    "v100": check_v100,
    "v100_state": check_v100_state,
}


def main():
    global OUT_DIR, KEEP
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--keep", default="")
    a = ap.parse_args()
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="orbit_check_")
    KEEP = bool(a.keep)
    os.makedirs(OUT_DIR, exist_ok=True)
    build_score()
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Renders in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
