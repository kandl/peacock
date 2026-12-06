#!/usr/bin/env python3
"""Flint sound checks: plays scores through tests/flint_host.cpp and measures the output.

Run from anywhere with the workspace venv, after building the plugin:
    .venv/bin/python -I plugins/Flint/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

The checks, and what each one is really asking:

  notes       Notes 36..43 strike Kick, Snare, Clap, C.Hat, O.Hat, L.Tom, H.Tom, Perc (the
              strike shows on that voice's Viz value and no other); every other note wraps
              onto the same eight; a note off changes nothing, sample for sample; the render
              harness's held notes 48, 55, 60, 64 strike O.Hat, C.Hat, Kick and O.Hat.
  retrigger   Every voice, rung long and struck again while loud: the old strike gives way
              without a click (above 9 kHz the retrigger is no louder than the same strike
              from silence, within 2x).
  choke       C.Hat silences a ringing O.Hat (60 dB down within 20 ms), without a click; with
              Hat Choke off the open hat rings on.
  latched     Model, Tune, Decay, Tone, the shape control, Vary, Vel Sens, Drift and Hat Choke
              moved while strikes ring change nothing that already sounds, sample for sample.
  velocity    Vel Sens 0: velocity 30 and 127 render the same, sample for sample. Vel Sens
              100: velocity 64 is 6 dB under 127 (within 1.5 dB) and darker; 50 (the
              default) is 3 dB under.
  vary        Vary 0: eight strikes, eight identical copies. Vary 100: the strikes spread in
              pitch (up to +-60 cents) and level (up to +-3 dB), none the same.
  drift       Drift 100: the kit's pitch wanders slowly (successive strikes closer to each
              other than the whole spread); Drift 0 holds it.
  routing     All Main: every voice on outputs 1-2 and nothing elsewhere. Split: Kick, Snare,
              Clap on 1-2, the hats on 3-4, the toms on 5-6, Perc on 7-8, nothing elsewhere.
  bus         Tone +100 brightens and -100 darkens the kit (spectral centroid); Drive 100
              adds harmonics to a sine kick and keeps its loudness within 4 dB.
  trims       Every model at its voice's defaults lands within 1 dB of the voice's loudness
              target (prints the modelTrim table in flint_models.h's layout).
  recall      Every program, traced out of the plugin and set again by name, gives the same
              parameters and the same sound, sample for sample. Program 0 is Init and equals
              the defaults; names are "TAG Name" in 24 characters, one block per tag; a
              program change leaves Routing and Dice Mode alone.
  distinct    Every two programs differ in at least two parameters.
  clicks      No Level, Pan, Output, Drive, Tone or Routing move clicks, nor a program change;
              a planted click of -60 dB is found.
  bounded     Every voice at Level 100, Drive 100, Output +12 dB, velocity 127 at 16ths for
              10 s, Tone at both ends: finite, under 0 dBFS, no growth.
  programs    Every program plays the groove (block 128; Init at 32, 128 and 512 too) at two
              accents: finite, under 0 dBFS, not silent, no DC. The bank's loudness on the
              groove: every program within 3 dB of the median. 40 random patches: finite,
              under 0 dBFS.
  dice        Dice in each mode, eight rolls: Sound moves models, tunes, decays, tones, shapes,
              pans and the bus; Motion moves only Vary and Drift; Nudge moves a knob a quarter
              of its travel at most; Output, the Levels, Vel Sens, Hat Choke, Routing and Dice
              Mode never move; the button springs back; every roll plays, finite and under
              0 dBFS. After Sound rolls each voice stays in its territory (the kick under 100
              Hz, the low tom under the high tom, the open hat longer than the closed one).
  cpu         Init with all eight voices at 16ths within 0.3 % (the brief asks well inside);
              the costliest program and the worst case within 0.6 %.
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
LIB = os.path.join(ROOT, "plugins", "Flint", "build", "native",
                   "flint.dylib" if sys.platform == "darwin" else "flint.so")
SR = 44100

VOICES = ["Kick", "Snare", "Clap", "C.Hat", "O.Hat", "L.Tom", "H.Tom", "Perc"]
SHAPE = {"Kick": "Punch", "Snare": "Snap", "Clap": "Spread", "C.Hat": "Metal", "O.Hat": "Metal",
         "L.Tom": "Bend", "H.Tom": "Bend", "Perc": "Ring"}
MODELS = {"Kick": ["Analog", "Hard", "FM", "Skin"], "Snare": ["Analog", "FM", "Skin", "Crack"],
          "Clap": ["Analog", "Crowd", "Foley", "Crackle"], "C.Hat": ["Analog", "Noise", "FM", "Plate"],
          "O.Hat": ["Analog", "Noise", "FM", "Plate"], "L.Tom": ["Analog", "Skin", "FM", "Log"],
          "H.Tom": ["Analog", "Skin", "FM", "Log"], "Perc": ["Wood", "Cowbell", "Glass", "Zap"]}
# Each voice's loudness target at its defaults (one strike, velocity 100; K-weighted, loudest
# 100 ms): the Init kit's balance, and what modelTrim levels every model to.
TARGET = {"Kick": -20.0, "Snare": -23.0, "Clap": -25.0, "C.Hat": -30.0, "O.Hat": -27.0, "L.Tom": -23.0,
          "H.Tom": -23.0, "Perc": -26.0}

OUT_DIR = None
HOST = None
OUT_KEEP = False
results = []


def build():
    global HOST
    HOST = os.path.join(OUT_DIR, "flint_host")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(SDK, "framework"),
                    os.path.join(HERE, "flint_host.cpp"), "-o", HOST], check=True)


def run(name, events=(), sets=(), seconds=2.0, block=128, program=None, dump_end=False):
    """Plays a score; returns (stats, float64 [n, outputs]): columns 0-1 are the main pair, 2-3,
    4-5 and 6-7 the others. With dump_end, stats["params"] holds every parameter at the end."""
    path = os.path.join(OUT_DIR, name + ".f32")
    cmd = [HOST, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path]
    if dump_end:
        cmd.append("--dump-end")
    if program is not None:
        cmd += ["--program", str(program)]
    for s in sets:
        cmd += ["--set", s]
    cmd += list(events)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("flint_host failed: %s\n%s" % (" ".join(cmd), p.stderr))
    lines = p.stdout.strip().splitlines()
    stats = json.loads(lines[-1])
    if dump_end:
        stats["params"] = json.loads(lines[-2])
    x = np.fromfile(path, dtype=np.float32).astype(np.float64).reshape(-1, stats["outputs"])
    if not OUT_KEEP:
        os.remove(path)
    return stats, x


def hit(t, voice, vel=100):
    return "%.5f:on:%d:%d" % (t, 36 + VOICES.index(voice), vel)


def db(x):
    return 20.0 * np.log10(max(float(x), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


def seg(x, t0, t1):
    return x[int(round(t0 * SR)):int(round(t1 * SR))]


def main_pair(x):
    return x[:, :2]


def report(name, ok, **numbers):
    results.append((name, ok, numbers))

    def f(v):
        if isinstance(v, float):
            return "%.4g" % v
        if isinstance(v, (list, tuple)):
            return "[" + " ".join(f(u) for u in v) + "]"
        return str(v)
    print("%-36s %s  %s" % (name, "PASS" if ok else "FAIL", ", ".join("%s=%s" % (k, f(v)) for k, v in numbers.items())),
          flush=True)


def kweight(x):
    """BS.1770's K-weighting, its two filters designed at 44.1 kHz (RBJ biquads): a +4 dB high
    shelf from 1.5 kHz (slope 1) and a 38 Hz high pass (Q 0.5)."""
    w0 = 2 * np.pi * 1500.0 / SR
    a, c = 10 ** (4.0 / 40), np.cos(w0)
    sa = 2 * np.sqrt(a) * np.sin(w0) / 2 * np.sqrt(2)
    x = lfilter([a * ((a + 1) + (a - 1) * c + sa), -2 * a * ((a - 1) + (a + 1) * c), a * ((a + 1) + (a - 1) * c - sa)],
                [(a + 1) - (a - 1) * c + sa, 2 * ((a - 1) - (a + 1) * c), (a + 1) - (a - 1) * c - sa], x, axis=0)
    w0 = 2 * np.pi * 38.0 / SR
    al, c = np.sin(w0), np.cos(w0)
    return lfilter([(1 + c) / 2, -(1 + c), (1 + c) / 2], [1 + al, -2 * c, 1 - al], x, axis=0)


def loudness(x):
    """The loudest 100 ms of the K-weighted output (both channels' power summed), in dB."""
    n = SR // 10
    e = np.convolve(np.sum(kweight(x) ** 2, axis=1), np.ones(n) / n, mode="valid")
    return 10 * np.log10(max(float(e.max()), 1e-24))


def groove_loudness(x):
    """A groove's loudness: the K-weighted power over the whole loop (both channels), in dB."""
    return 10 * np.log10(max(float(np.mean(np.sum(kweight(x) ** 2, axis=1))), 1e-24))


def centroid(y):
    p = np.abs(np.fft.rfft(y * np.hanning(len(y)))) ** 2
    f = np.fft.rfftfreq(len(y), 1.0 / SR)
    return float((f * p).sum() / max(p.sum(), 1e-30))


def dominant(y, lo=20.0, hi=20000.0):
    n = 8 * len(y)
    p = np.abs(np.fft.rfft(y * np.hanning(len(y)), n))
    f = np.fft.rfftfreq(n, 1.0 / SR)
    band = (f >= lo) & (f <= hi)
    return float(f[band][np.argmax(p[band])])


def params_meta():
    with open(os.path.join(ROOT, "plugins", "Flint", "build", "params.json")) as f:
        return json.load(f)


def is_viz(p):
    return not p["automatable"]          # the Viz values are the only ones a host cannot automate


def dump(sets=(), program=None):
    """Every parameter as the plugin holds it: [{"index", "name", "value" (normalized)}]."""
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


# The groove every program plays: two bars of 16ths at 120 bpm, every voice, accents at 127.
STEP = 0.125


def groove(bars=2, accent=127, base=96, t0=0.05):
    pat = {
        "Kick": [0, 6, 8, 11, 16, 24, 26],
        "Snare": [4, 12, 20, 28],
        "Clap": [28],
        "C.Hat": [0, 2, 4, 6, 8, 10, 12, 16, 18, 20, 22, 24, 26],
        "O.Hat": [14, 30],
        "L.Tom": [29, 31],
        "H.Tom": [27],
        "Perc": [3, 7, 10, 19, 23],
    }
    ev = []
    for b in range(0, bars, 2):
        for v, steps in pat.items():
            for s in steps:
                vel = accent if s % 8 == 0 else base
                ev.append(hit(t0 + (b * 16 + s) * STEP, v, vel))
    return ev


# Long, dark strikes: tonal voices only (no noise layer to hide a click under), every one
# ringing for seconds.
DARK = ["Kick Decay=5000", "Kick Tone=0", "Kick Punch=0", "L.Tom Decay=5000", "L.Tom Tone=0",
        "H.Tom Decay=5000", "H.Tom Tone=0", "Perc Decay=5000", "Perc Model=Wood", "Perc Ring=100"]
DARK_VOICES = ["Kick", "L.Tom", "H.Tom", "Perc"]
LONG_ALL = ["%s Decay=5000" % v for v in VOICES]


# ------------------------------------------------------------------------------------ notes

def check_notes():
    meta = params_meta()
    vix = {p["name"]: p["index"] for p in meta["params"]}
    wrong = []
    for note in list(range(36, 44)) + [35, 44, 47, 48, 55, 60, 64, 100]:
        want = VOICES[(note - 36) % 8]
        stats, _ = run("note_%d" % note, ["0.01:on:%d:100" % note], seconds=0.12, dump_end=True)
        lit = [v for v in VOICES if stats["params"][vix["Viz " + v]]["value"] > 0.3]
        if lit != [want]:
            wrong.append("%d->%s" % (note, "/".join(lit) or "none"))
    report("notes_map_and_wrap", not wrong, notes_checked=16, wrong=wrong or 0)

    # A note off is ignored: on + off 5 ms later is the same render as the on alone.
    diff = 0.0
    for v in VOICES:
        n = 36 + VOICES.index(v)
        _, a = run("off_a_%d" % n, ["0.05:on:%d:100" % n], seconds=1.0)
        _, b = run("off_b_%d" % n, ["0.05:on:%d:100" % n, "0.055:off:%d" % n], seconds=1.0)
        diff = max(diff, float(np.abs(a - b).max()))
    report("note_off_ignored", diff == 0.0, voices=8, max_sample_diff=diff)

    # The render harness (tools/verify_all.py) holds 48, 55, 60, 64 from 0 s: O.Hat, C.Hat (which
    # chokes the first O.Hat), Kick, O.Hat again. Something representative: a kick and hats.
    _, x = run("harness_notes", ["0:on:48:100", "0:on:55:100", "0:on:60:100", "0:on:64:100"], seconds=1.0)
    parts = {}
    for v in ("Kick", "C.Hat", "O.Hat"):
        _, y = run("harness_%s" % v, [hit(0, v)], seconds=1.0)
        parts[v] = loudness(main_pair(y))
    report("harness_notes_kick_and_hats", loudness(main_pair(x)) > -30.0, loudness_db=loudness(main_pair(x)),
           kick_db=parts["Kick"], chat_db=parts["C.Hat"], ohat_db=parts["O.Hat"])


# ------------------------------------------------------------------------------------ strikes

FRAME = int(0.001 * SR)


def hf(x, cut=9000.0):
    return np.abs(sosfilt(butter(4, cut, "hp", fs=SR, output="sos"), x, axis=0)).max(axis=1)


def check_retrigger():
    """Each voice long and loud; struck again at 0.6 s. Above 9 kHz, from 5 ms before to 30 ms
    after, the retrigger against the same second strike alone: an abrupt cut of the first strike
    would put its whole step up there."""
    worst = (0.0, "")
    for v in VOICES:
        for model in MODELS[v]:
            sets = ["%s Model=%s" % (v, model), "%s Decay=5000" % v, "%s Tone=0" % v]
            _, both = run("retrig", [hit(0.05, v), hit(0.6, v)], sets, seconds=0.8)
            _, alone = run("retrig_ref", [hit(0.6, v)], sets, seconds=0.8)
            a, b = int(0.595 * SR), int(0.63 * SR)
            floor = np.abs(alone[:, :2]).max() * 10 ** (-70 / 20)      # 70 dB under the strike's peak
            r = hf(both[:, :2])[a:b].max() / max(hf(alone[:, :2])[a:b].max(), floor)
            worst = max(worst, (float(r), "%s %s" % (v, model)))
    report("retrigger_no_click_every_model", worst[0] < 2.0, models=32, worst_hf_ratio=worst[0], at=worst[1])


def check_choke():
    sets = ["O.Hat Decay=5000", "O.Hat Model=Noise"]
    _, both = run("choke_both", [hit(0.05, "O.Hat"), hit(1.0, "C.Hat")], sets, seconds=1.5)
    _, chat = run("choke_chat", [hit(1.0, "C.Hat")], sets, seconds=1.5)
    ref = rms(seg(both, 0.8, 0.98)[:, :2].ravel())
    rest = db(rms(seg(both - chat, 1.02, 1.5)[:, :2].ravel()) / ref)
    a, b = int(0.995 * SR), int(1.03 * SR)
    hb, hc = hf(both[:, :2], 15000.0), hf(chat[:, :2], 15000.0)
    r = hb[a:b].max() / max(hc[a:b].max(), hb[a - 4000:a].max())
    _, off = run("choke_off", [hit(0.05, "O.Hat"), hit(1.0, "C.Hat")], sets + ["Hat Choke=@0"], seconds=1.5)
    rings = db(rms(seg(off - chat, 1.02, 1.5)[:, :2].ravel()) / ref)
    report("chat_chokes_ohat", rest < -60.0 and r < 2.0 and rings > -12.0, ohat_after_choke_db=rest,
           choke_hf_ratio=r, hat_choke_off_ohat_db=rings)


def check_latched():
    """Per-strike knobs move while every voice rings: the output does not change at all."""
    ev = [hit(0.05, v) for v in VOICES]
    base = LONG_ALL + ["%s Vary=0" % v for v in VOICES]
    _, still = run("latched_still", ev, base, seconds=2.0)
    moves, t = [], 0.3
    for v in VOICES:
        for knob, val in (("Model", "@1"), ("Tune", "@0"), ("Decay", "@0"), ("Tone", "@1"), (SHAPE[v], "@0"),
                          ("Vary", "@1")):
            moves.append("%.3f:set:%s %s=%s" % (t, v, knob, val))
            t += 0.02
    for name, val in (("Vel Sens", "@1"), ("Drift", "@1"), ("Hat Choke", "@0")):
        moves.append("%.3f:set:%s=%s" % (t, name, val))
        t += 0.02
    _, moved = run("latched_moved", ev + moves, base, seconds=2.0)
    diff = float(np.abs(still - moved).max())
    # Within -120 dB, not exactly: a move splits the host's block, and a layer 100 dB down
    # retires at the end of a render call, so it stops a few samples earlier or later.
    report("per_strike_knobs_latched", diff < 1e-6, moves=len(moves), max_sample_diff=diff)


def check_velocity():
    _, a = run("vel_a", [hit(0.05, "Kick", 30)], ["Vel Sens=0"], seconds=1.0)
    _, b = run("vel_b", [hit(0.05, "Kick", 127)], ["Vel Sens=0"], seconds=1.0)
    same = float(np.abs(a - b).max())
    rows = {}
    for vs in (100, 50):
        _, hi = run("vel_hi", [hit(0.05, "Snare", 127)], ["Vel Sens=%d" % vs], seconds=1.0)
        _, lo = run("vel_lo", [hit(0.05, "Snare", 64)], ["Vel Sens=%d" % vs], seconds=1.0)
        rows[vs] = (loudness(main_pair(lo)) - loudness(main_pair(hi)),
                    centroid(seg(lo, 0.05, 0.25)[:, 0]) - centroid(seg(hi, 0.05, 0.25)[:, 0]))
    want = 20 * np.log10(64 / 127.0)
    ok = same == 0.0 and abs(rows[100][0] - want) < 1.5 and rows[100][1] < -50 and abs(rows[50][0] - want / 2) < 1.5
    report("velocity_level_and_tone", ok, sens0_max_sample_diff=same, sens100_vel64_db=rows[100][0],
           sens100_centroid_shift_hz=rows[100][1], sens50_vel64_db=rows[50][0], expected_db=float(want))


def strikes(x, times, length=0.15):
    return [seg(x, t, t + length)[:, :2] for t in times]


def check_vary():
    # A wooden bar: its fundamental does not sweep, so the strike's pitch is its peak.
    times = [0.05 + 0.5 * k for k in range(8)]
    sets = ["Perc Model=Wood", "Perc Decay=200"]
    # Vary 0: the same pitch and level every strike (the mallet's roughness is fresh noise each
    # time, so the copies are not bit-identical).
    _, x0 = run("vary0", [hit(t, "Perc") for t in times], sets + ["Perc Vary=0"], seconds=4.2)
    s0 = strikes(x0, times)
    c0 = [1200 * np.log2(dominant(s[:, 0], 300, 900) / dominant(s0[0][:, 0], 300, 900)) for s in s0]
    l0 = [loudness(s) for s in s0]
    same = (max(c0) - min(c0), max(l0) - min(l0))
    _, x1 = run("vary100", [hit(t, "Perc") for t in times], sets + ["Perc Vary=100"], seconds=4.2)
    s1 = strikes(x1, times)
    f = [dominant(s[:, 0], 300, 900) for s in s1]
    cents = [1200 * np.log2(v / np.median(f)) for v in f]
    lv = [loudness(s) for s in s1]
    spread_c, spread_l = max(cents) - min(cents), max(lv) - min(lv)
    ok = same[0] < 1.0 and same[1] < 0.3 and 20.0 < spread_c < 125.0 and 0.8 < spread_l < 7.0
    report("vary_spreads_each_strike", ok, vary0_spread_cents_db=list(same), vary100_pitch_spread_cents=spread_c,
           vary100_level_spread_db=spread_l)


def check_drift():
    times = [0.05 + 0.25 * k for k in range(48)]
    sets = ["Perc Model=Wood", "Perc Decay=150"]
    _, x = run("drift100", [hit(t, "Perc") for t in times], sets + ["Drift=100"], seconds=12.2)
    f = np.array([dominant(s[:, 0], 300, 900) for s in strikes(x, times, 0.12)])
    c = 1200 * np.log2(f / np.median(f))
    spread, step = float(c.max() - c.min()), float(np.median(np.abs(np.diff(c))))
    _, x0 = run("drift0", [hit(t, "Perc") for t in times], sets, seconds=12.2)
    f0 = np.array([dominant(s[:, 0], 300, 900) for s in strikes(x0, times, 0.12)])
    held = float(np.ptp(1200 * np.log2(f0 / f0[0])))
    report("drift_wanders_slowly", spread > 30.0 and step < spread / 4 and held < 1.0,
           drift100_spread_cents=spread, median_step_cents=step, drift0_spread_cents=held)


def check_routing():
    want_split = {"Kick": 0, "Snare": 0, "Clap": 0, "C.Hat": 1, "O.Hat": 1, "L.Tom": 2, "H.Tom": 2, "Perc": 3}
    bad = []
    for mode in ("All Main", "Split"):
        for v in VOICES:
            _, x = run("route", [hit(0.05, v)], ["Routing=" + mode], seconds=0.6)
            e = [rms(x[:, 2 * b:2 * b + 2].ravel()) for b in range(4)]
            want = 0 if mode == "All Main" else want_split[v]
            if e[want] <= 0.0 or any(e[b] > 0.0 for b in range(4) if b != want):
                bad.append("%s %s %s" % (mode, v, ["%.0f" % db(u) for u in e]))
    report("routing_all_main_and_split", not bad, renders=16, wrong=bad or 0)


def check_bus():
    ev = groove()
    _, flat = run("bus_flat", ev, seconds=4.2)
    _, bright = run("bus_bright", ev, ["Tone=100"], seconds=4.2)
    _, dark = run("bus_dark", ev, ["Tone=-100"], seconds=4.2)
    c0, c1, c2 = (centroid(main_pair(x).sum(axis=1)) for x in (flat, bright, dark))
    sine = ["Kick Model=FM", "Kick Punch=0", "Kick Tone=0", "Kick Decay=2000"]
    _, k0 = run("bus_k0", [hit(0.05, "Kick")], sine, seconds=1.0)
    _, k1 = run("bus_k1", [hit(0.05, "Kick")], sine + ["Drive=100"], seconds=1.0)

    def thd(x):
        y = seg(x, 0.3, 0.8)[:, 0]
        p = np.abs(np.fft.rfft(y * np.hanning(len(y)))) ** 2
        f = np.fft.rfftfreq(len(y), 1.0 / SR)
        f0 = f[np.argmax(p)]
        fund = p[np.abs(f - f0) < 8].sum()
        harm = sum(p[np.abs(f - k * f0) < 8].sum() for k in range(2, 8))
        return 10 * np.log10(harm / fund + 1e-30)
    t0, t1 = thd(k0), thd(k1)
    dl = loudness(main_pair(k1)) - loudness(main_pair(k0))
    report("bus_tone_and_drive", c1 > 1.3 * c0 and c2 < c0 / 1.3 and t1 > t0 + 20 and abs(dl) < 4.0,
           centroid_hz=[c2, c0, c1], kick_harmonics_db=[t0, t1], drive_loudness_change_db=dl)


def check_trims():
    rows, worst = {}, (0.0, "")
    for v in VOICES:
        rows[v] = []
        for m in MODELS[v]:
            _, x = run("trim", [hit(0.05, v)], ["%s Model=%s" % (v, m)], seconds=2.0)
            err = loudness(main_pair(x)) - TARGET[v]
            rows[v].append(err)
            worst = max(worst, (abs(err), "%s %s %+.2f" % (v, m, err)))
    report("model_levels_on_target", worst[0] < 1.0, models=32, worst_error_db=worst[1])
    print("    errors (dB), the modelTrim table's layout:")
    for v in VOICES:
        print("        {%s},   // %s" % (", ".join("%+.2f" % e for e in rows[v]), v))


# ------------------------------------------------------------------------------------ programs

def check_recall():
    meta = params_meta()
    nonviz = [p["index"] for p in meta["params"] if not is_viz(p)]
    ev = groove()

    def one(i, name):
        a = dump(program=i)
        sets = ["%s=@%.9g" % (a[k]["name"], a[k]["value"]) for k in nonviz]
        b = dump(sets)
        bad = [a[k]["name"] for k in nonviz if abs(a[k]["value"] - b[k]["value"]) > 1e-6]
        _, xa = run("recall_%d_prog" % i, ev, program=i, seconds=4.2)
        _, xb = run("recall_%d_set" % i, ev, sets, seconds=4.2)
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

    # A program sets the kit, not the mixer or the dice: Routing and Dice Mode survive a change
    # through every program, and the panel lands on the last one.
    player = ["Routing=Split", "Dice Mode=Motion"]
    ev = ["%.3f:prog:%d" % (0.05 + 0.01 * i, i) for i in range(len(names))]
    stats, _ = run("program_change_keeps_player", ev, player, seconds=0.1 + 0.01 * len(names), dump_end=True)
    end, start, last = stats["params"], dump(player), dump(program=len(names) - 1)
    kept = {end[k]["name"]: end[k]["value"] == start[k]["value"] for k in nonviz
            if end[k]["name"] in ("Routing", "Dice Mode")}
    panel = [end[k]["name"] for k in nonviz if end[k]["name"] not in kept and end[k]["name"] != "Dice" and
             abs(end[k]["value"] - last[k]["value"]) > 1e-6]
    report("program_change_keeps_routing_and_dice_mode", len(kept) == 2 and all(kept.values()) and not panel,
           changes=len(names), kept=" ".join("%s=%s" % kv for kv in kept.items()), panel_not_on_last=panel[:4] or 0)

    tags = [n.split(" ", 1)[0] for n in names[1:]]
    blocks = [t for k, t in enumerate(tags) if k == 0 or t != tags[k - 1]]
    bad = [n for n in names[1:] if not re.fullmatch(r"[A-Z]{2,6} [A-Z0-9][A-Za-z0-9 '\-]+", n)]
    banned = [n for n in names if re.search(r"\d{3,}", n)]   # no model numbers in a name
    report("program_names", len(names) == 65 and len(set(names)) == len(names) and not bad and not banned and
           len(blocks) == len(set(blocks)) and max(map(len, names)) <= 24,
           programs=len(names), longest=max(map(len, names)),
           blocks=" ".join("%s:%d" % (t, tags.count(t)) for t in blocks), malformed=bad[:4] or 0,
           machine_names=banned or 0)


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

def fr(t):
    return int(round(t * SR / FRAME))


def hf_frames(x):
    """1 ms frames of the 9 kHz high-passed output (the peak over every channel)."""
    h = hf(x)
    n = len(h) // FRAME
    return h[: n * FRAME].reshape(n, FRAME).max(axis=1)


def click_metric(x, t_from):
    """Where nothing moves: each 1 ms frame of a 9 kHz high pass against the 90th percentile of
    the frames within +-250 ms; frames 70 dB under the signal RMS are ignored."""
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
    if p["kind"] in ("choice", "bool"):
        n = max(len(p["choices"]), 2)
        i = int(round(value * (n - 1)))
        return "@%.9g" % (((i + n // 2) % n) / float(n - 1))
    return "@1" if value < 0.5 else "@0"


def moves_score(names, voices, now, params_by_name, dt=0.6):
    """Strikes every 2 s; each parameter moved away and back, 0.6 and 1.2 s after a strike, so
    every judged window holds only the ringing tails."""
    ev, at, who = [], [], []
    t_strike = 0.05
    for k, name in enumerate(names):
        if k % 1 == 0:
            ev += [hit(t_strike, v) for v in voices]
        p = params_by_name[name]
        ev += ["%.3f:set:%s=%s" % (t_strike + dt, name, far_move(p, now[name])),
               "%.3f:set:%s=@%.9g" % (t_strike + 2 * dt, name, now[name])]
        at += [t_strike + dt, t_strike + 2 * dt]
        who += [name, name]
        t_strike += 2.0
    return ev, at, who, t_strike + 0.2


def check_clicks():
    meta = params_meta()
    by_name = {p["name"]: p for p in meta["params"]}
    groups = [
        ("dark_globals", DARK, DARK_VOICES, ["Output", "Drive", "Tone", "Routing"]),
        ("dark_levels_pans", DARK, DARK_VOICES, ["%s %s" % (v, k) for v in DARK_VOICES for k in ("Level", "Pan")]),
        ("all_levels_pans", LONG_ALL, VOICES, ["%s %s" % (v, k) for v in VOICES for k in ("Level", "Pan")]),
        ("driven_globals", DARK + ["Drive=60", "Tone=40", "Routing=Split"], DARK_VOICES,
         ["Output", "Drive", "Tone", "Routing"]),
    ]
    for gname, base, voices, names in groups:
        now = {d["name"]: d["value"] for d in dump(base)}
        ev, at, who, secs = moves_score(names, voices, now, by_name)
        _, x = run("clicks_" + gname, ev, base, seconds=secs)
        r, tt = move_clicks(x, at)
        report("clicks_" + gname, r < 4.0, moves=len(at), worst_ratio=r, at_s=tt, param=who[at.index(tt)])

    # Program changes while dark strikes ring: the old strikes fade in 8 ms on the old kit.
    names = meta["programs"]
    picks = [i for i in range(1, len(names), max(1, (len(names) - 1) // 6))][:6] or [0]
    ev, at, t = [], [], 0.05
    for i in picks:
        ev += [hit(t, v) for v in DARK_VOICES]
        ev.append("%.3f:prog:%d" % (t + 0.8, i))
        at.append(t + 0.8)
        ev.append("%.3f:prog:0" % (t + 1.6))
        t += 2.0
    _, x = run("clicks_program_change", ev, DARK, seconds=t + 0.2)
    # Each change is judged against the tail before it only: after it the kit is silent.
    f = hf_frames(x)
    floor = rms(x.ravel()) * 10 ** (-70 / 20)
    worst = max((f[fr(a - 0.005):fr(a + 0.05)].max() / max(f[fr(a - 0.3):fr(a - 0.02)].max(), floor), a) for a in at)
    report("clicks_program_change", worst[0] < 4.0, changes=len(at), worst_ratio=float(worst[0]), at_s=worst[1])

    # Nothing moves: the floor, and the positive controls planted in it (a 0.04 dB gain step at a
    # peak, and one sample of -60 dBFS) must both trip the threshold the moves are judged by.
    _, idle = run("clicks_idle", [hit(0.05, v) for v in DARK_VOICES], DARK, seconds=3.0)
    r, tt = click_metric(idle, 0.4)
    report("clicks_idle", r < 4.0, worst_ratio=r, at_s=tt)
    a = int(1.5 * SR)
    pos = a + int(np.argmax(np.abs(idle[a:a + SR // 50, 0])))
    stepped = idle.copy()
    stepped[pos:] *= 0.995
    ticked = idle.copy()
    ticked[pos, 0] += 1e-3
    for label, y in (("gain_step_0.04dB", stepped), ("one_sample_minus60dB", ticked)):
        r1, t1 = click_metric(y, 0.4)
        r2, _ = move_clicks(y, [pos / SR])
        report("clicks_detects_" + label, r1 > 4.0 and abs(t1 - pos / SR) < 0.005 and r2 > 4.0, running_ratio=r1,
               per_move_ratio=r2)


# ------------------------------------------------------------------------------------ bounded, programs

def sixteenths(seconds, vel=127, voices=VOICES, t0=0.05):
    ev, t = [], t0
    while t < seconds - 0.05:
        ev += [hit(t, v, vel) for v in voices]
        t += STEP
    return ev


def check_bounded():
    loud = ["%s Level=100" % v for v in VOICES] + ["Drive=100", "Output=12", "Vel Sens=0"] + \
        ["%s Decay=3000" % v for v in VOICES] + ["%s Tone=100" % v for v in VOICES]
    for tone in (100, -100):
        stats, x = run("bounded_%d" % tone, sixteenths(10.0), loud + ["Tone=%d" % tone], seconds=10.0)
        grow = db(rms(seg(x, 7, 10).ravel()) / rms(seg(x, 3, 6).ravel()))
        report("bounded_everything_loud_tone_%+d" % tone, stats["nonfinite"] == 0 and stats["peak_db"] < 0 and grow < 1.0,
               peak_dbfs=stats["peak_db"], last_3s_vs_3_to_6s_db=grow)


LOUDNESS_WINDOW_DB = 3.0

# The set's peak rule. Flint's output clip cannot pass it (ceiling 0.891), so the sparse kits
# that ride it read -1.00 instead of leaning on 0 dBFS.
PEAK_CEILING_DBFS = -1.0


def check_programs():
    def one(i, name):
        blocks = (32, 128, 512) if name == "Init" else (128,)
        worst, nonfinite, dc, quiet, loud = -240.0, 0, -240.0, 0.0, None
        for block in blocks:
            for accent in (100, 127):
                stats, x = run("prog_%d_%d_%d" % (i, block, accent), groove(accent=accent, base=accent - 24),
                               program=i, seconds=4.2, block=block)
                worst = max(worst, stats["peak_db"])
                nonfinite += stats["nonfinite"]
                dc = max(dc, db(np.abs(x.mean(axis=0)).max()))
                quiet = min(quiet, db(rms(seg(x, 0.05, 4.05).ravel())))
                if block == 128 and accent == 127:
                    loud = groove_loudness(seg(main_pair(x), 0.05, 4.05))
        return dict(name=name, ok=nonfinite == 0 and worst <= PEAK_CEILING_DBFS and dc < -40 and quiet > -60, peak=worst,
                    nonfinite=nonfinite, dc=dc, quiet=quiet, loud=loud, renders=2 * len(blocks))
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
    if "--loudness" in sys.argv:
        for r in sorted(rows, key=lambda r: r["loud"]):
            print("    %+5.1f  %s" % (r["loud"] - med, r["name"]))

    meta = params_meta()
    rng = np.random.default_rng(2026)
    worst, nonfinite = -240.0, 0
    for k in range(40):
        sets = ["%s=@%.6f" % (p["name"], rng.random()) for p in meta["params"] if not is_viz(p)] + ["Output=0"]
        stats, x = run("random_%d" % k, groove(), sets, seconds=4.2)
        worst = max(worst, stats["peak_db"])
        nonfinite += stats["nonfinite"]
    report("random_patches_40", nonfinite == 0 and worst <= PEAK_CEILING_DBFS, nonfinite=nonfinite,
           worst_peak_dbfs=worst, ceiling_dbfs=PEAK_CEILING_DBFS)


# ------------------------------------------------------------------------------------ dice

DICE_KEEP = ["Output", "Vel Sens", "Hat Choke", "Routing", "Dice Mode"] + ["%s Level" % v for v in VOICES]
MOTION = ["Drift"] + ["%s Vary" % v for v in VOICES]


def check_dice():
    meta = params_meta()
    params = [p for p in meta["params"] if not is_viz(p)]
    ev = groove(t0=0.3)
    for mode in ("All", "Sound", "Motion", "Nudge"):
        start = {d["name"]: d for d in dump(["Dice Mode=" + mode])}
        worst, quiet, nonfinite, kept, wrong, spring, moved, step = -240.0, 0.0, 0, [], [], [], [], (0.0, "")
        patches, territory = set(), []
        for k in range(8):
            stats, x = run("dice_%s_%d" % (mode.lower(), k), ["%g:set:Dice=@1" % (0.05 + 0.0113 * k)] + ev,
                           ["Dice Mode=" + mode], seconds=4.5, dump_end=True)
            after = {d["name"]: d for d in stats["params"]}
            worst = max(worst, stats["peak_db"])
            nonfinite += stats["nonfinite"]
            quiet = min(quiet, db(rms(seg(x, 0.3, 4.3).ravel())))
            changed = [p["name"] for p in params if abs(after[p["name"]]["value"] - start[p["name"]]["value"]) > 1e-6]
            kept += [n for n in changed if n in DICE_KEEP]
            if mode == "Sound":
                wrong += [n for n in changed if n in MOTION]
            if mode == "Motion":
                wrong += [n for n in changed if n not in MOTION and n != "Dice"]
            if after["Dice"]["value"] != 0.0:
                spring.append(k)
            moved.append(len(changed))
            if mode == "Nudge":
                step = max([step] + [(abs(after[n]["value"] - start[n]["value"]), n)
                                     for n in changed if meta["params"][after[n]["index"]]["kind"] == "float"])
            patches.add(tuple(round(after[p["name"]]["value"], 6) for p in params))
            if mode in ("All", "Sound"):
                territory += territory_faults(after)
        # Motion rolls nine values and each Vary rests at 0 (a tight voice) 15% of the time, so a
        # roll can leave a few of them where they were: at least three must move.
        ok = nonfinite == 0 and worst < 0.0 and quiet > -50 and not kept and not wrong and not spring and \
            len(patches) == 8 and min(moved) >= (3 if mode in ("Nudge", "Motion") else 20) and not territory
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, quietest_rms_dbfs=quiet, nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches), kept_moved=sorted(set(kept)) or 0,
               outside_mode=sorted(set(wrong))[:6] or 0, out_of_territory=territory[:4] or 0,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))


def territory_faults(after):
    """A rolled kit, voice by voice: the kick's fundamental under 100 Hz, the low tom below the
    high tom, the open hat longer than the closed one."""
    sets = ["%s=@%.9g" % (n, d["value"]) for n, d in after.items() if n not in ("Dice",) and not n.startswith("Viz")]
    out = []
    _, k = run("terr_kick", [hit(0.05, "Kick")], sets + ["Kick Vary=0", "Drift=0"], seconds=0.6)
    f = dominant(seg(k, 0.06, 0.4)[:, 0], 20, 2000)
    if f > 100.0:
        out.append("kick %.0f Hz" % f)
    toms = []
    for v in ("L.Tom", "H.Tom"):
        _, t = run("terr_tom", [hit(0.05, v)], sets + ["%s Vary=0" % v, "Drift=0"], seconds=0.6)
        toms.append(dominant(seg(t, 0.06, 0.4)[:, 0], 30, 2000))
    if toms[0] > toms[1] * 1.03:
        out.append("toms %.0f/%.0f Hz" % tuple(toms))
    if after["O.Hat Decay"]["value"] < after["C.Hat Decay"]["value"]:
        out.append("hats")
    return out


# ------------------------------------------------------------------------------------ cpu

def cpu_of(events, sets=(), program=None, runs=3, seconds=10.0):
    """flint_host's CPU figure (process time over audio time; tools/render measures the same way),
    the best of `runs` (the least disturbed by whatever else the machine does)."""
    best = None
    for _ in range(runs):
        cmd = [HOST, LIB, "--seconds", str(seconds), "--block", "128"]
        if program is not None:
            cmd += ["--program", str(program)]
        for s in sets:
            cmd += ["--set", s]
        cmd += events
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        if p.returncode not in (0, 1):
            raise RuntimeError("flint_host failed: " + p.stderr.strip())
        c = json.loads(p.stdout.strip().splitlines()[-1])["cpu_pct"]
        best = c if best is None else min(best, c)
    return best


# The costliest settings: the heaviest model of every voice, long decays, Vary and Drift, Split
# routing with every bus driven and tilted.
WORST = ["Kick Model=Skin", "Snare Model=Skin", "Clap Model=Foley", "C.Hat Model=Plate", "O.Hat Model=Plate",
         "L.Tom Model=Skin", "H.Tom Model=Skin", "Perc Model=Glass", "Routing=Split", "Drive=50", "Tone=30",
         "Drift=50", "Hat Choke=@0"] + ["%s Decay=5000" % v for v in VOICES] + ["%s Vary=50" % v for v in VOICES] + \
    ["%s Tone=100" % v for v in VOICES]


def check_cpu():
    dense = sixteenths(10.0, 110)
    typical = cpu_of(dense, program=0, runs=5)
    report("cpu_init_8_voices_16ths", typical < 0.3, cpu_pct=typical, budget=0.3)
    names = params_meta()["programs"]
    rank = sorted((cpu_of(dense, program=i, runs=1, seconds=4.0), i) for i in range(len(names)))[-3:]
    top = max((cpu_of(dense, program=i), names[i]) for _, i in rank)
    report("cpu_costliest_program_16ths", top[0] < 0.6, cpu_pct=top[0], budget=0.6, program=top[1])
    worst = cpu_of(dense, WORST)
    report("cpu_worst_case", worst < 0.6, cpu_pct=worst, budget=0.6,
           settings="the heaviest model per voice, 5 s decays, Vary, Drift, Split, Drive and Tone, 8 voices at 16ths")


CHECKS = {
    "notes": check_notes,
    "retrigger": check_retrigger,
    "choke": check_choke,
    "latched": check_latched,
    "velocity": check_velocity,
    "vary": check_vary,
    "drift": check_drift,
    "routing": check_routing,
    "bus": check_bus,
    "trims": check_trims,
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
    ap.add_argument("--keep", default="", help="keep the renders (raw float32, every output) in this folder")
    ap.add_argument("--loudness", action="store_true", help="with programs: print every program's loudness")
    a = ap.parse_args()
    OUT_KEEP = bool(a.keep)
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="flint_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    if not os.path.exists(LIB):
        print("Build the plugin first: python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Flint")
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
