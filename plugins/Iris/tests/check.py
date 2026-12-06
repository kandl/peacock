#!/usr/bin/env python3
"""Iris checks: the program bank, Init and the Dice, on a fixed input through tests/fx_host.cpp.

Run from anywhere with the workspace venv:
    .venv/bin/python -I plugins/Iris/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

  init      program 0 is Init and equals the defaults; Init's wet signal is clearly there;
            a program change keeps the Dice Mode
  recall    every program loads all its values whatever was loaded before, the same values set
            by name land the same, and both render the same samples
  programs  every program on the fixed input: finite, under 0 dBFS, no DC, the wet signal not
            silent, the output level within LOUDNESS_DB of the bank median; Init and a handful
            at blocks 32/128/512; FREEZE programs keep sounding frozen after the input stops
  distinct  every pair of programs differs in at least two parameters
  cpu       the costliest programs measured again with tools/render, as the README does
  dice      each Dice Mode rolls only its group, never the kept parameters, springs back, and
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

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Iris", "build", "native", "iris.dylib" if sys.platform == "darwin" else "iris.so")
SR = 44100
SECONDS = 6.0

# The output level of every program within this many dB of the bank median. Mix stays between
# 35 and 60 % across the bank, so the dry signal alone holds the output within about 2 dB; a
# program outside 4 dB would have a wet signal far louder or quieter than the rest.
LOUDNESS_DB = 4.0
# A roll's output RMS within this many dB of Init's on the same input (the brief's bound).
DICE_RMS_DB = 10.0

# The Dice groups, as the README documents them.
SOUND = {"Delay", "Size", "Density", "Pitch", "Shift Int", "Feedback", "Sync", "Tone", "Window"}
MOTION = {"Spray", "Pitch Rnd", "Shift Amt", "Reverse", "Spread"}
KEEP = {"Output", "Mix", "Freeze", "Dice Mode"}

OUT_DIR = None
HOST = None
INPUT = None
results = []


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


def db(x):
    return 20.0 * np.log10(max(float(x), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


def seg(x, t0, t1):
    return x[int(t0 * SR):int(t1 * SR)]


# ------------------------------------------------------------------------------------ host

def build():
    global HOST
    HOST = os.path.join(OUT_DIR, "fx_host")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(SDK, "framework"),
                    os.path.join(HERE, "fx_host.cpp"), "-o", HOST], check=True)


def make_input():
    """The fixed input, 6 s at 120 bpm: a drum loop (kick, snare, eighth hats) over a held
    Cmaj7 pad of band-limited saws, slightly detuned between the channels. Deterministic."""
    global INPUT
    INPUT = os.path.join(OUT_DIR, "input.f32")
    n = int(SECONDS * SR)
    t = np.arange(n) / SR
    rng = np.random.default_rng(7)
    x = np.zeros((n, 2))
    step = int(0.125 * SR)                      # an eighth at 120 bpm
    for k in range(n // step):
        a = k * step
        tt = np.arange(min(int(0.4 * SR), n - a)) / SR
        if k % 8 in (0, 3, 4):                 # kick: falling sine
            f = 45.0 + 90.0 * np.exp(-tt * 30.0)
            x[a:a + len(tt)] += (0.7 * np.sin(2 * np.pi * np.cumsum(f) / SR) * np.exp(-tt * 7.0))[:, None]
        if k % 8 in (2, 6):                    # snare: noise and a 185 Hz body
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
    x *= 10 ** (-6.0 / 20) / np.abs(x).max()   # peaks at -6 dBFS, as a mixed track sent to an insert
    x.astype(np.float32).tofile(INPUT)
    return x


def run(name, sets=(), events=(), program=None, seconds=SECONDS, block=128, dump_end=False, inp=True):
    """Renders the fixed input; returns (stats, stereo float64 [n, 2]). With dump_end,
    stats["params"] holds every parameter as the render left it."""
    path = os.path.join(OUT_DIR, name + ".f32")
    cmd = [HOST, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path]
    if inp:
        cmd += ["--in", INPUT]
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


KEEP_RENDERS = False


def dump(sets=(), program=None):
    cmd = [HOST, LIB, "--dump"]
    if program is not None:
        cmd += ["--program", str(program)]
    for s in sets:
        cmd += ["--set", s]
    return json.loads(subprocess.run(cmd, stdout=subprocess.PIPE, text=True, check=True).stdout)


def meta():
    with open(os.path.join(ROOT, "plugins", "Iris", "build", "params.json")) as f:
        return json.load(f)


def is_viz(p):
    return not p["automatable"]          # the Viz parameters are the only ones a host cannot automate


def as_sets(values):
    """A dump as --set arguments: every parameter but the Viz ones, by its exact normalized value."""
    return ["%s=@%.9g" % (d["name"], d["value"]) for d in values if not d["name"].startswith("Viz")]


def by_name(values):
    return {d["name"]: d for d in values}


def plain(d):
    """A dumped parameter's plain value, read from its display text ("1.20 s", "90 ms", "+12")."""
    text = d["display"]
    m = re.match(r"^([+-]?[0-9.]+)\s*(s|ms|Hz|kHz|%|ct|dB|st)?$", text.strip())
    if not m:
        return text
    v = float(m.group(1))
    return v * 1000.0 if m.group(2) == "s" else v


SYNC_BEATS = {"1/32": 0.125, "1/16": 0.25, "1/8T": 1.0 / 3.0, "1/8": 0.5, "1/4": 1.0}


def overlap(p, bpm=120.0):
    """Grains sounding at once for a patch (by_name dump): rate x Size."""
    rate = plain(p["Density"]) if p["Sync"]["display"] == "Free" else bpm / 60.0 / SYNC_BEATS[p["Sync"]["display"]]
    return rate * plain(p["Size"]) / 1000.0


def pitched_feedback(p):
    """The share of Feedback (%) that is re-pitched on every pass."""
    share = 1.0 if plain(p["Pitch"]) != 0 else plain(p["Shift Amt"]) / 100.0
    return share * plain(p["Feedback"])


def wet_of(x, inp, mix_pct):
    """The wet signal: the output minus the dry path (equal-power Mix, Output 0 dB, no latency)."""
    return x - np.cos(mix_pct / 100.0 * np.pi / 2.0) * inp[:len(x)]


# ------------------------------------------------------------------------------------ checks

def check_init():
    m = meta()
    names = m["programs"]
    report("program_0_named_init", names[0] == "Init", program_0=names[0])
    defaults, p0 = dump(), dump(program=0)
    off = [d["name"] for d, e in zip(defaults, p0) if not d["name"].startswith("Viz") and abs(d["value"] - e["value"]) > 1e-7]
    report("program_0_equals_defaults", not off, differing=off or 0)

    inp = INPUT_X
    stats, x = run("init")
    wet = wet_of(x, inp, plain(by_name(p0)["Mix"]))
    rel = db(rms(seg(wet, 1, SECONDS))) - db(rms(seg(inp, 1, SECONDS)))
    report("init_wet_clearly_audible", -12.0 < rel < 3.0 and stats["peak_db"] < 0, wet_vs_input_db=rel,
           peak_dbfs=stats["peak_db"])

    # Browsing programs keeps the Dice Mode the user chose.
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
        # Loaded over a different program, every value lands; set by name, the same values land.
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
    m = meta()
    names = m["programs"]
    inp = INPUT_X
    in_db = db(rms(seg(inp, 1, SECONDS)))
    levels, wets, failures = [], [], []
    for i, name in enumerate(names):
        stats, x = run("prog_%d" % i, program=i)
        p = by_name(dump(program=i))
        wet = wet_of(x, inp, plain(p["Mix"]))
        out_db = db(rms(seg(x, 1, SECONDS))) - in_db
        wet_db = db(rms(seg(wet, 1, SECONDS))) - in_db
        dc = db(np.abs(x.mean(axis=0)).max())
        ok = stats["nonfinite"] == 0 and stats["peak_db"] < 0.0 and dc < -40.0 and wet_db > -30.0
        if not ok:
            failures.append((i, name, stats["peak_db"], round(wet_db, 1), round(dc, 1)))
        levels.append(out_db)
        wets.append(wet_db)
        PROGRAM_STATS[i] = {"cpu": stats["cpu_pct"], "peak": stats["peak_db"], "out_db": out_db, "wet_db": wet_db}
    med = float(np.median(levels))
    outside = [(names[i], round(v - med, 1)) for i, v in enumerate(levels) if abs(v - med) > LOUDNESS_DB]
    report("programs_sound", not failures, programs=len(names), failures=failures[:4] or 0,
           worst_peak_dbfs=max(s["peak"] for s in PROGRAM_STATS.values()),
           quietest_wet_vs_input_db=min(wets))
    report("programs_loudness_window", not outside, output_vs_input_db_median=med,
           spread=[min(levels) - med, max(levels) - med], window_db=LOUDNESS_DB, outside=outside or 0,
           wet_vs_input_db=[min(wets), float(np.median(wets)), max(wets)])

    # Init and a handful (the densest, the longest, two octaves up and down, the 1/32 grid) at
    # every block size.
    pick = ["Init", "CLOUD Dense Fog", "WASH Slow Tide", "PITCH Sparkle", "PITCH Deep Drop", "SYNC 1/32 Roll"]
    worst, bad = -240.0, []
    for name in pick:
        i = names.index(name)
        for block in (32, 512):
            stats, x = run("blocks_%d_%d" % (i, block), program=i, block=block)
            worst = max(worst, stats["peak_db"])
            if stats["nonfinite"] or stats["peak_db"] >= 0.0 or db(np.abs(x.mean(axis=0)).max()) >= -40.0:
                bad.append((name, block))
    report("programs_block_sizes_32_512", not bad, programs=len(pick), worst_peak_dbfs=worst, failures=bad or 0)

    # The FREEZE programs are made to be frozen: Freeze at 3 s, the input stops at 3.5 s, and
    # the frozen cloud still sounds in the last second.
    frozen = [(i, n) for i, n in enumerate(names) if n.startswith("FREEZE ")]
    quiet, worst, bad = 0.0, -240.0, []
    cut = INPUT_X.copy()
    cut[int(3.5 * SR):] = 0.0
    path = os.path.join(OUT_DIR, "input_cut.f32")
    cut.astype(np.float32).tofile(path)
    for i, name in frozen:
        stats, x = run_with_input("freeze_%d" % i, path, program=i, events=["3.0:set:Freeze=1"])
        late = db(rms(seg(x, 5.0, 6.0))) - in_db
        quiet = min(quiet, late)
        worst = max(worst, stats["peak_db"])
        if stats["nonfinite"] or stats["peak_db"] >= 0.0 or late < -30.0:
            bad.append((name, round(late, 1)))
    report("freeze_programs_hold", not bad, programs=len(frozen), quietest_frozen_vs_input_db=quiet,
           worst_peak_dbfs=worst, failures=bad or 0)


def run_with_input(name, path, **kw):
    global INPUT
    keep, INPUT = INPUT, path
    try:
        return run(name, **kw)
    finally:
        INPUT = keep


def check_distinct():
    names = meta()["programs"]
    vals = [[d["value"] for d in dump(program=i) if not d["name"].startswith("Viz")] for i in range(len(names))]
    close = []
    fewest = (99, None)
    for a, b in itertools.combinations(range(len(names)), 2):
        k = sum(1 for u, v in zip(vals[a], vals[b]) if abs(u - v) > 1e-6)
        if k < fewest[0]:
            fewest = (k, (names[a], names[b]))
        if k < 2:
            close.append((names[a], names[b], k))
    report("programs_distinct", not close, pairs=len(names) * (len(names) - 1) // 2, fewest_differences=fewest[0],
           closest=fewest[1], failures=close[:3] or 0)


def cpu_of(program, runs=3):
    """tools/render's CPU figure (process time over audio time) on its drum loop, as the README
    measures it: the best of `runs`, the least disturbed by whatever else the machine does."""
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
    """Dice pressed while the input plays, at a different sample each time: in every mode the
    patch changes where the mode says and nowhere else, the button springs back, the clamps
    hold, and the result sounds within DICE_RMS_DB of Init on the same input."""
    m = meta()
    params = [p for p in m["params"] if not is_viz(p)]
    inp = INPUT_X
    _, xi = run("dice_init_ref")
    init_db = db(rms(seg(xi, 1.5, SECONDS)))
    for mode in ("All", "Sound", "Motion", "Nudge"):
        start = by_name(dump(["Dice Mode=" + mode]))
        worst, quiet, nonfinite, kept, wrong, spring, moved, step = -240.0, 0.0, 0, [], [], [], [], (0.0, "")
        rel, sparse, screaming = [], [], []
        patches = set()
        for k in range(8):
            t = 0.5 + 0.0113 * k
            stats, x = run("dice_%s_%d" % (mode.lower(), k), ["Dice Mode=" + mode], ["%.4f:set:Dice=@1" % t],
                           dump_end=True)
            after = by_name(stats["params"])
            worst = max(worst, stats["peak_db"])
            nonfinite += stats["nonfinite"]
            wet = wet_of(x, inp, plain(after["Mix"]))
            quiet = min(quiet, db(rms(seg(wet, 1.5, SECONDS))) - db(rms(seg(inp, 1.5, SECONDS))))
            rel.append(db(rms(seg(x, 1.5, SECONDS))) - init_db)
            changed = [p["name"] for p in params if abs(after[p["name"]]["value"] - start[p["name"]]["value"]) > 1e-6]
            kept += [n for n in changed if n in KEEP]
            if mode == "Sound":
                wrong += [n for n in changed if n not in SOUND]
            elif mode == "Motion":
                wrong += [n for n in changed if n not in MOTION]
            else:
                wrong += [n for n in changed if n not in SOUND | MOTION]
            if after["Dice"]["value"] != 0.0:
                spring.append(k)
            moved.append(len(changed))
            if mode == "Nudge":
                step = max([step] + [(abs(after[n]["value"] - start[n]["value"]), n)
                                     for n in changed if m["params"][after[n]["index"]]["kind"] == "float"])
            if mode != "Motion" and overlap(after) < 0.48:
                sparse.append(round(overlap(after), 2))
            if pitched_feedback(after) > 46.0:
                screaming.append(round(pitched_feedback(after), 1))
            patches.add(tuple(round(after[p["name"]]["value"], 6) for p in params))
        ok = nonfinite == 0 and worst < 0.0 and quiet > -30.0 and not kept and not wrong and not spring and \
            len(patches) == 8 and min(moved) >= (2 if mode in ("Nudge", "Motion") else 4) and \
            max(abs(r) for r in rel) <= DICE_RMS_DB and not sparse and not screaming
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, quietest_wet_vs_input_db=quiet, nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches),
               rms_vs_init_db=[min(rel), max(rel)], kept_moved=sorted(set(kept)) or 0,
               outside_mode=sorted(set(wrong))[:6] or 0, sparse=sparse or 0, pitched_feedback_over_45=screaming or 0,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))

    # The clamps from a patch that invites them: Motion rolls on a 75 % feedback wash keep the
    # re-pitched share of the loop at 45 % or less; All rolls on a sparse 1/4 grid fill it in.
    for label, prog, mode, test in (("motion_on_wash", "WASH Cathedral Grain", "Motion", pitched_feedback),
                                    ("all_on_chops", "SYNC Quarter Chops", "All", overlap)):
        i = m["programs"].index(prog)
        vals = []
        for k in range(8):
            stats, _ = run("dice_%s_%d" % (label, k), ["Dice Mode=" + mode], ["%.4f:set:Dice=@1" % (0.3 + 0.0171 * k)],
                           program=i, seconds=0.6, dump_end=True)
            vals.append(test(by_name(stats["params"])))
        ok = max(vals) <= 46.0 if test is pitched_feedback else min(vals) >= 0.48
        report("dice_clamp_" + label, ok, **{test.__name__: [min(vals), max(vals)]})

    # Nudge from programs whose knobs sit outside the Dice ranges (Pitch Rnd 700 ct, Size 10 and
    # 1000 ms, Delay 3 s, pitched Feedback 65 %) or whose short grains need a long fix when Sync
    # is redrawn (Bit Shards, Broken Radio): still a variation, every knob within 0.25.
    # About one press in six redraws Sync there into a fix; 16 presses each make a miss unlikely.
    steps, rolls = [], 0
    progs = {"GLITCH Pitch Jumble": 4, "GLITCH Crackle": 4, "FREEZE Still Life": 4, "WASH Slow Tide": 4,
             "WASH Dark Matter": 4, "GLITCH Bit Shards": 16, "GLITCH Broken Radio": 16}
    for prog, presses in progs.items():
        i = m["programs"].index(prog)
        start = by_name(dump(["Dice Mode=Nudge"], program=i))
        rolls += presses
        for k in range(presses):
            stats, _ = run("dice_nudge_p%d_%d" % (i, k), ["Dice Mode=Nudge"], ["%.4f:set:Dice=@1" % (0.3 + 0.0137 * k)],
                           program=i, seconds=0.6, dump_end=True)
            after = by_name(stats["params"])
            steps += [(abs(after[p["name"]]["value"] - start[p["name"]]["value"]), "%s %s" % (prog, p["name"]))
                      for p in params if p["kind"] == "float"]
    worst = max(steps)
    report("dice_nudge_from_programs", worst[0] <= 0.25, rolls=rolls, largest_knob_step="%.3f %s" % worst)

    # A project saved with Dice On loads without rolling.
    st, _ = run("dice_recalled", ["Dice=@1"], seconds=0.5, dump_end=True)
    after = by_name(st["params"])
    moved = [p["name"] for p in params if p["name"] != "Dice" and abs(after[p["name"]]["value"] - p["default"]) > 1e-5]
    report("dice_recalled_on_is_not_a_press", after["Dice"]["value"] == 0.0 and not moved, moved=moved or 0)


CHECKS = {
    "init": check_init,
    "recall": check_recall,
    "programs": check_programs,
    "distinct": check_distinct,
    "cpu": check_cpu,
    "dice": check_dice,
}

INPUT_X = None


def main():
    global OUT_DIR, KEEP_RENDERS, INPUT_X
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--keep", default="")
    a = ap.parse_args()
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="iris_check_")
    KEEP_RENDERS = bool(a.keep)
    os.makedirs(OUT_DIR, exist_ok=True)
    build()
    INPUT_X = make_input()
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Work files in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
