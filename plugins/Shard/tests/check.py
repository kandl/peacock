#!/usr/bin/env python3
"""Shard sound checks: the C++ regression tests (0.1.1's and 1.0's), then measurements
of renders through tests/fx_host.cpp (a fixed input, the transport playing from sample 0) and
tools/render/render (CPU).

Run from anywhere with the workspace venv:
    .venv/bin/python -I plugins/Shard/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

  regression  tests/regression.cpp under AddressSanitizer and UBSan: 0.1.1's timing (host clock
              jitter, block sizes, seeks, loops), Freeze, bounds, and the 1.0 edits
  clicks      every kind of edit at Mutation 100 on a smooth pad and a sine, every control
              moved while edits play, Freeze in and out, and a walk through the bank: no
              broadband step anywhere (the 9 kHz detector Cryo uses)
  tempo       ratchets of a click land on the host's grid at 90, 137.3 and 174 bpm, to the sample
  transport   stopped, the output is the input; after Play the second grid step can already
              ratchet (the first has no audio of the new take behind it, so it plays dry)
  freeze      Freeze holds a loop after the input stops, at a steady level
  bounded     at the most extreme settings of every edit, no output peak more than 1 dB over the
              input's; the output RMS at most 4 dB over the input's (a ratchet of eight kicks in a
              beat is denser than one kick, not amplified)
  viz         the Viz values move: grid position steps with the beat, the event shows edits,
              the level follows the output
  init        program 0 is Init and equals the defaults; its edits are clearly there; a program
              change keeps the Dice Mode
  recall      every program loads all its values whatever was loaded before, the same values set
              by name land the same, and both render the same samples
  programs    every program on 16 s of the fixed input (its three bars played on): finite, under
              0 dBFS, no DC, edits audible, the output within LOUDNESS_DB of the bank median; a
              Freeze toggle; blocks 32 and 512
  distinct    every pair of programs differs in at least two parameters
  cpu         Init and the costliest programs measured with tools/render, as the README does
  dice        each Dice Mode rolls only its group, never the kept parameters, springs back, and
              every roll sounds within DICE_RMS_DB of Init on the same input
"""
import argparse
import itertools
import json
import os
import re
import subprocess
import sys
import tempfile

import numpy as np
from scipy.ndimage import median_filter
from scipy.signal import butter, sosfilt

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Shard", "build", "native",
                   "shard.dylib" if sys.platform == "darwin" else "shard.so")
SR = 44100
SECONDS = 6.0
# The output level of every program within this many dB of the bank median.
LOUDNESS_DB = 4.0
# A roll's output RMS within this many dB of Init's on the same input.
DICE_RMS_DB = 8.0
# The click detector's limit: a 1 ms frame's 9 kHz content against its +-40 ms neighbourhood.
CLICK_RATIO = 4.0

# The Dice groups, as the README documents them.
SOUND = {"Repeats", "Grid", "Pitch", "Pitch Mode", "Decay", "Gate", "Filter", "Drift", "Tone", "Edge"}
MOTION = {"Mutation", "Reverse", "Stop", "Smear", "Scatter", "Seed"}
KEEP = {"Output", "Mix", "Freeze", "Dice Mode"}

OUT_DIR = None
HOST = None
INPUT = None
INPUT_X = None
KEEP_RENDERS = False
results = []


def db(x):
    return 20.0 * np.log10(max(float(x), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


def seg(x, t0, t1):
    return x[int(t0 * SR):int(t1 * SR)]


def report(name, ok, **numbers):
    results.append((name, ok, numbers))

    def f(v):
        if isinstance(v, float):
            return "%.4g" % v
        if isinstance(v, (list, tuple)):
            return "[" + ", ".join(f(u) for u in v) + "]"
        return str(v)

    print("%-34s %s  %s" % (name, "PASS" if ok else "FAIL", "  ".join("%s=%s" % (k, f(v)) for k, v in numbers.items())),
          flush=True)


# ----------------------------------------------------------------------------------- harness

def build_host():
    global HOST
    HOST = os.path.join(OUT_DIR, "fx_host")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(SDK, "framework"),
                    os.path.join(HERE, "fx_host.cpp"), "-o", HOST], check=True)


def write_raw(name, x):
    path = os.path.join(OUT_DIR, name + ".f32")
    np.asarray(x, dtype=np.float32).tofile(path)
    return path


def make_input():
    """The fixed input, 6 s at 120 bpm: a drum loop (kick, snare, eighth hats) over a held
    Cmaj7 pad of band-limited saws, slightly detuned between the channels, peaking at -6 dBFS.
    Deterministic; the same as Cryo's and Iris's."""
    global INPUT, INPUT_X
    n = int(SECONDS * SR)
    t = np.arange(n) / SR
    rng = np.random.default_rng(7)
    x = np.zeros((n, 2))
    step = int(0.125 * SR)
    for k in range(n // step):
        a = k * step
        tt = np.arange(min(int(0.4 * SR), n - a)) / SR
        if k % 8 in (0, 3, 4):
            f = 45.0 + 90.0 * np.exp(-tt * 30.0)
            x[a:a + len(tt)] += (0.7 * np.sin(2 * np.pi * np.cumsum(f) / SR) * np.exp(-tt * 7.0))[:, None]
        if k % 8 in (2, 6):
            body = 0.25 * np.sin(2 * np.pi * 185.0 * tt) * np.exp(-tt * 25.0)
            x[a:a + len(tt)] += (body + 0.3 * rng.standard_normal(len(tt)) * np.exp(-tt * 18.0))[:, None]
        hat = np.diff(rng.standard_normal(len(tt) + 1)) * 0.08 * np.exp(-tt * 60.0)
        x[a:a + len(tt), 0] += hat
        x[a:a + len(tt), 1] += 0.8 * hat
    env = np.minimum(1.0, t / 0.05)
    for c, detune in ((0, 1.002), (1, 0.998)):
        for hz in (130.81, 164.81, 196.0, 246.94):
            f0 = hz * detune
            for h in range(1, int(8000 / f0)):
                x[:, c] += 0.05 * env * np.sin(2 * np.pi * f0 * h * t + 0.3 * h) / h
    x *= 10 ** (-6.0 / 20) / np.abs(x).max()
    INPUT = write_raw("input", x)
    INPUT_X = x


_SMOOTH = {}


def smooth_input(kind, seconds=12.0):
    """Inputs for the click detector, with nothing above 400 Hz and no step anywhere: a pad of
    four sines (G3 B3 D4 G4, each channel its own phases, slowly swelling) or a 220 Hz sine."""
    if kind not in _SMOOTH:
        t = np.arange(int(seconds * SR)) / SR
        if kind == "pad":
            swell = 0.85 + 0.15 * np.sin(2 * np.pi * 0.3 * t)
            chans = [sum(0.07 * np.sin(2 * np.pi * f * t + k + ph) for k, f in enumerate((196.0, 246.94, 293.66, 392.0)))
                     * swell for ph in (0.0, 1.3)]
            x = np.stack(chans, axis=1)
        else:
            y = 0.3 * np.sin(2 * np.pi * 220.0 * t)
            x = np.stack([y, y], axis=1)
        _SMOOTH[kind] = (write_raw("smooth_" + kind, x), x)
    return _SMOOTH[kind]


def run(name, sets=(), events=(), program=None, seconds=SECONDS, block=128, dump_end=False, inp=None, bpm=None):
    """Plays the fixed input (or the raw file inp, or nothing with inp=False) with the transport
    playing; returns (stats, stereo float64 [n, 2])."""
    path = os.path.join(OUT_DIR, name + ".out.f32")
    cmd = [HOST, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path]
    if inp is not False:
        cmd += ["--in", inp or INPUT]
    if bpm is not None:
        cmd += ["--bpm", str(bpm)]
    if dump_end:
        cmd.append("--dump-end")
    if program is not None:
        cmd += ["--program", str(program)]
    for s in sets:
        cmd += ["--set", s]
    cmd += list(events)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("fx_host failed: %s\n%s" % (" ".join(cmd), p.stderr))
    lines = p.stdout.strip().splitlines()
    stats = json.loads(lines[-1])
    if dump_end:
        stats["params"] = json.loads(lines[-2])
    x = np.fromfile(path, dtype=np.float32).astype(np.float64).reshape(-1, 2)
    if not KEEP_RENDERS:
        os.remove(path)
    return stats, x


def dump(sets=(), program=None):
    cmd = [HOST, LIB, "--dump"]
    if program is not None:
        cmd += ["--program", str(program)]
    for s in sets:
        cmd += ["--set", s]
    return json.loads(subprocess.run(cmd, stdout=subprocess.PIPE, text=True, check=True).stdout)


def meta():
    with open(os.path.join(ROOT, "plugins", "Shard", "build", "params.json")) as f:
        return json.load(f)


def is_viz(p):
    return not p["automatable"]


def as_sets(values):
    return ["%s=@%.9g" % (d["name"], d["value"]) for d in values if not d["name"].startswith("Viz")]


def by_name(values):
    return {d["name"]: d for d in values}


def plain(d):
    m = re.match(r"^([+-]?[0-9.]+)\s*(s|ms|%|dB|st|Hz|kHz)?$", d["display"].strip())
    if not m:
        return d["display"]
    v = float(m.group(1))
    return v * 1000.0 if m.group(2) in ("s", "kHz") else v


def click_metric(x, t_from):
    """Cryo's click detector: the output high passed at 9 kHz in 1 ms frames, each frame's peak
    against the median of the frames within +-40 ms; frames 70 dB under the signal are ignored.
    Returns (worst ratio, its time, its level in dB re the signal RMS)."""
    sos = butter(4, 9000, "hp", fs=SR, output="sos")
    a = int(t_from * SR)
    hp = np.abs(sosfilt(sos, x, axis=0)[a:]).max(axis=1)
    frame = SR // 1000
    n = len(hp) // frame
    f = hp[: n * frame].reshape(n, frame).max(axis=1)
    med = median_filter(f, size=81, mode="nearest")
    sig = rms(x[a:])
    floor = sig * 10 ** (-70 / 20)
    ratio = np.where(f > floor, f / np.maximum(med, floor), 0.0)
    i = int(np.argmax(ratio))
    return float(ratio[i]), t_from + i / 1000.0, db(f[i] / sig)


# ------------------------------------------------------------------------------------ checks

def check_regression():
    exe = os.path.join(OUT_DIR, "regression")
    subprocess.run(["clang++", "-std=c++17", "-O1", "-g", "-fsanitize=address,undefined",
                    "-I" + os.path.join(SDK, "framework"), os.path.join(HERE, "regression.cpp"), "-o", exe], check=True)
    p = subprocess.run([exe], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    passed = p.stdout.count("PASS ")
    fail = [l for l in p.stdout.splitlines() if l.startswith("FAIL") or "runtime error" in l or "ERROR:" in l]
    report("regression_cpp_asan_ubsan", p.returncode == 0 and not fail, passed=passed, failures=fail[:2] or 0)


EDITS = {
    "repeat": ["Mutation=100"],
    "ratchet_1/4": ["Mutation=100", "Repeats=4", "Grid=1/4"],
    "reverse": ["Mutation=100", "Reverse=100"],
    "pitch_steps": ["Mutation=100", "Repeats=4", "Pitch=5"],
    "pitch_glide": ["Mutation=100", "Repeats=3", "Pitch=-7", "Pitch Mode=Glide"],
    "gate": ["Mutation=100", "Repeats=4", "Gate=40"],
    "decay": ["Mutation=100", "Repeats=4", "Decay=100"],
    "filter_lp": ["Mutation=100", "Filter=-100"],
    "filter_hp": ["Mutation=100", "Filter=100"],
    "drift": ["Mutation=100", "Repeats=6", "Drift=100"],
    "stop": ["Mutation=100", "Stop=100"],
    "smear": ["Mutation=100", "Smear=100"],
    "scatter_1/16": ["Mutation=100", "Scatter=100", "Grid=1/16"],
    "ratchet_1/32": ["Mutation=100", "Repeats=4", "Grid=1/32"],
    "tone": ["Mutation=100", "Tone=800"],
    "edge_1ms": ["Mutation=100", "Repeats=3", "Edge=1"],
}

MOVES = ["1.0:set:Mutation=100", "1.4:set:Repeats=4", "1.8:set:Grid=1/16", "2.2:set:Pitch=7", "2.6:set:Pitch Mode=Glide",
         "3.0:set:Gate=50", "3.4:set:Decay=60", "3.8:set:Filter=-70", "4.2:set:Drift=80", "4.6:set:Tone=1500",
         "5.0:set:Edge=6", "5.4:set:Mix=40", "5.8:set:Output=-9", "6.2:set:Seed=900", "6.6:set:Scatter=90",
         "7.0:set:Reverse=80", "7.4:set:Stop=60", "7.8:set:Smear=70", "8.2:set:Grid=1/4", "8.6:set:Freeze=1",
         "9.4:set:Gate=100", "9.8:set:Freeze=0", "10.2:set:Pitch=-12", "10.6:set:Filter=60", "11.0:set:Mix=100"]


def check_clicks():
    worst = {}
    for kind in ("pad", "sine"):
        path, _ = smooth_input(kind)
        bad = []
        for label, sets in EDITS.items():
            if kind == "sine" and label == "ratchet_1/32":
                continue   # a 1/32 slice of one sine is legitimately not smooth at its seams; the pad covers it
            _, x = run("clicks_%s_%s" % (kind, label.replace("/", "-")), sets, inp=path, seconds=8.0)
            r, t, lvl = click_metric(x, 0.6)
            worst[(kind, label)] = r
            if r >= CLICK_RATIO:
                bad.append((label, round(r, 2), round(t, 3), round(lvl, 1)))
        w = max((v, k[1]) for k, v in worst.items() if k[0] == kind)
        report("clicks_edits_" + kind, not bad, edits=len(EDITS), worst_ratio=w[0], worst_edit=w[1], failures=bad or 0)

        _, x = run("clicks_%s_moves" % kind, [], MOVES, inp=path, seconds=11.5)
        r, t, lvl = click_metric(x, 0.6)
        report("clicks_controls_" + kind, r < CLICK_RATIO, moves=len(MOVES), worst_ratio=r, at_s=t, level_db_re_rms=lvl)

        # A walk through the bank while it plays, every 0.35 s, as when browsing on the MPC.
        n = len(meta()["programs"])
        events = ["%.2f:prog:%d" % (0.8 + 0.35 * k, (k * 7 + 1) % n) for k in range(28)]
        _, x = run("clicks_%s_programs" % kind, [], events, inp=path, seconds=11.0)
        r, t, lvl = click_metric(x, 0.6)
        report("clicks_program_changes_" + kind, r < CLICK_RATIO, changes=len(events), worst_ratio=r, at_s=t,
               level_db_re_rms=lvl)


def onsets(y, thresh):
    """Sample indices where |y| first rises above thresh after at least 2 ms below it."""
    above = np.abs(y) > thresh
    idx, last = [], -10 ** 9
    for i in np.flatnonzero(above):
        if i - last > 88:
            idx.append(int(i))
        last = i
    return idx


def check_tempo():
    """A 0.2 ms tick on every beat (the transport plays from 0, so beat k is at k * 60 / bpm s);
    with Mutation 100, Repeats 4, Grid 1/4 each beat's tick is ratcheted: ticks at
    beat + j * beat / 4. Every tick found where the grid says, to a sample."""
    errs, missing = [], 0
    for bpm in (90.0, 137.3, 174.0):
        n = int(6.0 * SR)
        beat = 60.0 / bpm * SR
        x = np.zeros((n, 2))
        for k in range(int(n / beat) + 1):
            a = int(np.ceil(k * beat))
            x[a:a + 9] = 0.5
        path = write_raw("ticks_%g" % bpm, x)
        _, y = run("tempo_%g" % bpm, ["Mutation=100", "Repeats=4", "Grid=1/4", "Reverse=0", "Edge=0.5"],
                   inp=path, bpm=bpm, seconds=6.0)
        found = onsets(y[:, 0], 0.25)
        expect = []
        for k in range(1, int(n / beat) - 1):
            b = int(np.ceil(k * beat))
            L = int(round(beat / 4))
            expect += [b + j * L for j in range(4)]
        for e in expect:
            near = [f for f in found if abs(f - e) <= 64]
            if not near:
                missing += 1
            else:
                errs.append(abs(near[0] - e))
    worst = max(errs) if errs else 99
    report("tempo_ratchets_on_grid", missing == 0 and worst <= 1, tempos=[90.0, 137.3, 174.0], ticks=len(errs),
           missing=missing, worst_error_samples=worst)


def check_transport():
    # Stopped: fx_host always plays, so the render harness (which also plays) cannot show it;
    # the regression tests cover a stopped transport sample for sample. Here: playing, Init's
    # edits start on the first grid line, and Mutation 0 is the input exactly.
    _, x = run("transport_m0", ["Mutation=0"])
    diff0 = float(np.abs(x - INPUT_X[:len(x)]).max())
    _, y = run("transport_first", ["Mutation=100", "Repeats=2", "Reverse=0"], seconds=1.0)
    b, L = 11025, 5513   # Grid 1/8 at 120 bpm: the second step's line, and a slice of half a step
    first = float(np.abs(y[b + L:b + 2 * L - 100] - INPUT_X[b:b + L - 100]).max())
    report("transport_playing", diff0 < 1e-6 and first < 1e-6, mutation0_max_diff=diff0,
           second_step_ratchet_diff=first)


def check_freeze():
    cut = INPUT_X.copy()
    cut[int(3.0 * SR):] = 0.0
    path = write_raw("input_cut", cut)
    spreads, levels, bad = [], [], []
    for label, sets in (("init", ["Mutation=100"]), ("ratchet", ["Mutation=100", "Repeats=4", "Grid=1/4"]),
                        ("reverse", ["Mutation=100", "Reverse=100", "Repeats=1"]),
                        ("smear", ["Mutation=100", "Smear=100"]), ("gate", ["Mutation=100", "Gate=45"])):
        stats, x = run("freeze_" + label, sets, ["2.6:set:Freeze=1"], inp=path, seconds=10.0)
        w = int(0.5 * SR)   # whole loops of any grid at 120 bpm
        lv = [db(rms(x[a:a + w])) for a in range(int(4.0 * SR), int(9.5 * SR), w)]
        spread = max(lv) - min(lv)
        spreads.append(spread)
        levels.append(float(np.mean(lv)))
        if spread > 1.0 or np.mean(lv) < -40.0 or stats["nonfinite"] or stats["peak_db"] >= 0:
            bad.append((label, round(spread, 2), round(float(np.mean(lv)), 1)))
    report("freeze_holds_after_input_stops", not bad, cases=5, worst_spread_db=max(spreads),
           quietest_loop_dbfs=min(levels), failures=bad or 0)


EXTREMES = {
    "ratchet8_1/32": ["Mutation=100", "Repeats=8", "Grid=1/32"],
    "pitch_up": ["Mutation=100", "Repeats=8", "Grid=1/4", "Pitch=12"],
    "glide_up": ["Mutation=100", "Repeats=4", "Pitch=12", "Pitch Mode=Glide"],
    "glide_down": ["Mutation=100", "Repeats=2", "Pitch=-12", "Pitch Mode=Glide", "Grid=1/4"],
    "filter_lp": ["Mutation=100", "Filter=-100", "Repeats=1"],
    "filter_hp": ["Mutation=100", "Filter=100", "Repeats=1"],
    "drift": ["Mutation=100", "Repeats=8", "Drift=100", "Grid=1/4"],
    "stop": ["Mutation=100", "Stop=100", "Grid=1/4"],
    "smear": ["Mutation=100", "Smear=100", "Grid=1/4"],
    "scatter": ["Mutation=100", "Scatter=100", "Grid=1/16"],
    "all": ["Mutation=100", "Repeats=6", "Reverse=50", "Scatter=80", "Stop=30", "Smear=40", "Drift=70", "Pitch=-3",
            "Filter=-40", "Grid=1/16"],
}


def check_bounded():
    in_peak = db(np.abs(INPUT_X).max())
    in_db = db(rms(seg(INPUT_X, 1, SECONDS)))
    worst_peak, worst_rms, bad = -240.0, -240.0, []
    for label, sets in EXTREMES.items():
        stats, x = run("bounded_" + label.replace("/", "-"), sets)
        over = stats["peak_db"] - in_peak
        louder = db(rms(seg(x, 1, SECONDS))) - in_db
        worst_peak = max(worst_peak, over)
        worst_rms = max(worst_rms, louder)
        if stats["nonfinite"] or over > 1.0 or louder > 4.0:
            bad.append((label, round(over, 2), round(louder, 2)))
    report("bounded_extremes", not bad, cases=len(EXTREMES), worst_peak_over_input_db=worst_peak,
           worst_rms_vs_input_db=worst_rms, failures=bad or 0)


def check_viz():
    cmd = [RENDER, LIB, "--in", "drums", "--seconds", "4", "--set", "Mutation=60", "--trace", "Viz Grid", "--trace",
           "Viz Slice", "--trace", "Viz Event", "--trace", "Viz Level", "--out", os.path.join(OUT_DIR, "viz.wav")]
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=True)
    rows = []
    for line in p.stderr.splitlines():
        vals = dict(re.findall(r"(Viz \w+)=([0-9.]+)", line))
        if len(vals) == 4:
            rows.append({k: float(v) for k, v in vals.items()})
    pos = [r["Viz Grid"] for r in rows]
    ok = (len(rows) >= 12 and len(set(round(v, 3) for v in pos)) >= 4 and max(r["Viz Event"] for r in rows) > 0.03
          and max(r["Viz Slice"] for r in rows) > 0.02 and min(r["Viz Level"] for r in rows[2:]) > 0.3)
    report("viz_values_move", ok, samples=len(rows), distinct_positions=len(set(round(v, 3) for v in pos)),
           max_event=max(r["Viz Event"] for r in rows), level_range=[min(r["Viz Level"] for r in rows[2:]),
                                                                    max(r["Viz Level"] for r in rows)])


def check_init():
    names = meta()["programs"]
    report("program_0_named_init", names[0] == "Init", program_0=names[0])
    defaults, p0 = dump(), dump(program=0)
    off = [d["name"] for d, e in zip(defaults, p0) if not d["name"].startswith("Viz") and abs(d["value"] - e["value"]) > 1e-7]
    report("program_0_equals_defaults", not off, differing=off or 0)
    stats, x = run("init")
    changed = rms(seg(x - INPUT_X[:len(x)], 1, SECONDS)) / rms(seg(INPUT_X, 1, SECONDS))
    report("init_edits_clearly_audible", 0.2 < changed and stats["peak_db"] < 0, edit_vs_input=changed,
           peak_dbfs=stats["peak_db"])
    st, _ = run("dmode_kept", events=["0:set:Dice Mode=Motion", "0.01:prog:5", "0.02:prog:40"], seconds=0.05,
                dump_end=True, inp=False)
    kept = by_name(st["params"])["Dice Mode"]["display"]
    report("program_change_keeps_dice_mode", kept == "Motion", dice_mode_after=kept)


def check_recall():
    names = meta()["programs"]
    n = len(names)
    bad_values, bad_audio, worst = [], [], 0.0
    for i in range(n):
        want = dump(program=i)
        st, _ = run("recall_over_%d" % i, program=(i + 1) % n, events=["0:prog:%d" % i], seconds=0.01, dump_end=True,
                    inp=False)
        by_set = dump(as_sets(want))
        for label, got in (("over", st["params"]), ("set", by_set)):
            wrong = [g["name"] for g, w in zip(got, want) if not g["name"].startswith("Viz") and g["value"] != w["value"]]
            if wrong:
                bad_values.append((i, label, wrong[:4]))
        _, xa = run("recall_prog_%d" % i, program=i, seconds=3.0)
        _, xb = run("recall_set_%d" % i, as_sets(want), seconds=3.0)
        diff = float(np.abs(xa - xb).max())
        worst = max(worst, diff)
        if diff != 0.0:
            bad_audio.append((i, diff))
    report("recall_all_programs", not bad_values and not bad_audio, programs=n, value_mismatches=bad_values[:3] or 0,
           audio_mismatches=bad_audio[:3] or 0, max_sample_diff=worst)


PROGRAM_STATS = {}


def check_programs():
    # 16 s (the 6 s loop, three bars, played on): a sparse program edits few steps, and a
    # pattern's first edit can come a few bars in (FILLS Ghost Fills, 0.1.1's values: step 25).
    names = meta()["programs"]
    long_s = 16.0
    long_x = np.tile(INPUT_X, (3, 1))[:int(long_s * SR)]
    long_in = write_raw("input_long", long_x)
    in_db = db(rms(seg(long_x, 1, long_s)))
    in_peak = db(np.abs(long_x).max())
    levels, edits, failures, toggles = [], [], [], []
    for i, name in enumerate(names):
        stats, x = run("prog_%d" % i, program=i, inp=long_in, seconds=long_s)
        out_db = db(rms(seg(x, 1, long_s))) - in_db
        edit = rms(seg(x - long_x[:len(x)], 1, long_s)) / rms(seg(long_x, 1, long_s))
        dc = db(np.abs(x.mean(axis=0)).max())
        ok = (stats["nonfinite"] == 0 and stats["peak_db"] < 0.0 and stats["peak_db"] - in_peak <= 2.0 and dc < -40.0
              and edit > 0.1)
        if not ok:
            failures.append((i, name, stats["peak_db"], round(edit, 2), round(dc, 1)))
        st, _ = run("prog_%d_freeze" % i, program=i, events=["2.0:set:Freeze=1", "4.0:set:Freeze=0"])
        if st["nonfinite"] or st["peak_db"] >= 0.0:
            toggles.append((i, name, st["peak_db"]))
        levels.append(out_db)
        edits.append(edit)
        PROGRAM_STATS[i] = {"cpu": stats["cpu_pct"], "peak": max(stats["peak_db"], st["peak_db"]), "out_db": out_db}
    med = float(np.median(levels))
    outside = [(names[i], round(v - med, 1)) for i, v in enumerate(levels) if abs(v - med) > LOUDNESS_DB]
    report("programs_sound", not failures and not toggles, programs=len(names), failures=failures[:4] or 0,
           freeze_toggle_failures=toggles[:4] or 0, worst_peak_dbfs=max(s["peak"] for s in PROGRAM_STATS.values()),
           least_edited=min(edits))
    report("programs_loudness_window", not outside, output_vs_input_db_median=med,
           spread=[min(levels) - med, max(levels) - med], window_db=LOUDNESS_DB, outside=outside or 0)

    worst, bad = -240.0, []
    pick = [0] + sorted(PROGRAM_STATS, key=lambda i: -PROGRAM_STATS[i]["cpu"])[:5]
    for i in pick:
        for block in (32, 512):
            stats, x = run("blocks_%d_%d" % (i, block), program=i, block=block)
            worst = max(worst, stats["peak_db"])
            if stats["nonfinite"] or stats["peak_db"] >= 0.0 or db(np.abs(x.mean(axis=0)).max()) >= -40.0:
                bad.append((names[i], block))
    report("programs_block_sizes_32_512", not bad, programs=len(pick), worst_peak_dbfs=worst, failures=bad or 0)


def check_distinct():
    names = meta()["programs"]
    vals = [[d["value"] for d in dump(program=i) if not d["name"].startswith("Viz")] for i in range(len(names))]
    close, fewest = [], (99, None)
    for a, b in itertools.combinations(range(len(names)), 2):
        k = sum(1 for u, v in zip(vals[a], vals[b]) if abs(u - v) > 1e-6)
        if k < fewest[0]:
            fewest = (k, (names[a], names[b]))
        if k < 2:
            close.append((names[a], names[b], k))
    long_names = [n for n in names if len(n) > 24]
    report("programs_distinct", not close and not long_names, pairs=len(names) * (len(names) - 1) // 2,
           fewest_differences=fewest[0], closest=fewest[1], failures=close[:3] or 0, names_over_24=long_names or 0)


def cpu_of(program, runs=3):
    best = None
    for k in range(runs):
        cmd = [RENDER, LIB, "--program", str(program), "--in", "drums", "--seconds", "8",
               "--out", os.path.join(OUT_DIR, "cpu_%d_%d.wav" % (program, k))]
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=True)
        c = json.loads(p.stdout.strip().splitlines()[-1])["cpu_pct"]
        best = c if best is None else min(best, c)
    return best


def check_cpu():
    names = meta()["programs"]
    if not PROGRAM_STATS:
        for i in range(len(names)):
            stats, _ = run("cpu_scan_%d" % i, program=i)
            PROGRAM_STATS[i] = {"cpu": stats["cpu_pct"]}
    top = sorted(PROGRAM_STATS, key=lambda i: -PROGRAM_STATS[i]["cpu"])[:4]
    measured = {i: cpu_of(i) for i in [0] + top}
    worst = max(top, key=lambda i: measured[i])
    report("cpu_budget", measured[0] <= 0.30 and measured[worst] <= 0.60, init_pct=measured[0],
           costliest=names[worst], costliest_pct=measured[worst],
           measured=["%s %.3f" % (names[i], measured[i]) for i in top])


def check_dice():
    m = meta()
    params = [p for p in m["params"] if not is_viz(p)]
    _, xi = run("dice_init_ref")
    init_db = db(rms(seg(xi, 1.5, SECONDS)))
    for mode in ("All", "Sound", "Motion", "Nudge"):
        start = by_name(dump(["Dice Mode=" + mode]))
        worst, nonfinite, kept, wrong, spring, moved, step = -240.0, 0, [], [], [], [], (0.0, "")
        rel, patches, seeds = [], set(), 0
        for k in range(8):
            t = 0.5 + 0.0113 * k
            stats, x = run("dice_%s_%d" % (mode.lower(), k), ["Dice Mode=" + mode], ["%.4f:set:Dice=@1" % t],
                           dump_end=True)
            after = by_name(stats["params"])
            worst = max(worst, stats["peak_db"])
            nonfinite += stats["nonfinite"]
            rel.append(db(rms(seg(x, 1.5, SECONDS))) - init_db)
            changed = [p["name"] for p in params if abs(after[p["name"]]["value"] - start[p["name"]]["value"]) > 1e-6]
            kept += [n for n in changed if n in KEEP]
            if mode == "Sound":
                wrong += [n for n in changed if n not in SOUND]
            elif mode == "Motion":
                wrong += [n for n in changed if n not in MOTION]
            elif mode == "Nudge":
                wrong += [n for n in changed if n not in (SOUND | MOTION) - {"Seed"}]
            else:
                wrong += [n for n in changed if n not in SOUND | MOTION]
            seeds += "Seed" in changed
            if after["Dice"]["value"] != 0.0:
                spring.append(k)
            moved.append(len(changed))
            if mode == "Nudge":
                step = max([step] + [(abs(after[n]["value"] - start[n]["value"]), n)
                                     for n in changed if m["params"][after[n]["index"]]["kind"] == "float"])
            patches.add(tuple(round(after[p["name"]]["value"], 6) for p in params))
        ok = (nonfinite == 0 and worst < 0.0 and not kept and not wrong and not spring and len(patches) == 8
              and min(moved) >= 1 and max(abs(r) for r in rel) <= DICE_RMS_DB)
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches), rms_vs_init_db=[min(rel), max(rel)],
               seed_rolled=seeds, kept_moved=sorted(set(kept)) or 0, outside_mode=sorted(set(wrong))[:6] or 0,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))

    # Rolls stay inside the ranges the README gives (a sample of the rules).
    ranges = {"Mutation": (20, 85), "Decay": (0, 70), "Gate": (35, 100), "Filter": (-80, 60), "Drift": (0, 60),
              "Stop": (0, 35), "Smear": (0, 45), "Scatter": (0, 80), "Tone": (2500, 18000), "Edge": (1, 5),
              "Pitch": (-12, 12)}
    out = []
    for k in range(12):
        st, _ = run("dice_range_%d" % k, ["Dice Mode=All"], ["%.4f:set:Dice=@1" % (0.05 + 0.0173 * k)], seconds=0.3,
                    dump_end=True, inp=False)
        a = by_name(st["params"])
        for n, (lo, hi) in ranges.items():
            v = plain(a[n])
            if not (lo - 0.6 <= v <= hi + 0.6):
                out.append((n, v))
    report("dice_ranges", not out, rolls=12, outside=out[:4] or 0)

    st, _ = run("dice_recalled", ["Dice=@1"], seconds=0.5, dump_end=True)
    after = by_name(st["params"])
    moved = [p["name"] for p in params if p["name"] != "Dice" and abs(after[p["name"]]["value"] - p["default"]) > 1e-5]
    report("dice_recalled_on_is_not_a_press", after["Dice"]["value"] == 0.0 and not moved, moved=moved or 0)


CHECKS = {
    "regression": check_regression,
    "clicks": check_clicks,
    "tempo": check_tempo,
    "transport": check_transport,
    "freeze": check_freeze,
    "bounded": check_bounded,
    "viz": check_viz,
    "init": check_init,
    "recall": check_recall,
    "programs": check_programs,
    "distinct": check_distinct,
    "cpu": check_cpu,
    "dice": check_dice,
}


def main():
    global OUT_DIR, KEEP_RENDERS
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--keep", default="")
    a = ap.parse_args()
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="shard_check_")
    KEEP_RENDERS = bool(a.keep)
    os.makedirs(OUT_DIR, exist_ok=True)
    build_host()
    make_input()
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Renders in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
