#!/usr/bin/env python3
"""Flare checks: the sound, the program bank and the Dice, through tests/fx_host.cpp (and
tools/render, by way of measure.py and cpu.py).

Run from anywhere with the workspace venv, after building the plugin:
    .venv/bin/python -I plugins/Flare/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.
The bank and Dice renders play the same input: a drum loop with a sustained Cmaj7 under it.

  names     Program 0 is Init, every other name is a category tag and a name of at most 24
            characters, each category one block, at least 64 programs.
  program0  Program 0 equals the parameter defaults.
  recall    Every program, dumped out of the plugin, set back by name gives the same values and
            the same sound sample for sample; loaded over another program it leaves none of it.
  programs  Every program: finite, under 0 dBFS, not silent, no DC, its level within 6 dB of
            the bank median. Init and the bank's extremes at blocks 32, 128 and 512: the same.
  distinct  Every pair of programs differs in at least two parameters.
  clicks    No click when a control jumps (every control that moves the sound, on a 1 kHz tone)
            or when a program changes to the next (every program): the HF burst at the change
            stays within 6 dB of the steady state before or after, or under -80 dBFS (68 dB
            under the tone); or, where the sound passes through the settings in between (a
            loop retuning, one circuit fading into another), within 15 dB of the steady state
            with no 1 ms transient more than 6 dB over the windows 6..20 ms before or after it.
  feedback  Bounded: every circuit at Drive 24 and 40, Feedback +-100 %, Fb Time 1 / 12 / 50 ms,
            on drums then silence: finite, peaks under 0 dBFS. Tuned: Fb Tune rings at Fb Note
            within 25 cents (Tube, Fuzz, Fold, Slew; A0 to A4).
  sync      LFO Sync: the modulation's period is the division at the host tempo within 1 %.
  alias     A 3 kHz sine at Drive 40: per circuit the strongest alias component, at Character
            0 / 30 / 70 / 100 %, under -40 dB against the strongest harmonic.
  dice      Dice in each mode, eight rolls: only the mode's group moves, Output, Mix, Auto Gain
            and Dice Mode never do, the button springs back, every roll distinct, finite, under
            0 dBFS and within 10 dB of Init's level; Nudge moves a knob a quarter of its travel
            at most; with Auto Gain off a roll leaves Drive alone; 200 more rolls of All: every
            level within 10 dB of Init's, no peak 3 dB over the input's.
  dry       Mix 0, Output 0 dB: the output is the input, late by the latency Flare reports (11
            samples), within 1e-6, on Init, a singing loop and every stage awake. Mix 50 on
            quiet noise (Tube, Drive 0, Auto Gain off): within 1.6 dB of the input to 16 kHz.
  cpu       Init within the 0.3 % budget, the costliest program within 0.6 % (cpu.py's method).
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
LIB = os.path.join(ROOT, "plugins", "Flare", "build", "native", "flare.dylib" if sys.platform == "darwin" else "flare.so")
SR = 44100
SECONDS = 4.0

sys.path.insert(0, HERE)
import cpu  # noqa: E402
import measure  # noqa: E402

OUT_DIR = None
HOST = None
INPUT = None
TONE = None
INPUT_RMS_DB = None
results = []

CATEGORIES = ("WARM", "FUZZ", "FOLD", "OCTAVE", "SHRED", "MOTION", "RING", "BUS", "FX")
SOUND = {"Circuit", "Drive", "Bias", "Character", "Low Cut", "Emphasis", "Tone", "Band", "Crossover"}
MOTION = {"Feedback", "Fb Time", "Fb Tune", "Fb Note", "LFO Shape", "LFO Sync", "LFO Rate", "LFO Div",
          "LFO>Drive", "LFO>Bias", "LFO>Char", "LFO>Tone", "Env Time", "Env>Drive", "Env>Bias", "Env>Char",
          "Env>Tone", "Stereo"}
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
    x -= x.mean()
    t = np.arange(n) / SR
    pad = []
    for detune in (1.003, 0.997):
        y = np.zeros(n)
        for f0 in (130.81, 164.81, 196.0, 246.94):
            for h in range(1, int(6000 / f0) + 1):
                y += np.sin(2 * np.pi * f0 * detune * h * t) / h
        pad.append(0.035 * y * np.minimum(1.0, t / 0.05))
    return np.stack([x + pad[0], x + pad[1]], axis=1).astype(np.float32)


def build():
    global HOST, INPUT, INPUT_RMS_DB, TONE
    HOST = os.path.join(OUT_DIR, "fx_host")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(SDK, "framework"),
                    os.path.join(HERE, "fx_host.cpp"), "-o", HOST], check=True)
    x = make_input()
    INPUT = os.path.join(OUT_DIR, "input.f32")
    x.tofile(INPUT)
    INPUT_RMS_DB = db(rms(x[SR:]))
    t = np.arange(int(SECONDS * SR)) / SR
    tone = 0.25 * np.sin(2 * np.pi * 1000.0 * t)
    TONE = os.path.join(OUT_DIR, "tone.f32")
    np.stack([tone, tone], axis=1).astype(np.float32).tofile(TONE)


KEEP = False


def run(name, sets=(), events=(), seconds=SECONDS, block=128, program=None, dump_end=False, inp=None):
    """Plays the input; returns (stats, stereo float64 [n, 2]). With dump_end, stats["params"]
    holds every parameter as the render left it."""
    path = os.path.join(OUT_DIR, name + ".f32")
    cmd = [HOST, LIB, "--in", inp or INPUT, "--seconds", str(seconds), "--block", str(block), "--out", path]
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


def dump(sets=(), program=None):
    cmd = [HOST, LIB, "--dump"]
    if program is not None:
        cmd += ["--program", str(program)]
    for s in sets:
        cmd += ["--set", s]
    return json.loads(subprocess.run(cmd, stdout=subprocess.PIPE, text=True, check=True).stdout)


def meta():
    with open(os.path.join(ROOT, "plugins", "Flare", "build", "params.json")) as f:
        return json.load(f)


def is_viz(p):
    return p["name"].startswith("Viz ")


def as_sets(params):
    """A dump as --set arguments by name, normalized values (exact, so the plain value the plugin
    derives is the same float)."""
    return ["%s=@%.9g" % (p["name"], p["value"]) for p in params if not is_viz(p)]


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
    ok = names[0] == "Init" and not bad and len(blocks) == len(set(blocks)) and len(names) >= 65 and \
        len(set(names)) == len(names) and max(len(n) for n in names) <= 24
    report("program_names", ok, programs=len(names), longest=max(len(n) for n in names), bad=bad or 0,
           categories=" ".join("%s:%d" % kv for kv in counts.items()))


def check_program0():
    names = meta()["programs"]
    a, d = program_dump(0), dump()
    off = [p["name"] for p, q in zip(a, d) if not is_viz(p) and abs(p["value"] - q["value"]) > 1e-7]
    report("program_0_init_is_defaults", names[0] == "Init" and not off, program=names[0], differing=off or 0)


def check_recall():
    n = meta()["numPrograms"]
    worst, bad, stale = 0.0, [], []
    for i in range(n):
        a = program_dump(i)
        b = dump(as_sets(a))
        over, _ = run("recall_%d_over" % i, program=(i + 1) % n, events=["0:prog:%d" % i], seconds=0.05, dump_end=True)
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
    most programs near the input; the window is 6 dB either side of the median."""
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

    # Init, the bank's extremes and one program of each block at three host block sizes: the
    # control rate is 32 samples whatever the host block, so the output has to be the same.
    firsts = sorted({next(i for i, nm in enumerate(names) if nm.startswith(c + " ")) for c in CATEGORIES
                     if any(nm.startswith(c + " ") for nm in names)})
    pick = sorted({0, lo, hi} | set(firsts))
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


# ------------------------------------------------------------------------------------ sound

def hf_burst(y, at):
    """measure.click_energy on a render with the change at `at` seconds, plus how far any audible
    1 ms (over -80 dBFS) stands above its neighbourhood: the louder of the medians of the 1 ms
    windows 6..20 ms before and after it. A click is a transient; a change of sound lasts."""
    peak, before, after = measure.click_energy(y, at)
    b, a = measure.signal.butter(4, 12000, btype="high", fs=SR)
    h = measure.signal.filtfilt(b, a, y.mean(axis=1))
    w = int(0.001 * SR)
    e = np.array([db(rms(h[int(at * SR) + k * w: int(at * SR) + (k + 1) * w])) for k in range(-30, 125)])
    transient = max([e[k] - max(np.median(e[k - 20:k - 5]), np.median(e[k + 6:k + 21])) for k in range(25, 130)
                     if e[k] > -80.0] or [0.0])
    return peak, max(before, after), transient


def click_ok(peak, steady, transient):
    """Quiet (under -80 dBFS, 68 dB under the tone), or within 6 dB of the steady state before
    or after; or, while the sound passes through the settings between two programs or two
    values, within 15 dB of them with no 1 ms transient more than 6 dB over its neighbours."""
    return peak <= -80.0 or peak - steady <= 6.0 or (peak - steady <= 15.0 and transient <= 6.0)


def check_clicks():
    """Controls: measure.JUMPS on the 1 kHz tone (Tube at Drive 12). Programs: each program to
    the next at 2 s on the same tone; the glide and the circuit crossfade must not click."""
    worst = worst_tr = (-99.0, "")
    fails = []
    for label, name, a, b, more in measure.JUMPS:
        s = dict(measure.CLEAN, Drive=12, **more)
        s[name] = a
        sets = ["%s=%s" % kv for kv in s.items()]
        _, y = run("click_ctl", sets, ["2:set:%s=%s" % (name, b)], seconds=3.0, inp=TONE)
        peak, steady, tr = hf_burst(y, 2.0)
        if not click_ok(peak, steady, tr):
            fails.append((label, round(peak - steady, 1), round(peak, 1), round(tr, 1)))
        if peak > -80.0:
            worst = max(worst, (round(peak - steady, 1), label))
            worst_tr = max(worst_tr, (round(tr, 1), label))
    report("clicks_controls", not fails, jumps=len(measure.JUMPS), worst_audible_above_steady_db=worst[0],
           at=worst[1], worst_transient_db=worst_tr[0], transient_at=worst_tr[1], failing=fails or 0)
    names = meta()["programs"]
    n = len(names)
    worst = worst_tr = (-99.0, "")
    fails = []
    for i in range(n):
        j = (i + 1) % n
        _, y = run("click_prog", program=i, events=["2:prog:%d" % j], seconds=3.0, inp=TONE)
        peak, steady, tr = hf_burst(y, 2.0)
        if not np.all(np.isfinite(y)) or not click_ok(peak, steady, tr):
            fails.append(("%s>%s" % (names[i], names[j]), round(peak - steady, 1), round(peak, 1), round(tr, 1)))
        if peak > -80.0:
            worst = max(worst, (round(peak - steady, 1), "%s > %s" % (names[i], names[j])))
            worst_tr = max(worst_tr, (round(tr, 1), "%s > %s" % (names[i], names[j])))
    report("clicks_program_changes", not fails, changes=n, worst_audible_above_steady_db=worst[0], at=worst[1],
           worst_transient_db=worst_tr[0], transient_at=worst_tr[1], failing=fails[:6] or 0)


def check_feedback():
    worst_peak, bad = -240.0, []
    for c in measure.CIRCUITS:
        for drive in (24, 40):
            for fb in (100, -100):
                for ms in (1, 12, 50):
                    sets = ["%s=%s" % kv for kv in dict(measure.CLEAN, Circuit=c, Drive=drive, Feedback=fb,
                                                         **{"Fb Time": ms}).items()]
                    st, x = run("fb", sets, seconds=4.0)
                    worst_peak = max(worst_peak, st["peak_db"])
                    if st["nonfinite"] or st["peak_db"] >= 0.0:
                        bad.append((c, drive, fb, ms, st["peak_db"]))
    report("feedback_bounded", not bad, renders=len(measure.CIRCUITS) * 12, loudest_peak_dbfs=worst_peak, failing=bad[:6] or 0)
    errs = []
    for c in ("Tube", "Fuzz", "Fold", "Slew"):
        for name, midi in (("A0", 33), ("A1", 45), ("A2", 57), ("A3", 69), ("A4", 81)):
            hz = 440.0 * 2 ** ((midi - 69) / 12.0)
            s = dict(measure.CLEAN, Drive=6, Circuit=c, Character=0, Feedback=95, **{"Fb Tune": 1, "Fb Note": name})
            y, _ = measure.render(s, "click", 2.0, name="fbt")
            got = measure.pitch_of(y[int(0.4 * SR): int(1.4 * SR), 0], lo=25, hi=1500)
            cents = abs(1200 * np.log2(got / hz)) if np.isfinite(got) else 9999.0
            errs.append((cents, "%s %s" % (c, name)))
    w = max(errs)
    report("feedback_tuned", w[0] <= 25.0, notes=len(errs), worst_cents=w[0], at=w[1])


def check_sync():
    err = measure.check_sync()
    report("lfo_tempo_sync", err <= 0.01, worst_period_error_pct=100 * err)


def check_alias():
    worst = measure.check_alias()
    report("alias_3khz_drive_40", max(worst.values()) <= -40.0,
           **{c: round(v, 1) for c, v in worst.items()})


# ------------------------------------------------------------------------------------ dice

def check_dice():
    params = [p for p in meta()["params"] if not is_viz(p)]
    kinds = {p["name"]: p["kind"] for p in params}
    _, init = run("dice_init")
    init_db = db(rms(init[SR:]))
    floor = {"All": 8, "Sound": 4, "Motion": 4, "Nudge": 6}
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

    sets = ["Auto Gain=0", "Drive=6"]
    _, plain = run("dice_ag_off_plain", sets)
    ref = db(rms(plain[SR:]))
    drives, levels = set(), []
    for k in range(8):
        st, x = run("dice_ag_off_%d" % k, sets, ["%g:set:Dice=@1" % (0.05 + 0.0113 * k)], dump_end=True)
        drives.add(next(d["display"] for d in st["params"] if d["name"] == "Drive"))
        levels.append(db(rms(x[SR:])) - ref)
    report("dice_auto_gain_off_keeps_drive", len(drives) == 1 and max(abs(v) for v in levels) <= 10.0,
           drive_after=sorted(drives), level_vs_unrolled_db="%+.1f..%+.1f" % (min(levels), max(levels)))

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


# ------------------------------------------------------------------------------------ dry

# Mix 0 must leave the input alone whatever the wet is doing: Init, a singing loop, and every
# stage awake (the bank's input, Output 0 dB).
DRY_CASES = [
    ("Init", []),
    ("singing loop", ["Circuit=Fuzz", "Drive=30", "Feedback=90", "Fb Time=7"]),
    ("everything on", ["Circuit=Slew", "Drive=24", "Low Cut=80", "Emphasis=30", "Tone=-40", "Feedback=60",
                       "LFO>Drive=50", "Env>Char=50", "Stereo=60"]),
]
BLEND_FLOOR_DB = -1.6   # Mix 50, Tube at Drive 0: was -2.09 dB with the old dry delay and allpass


def check_dry():
    x = np.fromfile(INPUT, dtype=np.float32).astype(np.float64).reshape(-1, 2)
    worst, lat = 0.0, set()
    for name, sets in DRY_CASES:
        st, y = run("dry_" + name.replace(" ", "_"), sets=sets + ["Mix=0", "Output=0"])
        k = st["latency"]
        lat.add(k)
        worst = max(worst, float(np.abs(y[k:len(x)] - x[: len(x) - k]).max()))
    report("dry_is_the_input", worst <= 1e-6 and lat == {11}, cases=len(DRY_CASES), latency=sorted(lat),
           max_sample_diff=worst)
    # The wet lines up with that dry: Mix 50 on quiet noise, the cleanest setting, against the input.
    rng = np.random.default_rng(3)
    noise = (0.01 * rng.standard_normal((int(SECONDS * SR), 2))).astype(np.float32)
    path = os.path.join(OUT_DIR, "noise.f32")
    noise.tofile(path)
    _, y = run("blend", sets=["Circuit=Tube", "Drive=0", "Character=0", "Auto Gain=0", "Mix=50"], inp=path)
    f, h = measure.transfer(noise[SR:, 0].astype(np.float64), y[SR:, 0])
    mag = 20 * np.log10(np.abs(h) + 1e-12)
    sel = (f >= 20) & (f <= 16000)
    dip = float(mag[sel].min())
    report("blend_lines_up", dip >= BLEND_FLOOR_DB, mix=50, worst_below_16k_db=dip,
           at_hz=float(f[sel][np.argmin(mag[sel])]), floor_db=BLEND_FLOOR_DB)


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


CHECKS = {
    "names": check_names,
    "program0": check_program0,
    "recall": check_recall,
    "programs": check_programs,
    "distinct": check_distinct,
    "clicks": check_clicks,
    "feedback": check_feedback,
    "sync": check_sync,
    "alias": check_alias,
    "dice": check_dice,
    "dry": check_dry,
    "cpu": check_cpu,
}


def main():
    global OUT_DIR, KEEP
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="", help="comma-separated check names")
    ap.add_argument("--keep", default="", help="keep the renders (raw float32 stereo) in this folder")
    a = ap.parse_args()
    KEEP = bool(a.keep)
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="flare_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    if not os.path.exists(LIB):
        print("Build the plugin first: python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Flare")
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
