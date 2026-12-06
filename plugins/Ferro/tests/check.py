#!/usr/bin/env python3
"""Ferro checks: the program bank and the Dice, through tests/fx_host.cpp (and tools/render, by
way of cpu.py, for the CPU figures). measure.py holds the sound measurements.

Run from anywhere with the workspace venv, after building the plugin:
    .venv/bin/python -I plugins/Ferro/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.
Every render plays the same input: a drum loop with a sustained Cmaj7 under it (make_input).

  names     Program 0 is Init, every other name is a category tag and a name of at most 24
            characters, each category one block, at least 64 programs.
  program0  Program 0 equals the parameter defaults.
  recall    Every program, dumped out of the plugin, set back by name gives the same values and,
            loaded over a different program, the same sound sample for sample.
  programs  Every program: finite, under 0 dBFS, not silent, no DC, its level within 6 dB of
            the bank median. Init and five others at blocks 32, 128 and 512: the same output.
  distinct  Every pair of programs differs in at least two parameters.
  dice      Dice in each mode, eight rolls: only the mode's group moves, Output, Mix, Auto Gain
            and Dice Mode never do, the button springs back, every roll is distinct, finite,
            under 0 dBFS, and within 10 dB of Init's level; Nudge moves a knob a quarter of its
            travel at most; with Auto Gain off a roll leaves Drive alone. Then 200 more rolls
            of All: every level within 10 dB of Init's, no peak 3 dB over the input's.
  cpu       Init within the 0.3 % budget, the costliest program within 0.6 % (cpu.py's method).
  clicks    Output turned quickly on a smooth pad at blocks 32, 128 and 512 does not click
            (tools/render), and the detector sees a planted step.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile

import numpy as np
from scipy.io import wavfile
from scipy.ndimage import median_filter
from scipy.signal import butter, sosfilt

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
LIB = os.path.join(ROOT, "plugins", "Ferro", "build", "native", "ferro.dylib" if sys.platform == "darwin" else "ferro.so")
SR = 44100
SECONDS = 4.0

sys.path.insert(0, HERE)
import cpu  # noqa: E402

OUT_DIR = None
HOST = None
INPUT = None
INPUT_RMS_DB = None
results = []

CATEGORIES = ("BUS", "DRUM", "BASS", "KEYS", "VOX", "LOFI", "WARP", "WORN")
SOUND = {"Drive", "Machine", "Bias", "Hiss", "Age", "Tone", "Head Bump"}
MOTION = {"Wow", "Flutter"}
NEVER = {"Output", "Mix", "Auto Gain", "Dice Mode"}


def report(name, ok, **numbers):
    def f(v):
        if isinstance(v, (float, np.floating)):
            return "%.4g" % v
        return str(v)
    results.append((name, bool(ok)))
    print("%-34s %s  %s" % (name, "PASS" if ok else "FAIL", ", ".join("%s=%s" % (k, f(v)) for k, v in numbers.items())),
          flush=True)


def db(x):
    return 20.0 * np.log10(max(float(x), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x))))


def make_input():
    """A drum loop (kick, snare, hats at 120 BPM, as tools/render's drums) over a held Cmaj7 of
    band-limited saws, detuned left and right: transients and a sustained tone at once."""
    n = int(SECONDS * SR)
    rng = np.random.default_rng(7)
    x = np.zeros(n)
    step = int(round(60.0 / 120.0 / 4.0 * SR))
    hit = np.arange(int(0.4 * SR)) / SR
    kick = 0.9 * np.sin(2 * np.pi * np.cumsum(45.0 + 90.0 * np.exp(-hit * 30.0)) / SR) * np.exp(-hit * 7.0)
    for s in range(n // step + 1):
        i0, k = s * step, s % 16
        m = min(len(hit), n - i0)
        if m <= 0:
            break
        v = np.zeros(len(hit))
        if k in (0, 6, 8):
            v += kick
        if k in (4, 12, 15):
            v += 0.35 * rng.uniform(-1, 1, len(hit)) * np.exp(-hit * 18.0) + \
                0.3 * np.sin(2 * np.pi * 185.0 * hit) * np.exp(-hit * 25.0)
        v += 0.18 * np.diff(rng.uniform(-1, 1, len(hit) + 1)) * np.exp(-hit * 60.0) * (1.0 if k % 2 == 0 else 0.6)
        x[i0:i0 + m] += 0.6 * v[:m]
    x -= x.mean()   # the kick's decaying sine leaves 1e-3 of DC: take it out, so DC in the output is Ferro's
    t = np.arange(n) / SR
    pad = []
    for detune in (1.003, 0.997):
        y = np.zeros(n)
        for f0 in (130.81, 164.81, 196.0, 246.94):
            for h in range(1, int(6000 / f0) + 1):
                y += np.sin(2 * np.pi * f0 * detune * h * t) / h
        pad.append(0.035 * y * np.minimum(1.0, t / 0.05))
    st = np.stack([x + pad[0], x + pad[1]], axis=1).astype(np.float32)
    return st


def build():
    global HOST, INPUT, INPUT_RMS_DB
    HOST = os.path.join(OUT_DIR, "fx_host")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(SDK, "framework"),
                    os.path.join(HERE, "fx_host.cpp"), "-o", HOST], check=True)
    x = make_input()
    INPUT = os.path.join(OUT_DIR, "input.f32")
    x.tofile(INPUT)
    INPUT_RMS_DB = db(rms(x[SR:]))


def run(name, sets=(), events=(), seconds=SECONDS, block=128, program=None, dump_end=False):
    """Plays the input; returns (stats, stereo float64 [n, 2]). With dump_end, stats["params"]
    holds every parameter as the render left it."""
    path = os.path.join(OUT_DIR, name + ".f32")
    cmd = [HOST, LIB, "--in", INPUT, "--seconds", str(seconds), "--block", str(block), "--out", path]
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
    if not KEEP:
        os.remove(path)
    return stats, x


KEEP = False


def dump(sets=(), program=None):
    cmd = [HOST, LIB, "--dump"]
    if program is not None:
        cmd += ["--program", str(program)]
    for s in sets:
        cmd += ["--set", s]
    return json.loads(subprocess.run(cmd, stdout=subprocess.PIPE, text=True, check=True).stdout)


def meta():
    with open(os.path.join(ROOT, "plugins", "Ferro", "build", "params.json")) as f:
        return json.load(f)


def is_viz(p):
    return p["name"].startswith("Viz ")


def as_sets(params):
    """A dump as --set arguments, by name: choice labels, and normalized values for the rest
    (exact, so the plain value the plugin derives is the same float)."""
    out = []
    for p in params:
        if is_viz(p):
            continue
        out.append("%s=@%.9g" % (p["name"], p["value"]))
    return out


PROGRAM_DUMPS = {}


def program_dump(i):
    if i not in PROGRAM_DUMPS:
        PROGRAM_DUMPS[i] = dump(program=i)
    return PROGRAM_DUMPS[i]


# ------------------------------------------------------------------------------------ programs

def check_names():
    names = meta()["programs"]
    bad = [n for n in names[1:] if len(n) > 24 or n.split(" ", 1)[0] not in CATEGORIES or len(n.split(" ", 1)) < 2]
    tags = [n.split(" ", 1)[0] for n in names[1:]]
    blocks = [t for i, t in enumerate(tags) if i == 0 or t != tags[i - 1]]
    counts = {c: tags.count(c) for c in CATEGORIES}
    ok = names[0] == "Init" and not bad and len(blocks) == len(set(blocks)) and len(names) >= 64 and \
        len(set(names)) == len(names) and max(len(n) for n in names) <= 24
    report("program_names", ok, programs=len(names), longest=max(len(n) for n in names), bad=bad or 0,
           categories=" ".join("%s:%d" % kv for kv in counts.items()))


def check_program0():
    names = meta()["programs"]
    a, d = program_dump(0), dump()
    off = [p["name"] for p, q in zip(a, d) if not is_viz(p) and abs(p["value"] - q["value"]) > 1e-7]
    report("program_0_init_is_defaults", names[0] == "Init" and not off, program=names[0], differing=off or 0)


def check_recall():
    """Each program dumped out of the plugin and set back by name: the same values, and the same
    sound sample for sample. Loaded over the next program, it leaves no value of that one behind
    (a glide from it is the point of loading over it, so that render is compared by values)."""
    n = meta()["numPrograms"]
    worst, bad, stale = 0.0, [], []
    for i in range(n):
        a = program_dump(i)
        b = dump(as_sets(a))
        over, _ = run("recall_%d_over" % i, program=(i + 1) % n, events=["0:prog:%d" % i], seconds=0.05,
                      dump_end=True)
        if any(not is_viz(p) and p["value"] != q["value"] for p, q in zip(a, over["params"])):
            stale.append(i)
        if any(not is_viz(p) and p["value"] != q["value"] for p, q in zip(a, b)):
            bad.append(i)
            continue
        _, xa = run("recall_%d_prog" % i, program=i, seconds=1.5)
        _, xb = run("recall_%d_set" % i, sets=as_sets(a), seconds=1.5)
        d = float(np.abs(xa - xb).max())
        worst = max(worst, d)
        if d != 0.0:
            bad.append(i)
    report("recall_every_program", not bad and not stale, programs=n,
           values=len([p for p in program_dump(0) if not is_viz(p)]), max_sample_diff=worst, failing=bad[:8] or 0,
           stale_after_load_over=stale[:8] or 0)


def check_programs():
    """Level is the output RMS over the last three seconds against the input's. Auto Gain holds
    every program near the input, so the window is 6 dB either side of the median: wider than
    any program needs (Tone and Head Bump move the level a few dB on purpose), narrow enough
    that a program twice as loud or half as loud as its neighbours fails."""
    names = meta()["programs"]
    levels, bad = [], []
    worst_peak, worst_dc = -240.0, 0.0
    for i, name in enumerate(names):
        st, x = run("prog_%d" % i, program=i)
        lv = db(rms(x[SR:])) - INPUT_RMS_DB
        levels.append(lv)
        worst_peak = max(worst_peak, st["peak_db"])
        worst_dc = max(worst_dc, abs(st["dc"]))
        if st["nonfinite"] or st["peak_db"] >= 0.0 or abs(st["dc"]) > 1e-3 or lv < -30.0:
            bad.append(name)
    med = float(np.median(levels))
    outside = [(names[i], round(v - med, 1)) for i, v in enumerate(levels) if abs(v - med) > 6.0]
    lo, hi = int(np.argmin(levels)), int(np.argmax(levels))
    report("programs_sound", not bad, programs=len(names), worst_peak_dbfs=worst_peak, worst_dc=worst_dc, failing=bad or 0)
    report("programs_level_window", not outside, median_vs_input_db=med, spread_db=max(levels) - min(levels),
           quietest="%s %+.1f" % (names[lo], levels[lo] - med), loudest="%s %+.1f" % (names[hi], levels[hi] - med),
           outside_6db=outside or 0)

    # Init and the extremes of the bank at three block sizes: the control rate is 32 samples
    # whatever the host block, so the output has to be the same.
    pick = sorted({0, lo, hi} | {names.index(n) for n in ("DRUM Parallel Smash", "WARP Melted", "WORN Chewed Tape")})
    worst = 0.0
    fails = []
    for i in pick:
        ref = None
        for block in (128, 32, 512):
            st, x = run("prog_%d_b%d" % (i, block), program=i, block=block)
            if st["nonfinite"] or st["peak_db"] >= 0.0 or abs(st["dc"]) > 1e-3:
                fails.append((names[i], block))
            if ref is None:
                ref = x
            else:
                worst = max(worst, float(np.abs(x - ref).max()))
    report("programs_block_sizes", not fails and worst <= 1e-6, programs=len(pick), blocks="32/128/512",
           max_diff_vs_128=worst, failing=fails or 0)


def check_distinct():
    n = meta()["numPrograms"]
    dumps = [[p["value"] for p in program_dump(i) if not is_viz(p)] for i in range(n)]
    fewest, pair = 99, None
    for i in range(n):
        for j in range(i + 1, n):
            k = sum(1 for a, b in zip(dumps[i], dumps[j]) if abs(a - b) > 1e-6)
            if k < fewest:
                fewest, pair = k, (i, j)
    names = meta()["programs"]
    report("programs_distinct", fewest >= 2, fewest_differing_params=fewest,
           pair="%s / %s" % (names[pair[0]], names[pair[1]]))


# ------------------------------------------------------------------------------------ dice

def check_dice():
    """Dice pressed early in a render (each roll at a different sample, so each draws a different
    patch); the parameters are read back after it, the output measured once the glides settle,
    against Init's on the same input."""
    params = [p for p in meta()["params"] if not is_viz(p)]
    kinds = {p["name"]: p["kind"] for p in params}
    _, init = run("dice_init")
    init_db = db(rms(init[SR:]))
    floor = {"All": 5, "Sound": 4, "Motion": 1, "Nudge": 4}
    for mode in ("All", "Sound", "Motion", "Nudge"):
        start = {d["name"]: d["value"] for d in dump(["Dice Mode=" + mode])}
        worst, nonfinite, kept, wrong, spring, moved, step = -240.0, 0, set(), set(), [], [], (0.0, "")
        levels, patches = [], set()
        for k in range(8):
            st, x = run("dice_%s_%d" % (mode.lower(), k), ["Dice Mode=" + mode],
                        ["%g:set:Dice=@1" % (0.05 + 0.0113 * k)], dump_end=True)
            after = {d["name"]: d["value"] for d in st["params"]}
            worst = max(worst, st["peak_db"])
            nonfinite += st["nonfinite"]
            levels.append(db(rms(x[SR:])) - init_db)
            changed = [p["name"] for p in params if abs(after[p["name"]] - start[p["name"]]) > 1e-6]
            kept |= {c for c in changed if c in NEVER}
            if mode == "Sound":
                wrong |= {c for c in changed if c not in SOUND}
            elif mode == "Motion":
                wrong |= {c for c in changed if c not in MOTION}
            else:
                wrong |= {c for c in changed if c not in SOUND | MOTION}
            if after["Dice"] != 0.0:
                spring.append(k)
            moved.append(len(changed))
            if mode == "Nudge":
                step = max([step] + [(abs(after[c] - start[c]), c) for c in changed if kinds[c] == "float"])
            patches.add(tuple(round(after[p["name"]], 6) for p in params))
        ok = nonfinite == 0 and worst < 0.0 and not kept and not wrong and not spring and len(patches) == 8 and \
            min(moved) >= floor[mode] and max(abs(v) for v in levels) <= 10.0
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, level_vs_init_db="%+.1f..%+.1f" % (min(levels), max(levels)),
               params_moved="%d..%d" % (min(moved), max(moved)), distinct=len(patches),
               never_rolled_moved=sorted(kept) or 0, outside_mode=sorted(wrong) or 0, nonfinite=nonfinite,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))

    # Auto Gain off: Drive is the level, so the roll leaves it; the level stays near the unrolled one.
    sets = ["Auto Gain=0", "Drive=6"]
    _, plain = run("dice_ag_off_plain", sets)
    ref = db(rms(plain[SR:]))
    drives, levels = set(), []
    for k in range(8):
        st, x = run("dice_ag_off_%d" % k, sets, ["%g:set:Dice=@1" % (0.05 + 0.0113 * k)], dump_end=True)
        drives.add(next(d["display"] for d in st["params"] if d["name"] == "Drive"))
        levels.append(db(rms(x[SR:])) - ref)
    report("dice_auto_gain_off_keeps_drive", drives == {"+6.0 dB"} and max(abs(v) for v in levels) <= 10.0,
           drive_after=sorted(drives), level_vs_unrolled_db="%+.1f..%+.1f" % (min(levels), max(levels)))

    # Many more rolls of All, for the spread: the level within 10 dB of Init's and no peak more
    # than 3 dB over the input's (a tape EQ lifts a kick a little; a roll must not do more).
    in_peak = db(np.abs(np.fromfile(INPUT, dtype=np.float32)).max())
    levels, peaks, bad = [], [], 0
    for k in range(SWEEP):
        st, x = run("dice_sweep_%d" % k, events=["%g:set:Dice=@1" % (0.05 + 0.00037 * k)])
        levels.append(db(rms(x[SR:])) - init_db)
        peaks.append(st["peak_db"] - in_peak)
        bad += st["nonfinite"] > 0
    lv = np.array(levels)
    report("dice_sweep_%d_rolls" % SWEEP, bad == 0 and np.abs(lv).max() <= 10.0 and max(peaks) <= 3.0,
           level_vs_init_db="%+.1f..%+.1f" % (lv.min(), lv.max()), p5_p95="%+.1f..%+.1f" % tuple(np.percentile(lv, [5, 95])),
           hottest_peak_vs_input_db=max(peaks), nonfinite_rolls=bad)


SWEEP = 200


# ------------------------------------------------------------------------------------ cpu

def check_cpu():
    n = meta()["numPrograms"]
    cases = [("program %d" % p, ["--program", str(p)]) for p in range(n)]
    med = cpu.medians(cases, runs=3)
    names = meta()["programs"]
    top = max(range(n), key=lambda p: med["program %d" % p])
    init, worst = med["program 0"], med["program %d" % top]
    report("cpu_init", init < 0.3, cpu_pct=init, budget=0.3)
    report("cpu_costliest_program", worst < 0.6, cpu_pct=worst, program=names[top], budget=0.6,
           within_typical_0_3=worst < 0.3)


RENDER = os.path.join(ROOT, "tools", "render", "render")


def render(name, *args, seconds=4.0, block=128):
    """tools/render from Init; returns the stereo output as float64 [n, 2]."""
    path = os.path.join(OUT_DIR, name + ".wav")
    cmd = [RENDER, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path] + list(args)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("render failed: %s\n%s" % (" ".join(cmd), p.stderr))
    return wavfile.read(path)[1].astype(np.float64)


_PAD = None


def pad_input():
    """A smooth chord: four sines (G3 B3 D4 G4), 0.07 each, slowly swelling, 14 s. Nothing above
    400 Hz, so whatever the click detector's 9 kHz high pass finds, the plugin made."""
    global _PAD
    if _PAD is None:
        _PAD = os.path.join(OUT_DIR, "pad.wav")
        t = np.arange(int(14 * SR)) / SR
        swell = 0.85 + 0.15 * np.sin(2 * np.pi * 0.3 * t)
        y = sum(0.07 * np.sin(2 * np.pi * f * t + k) for k, f in enumerate((196.0, 246.94, 293.66, 392.0)))
        y = (y * swell).astype(np.float32)
        wavfile.write(_PAD, SR, np.stack([y, np.roll(y, 37)], axis=1))
    return _PAD


def click_metric(x, t_from, max_hz):
    """Click detector for smooth test signals (Veil's), scanning everything from t_from on: the
    output high passed at 9 kHz, cut into 1 ms frames, each frame's peak against the median of
    the frames within +-40 ms; frames 70 dB under the signal RMS are ignored. Returns (worst
    ratio, its time, its level in dB re signal RMS, the largest sample step over the steepest
    slope a sine at max_hz with the signal's peak can have)."""
    sos = butter(4, 9000, "hp", fs=SR, output="sos")
    a = int(t_from * SR)
    seg = x[a:]
    hp = np.abs(sosfilt(sos, x, axis=0)[a:]).max(axis=1)
    frame = SR // 1000
    n = len(hp) // frame
    f = hp[: n * frame].reshape(n, frame).max(axis=1)
    med = median_filter(f, size=81, mode="nearest")
    sig = rms(seg)
    floor = sig * 10 ** (-70 / 20)
    ratio = np.where(f > floor, f / np.maximum(med, floor), 0.0)
    i = int(np.argmax(ratio))
    peak = np.abs(seg).max()
    jump = np.abs(np.diff(seg, axis=0)).max() / (2 * np.pi * max_hz / SR * peak)
    return float(ratio[i]), t_from + i / 1000.0, db(f[i] / sig), float(jump)


def knob_moves(moves, t0=1.5, gap=0.4):
    """--at arguments for (name, from, to, seconds) turns one after another: the knob jumps to
    `from`, and `gap` later turns to `to`, at once (seconds 0) or in 25 steps over `seconds`.
    Returns the arguments and a render length that holds them all."""
    ats, t = [], t0
    for name, a, b, dur in moves:
        ats += ["--at", "%.4f:%s=%g" % (t, name, a)]
        t += gap
        steps = 25 if dur else 1
        for k in range(1, steps + 1):
            ats += ["--at", "%.4f:%s=%g" % (t + dur * k / steps, name, a + (b - a) * k / steps)]
        t += dur + gap
    return ats, t + 0.5


# Quick turns of Output. In 1.0.0 one 20 ms one-pole (in dB) started a turn at full speed, a
# corner in the level: on this pad from Init, Output +12 to -24 dB read 4.1 (worst 1 ms frame of
# the 9 kHz band against its +-40 ms median).
KNOB_MOVES = [("Output", 12, -24, 0), ("Output", -24, 12, 0), ("Output", 12, -24, 0.25), ("Output", -24, 12, 0.25)]


def check_clicks():
    """KNOB_MOVES from Init on the pad, at blocks 32, 128 and 512. Then the detector's positive
    control: a step of -40 dB re the pad's RMS put into the clean output reads over the same
    limit, where it was put."""
    ats, secs = knob_moves(KNOB_MOVES)
    for block in (32, 128, 512):
        x = render("knob_clicks_b%d" % block, "--in", pad_input(), *ats, seconds=secs, block=block)
        r, t, lvl, _ = click_metric(x, 1.4, 800.0)
        report("knob_clicks_b%d" % block, r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl)
    planted = x.copy()
    planted[int(1.45 * SR):] += rms(x[int(1.4 * SR):]) * 10 ** (-40 / 20)
    r, t, _, _ = click_metric(planted, 1.4, 800.0)
    report("knob_clicks_detect_step_-40dB", r > 4.0 and abs(t - 1.45) < 0.005, worst_ratio=r, at_s=t)


CHECKS = {
    "names": check_names,
    "program0": check_program0,
    "recall": check_recall,
    "programs": check_programs,
    "distinct": check_distinct,
    "dice": check_dice,
    "cpu": check_cpu,
    "clicks": check_clicks,
}


def main():
    global OUT_DIR, KEEP
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="", help="comma-separated check names")
    ap.add_argument("--keep", default="", help="keep the renders (raw float32 stereo) in this folder")
    a = ap.parse_args()
    KEEP = bool(a.keep)
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="ferro_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    if not os.path.exists(LIB):
        print("Build the plugin first: python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Ferro")
        return 2
    build()
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    try:
        for n in names:
            CHECKS[n]()
    finally:
        if not KEEP:
            shutil.rmtree(OUT_DIR, ignore_errors=True)
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed." % (len(results), len(fails)))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
