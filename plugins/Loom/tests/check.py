#!/usr/bin/env python3
"""Loom sound checks: plays scores through tests/loom_host.cpp (and tools/render for the CPU
figures) and measures the output.

Run from anywhere with the workspace venv, after building the plugin:
    .venv/bin/python -I plugins/Loom/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

Every render first waits until Status no longer says "Weaving" (loom_host --settle), then
restarts the plugin, so a Smear render starts from its finished bank and is repeatable.

The checks, and what each one is really asking:

  recall      Every program, traced out of the plugin and set again by name (every non-viz
              value), gives the same parameters and the same sound, sample for sample. Program 0
              is Init and equals the defaults; a program change keeps Steal and Dice Mode; the
              names are "TAG Name" in 24 characters, one block per tag, 64 to 128 programs.
  distinct    Every two programs differ in at least two parameters.
  clicks      On each engine with a held chord, every sound parameter moved to the far end of
              its range and back, every program change (the new program's chord 150 ms after
              it), every engine change and source change: nothing louder above 9 kHz than the
              sounds before and after (ratio under 4). A
              planted one-sample tick of -60 dBFS and a 0.04 dB gain step (0.1 dB on Smear)
              are found in each base (the detector works).
  bounded     Overdub 100 % on a short loop, 8 notes at velocity 127, the loop sliding (LFO>Pos)
              and wobbling (Wow, Drift), Resonance 100 %, 20 s: finite, under 0 dBFS, no growth
              (the last 5 s no louder than seconds 2 to 7).
  tape        Varispeed: an octave up plays the loop in half the time (period ratio 0.5). Phase
              100 % makes the first note's loop 0.8124 of its length (the sequence in Loom.cpp).
              Overdub 90 % keeps the old loop playing after the loop moves (one pass later the
              sound still repeats the pass before it; without overdub it does not). Wear 100 %
              darkens the loop pass after pass (spectral centroid down by a third over 8
              passes) and Wear 0 does not. Reverse plays the loop backwards (the forward render,
              reversed, matches it). Age 100 % leaves dropouts (a 20 ms frame 6 dB further
              under its Age 0 counterpart than the median frame is).
  smear       Smear at x100 is still: its spectrum changes far less from one 0.5 s window to
              the next than Tape's does (flux ratio under 0.35), and less at x100 than at x2.
              Shimmer 100 % moves the spectral centroid up (ratio over 1.4). The bank's render
              time per second of source and for a 10 s sample (any Stretch: the bank does not
              depend on it), with the A17 estimate at 25x this machine; the FFT matches a
              direct DFT.
  mosaic      Match 0 (no Shuffle, Drift or Width) rebuilds the source: the same note on Tape
              and on Mosaic correlate above 0.98. Match 100 % rebuilds it from other fragments:
              correlation under 0.5. Shuffle and Wander change the order.
  lfosync     LFO Sync at 1/4, a square into the cutoff: the filter opens on every beat of the
              song position (edges within 3 ms of the beat), at 120 and 90 bpm.
  voicing     Mono plays one voice (a chord sounds as its last note alone, sample for sample
              after the first note's release); a ninth key with every voice held and Steal on
              Released does not sound (the render equals the eight alone).
  programs    Every program with 4 and 8 held notes at velocity 100 and 127: finite, under
              0 dBFS, not silent (RMS over 0.2 to 1.9 s above -60 dBFS), no DC; Init at blocks
              32, 128 and 512 too. The bank's loudness spread (the loudest 100 ms of the
              K-weighted 4-note chord), every program within 6 dB of the median. 40 random patches:
              finite, under 0 dBFS.
  dice        Dice in each mode, eight rolls on each engine: only what the mode names moves,
              only the engine playing has its block moved, Output, Engine, Source, Transpose,
              Tune, Key Track, Mode, Bend, the region, Steal and Dice Mode never move, the button
              springs back, and every roll sounds, finite and under 0 dBFS.
  cpu         Init with an 8-note chord within 0.3 %; Smear and Mosaic on Init's settings and
              the costliest program within 0.6 %.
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
from scipy.signal import butter, lfilter, sosfilt

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Loom", "build", "native", "loom.dylib" if sys.platform == "darwin" else "loom.so")
SR = 44100

OUT_DIR = None
OUT_KEEP = False
HOST = None
BENCH = None
results = []

EIGHT = [48, 52, 55, 59, 60, 64, 67, 71]
FOUR = [48, 55, 60, 64]
CHORD = [48, 55, 60]


def build():
    global HOST, BENCH
    HOST = os.path.join(OUT_DIR, "loom_host")
    BENCH = os.path.join(OUT_DIR, "smear_bench")
    inc = ["-I" + os.path.join(SDK, "framework"), "-I" + os.path.join(HERE, "..", "src")]
    for src, exe in (("loom_host.cpp", HOST), ("smear_bench.cpp", BENCH)):
        subprocess.run(["clang++", "-std=c++17", "-O2"] + inc + [os.path.join(HERE, src), "-o", exe], check=True)


def run(name, events=(), sets=(), seconds=2.0, block=128, program=None, bpm=None, dump_end=False, settle=True):
    """Plays a score; returns (stats, stereo float64 [n, 2]). With dump_end, stats["params"] holds
    every parameter as the render left it."""
    path = os.path.join(OUT_DIR, name + ".f32")
    cmd = [HOST, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path]
    if settle:
        cmd += ["--settle", "10"]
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
        raise RuntimeError("loom_host failed: %s\n%s" % (" ".join(cmd), p.stderr))
    if "still weaving" in p.stderr:
        raise RuntimeError("loom_host: the smear bank never arrived: %s" % " ".join(cmd))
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


def held(notes, seconds, vel=100, t0=0.0):
    ev = []
    for n in notes:
        ev += note(n, t0, seconds, vel)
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


def params_meta():
    with open(os.path.join(ROOT, "plugins", "Loom", "build", "params.json")) as f:
        return json.load(f)


def is_viz(p):
    return not p["automatable"]          # the Viz parameters are the only ones a host cannot automate


def dump(sets=(), program=None):
    """Every parameter as the plugin holds it: [{"index", "name", "value" (normalized), "display"}]."""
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


def highs_vs_lows(y):
    """dB of the energy from 2 to 10 kHz over the energy from 100 to 600 Hz."""
    p = np.abs(np.fft.rfft(y * np.hanning(len(y)))) ** 2
    f = np.fft.rfftfreq(len(y), 1.0 / SR)
    hi = p[(f >= 2000) & (f < 10000)].sum()
    lo = p[(f >= 100) & (f < 600)].sum()
    return 10 * np.log10(max(hi, 1e-30) / max(lo, 1e-30))


def centroid(y):
    p = np.abs(np.fft.rfft(y * np.hanning(len(y)))) ** 2
    f = np.fft.rfftfreq(len(y), 1.0 / SR)
    return float((p * f).sum() / max(p.sum(), 1e-30))


def period(y, lo, hi):
    """The lag (s) of the highest normalised autocorrelation between lo and hi seconds."""
    n = len(y)
    m = 1 << int(np.ceil(np.log2(2 * n)))
    F = np.fft.rfft(y, m)
    ac = np.fft.irfft(F * np.conj(F), m)[:n]
    ac /= np.maximum(np.arange(n, 0, -1), 1)
    a, b = int(lo * SR), int(hi * SR)
    k = a + int(np.argmax(ac[a:b]))
    # parabolic refinement
    if 0 < k < n - 1:
        y0, y1, y2 = ac[k - 1], ac[k], ac[k + 1]
        d = 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2) if (y0 - 2 * y1 + y2) != 0 else 0.0
        return (k + d) / SR
    return k / SR


def corr(a, b):
    n = min(len(a), len(b))
    a, b = a[:n], b[:n]
    a = a - a.mean()
    b = b - b.mean()
    return float(np.dot(a, b) / max(np.sqrt(np.dot(a, a) * np.dot(b, b)), 1e-30))


def slide_corr(a, b):
    """The correlation of a with every stretch of b as long as a (b longer), every sample."""
    from scipy.signal import fftconvolve
    a = a - a.mean()
    n = len(a)
    num = fftconvolve(b, a[::-1], mode="valid")
    c1 = np.concatenate(([0.0], np.cumsum(b)))
    c2 = np.concatenate(([0.0], np.cumsum(b * b)))
    s1, s2 = c1[n:] - c1[:-n], c2[n:] - c2[:-n]
    var = np.maximum(s2 - s1 * s1 / n, 1e-30)
    return num / np.sqrt(var * np.dot(a, a))


def best_corr(a, b, max_lag):
    """The highest correlation of a with b shifted by up to max_lag samples either way."""
    best = -1.0
    n = min(len(a), len(b)) - 2 * max_lag
    for lag in range(-max_lag, max_lag + 1):
        best = max(best, corr(a[max_lag:max_lag + n], b[max_lag + lag:max_lag + lag + n]))
    return best


# ------------------------------------------------------------------------------------ recall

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

    # A program sets the sound, not how it is played: Steal and Dice Mode, set away from their
    # defaults, survive a change through every program, and the panel lands on the last one.
    player = ["Steal=Oldest", "Dice Mode=Motion"]
    ev = note(60, 0, 1.5) + ["%.3f:prog:%d" % (0.2 + 0.005 * i, i) for i in range(len(names))]
    stats, _ = run("program_change_keeps_player", ev, player, seconds=1.6, dump_end=True)
    end, start, last = stats["params"], dump(player), dump(program=len(names) - 1)
    kept = {k: end[k]["value"] == start[k]["value"] for k in nonviz if end[k]["name"] in ("Steal", "Dice Mode")}
    browser = ("Browse", "Open", "Back", "Dice")
    panel = [end[k]["name"] for k in nonviz if k not in kept and end[k]["name"] not in browser and
             abs(end[k]["value"] - last[k]["value"]) > 1e-6]
    report("program_change_keeps_steal_and_dice_mode", len(kept) == 2 and all(kept.values()) and not panel,
           changes=len(names), kept=" ".join("%s=%s" % (end[k]["name"], ok) for k, ok in kept.items()),
           panel_not_on_last_program=panel[:4] or 0)

    tags = [n.split(" ", 1)[0] for n in names[1:]]
    blocks = [t for k, t in enumerate(tags) if k == 0 or t != tags[k - 1]]
    bad = [n for n in names[1:] if not re.fullmatch(r"[A-Z]{2,7} [A-Z0-9][A-Za-z0-9 '\-]+", n)]
    report("program_names", 65 <= len(names) <= 129 and len(set(names)) == len(names) and not bad and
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
    """1 ms frames of the 9 kHz high-passed output (the peak of both channels)."""
    hp = np.abs(sosfilt(butter(4, 9000, "hp", fs=SR, output="sos"), x, axis=0)).max(axis=1)
    n = len(hp) // FRAME
    return hp[: n * FRAME].reshape(n, FRAME).max(axis=1)


def move_clicks(x, at, settle=0.12):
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


def far_move(p, value):
    if p["kind"] == "choice":
        n = len(p["choices"])
        i = int(round(value * (n - 1)))
        return "@%.9g" % (((i + n // 2) % n) / float(n - 1))
    return "@1" if value < 0.5 else "@0"


# Bases for the click checks: each engine with its character turned up (Aurora, a pad, so the
# source itself has no onsets for the detector to mistake).
BASES = {
    "tape": ["Phase=40", "Wear=30", "Age=20", "Overdub=50", "Wow=20", "Flutter=10", "Loop Start=20", "Loop End=45",
             "Cutoff=800", "Resonance=20"],
    "smear": ["Engine=Smear", "Stretch=20", "Blur=30", "Shimmer=20", "Cutoff=500", "Resonance=20"],
    "mosaic": ["Engine=Mosaic", "Match=40", "Fragment=150", "Shuffle=20", "Cutoff=800", "Resonance=20"],
}
NO_MOVE = ("Dice", "Dice Mode", "Browse", "Open", "Back", "Steal", "Mode", "Bend", "Glide", "Vel Sens", "Engine", "Source")


def check_clicks():
    meta = params_meta()
    params = [p for p in meta["params"] if not is_viz(p) and p["name"] not in NO_MOVE]
    dt = 0.5
    for base_name, base in BASES.items():
        now = {d["index"]: d["value"] for d in dump(base)}
        groups = [params[k:k + 12] for k in range(0, len(params), 12)]
        for gi, group in enumerate(groups):
            ev, at, t = [], [], 1.5
            for p in group:
                ev += ["%.3f:set:%s=%s" % (t, p["name"], far_move(p, now[p["index"]])),
                       "%.3f:set:%s=@%.9g" % (t + dt, p["name"], now[p["index"]])]
                at += [t, t + dt]
                t += 2 * dt
            secs = t + 0.5
            _, x = run("clicks_%s_%d" % (base_name, gi), held(CHORD, secs) + ev, base, seconds=secs)
            r, tt = move_clicks(x, at)
            who = group[min(len(group) - 1, int((tt - 1.5) // (2 * dt)))]["name"]
            report("clicks_%s_knobs_%d" % (base_name, gi + 1), r < 4.0, moves=len(at), worst_ratio=r, at_s=tt,
                   param=who)

    # Engine changes and source changes under a held chord.
    for base_name, base in BASES.items():
        ev, at, t = [], [], 1.5
        for eng in ("Tape", "Smear", "Mosaic", "Tape", "Mosaic", "Smear", "Tape"):
            ev.append("%.3f:set:Engine=%s" % (t, eng))
            at.append(t)
            t += 0.6
        secs = t + 0.5
        _, x = run("clicks_engine_%s" % base_name, held(CHORD, secs) + ev, base, seconds=secs)
        r, tt = move_clicks(x, at, settle=0.2)
        report("clicks_engine_changes_from_%s" % base_name, r < 4.0, moves=len(at), worst_ratio=r, at_s=tt)
    for base_name, base in BASES.items():
        ev, at, t = [], [], 1.5
        for src in ("Strings", "Aurora", "Drone", "Glass", "Aurora"):
            ev.append("%.3f:set:Source=%s" % (t, src))
            at.append(t)
            t += 0.8
        secs = t + 0.5
        _, x = run("clicks_source_%s" % base_name, held(CHORD, secs) + ev, base, seconds=secs)
        r, tt = move_clicks(x, at, settle=0.2)
        report("clicks_source_changes_%s" % base_name, r < 4.0, moves=len(at), worst_ratio=r, at_s=tt)

    # Every program change under a held chord: the old notes fade out in 8 ms on the old sound,
    # and the new program's chord comes 150 ms later, after the judged window (its attack is the
    # program's sound, not the change's: KEYS Pulse Lead's filter sweep alone scores 5).
    names = meta["programs"]
    ev, at, t = held(CHORD, 1.05), [], 1.0
    for i in range(len(names)):
        ev.append("%.3f:prog:%d" % (t, i))
        ev += held(CHORD, t + 0.55, t0=t + 0.15)
        at.append(t)
        t += 0.5
    secs = t + 0.5
    _, x = run("clicks_programs", ev, seconds=secs)
    r, tt = move_clicks(x, at, settle=0.1)
    report("clicks_program_changes", r < 4.0, changes=len(at), worst_ratio=r, at_s=tt,
           program=names[min(len(names) - 1, int(round((tt - 1.0) / 0.5)))])

    # The detector works: in each base's chord with nothing moving, a one-sample tick of -60 dBFS
    # and a 0.04 dB gain step at a peak (0.1 dB on Smear, whose still noise masks a smaller
    # step) must both read over 4. The bases are dark (Cutoff 800 Hz, Smear 500 Hz) as Strata's:
    # above 9 kHz, where the detector listens, a bright chord hides both.
    worst, rows = (1e9, ""), {}
    for eng in ("tape", "smear", "mosaic"):
        _, idle = run("clicks_idle_" + eng, held(CHORD, 3.0), BASES[eng], seconds=3.0)
        a = int(1.7 * SR)
        pos = a + int(np.argmax(np.abs(idle[a:a + SR // 50, 0])))
        stepped = idle.copy()
        stepped[pos:] *= 0.9886 if eng == "smear" else 0.995
        ticked = idle.copy()
        ticked[pos, 0] += 1e-3
        for label, y in (("step", stepped), ("tick", ticked)):
            r, _ = move_clicks(y, [pos / SR])
            rows[eng + "_" + label] = r
            worst = min(worst, (r, eng + " " + label))
    report("clicks_planted_found", worst[0] > 4.0, weakest=worst[1], **rows)


# ------------------------------------------------------------------------------------ bounded

def check_bounded():
    # Output -12: the clipper at the output never hides a path that grows inside.
    loud = ["Output=-12", "Overdub=100", "Loop Start=20", "Loop End=21", "LFO>Pos=60", "LFO Rate=0.3", "Wow=100", "Flutter=100",
            "Drift=100", "Resonance=100", "Cutoff=900", "Env Amt=0", "Sustain=100", "Phase=100"]
    for eng in ("Tape", "Smear", "Mosaic"):
        sets = loud + ["Engine=" + eng] + (["Shimmer=100", "Stretch=2"] if eng == "Smear" else []) + \
            (["Match=100", "Fragment=20", "Shuffle=100"] if eng == "Mosaic" else [])
        stats, x = run("bounded_" + eng.lower(), held(EIGHT, 20.0, 127), sets, seconds=20.0)
        early, late = rms(seg(x, 2.0, 7.0).ravel()), rms(seg(x, 15.0, 20.0).ravel())
        report("bounded_overdub_" + eng.lower(), stats["nonfinite"] == 0 and stats["peak_db"] < 0.0 and
               db(late) - db(early) < 1.0, peak_dbfs=stats["peak_db"], early_rms_db=db(early),
               late_rms_db=db(late))


# ------------------------------------------------------------------------------------ tape

LOOP = ["Start=20", "Loop Start=20", "Loop End=30", "Width=0", "Vel Sens=0"]


def check_tape():
    # Varispeed: the loop at the root and an octave up.
    _, a = run("tape_root", note(48, 0, 6.0), LOOP, seconds=6.0)
    _, b = run("tape_octave", note(60, 0, 6.0), LOOP, seconds=6.0)
    pa = period(mono(seg(a, 0.5, 5.5)), 0.1, 2.0)
    pb = period(mono(seg(b, 0.5, 5.5)), 0.05, 1.0)
    report("tape_varispeed_octave", abs(pb / pa - 0.5) < 0.002, root_period_s=pa, octave_period_s=pb,
           ratio=pb / pa)

    # Phase: the first note's loop is 0.8124 long at Phase 100 %.
    _, c = run("tape_phase", note(48, 0, 6.0), LOOP + ["Phase=100"], seconds=6.0)
    pc = period(mono(seg(c, 0.5, 5.5)), 0.1, 2.0)
    report("tape_phase_first_loop", abs(pc / pa - 0.81244) < 0.003, period_s=pc, ratio=pc / pa, expected=0.81244)

    # Overdub: the loop moves at 3 s; with overdub the sound after it still repeats the pass
    # before (the old loop replays through the delay), without it the new material does not.
    move = ["3:set:Loop Start=50", "3:set:Loop End=60"]
    rows = {}
    for od in (0, 90):
        _, x = run("tape_overdub_%d" % od, note(48, 0, 6.0) + move, LOOP + ["End=100", "Overdub=%d" % od], seconds=6.0)
        y = mono(x)
        P = pa
        t = 3.0 + 0.3
        rows[od] = corr(seg(y, t, t + P), seg(y, t - P, t))
    report("tape_overdub_keeps_old_loop", rows[90] > 0.6 and rows[0] < 0.4, repeat_corr_overdub_90=rows[90],
           repeat_corr_overdub_0=rows[0])

    # Wear: the highs (2 to 10 kHz) against the lows (100 to 600 Hz), pass 2 against pass 9.
    tilt = {}
    for wear in (0, 100):
        _, x = run("tape_wear_%d" % wear, note(48, 0, 1.0 + 9 * pa), LOOP + ["Wear=%d" % wear], seconds=1.0 + 9 * pa)
        y = mono(x)
        tilt[wear] = (highs_vs_lows(seg(y, 0.05 + pa, 0.05 + 2 * pa)), highs_vs_lows(seg(y, 0.05 + 8 * pa, 0.05 + 9 * pa)))
    drop = tilt[100][0] - tilt[100][1]
    flat = tilt[0][0] - tilt[0][1]
    report("tape_wear_darkens", drop > 10.0 and abs(flat) < 1.0, highs_drop_wear100_db=drop, highs_drop_wear0_db=flat)

    # Reverse: the loop backwards (the forward loop reversed in time matches it).
    _, f = run("tape_fwd", note(48, 0, 5.0), LOOP, seconds=5.0)
    _, r = run("tape_rev", note(48, 0, 5.0), LOOP + ["End=30", "Reverse=1"], seconds=5.0)   # from Loop End
    yf = mono(seg(f, 1.0, 1.0 + pa))[::-1]
    yr = mono(seg(r, 1.0, 4.0))
    # find where the reversed loop sits in the reverse render
    best = float(slide_corr(yf, yr).max())
    report("tape_reverse_plays_backwards", best > 0.9, best_corr=best)

    # Age: dropouts appear. Each 20 ms frame against the same frame at Age 0 (the loop's timing
    # is the same in both): a dropout is a frame 6 dB further down than the median difference.
    lv = {}
    for age in (0, 100):
        _, x = run("tape_age_%d" % age, note(48, 0, 12.0), LOOP + ["Loop End=22", "Age=%d" % age], seconds=12.0)
        y = mono(seg(x, 1.0, 12.0))
        n = int(0.02 * SR)
        lv[age] = np.array([db(rms(y[i:i + n])) for i in range(0, len(y) - n, n)])
    d = lv[0] - lv[100]
    dip = float(d.max() - np.median(d))
    report("tape_age_dropouts", dip > 6.0, deepest_dropout_db=dip, median_level_change_db=float(np.median(d)))


# ------------------------------------------------------------------------------------ smear

def band_levels(y):
    """Third-octave band levels (dB, 100 Hz to 8 kHz) of y, less their mean."""
    f = np.fft.rfftfreq(len(y), 1.0 / SR)
    edges = 100.0 * 2.0 ** (np.arange(0, 19) / 3.0)
    p = np.abs(np.fft.rfft(y * np.hanning(len(y)))) ** 2
    lv = 10 * np.log10(np.maximum([p[(f >= a) & (f < b)].sum() for a, b in zip(edges[:-1], edges[1:])], 1e-20))
    return lv - lv.mean()


def change(y):
    """How far the sound moves in 5 s: the mean difference (dB) of the band levels of 0.5..2.5 s
    and 5.5..7.5 s. Bands over 2 s, not bins over a short window: a stretch's scattered phases
    make every bin flicker even when the sound stands still."""
    return float(np.mean(np.abs(band_levels(seg(y, 0.5, 2.5)) - band_levels(seg(y, 5.5, 7.5)))))


def check_smear():
    _, t = run("smear_tape", note(48, 0, 8.0), ["Width=0"], seconds=8.0)
    _, s100 = run("smear_x100", note(48, 0, 8.0), ["Width=0", "Engine=Smear", "Stretch=100", "Blur=0"], seconds=8.0)
    _, s2 = run("smear_x2", note(48, 0, 8.0), ["Width=0", "Engine=Smear", "Stretch=2", "Blur=0"], seconds=8.0)
    ct, c100, c2 = change(mono(t)), change(mono(s100)), change(mono(s2))
    report("smear_still_at_x100", c100 / ct < 0.2 and c100 < 0.5 * c2, change_tape_db=ct, change_x100_db=c100,
           change_x2_db=c2)

    # Blur: at x10 the smear moves through 0.7 s of the source in 7 s; Blur 100 averages 1.5 s
    # either side, so it moves far less.
    _, b0 = run("smear_blur0", note(48, 0, 8.0), ["Width=0", "Engine=Smear", "Stretch=5", "Blur=0"], seconds=8.0)
    _, b100 = run("smear_blur100", note(48, 0, 8.0), ["Width=0", "Engine=Smear", "Stretch=5", "Blur=100"], seconds=8.0)
    cb0, cb100 = change(mono(b0)), change(mono(b100))
    report("smear_blur_smooths", cb100 < 0.6 * cb0, change_blur0_db=cb0, change_blur100_db=cb100)

    _, sh = run("smear_shimmer", note(48, 0, 4.0), ["Width=0", "Engine=Smear", "Shimmer=100"], seconds=4.0)
    _, s0 = run("smear_plain", note(48, 0, 4.0), ["Width=0", "Engine=Smear"], seconds=4.0)
    ratio = centroid(mono(seg(sh, 0.5, 3.5))) / centroid(mono(seg(s0, 0.5, 3.5)))
    report("smear_shimmer_up", ratio > 1.4, centroid_ratio=ratio)

    b = json.loads(subprocess.run([BENCH, "fft"], stdout=subprocess.PIPE, text=True, check=True).stdout)
    report("smear_fft_exact", b["dft_rel_err"] < 1e-5 and b["roundtrip_err"] < 1e-5, **b)
    # The bank is the same at every Stretch; Blur 100 is its slowest render (the widest average).
    rows = {}
    for secs, blur in ((1, 1.0), (10, 1.0), (10, 0.2)):
        rows[secs, blur] = json.loads(subprocess.run([BENCH, str(secs), "3", str(blur)], stdout=subprocess.PIPE,
                                                     text=True, check=True).stdout)
    ten = rows[10, 1.0]["render_s"]
    report("smear_render_time", ten * 25 < 2.0, per_second_of_source_ms=1000 * rows[1, 1.0]["render_s"],
           ten_s_any_stretch_blur100_ms=1000 * ten, ten_s_blur20_ms=1000 * rows[10, 0.2]["render_s"],
           frames_10s=rows[10, 1.0]["frames"], a17_estimate_s=25 * ten)


# ------------------------------------------------------------------------------------ mosaic

def check_mosaic():
    plain = ["Width=0", "Vel Sens=0", "Shuffle=0", "Wander=0", "Drift=0", "Slice=Grid"]
    _, t = run("mosaic_tape", note(48, 0, 4.0), plain, seconds=4.0)
    _, m0 = run("mosaic_match0", note(48, 0, 4.0), plain + ["Engine=Mosaic", "Match=0"], seconds=4.0)
    _, m100 = run("mosaic_match100", note(48, 0, 4.0), plain + ["Engine=Mosaic", "Match=100"], seconds=4.0)
    c0 = corr(mono(seg(t, 0.3, 3.5)), mono(seg(m0, 0.3, 3.5)))
    c100 = corr(mono(seg(t, 0.3, 3.5)), mono(seg(m100, 0.3, 3.5)))
    _, m0o = run("mosaic_match0_onset", note(48, 0, 4.0), plain[:-1] + ["Engine=Mosaic", "Match=0", "Slice=Onset"],
                 seconds=4.0)
    c0o = corr(mono(seg(t, 0.3, 3.5)), mono(seg(m0o, 0.3, 3.5)))
    report("mosaic_match_0_rebuilds_source", c0 > 0.98 and c0o > 0.98, corr_with_tape_grid=c0,
           corr_with_tape_onset=c0o)
    report("mosaic_match_100_reweaves", c100 < 0.5, corr_with_tape=c100)
    _, s = run("mosaic_shuffle", note(48, 0, 4.0), plain + ["Engine=Mosaic", "Match=0", "Shuffle=100"], seconds=4.0)
    _, w = run("mosaic_wander", note(48, 0, 4.0), plain + ["Engine=Mosaic", "Match=0", "Wander=100"], seconds=4.0)
    cs = corr(mono(seg(t, 0.3, 3.5)), mono(seg(s, 0.3, 3.5)))
    cw = corr(mono(seg(t, 0.3, 3.5)), mono(seg(w, 0.3, 3.5)))
    report("mosaic_shuffle_and_wander_move", cs < 0.8 and cw < 0.95, corr_shuffle=cs, corr_wander=cw)


# ------------------------------------------------------------------------------------ lfosync

def check_lfosync():
    # A square on the cutoff at 1/4 with the note off the beat (0.37 s): the filter opens on every
    # beat at 120 and at 90 bpm (locked to the song position, not to the note). The opening is
    # found by fitting a square wave one beat long to the level above 3 kHz (1 ms frames) at
    # every offset; a fixed delay (the LFO's 1.5 ms smoothing, the cutoff's, the detector's) is
    # the same at both tempi, a phase error would grow with the beat.
    delays = {}
    for bpm in (120, 90):
        beat = 60.0 / bpm
        sets = ["Cutoff=700", "LFO>Cutoff=100", "LFO Sync=1", "LFO Div=1/4", "LFO Shape=Square", "Width=0"]
        _, x = run("lfosync_%d" % bpm, note(60, 0.37, 4.0), sets, seconds=4.0, bpm=bpm)
        hi = sosfilt(butter(4, 3000, "hp", fs=SR, output="sos"), mono(x))
        n = int(0.001 * SR)
        e = np.array([rms(hi[i:i + n]) for i in range(0, len(hi) - n, n)])
        lv = 20 * np.log10(np.maximum(e, 1e-9))[600:]
        lv -= lv.mean()
        t = (np.arange(len(lv)) + 600) / 1000.0
        offsets = np.arange(-int(beat * 500), int(beat * 500)) / 1000.0
        fit = [float(np.dot(lv, np.where(((t - d) % beat) < beat / 2, 1.0, -1.0))) for d in offsets]
        k = int(np.argmax(fit))
        delays[bpm] = float(offsets[k])
        sharp = fit[k] / float(np.sum(np.abs(lv)))
        report("lfo_sync_1_4_at_%d" % bpm, 0.0 <= delays[bpm] < 0.010 and sharp > 0.7, delay_ms=1000 * delays[bpm],
               fit=sharp)
    d = abs(delays[120] - delays[90])
    report("lfo_sync_delay_fixed", d < 0.0015, delay_120_vs_90_ms=1000 * d)


# ------------------------------------------------------------------------------------ voicing

def check_voicing():
    # Mono: a chord played one key after another sounds as the last key alone once the first
    # notes' 8 ms fades are over (each new key retriggers voice 0 with a crossfade).
    sets = ["Mode=Mono", "Release=5", "Attack=1"]
    _, a = run("mono_chord", note(48, 0.0, 2.0) + note(55, 0.3, 2.0) + note(60, 0.6, 2.0), sets, seconds=2.5)
    _, b = run("mono_alone", note(48, 0.0, 0.3) + note(55, 0.3, 0.6) + note(60, 0.6, 2.0), sets, seconds=2.5)
    d = float(np.abs(seg(a, 0.7, 1.9) - seg(b, 0.7, 1.9)).max())
    report("mono_plays_one_voice", d < 1e-6, max_diff=d)

    # Steal Released: a ninth key with eight held does not sound.
    nine = EIGHT + [72]
    _, a = run("steal_nine", held(EIGHT, 2.0) + note(72, 0.5, 2.0), seconds=2.5)
    _, b = run("steal_eight", held(EIGHT, 2.0), seconds=2.5)
    d = float(np.abs(a - b).max())
    report("steal_released_keeps_held", d == 0.0, keys=len(nine), max_diff=d)

    # Glide in Legato: the second key glides (Tape varispeed: the loop period follows).
    _, g = run("legato_glide", note(48, 0.0, 3.0) + note(60, 1.0, 3.0), LOOP + ["Mode=Legato", "Glide=300"], seconds=3.0)
    _, s = run("legato_step", note(48, 0.0, 3.0) + note(60, 1.0, 3.0), LOOP + ["Mode=Legato", "Glide=0"], seconds=3.0)
    diff_early = rms(seg(g, 1.02, 1.2).ravel() - seg(s, 1.02, 1.2).ravel())
    diff_late = rms(seg(g, 2.5, 2.9).ravel() - seg(s, 2.5, 2.9).ravel())
    report("legato_glide_moves_pitch", diff_early > 0.01 and stats_ok(g), glide_vs_step_early=diff_early,
           glide_vs_step_late=diff_late)


def stats_ok(x):
    return bool(np.isfinite(x).all())


# ------------------------------------------------------------------------------------ programs

def kweight(x):
    """BS.1770's K-weighting at 44.1 kHz (RBJ biquads): +4 dB shelf from 1.5 kHz, 38 Hz high pass."""
    w0 = 2 * np.pi * 1500.0 / SR
    a, c = 10 ** (4.0 / 40), np.cos(w0)
    sa = 2 * np.sqrt(a) * np.sin(w0) / 2 * np.sqrt(2)
    x = lfilter([a * ((a + 1) + (a - 1) * c + sa), -2 * a * ((a - 1) + (a + 1) * c), a * ((a + 1) + (a - 1) * c - sa)],
                [(a + 1) - (a - 1) * c + sa, 2 * ((a - 1) - (a + 1) * c), (a + 1) - (a - 1) * c - sa], x, axis=0)
    w0 = 2 * np.pi * 38.0 / SR
    al, c = np.sin(w0), np.cos(w0)
    return lfilter([(1 + c) / 2, -(1 + c), (1 + c) / 2], [1 + al, -2 * c, 1 - al], x, axis=0)


def loudness(x):
    """The loudest 100 ms of the K-weighted output (both channels' power summed), in dB (Strata's
    measure: a pluck's attack and a pad's swell compare as they are heard)."""
    n = SR // 10
    e = np.convolve(np.sum(kweight(x) ** 2, axis=1), np.ones(n) / n, mode="valid")
    return 10 * np.log10(max(float(e.max()), 1e-24))


LOUDNESS_WINDOW_DB = 6.0


def check_programs():
    def one(i, name):
        blocks = (32, 128, 512) if name == "Init" else (128,)
        worst, nonfinite, dc, quiet, loud = -240.0, 0, -240.0, 0.0, None
        for block in blocks:
            for notes in (FOUR, EIGHT):
                for vel in (100, 127):
                    stats, x = run("prog_%d_%d_%d_%d" % (i, block, len(notes), vel), held(notes, 3.0, vel), program=i,
                                   seconds=3.5, block=block)
                    worst = max(worst, stats["peak_db"])
                    nonfinite += stats["nonfinite"]
                    dc = max(dc, db(np.abs(x.mean(axis=0)).max()))
                    quiet = min(quiet, db(rms(seg(x, 0.2, 1.9).ravel())))
                    if block == 128 and notes is FOUR and vel == 100:
                        loud = loudness(x)
        return dict(name=name, ok=nonfinite == 0 and worst < 0.0 and dc < -40 and quiet > -60, peak=worst,
                    nonfinite=nonfinite, dc=dc, quiet=quiet, loud=loud, renders=4 * len(blocks))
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
    if OUT_KEEP:
        with open(os.path.join(OUT_DIR, "loudness.json"), "w") as f:
            json.dump([(r["name"], r["loud"] - med, r["peak"]) for r in rows], f, indent=1)

    meta = params_meta()
    rng = np.random.default_rng(2026)
    worst, nonfinite = -240.0, 0
    skip = ("Output", "Open", "Back", "Dice", "Browse")
    for k in range(40):
        sets = ["%s=@%.6f" % (p["name"], rng.random()) for p in meta["params"] if not is_viz(p) and p["name"] not in skip]
        stats, x = run("random_%d" % k, held(FOUR, 1.5, 127), sets + ["Output=0"], seconds=2.0)
        worst = max(worst, stats["peak_db"])
        nonfinite += stats["nonfinite"]
    report("random_patches_40", nonfinite == 0 and worst < 0.0, nonfinite=nonfinite, worst_peak_dbfs=worst)


# ------------------------------------------------------------------------------------ dice

DICE_KEEP = ("Output", "Engine", "Source", "Transpose", "Tune", "Key Track", "Mode", "Bend", "Start", "End",
             "Loop Start", "Loop End", "Steal", "Dice Mode", "Browse", "Open", "Back")
MOTION = ("Wow", "Flutter", "Shuffle", "Wander", "Drift", "LFO Sync", "LFO Rate", "LFO Div", "LFO Shape",
          "LFO>Pitch", "LFO>Cutoff", "LFO>Pos")
BLOCKS = {"Tape": ("Phase", "Wear", "Age", "Overdub", "Wow", "Flutter", "Reverse"),
          "Smear": ("Stretch", "Scan", "Blur", "Shimmer"),
          "Mosaic": ("Match", "Fragment", "Slice", "Shuffle", "Wander")}


def check_dice():
    meta = params_meta()
    params = [p for p in meta["params"] if not is_viz(p)]
    ev = [e for n in FOUR for e in note(n, 0.3, 2.3)]
    for engine in ("Tape", "Smear", "Mosaic"):
        others = [n for e, names in BLOCKS.items() if e != engine for n in names]
        for mode in ("All", "Sound", "Motion", "Nudge"):
            base = ["Dice Mode=" + mode, "Engine=" + engine]
            # The baseline is the same render with no roll: the browser moves Browse on its own
            # when its listing arrives, and that is not the Dice's doing.
            st, _ = run("dice_%s_%s_ref" % (engine, mode), ev, base, seconds=2.8, dump_end=True)
            start = {d["name"]: d for d in st["params"]}
            worst, quiet, nonfinite, kept, wrong, spring, moved, step = -240.0, 0.0, 0, [], [], [], [], (0.0, "")
            patches = set()
            for k in range(8):
                stats, x = run("dice_%s_%s_%d" % (engine, mode, k), ["%g:set:Dice=@1" % (0.05 + 0.0113 * k)] + ev,
                               base, seconds=2.8, dump_end=True)
                after = {d["name"]: d for d in stats["params"]}
                worst = max(worst, stats["peak_db"])
                nonfinite += stats["nonfinite"]
                quiet = min(quiet, db(rms(seg(x, 0.6, 2.4).ravel())))
                changed = [p["name"] for p in params if p["name"] != "Dice" and
                           abs(after[p["name"]]["value"] - start[p["name"]]["value"]) > 1e-6]
                kept += [n for n in changed if n in DICE_KEEP or n in others]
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
            least = 2 if mode == "Nudge" else (3 if mode == "Motion" else 8)
            ok = nonfinite == 0 and worst < 0.0 and quiet > -50 and not kept and not wrong and not spring and \
                len(patches) == 8 and min(moved) >= least
            if mode == "Nudge":
                ok = ok and step[0] <= 0.25
            report("dice_%s_%s" % (engine.lower(), mode.lower()), ok, worst_peak_dbfs=worst, quietest_rms_dbfs=quiet,
                   nonfinite=nonfinite, params_moved=[min(moved), max(moved)], distinct=len(patches),
                   kept_moved=sorted(set(kept)) or 0, outside_mode=sorted(set(wrong))[:6] or 0,
                   **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))


# ------------------------------------------------------------------------------------ cpu

def cpu_of(sets=(), program=None, runs=3, seconds=10.0):
    """The render harness's CPU figure (process time over audio time) for an 8-note chord, the
    best of `runs` (the least disturbed by whatever else the machine does)."""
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


def check_cpu():
    typical = cpu_of(program=0)
    report("cpu_init_8_notes", typical < 0.3, cpu_pct=typical, budget=0.3)
    for eng in ("Smear", "Mosaic"):
        c = cpu_of(["Engine=" + eng])
        report("cpu_%s_8_notes" % eng.lower(), c < 0.6, cpu_pct=c, budget=0.6)
    names = params_meta()["programs"]
    rank = sorted((cpu_of(program=i, runs=1, seconds=4.0), i) for i in range(len(names)))[-3:]
    top = max((cpu_of(program=i), names[i]) for _, i in rank)
    report("cpu_costliest_program_8_notes", top[0] < 0.6, cpu_pct=top[0], budget=0.6, program=top[1])


CHECKS = {
    "recall": check_recall,
    "distinct": check_distinct,
    "clicks": check_clicks,
    "bounded": check_bounded,
    "tape": check_tape,
    "smear": check_smear,
    "mosaic": check_mosaic,
    "lfosync": check_lfosync,
    "voicing": check_voicing,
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
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="loom_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    if not os.path.exists(LIB):
        print("Build the plugin first: python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Loom")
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
