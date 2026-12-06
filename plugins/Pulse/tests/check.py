#!/usr/bin/env python3
"""Pulse sound checks: renders scenarios through tools/render/render and measures them.

Run from anywhere with the workspace venv:
    .venv/bin/python -I plugins/Pulse/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

The `write` check uses tests/write_probe.cpp, a tiny host that counts the automation reports
the render harness ignores; this script compiles it on demand.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile

import numpy as np
from scipy.io import wavfile
from scipy.ndimage import median_filter
from scipy.signal import butter, lfilter, sosfilt

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Pulse", "build", "native",
                   "pulse.dylib" if sys.platform == "darwin" else "pulse.so")
SR = 44100
BPM = 120.0

# The plugin's own constants, from src/Pulse.cpp.
G_COEFF = 1.0 - np.exp(-1.0 / (0.001 * SR))      # the 1 ms one-pole on g
EDGE_MEAN_SQ = 0.375                             # mean of a raised-cosine edge squared
TRANCE = [100, 0, 80, 0] * 8                     # the Trance pattern
OFFBEAT = [0, 0, 100, 0] * 8

# The defaults before Init (the Trance Gate program, which still holds them). The sound checks
# below were written against them, so render() sets them by name unless told otherwise.
TRANCE_GATE = ["Depth=100", "Shape=80", "Gate Len=60", "Pattern=Trance"] + \
    ["Step %d=%d" % (k + 1, v) for k, v in enumerate(TRANCE)]

OUT_DIR = None
results = []


def render(name, *args, seconds=4.0, block=128, bpm=BPM, base=TRANCE_GATE):
    """Render with the harness; returns (stats dict, stereo float array [n, 2], stderr). `base`
    is set first, so the scenario's own --set and --program win over it."""
    path = os.path.join(OUT_DIR, name + ".wav")
    cmd = [RENDER, LIB, "--seconds", str(seconds), "--block", str(block), "--bpm", str(bpm),
           "--out", path] + sum((["--set", s] for s in base), []) + list(args)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("render failed: %s\n%s" % (" ".join(cmd), p.stderr))
    stats = json.loads(p.stdout.strip().splitlines()[-1])
    sr, x = wavfile.read(path)
    assert sr == SR
    return stats, x.astype(np.float64), p.stderr


def db(x):
    return 20.0 * np.log10(max(float(x), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


def envelope(y, ms=2.0):
    k = int(ms * 0.001 * SR)
    return np.convolve(np.abs(y), np.ones(k) / k, mode="same")


def report(name, ok, **numbers):
    results.append((name, ok, numbers))
    fmt = ", ".join("%s=%s" % (k, ("%.4g" % v) if isinstance(v, float) else v) for k, v in numbers.items())
    print("%-30s %s  %s" % (name, "PASS" if ok else "FAIL", fmt), flush=True)


def step_seconds(rate="1/16"):
    beats = {"1/32": 0.125, "1/16T": 1 / 6, "1/16": 0.25, "1/8T": 1 / 3, "1/8": 0.5, "1/4T": 2 / 3, "1/4": 1.0}[rate]
    return beats * 60.0 / BPM


def dry_reference(name, src="sine:220", seconds=4.0):
    """The same input through the plugin with Depth 0: g == 1, so this is the dry signal."""
    _, x, _ = render(name, "--in", src, "--set", "Depth=0", seconds=seconds)
    return x


# --------------------------------------------------------------------------- checks


def check_steps():
    """Per-step RMS against the Trance levels, with the window integral worked out.

    With Depth 100 in Gate mode the gain is g = L x e(phi), so a step's mean square is
    L^2 x (G - 1.25 w) where G is Gate Len and w = (1 - Shape) G / 2 the edge width: the open
    plateau contributes (G - 2w) and the two edges 2 x 0.375 w. The input level is measured from
    a Depth 0 render of the same signal, so the prediction uses nothing but the contract.
    """
    dry = dry_reference("steps_dry")
    _, x, _ = render("steps_trance", "--in", "sine:220")
    sec = step_seconds("1/16")
    gate, shape = 0.60, 0.80
    edge = (1.0 - shape) * gate * 0.5
    expect_scale = np.sqrt(gate - (1.0 - EDGE_MEAN_SQ) * 2 * edge)
    worst_open, closed_max = 0.0, -240.0
    levels = []
    for k in range(16):
        a, b = int(k * sec * SR), int((k + 1) * sec * SR)
        got, ref = rms(x[a:b, 0]), rms(dry[a:b, 0])
        lvl = TRANCE[k] / 100.0
        levels.append(round(db(got), 2))
        if lvl > 0:
            worst_open = max(worst_open, abs(db(got) - db(ref * lvl * expect_scale)))
        else:
            closed_max = max(closed_max, db(got) - db(ref))
    report("steps_trance_levels", worst_open < 0.3 and closed_max < -80.0,
           worst_open_err_db=worst_open, closed_re_dry_db=closed_max, step_rms_db=levels[:8])

    # Length: with Length 4 the pattern repeats every 4 steps, so steps 5..8 repeat 1..4.
    _, x4, _ = render("steps_len4", "--in", "sine:220", "--set", "Length=4", "--set", "Pattern=Ramp Up",
                      "--at", "0.05:Write=1", seconds=4.0)
    seg = [rms(x4[int((k + 8) * sec * SR):int((k + 9) * sec * SR), 0]) for k in range(8)]
    pairs = [abs(db(seg[k]) - db(seg[k + 4])) for k in range(4)]
    report("length_4_repeats", max(pairs) < 0.1, worst_pair_db=max(pairs),
           ramp_steps_db=[round(db(v), 2) for v in seg[:4]])


def check_swing():
    """Swing delays every second step by Swing x 1/3 of a step and shortens it to match."""
    sec = step_seconds("1/4")
    for sw in (0, 60, 100):
        _, x, _ = render("swing_%d" % sw, "--in", "sine:220", "--set", "Pattern=Full", "--at", "0.05:Write=1",
                         "--set", "Rate=1/4", "--set", "Gate Len=10", "--set", "Shape=100",
                         "--set", "Swing=%d" % sw, seconds=4.0)
        e = envelope(x[:, 0])
        on = e > 0.5 * e.max()
        starts = []
        for i in np.flatnonzero(np.diff(on.astype(int)) == 1) + 1:
            if not starts or i - starts[-1] > 0.08 * SR:
                starts.append(i)
        got = np.array(starts) / SR
        delay = sw / 100.0 / 3.0 * sec
        want = np.array([(k // 2) * 2 * sec + (delay + sec if k % 2 else 0.0) for k in range(len(got))])
        err = np.abs(got - want)
        # The 50 % crossing of the gate's 1 ms one-pole sits about 0.7 ms after the step edge.
        report("swing_%d_onsets" % sw, float(err.max()) < 0.003,
               worst_err_ms=float(err.max()) * 1000.0, onsets_s=[round(v, 4) for v in got[:5]],
               expected_s=[round(v, 4) for v in want[:5]])


def jump_bound(dry, depth=1.0, filt=False):
    """The largest sample-to-sample step the contract allows, from the dry signal alone.

    out = dry x g, so diff(out) <= max|diff(dry)| + max|dry| x max|diff(g)|, and the 1 ms
    one-pole on g cannot move it by more than its coefficient times the depth. With the
    low-pass gate crossfaded in, the filtered path adds a second term of the same size.
    """
    base = float(np.abs(np.diff(dry, axis=0)).max())
    gate = float(np.abs(dry).max()) * G_COEFF * depth
    return base + (2.0 if filt else 1.0) * gate


def check_clicks():
    dry = dry_reference("clicks_dry")
    # A hard gate: Shape 100 with the Trance pattern slams between open and shut every step.
    _, x, _ = render("clicks_hard", "--in", "sine:220", "--set", "Shape=100", "--set", "Gate Len=100")
    bound = jump_bound(dry[:, 0])
    jump = float(np.abs(np.diff(x[:, 0])).max())
    report("clicks_shape100", jump <= bound, jump=jump, allowed=bound, ratio=jump / bound)

    # Shape 100 with Gate Len 100: two open steps must join with no dip at all. The gain is read
    # as out/dry where the input is well away from zero, so the sine's own shape cannot hide a dip.
    _, x, _ = render("clicks_open", "--in", "sine:220", "--set", "Shape=100", "--set", "Gate Len=100",
                     "--set", "Pattern=Full", "--at", "0.05:Write=1")
    s = slice(int(1.0 * SR), int(4.0 * SR))
    mask = np.abs(dry[s, 0]) > 0.5 * np.abs(dry[s, 0]).max()
    g = x[s, 0][mask] / dry[s, 0][mask]
    report("gate100_shape100_no_dip", float(g.min()) > 0.995, min_gain=float(g.min()),
           max_gain=float(g.max()))

    # Everything moving at once, including the low-pass gate and a pattern write.
    moves = ["--at", "0.5:Gate Len=100", "--at", "0.8:Shape=0", "--at", "1.1:Swing=100",
             "--at", "1.4:Rate=1/8", "--at", "1.7:Mode=Duck", "--at", "2.0:Length=5",
             "--at", "2.3:Stereo=Ping-Pong", "--at", "2.6:Pattern=Stutter", "--at", "2.65:Write=1",
             "--at", "2.9:Filter=100", "--at", "3.2:Shape=100", "--at", "3.5:Stereo=Auto-Pan",
             "--at", "3.8:Depth=40"]
    _, x, _ = render("clicks_moves", "--in", "sine:220", *moves, seconds=4.2)
    bound = jump_bound(dry[:, 0], filt=True)
    jump = float(np.abs(np.diff(x[:int(4.0 * SR)], axis=0)).max())
    report("clicks_param_moves", jump <= bound, jump=jump, allowed=bound, ratio=jump / bound)


def check_duck():
    """Duck dips at every step start and is back within Gate Len."""
    sec = step_seconds("1/4")
    for shape in (0, 50, 100):
        _, x, _ = render("duck_%d" % shape, "--in", "sine:220", "--set", "Mode=Duck", "--set", "Rate=1/4",
                         "--set", "Gate Len=50", "--set", "Shape=%d" % shape, "--set", "Depth=100",
                         "--set", "Pattern=Full", "--at", "0.05:Write=1", seconds=4.0)
        e = envelope(x[:, 0], ms=3.0)
        full = float(np.median(e[int(1.9 * SR):int(2.0 * SR)]))   # the end of a step: recovered
        dips, recov = [], []
        for k in (4, 5, 6, 7):
            a = int(k * sec * SR)
            win = e[a:a + int(sec * SR)]
            dips.append(float(win[: int(0.004 * SR)].min()) / full)
            back = np.flatnonzero(win > 0.95 * full)
            recov.append(float(back[0]) / SR if len(back) else float("nan"))
        gate = 0.5 * sec
        ok = max(dips) < 0.12 and max(recov) <= gate + 0.005 and min(recov) > 0.25 * gate
        report("duck_shape%d_recovery" % shape, ok, dip_frac=max(dips), recover_s=max(recov),
               gate_len_s=gate)


def build_probe(name):
    """Compile tests/write_probe.cpp, the host that sees what the render harness ignores."""
    probe = os.path.join(OUT_DIR, "write_probe")
    if os.path.exists(probe):
        return probe
    src = os.path.join(HERE, "write_probe.cpp")
    build = subprocess.run(["clang++", "-std=c++17", "-O2", "-Wall", "-Wextra",
                            "-I" + os.path.join(SDK, "framework"), src, "-o", probe],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if build.returncode != 0:
        report(name, False, error=build.stdout.strip()[-200:])
        return None
    return probe


def check_write():
    """Write fills the 32 steps from Pattern and reports every one without flooding the host."""
    probe = build_probe("write_probe_builds")
    if probe is None:
        return
    for label, pat, want in (("Offbeat", 1, OFFBEAT), ("Full", 11, [100] * 32)):
        p = subprocess.run([probe, LIB, str(pat)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        if p.returncode != 0:
            report("write_%s" % label, False, error=p.stderr.strip()[-200:])
            continue
        r = json.loads(p.stdout.strip().splitlines()[-1])
        steps = [v * 100.0 for v in r["steps"]]
        worst = max(abs(a - b) for a, b in zip(steps, want))
        reports = [(pos, i) for pos, i, _ in r["reports"] if 12 <= i <= 44 and pos >= r["press_at"]]
        got = {i for _, i in reports}
        ticks = {}
        for pos, _ in reports:
            ticks[pos] = ticks.get(pos, 0) + 1
        ok = (worst < 0.6 and r["write_after"] < 0.5 and got == set(range(12, 45))
              and max(ticks.values()) <= 12 and len(ticks) <= 4)
        report("write_%s" % label, ok, worst_step_err=worst, write_after=r["write_after"],
               reported=len(got), ticks=len(ticks), max_per_tick=max(ticks.values()))
    # Random: a new pattern on every press of the same instance, step 1 always open.
    r = json.loads(subprocess.run([probe, LIB, "12", "--presses", "4"], stdout=subprocess.PIPE,
                                  text=True).stdout)
    patterns = [tuple(round(v, 4) for v in p) for p in r["patterns"]]
    report("write_random", min(p[0] for p in patterns) > 0.99 and len(set(patterns)) == len(patterns),
           presses=len(patterns), distinct_patterns=len(set(patterns)),
           step1=min(p[0] for p in patterns), open_steps=[sum(1 for v in p if v > 0) for p in patterns])


def check_freerun():
    """Stopped, the step clock free-runs at the host tempo from where it was.

    The render harness always reports the transport as playing, so this one goes through
    write_probe: it plays for two seconds and then reports the transport stopped for two more,
    and the plugin's own Viz Step reports (30 a second) show where the pattern is. Those reports
    land on the screen tick after a step boundary, so a single transition is only good to one
    tick (34.8 ms at a 128-frame block); the period is measured across all of them instead.
    """
    probe = build_probe("freerun_probe_builds")
    if probe is None:
        return
    stop_at, sec = 2.0, step_seconds("1/16")
    p = subprocess.run([probe, LIB, "0", "--stopped", "4.0", "--stop-at", str(stop_at)],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode != 0:
        report("freerun_step_clock", False, error=p.stderr.strip()[-200:])
        return
    r = json.loads(p.stdout.strip().splitlines()[-1])
    # Viz Step is parameter 45 and carries (step index + 0.5) / 32.
    seen = [(pos / SR, int(round(v * 32.0 - 0.5))) for pos, i, v in r["reports"] if i == 45]
    moves = [(t, s) for (t, s), (_, prev) in zip(seen[1:], seen[:-1]) if s != prev]
    if len(moves) < 20:
        report("freerun_step_clock", False, step_reports=len(seen), transitions=len(moves))
        return
    period = (moves[-1][0] - moves[0][0]) / (len(moves) - 1)
    # Every transition advances the index by one, Length 16 wide, across the stop as well.
    walk = max(abs(((b - a) % 16) - 1) for (_, a), (_, b) in zip(moves[:-1], moves[1:]))
    # The first step reported after the stop is the one the playing clock had reached.
    before = [(t, s) for t, s in moves if t < stop_at]
    after = [(t, s) for t, s in moves if t >= stop_at]
    seam = abs(((after[0][1] - before[-1][1]) % 16) - round((after[0][0] - before[-1][0]) / sec))
    report("freerun_step_clock", abs(period - sec) < 0.004 and walk == 0 and seam == 0,
           period_ms=period * 1000.0, want_ms=sec * 1000.0, transitions=len(moves),
           index_walk_err=walk, seam_err=seam, after_stop=len(after))


def check_stereo():
    sec = step_seconds("1/16")
    _, mono, _ = render("stereo_mono", "--in", "sine:220")
    report("stereo_mono_identical", float(np.abs(mono[:, 0] - mono[:, 1]).max()) == 0.0,
           max_abs_diff=float(np.abs(mono[:, 0] - mono[:, 1]).max()))

    # Spread: the right channel's pattern runs half a step late. The Trance pattern repeats every
    # four steps, so the lag that lines the two envelopes up is unambiguous.
    _, x, _ = render("stereo_spread", "--in", "sine:220", "--set", "Stereo=Spread")
    a = envelope(x[int(1.0 * SR):int(3.0 * SR), 0], ms=4.0)
    b = envelope(x[int(1.0 * SR):int(3.0 * SR), 1], ms=4.0)
    a, b = a - a.mean(), b - b.mean()
    lags = np.arange(-int(sec * SR), int(sec * SR) + 1)
    corr = [float(np.dot(a[int(sec * SR):-int(sec * SR)], b[int(sec * SR) + L:len(b) - int(sec * SR) + L]))
            for L in lags]
    lag = lags[int(np.argmax(corr))] / SR
    report("stereo_spread_half_step", abs(lag - 0.5 * sec) < 0.004, lag_s=float(lag),
           half_step_s=0.5 * sec)

    # Ping-Pong: a step's level reaches one channel only, even steps left.
    _, x, _ = render("stereo_pingpong", "--in", "sine:220", "--set", "Stereo=Ping-Pong",
                     "--set", "Pattern=Full", "--at", "0.05:Write=1")
    bal = []
    for k in range(16, 24):
        s = slice(int(k * sec * SR), int((k + 1) * sec * SR))
        bal.append(db(rms(x[s, 0])) - db(rms(x[s, 1])))
    even = [bal[i] for i in range(0, 8, 2)]
    odd = [bal[i] for i in range(1, 8, 2)]
    report("stereo_pingpong_alternates", min(even) > 60.0 and max(odd) < -60.0,
           even_steps_lr_db=round(min(even), 1), odd_steps_lr_db=round(max(odd), 1))

    # Auto-Pan: e_R = 1 - e_L, so with every step open the two channels' gains sum to 1.
    _, x, _ = render("stereo_autopan", "--in", "sine:220", "--set", "Stereo=Auto-Pan", "--set", "Shape=0",
                     "--set", "Gate Len=100", "--set", "Pattern=Full", "--at", "0.05:Write=1")
    dry = dry_reference("autopan_dry")
    s = slice(int(1.0 * SR), int(3.0 * SR))
    total = envelope(x[s, 0], ms=1.0) + envelope(x[s, 1], ms=1.0)
    ref = envelope(dry[s, 0], ms=1.0)
    ratio = total / np.maximum(ref, 1e-9)
    inner = ratio[int(0.05 * SR):-int(0.05 * SR)]
    report("stereo_autopan_sums_to_one", abs(float(np.median(inner)) - 1.0) < 0.05
           and float(inner.std()) < 0.05, median_sum=float(np.median(inner)), spread=float(inner.std()))


def check_filter():
    """Filter 100 replaces the VCA with a low-pass gate: closed steps go dark, not silent."""
    _, x, _ = render("filter_noise", "--in", "noise", "--set", "Filter=100")
    sec = step_seconds("1/16")
    sos = butter(4, 2000, "hp", fs=SR, output="sos")
    hp = sosfilt(sos, x[:, 0])
    open_hp, closed_hp, closed_all = [], [], []
    for k in range(8, 24):
        a = int((k + 0.35) * sec * SR)
        b = int((k + 0.5) * sec * SR)
        (open_hp if TRANCE[k % 16] else closed_hp).append(rms(hp[a:b]))
        if not TRANCE[k % 16]:
            closed_all.append(rms(x[a:b, 0]))
    dark = db(np.mean(open_hp)) - db(np.mean(closed_hp))
    report("filter100_darkens_closed", dark > 25.0 and db(np.mean(closed_all)) > -45.0,
           hf_drop_db=dark, closed_broadband_db=db(np.mean(closed_all)),
           open_hf_db=db(np.mean(open_hp)))

    # Filter 0 is the plain VCA: a closed step is silent.
    _, x0, _ = render("filter_off", "--in", "noise", "--set", "Filter=0")
    quiet = [rms(x0[int((k + 0.35) * sec * SR):int((k + 0.5) * sec * SR), 0])
             for k in range(8, 24) if not TRANCE[k % 16]]
    report("filter0_closes_fully", db(np.mean(quiet)) < -100.0, closed_rms_db=db(np.mean(quiet)))


# --------------------------------------------------------------------------- bank and dice


FX_HOST_SRC = os.path.join(HERE, "fx_host.cpp")
PARAMS_JSON = os.path.join(ROOT, "plugins", "Pulse", "build", "params.json")
IN_SECONDS = 8.0           # four bars at 120 bpm: the longest program cycle (a 1/4 ramp over 16 steps)


def build_fx_host():
    path = os.path.join(OUT_DIR, "fx_host")
    if not os.path.exists(path):
        subprocess.run(["clang++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-I" + os.path.join(SDK, "framework"),
                        FX_HOST_SRC, "-o", path], check=True)
    return path


def params_meta():
    with open(PARAMS_JSON) as f:
        return json.load(f)


def is_viz(p):
    return not p["automatable"]          # the Viz parameters are the only ones a host cannot automate


def test_input(pad_only=False):
    """The fixed input of the bank and Dice checks, written once as interleaved float32: a drum
    loop (kick, snare, closed hats) over a sustained Cmaj7 saw pad, 120 bpm, deterministic.
    pad_only leaves the drums out: sustained material, where a gate takes the most level."""
    path = os.path.join(OUT_DIR, "pad.f32" if pad_only else "input.f32")
    if os.path.exists(path):
        return path
    n = int(IN_SECONDS * SR)
    rng = np.random.default_rng(7)
    step = 60.0 / BPM / 4.0
    drums = np.zeros(n)
    for s in range(int(IN_SECONDS / step) + 1):
        a, k = int(round(s * step * SR)), s % 16
        m = min(n - a, int(0.4 * SR))
        if m <= 0:
            break
        t = np.arange(m) / SR
        v = 0.18 * np.diff(rng.uniform(-1, 1, m + 1)) * np.exp(-t * 60.0) * (1.0 if k % 2 == 0 else 0.6)
        if k in (0, 6, 8):
            v += 0.9 * np.sin(2 * np.pi * (45.0 * t + 3.0 * (1.0 - np.exp(-30.0 * t)))) * np.exp(-t * 7.0)
        if k in (4, 12, 15):
            v += 0.35 * rng.uniform(-1, 1, m) * np.exp(-t * 18.0)
            v += 0.3 * np.sin(2 * np.pi * 185.0 * t) * np.exp(-t * 25.0)
        drums[a:a + m] += v
    t = np.arange(n) / SR
    pad = np.zeros((n, 2))
    for f in (130.81, 164.81, 196.0, 246.94):
        for c, detune in ((0, 1.003), (1, 0.997)):
            pad[:, c] += 2.0 * ((f * detune * t) % 1.0) - 1.0
    pad = lfilter([0.08], [1.0, -0.92], pad, axis=0) * 0.12
    x = pad if pad_only else 0.5 * drums[:, None] + pad
    x.astype(np.float32).tofile(path)
    return path


def input_rms_db(pad_only=False):
    x = np.fromfile(test_input(pad_only), dtype=np.float32).reshape(-1, 2).astype(np.float64)
    return db(rms(x.ravel()))


def host(name, *args, program=None, sets=(), block=128, dump_end=False, reports=False, seconds=IN_SECONDS,
         pad_only=False):
    """fx_host on the fixed input. Returns (stats, stereo float64 [n, 2], params after the render or
    None, automation reports or None)."""
    out = os.path.join(OUT_DIR, name + ".f32")
    cmd = [build_fx_host(), LIB, "--in", test_input(pad_only), "--seconds", str(seconds), "--block", str(block),
           "--out", out]
    if program is not None:
        cmd += ["--program", str(program)]
    for s in sets:
        cmd += ["--set", s]
    if dump_end:
        cmd.append("--dump-end")
    if reports:
        cmd.append("--reports")
    p = subprocess.run(cmd + list(args), stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("fx_host failed: %s\n%s" % (" ".join(cmd), p.stderr))
    lines = p.stdout.strip().splitlines()
    stats = json.loads(lines[-1])
    rest = [json.loads(l) for l in lines[:-1]]
    params = rest.pop(0) if dump_end else None
    reps = rest.pop(0) if reports else None
    x = np.fromfile(out, dtype=np.float32).reshape(-1, 2).astype(np.float64)
    return stats, x, params, reps


def dump(sets=(), program=None):
    cmd = [build_fx_host(), LIB, "--dump"]
    if program is not None:
        cmd += ["--program", str(program)]
    for s in sets:
        cmd += ["--set", s]
    return json.loads(subprocess.run(cmd, stdout=subprocess.PIPE, text=True, check=True).stdout)


def as_sets(values):
    """Every non-viz parameter of a dump, set by name to its normalized value."""
    meta = params_meta()["params"]
    return ["%s=@%.9g" % (d["name"], d["value"]) for d, p in zip(values, meta) if not is_viz(p)]


# The nine programs from before the bank, in their old order and with their old values (the
# rows of the old program() calls), now under a category tag.
LEGACY = [
    ("GATE Trance Gate", 100, "1/16", 16, 0, 80, 60, "Gate", "Mono", 0, 0, "Trance"),
    ("TREM Soft Tremolo", 60, "1/8", 16, 0, 0, 100, "Gate", "Mono", 0, 0, "Full"),
    ("PUMP Sidechain Pump", 85, "1/4", 4, 0, 70, 80, "Duck", "Mono", 0, 0, "Full"),
    ("PAN Ping-Pong Chop", 100, "1/16", 16, 0, 90, 55, "Gate", "Ping-Pong", 0, 0, "Full"),
    ("FILT Filter Gate", 100, "1/16", 16, 0, 75, 65, "Gate", "Mono", 0, 100, "Trance"),
    ("FX Stutter 32", 100, "1/32", 32, 0, 100, 45, "Gate", "Spread", 0, 0, "Stutter"),
    ("GROOVE Swing Shuffle", 90, "1/16", 16, 60, 85, 50, "Gate", "Mono", 0, 35, "Gallop"),
    ("PAN Auto-Pan Waves", 80, "1/8", 16, 0, 0, 100, "Gate", "Auto-Pan", 0, 0, "Full"),
    ("FX Dynamic Chop", 100, "1/16", 16, 0, 85, 55, "Gate", "Mono", -70, 0, "Offbeat"),
]
LEGACY_KEYS = ["Depth", "Rate", "Length", "Swing", "Shape", "Gate Len", "Mode", "Stereo", "Dynamics", "Filter",
               "Pattern"]
PATTERN_STEPS = {"Trance": TRANCE, "Full": [100] * 32, "Offbeat": OFFBEAT, "Gallop": [100, 0, 70, 70] * 8,
                 "Stutter": [100, 100, 0, 100, 0, 100, 100, 0] * 4}


def nonviz_diff(a, b):
    meta = params_meta()["params"]
    return [x["name"] for x, y, p in zip(a, b, meta) if not is_viz(p) and abs(x["value"] - y["value"]) > 1e-6]


def check_recall():
    """Every program traced out of the plugin equals the same values set by name, value for
    value and sample for sample; program 0 is Init and equals the defaults; the nine programs
    from before the bank kept their values."""
    names = params_meta()["programs"]
    bad_values, bad_audio, worst = [], [], 0.0
    for i, name in enumerate(names):
        a = dump(program=i)
        b = dump(as_sets(a))
        if nonviz_diff(a, b):
            bad_values.append("%d %s: %s" % (i, name, nonviz_diff(a, b)[:3]))
        _, xa, _, _ = host("recall_%d_prog" % i, program=i, seconds=2.0)
        _, xb, _, _ = host("recall_%d_set" % i, sets=as_sets(a), seconds=2.0)
        diff = float(np.abs(xa - xb).max())
        worst = max(worst, diff)
        if diff != 0.0:
            bad_audio.append("%d %s" % (i, name))
    report("recall_all_programs", not bad_values and not bad_audio, programs=len(names),
           value_mismatch=bad_values or 0, audio_mismatch=bad_audio or 0, max_sample_diff=worst)

    off = nonviz_diff(dump(), dump(program=0))
    report("program_0_init_equals_defaults", names[0] == "Init" and not off, program_name=names[0], differing=off or 0)

    bad = []
    for row in LEGACY:
        name, vals = row[0], row[1:]
        if name not in names:
            bad.append("%s missing" % name)
            continue
        sets = ["%s=%s" % (k, v) for k, v in zip(LEGACY_KEYS, vals)] + \
            ["Step %d=%d" % (k + 1, v) for k, v in enumerate(PATTERN_STEPS[vals[-1]])] + ["Output=0", "Write=0"]
        d = nonviz_diff(dump(program=names.index(name)), dump(["Dice Mode=All"] + sets))
        if d:
            bad.append("%s: %s" % (name, d[:4]))
    report("legacy_programs_kept", not bad, programs=len(LEGACY), problems=bad or 0)


def check_names():
    """Init, then category blocks: a caps tag, a space and a name, 24 characters at most, each
    tag in one contiguous block."""
    names = params_meta()["programs"]
    tags = [n.split(" ")[0] for n in names[1:]]
    blocks = [t for k, t in enumerate(tags) if k == 0 or tags[k - 1] != t]
    well_formed = all(re.fullmatch(r"[A-Z]+ \S.*", n) for n in names[1:])
    ok = names[0] == "Init" and well_formed and len(blocks) == len(set(blocks)) and \
        max(len(n) for n in names) <= 24 and 5 <= len(blocks) <= 9 and len(set(names)) == len(names)
    report("program_names", ok, programs=len(names), longest=max(len(n) for n in names),
           categories=", ".join("%s %d" % (t, tags.count(t)) for t in blocks))


def check_distinct():
    """Every pair of programs differs in at least two parameters."""
    names = params_meta()["programs"]
    meta = params_meta()["params"]
    vals = [np.array([d["value"] for d, p in zip(dump(program=i), meta) if not is_viz(p)]) for i in range(len(names))]
    worst = (99, "")
    for i in range(len(vals)):
        for j in range(i):
            n = int(np.sum(np.abs(vals[i] - vals[j]) > 1e-6))
            if n < worst[0]:
                worst = (n, "%s / %s" % (names[j], names[i]))
    report("programs_distinct", worst[0] >= 2, closest_pair=worst[1], params_apart=worst[0])


def check_programs():
    """Every program on the fixed input at a 128 block: finite, under 0 dBFS, not silent, no DC,
    and inside the bank's loudness window. Init and one program per category also at blocks 32
    and 512, and with a Random write pressed twice mid-render."""
    names = params_meta()["programs"]
    ref = input_rms_db()
    levels, bad = [], []
    for i, name in enumerate(names):
        stats, x, _, _ = host("prog_%d" % i, program=i)
        dc = db(np.abs(x.mean(axis=0)).max())
        level = stats["rms_db"] - ref
        levels.append(level)
        if not (stats["nonfinite"] == 0 and stats["peak_db"] < 0.0 and stats["rms_db"] > -60.0 and dc < -50.0):
            bad.append("%s peak %.1f rms %.1f dc %.1f" % (name, stats["peak_db"], stats["rms_db"], dc))
    med = float(np.median(levels))
    out = [(round(l - med, 1), n) for l, n in zip(levels, names) if abs(l - med) > LOUDNESS_WINDOW_DB]
    order = np.argsort(levels)
    report("programs_all_sound", not bad, programs=len(names), problems=bad or 0)
    report("programs_loudness_window", not out, median_vs_input_db=med, window_db=LOUDNESS_WINDOW_DB,
           quietest="%s %.1f" % (names[order[0]], levels[order[0]] - med),
           loudest="%s %+.1f" % (names[order[-1]], levels[order[-1]] - med), outside=out or 0)

    tags = {}
    for i, n in enumerate(names):
        tags.setdefault(n.split(" ")[0], i)
    picks = sorted(set(tags.values()))
    bad = []
    for i in picks:
        for block in (32, 128, 512):
            stats, x, _, _ = host("matrix_%d_b%d" % (i, block), "2.0:set:Pattern=Random", "2.1:set:Write=1",
                                  "4.0:set:Write=1", program=i, block=block)
            if not (stats["nonfinite"] == 0 and stats["peak_db"] < 0.0 and stats["rms_db"] > -60.0):
                bad.append("%s b%d peak %.1f" % (names[i], block, stats["peak_db"]))
    report("programs_block_matrix_and_writes", not bad, programs=[names[i] for i in picks], problems=bad or 0)


# A program sits within this many dB of the bank's median level on the fixed input. A gate takes
# level away by design (a sparse rhythm under full depth loses 10 dB or more on a pad), so the
# window is the brief's 9 dB: the quietest stabs are made up with Output to stay inside it.
LOUDNESS_WINDOW_DB = 9.0


def check_cpu():
    """The render harness's CPU figure for every program on drums at a 128 block (the method this
    suite always used), and the worst single block at 32 frames for Init and the costliest."""
    names = params_meta()["programs"]
    cpus = []
    for i in range(len(names)):
        stats, _, _ = render("cpu_%d" % i, "--program", str(i), "--in", "drums", seconds=8.0, base=())
        cpus.append((stats["cpu_pct"], i))
    worst = max(cpus)
    spikes = []
    for i in (0, worst[1]):
        stats, _, _ = render("cpu_b32_%d" % i, "--program", str(i), "--in", "drums", seconds=8.0, block=32, base=())
        spikes.append((stats["max_block_pct"], names[i]))
    report("cpu_budget", cpus[0][0] < 0.30 and worst[0] < 0.60 and max(spikes)[0] < 25.0, init_pct=cpus[0][0],
           worst_pct=worst[0], worst_program=names[worst[1]], worst_block_pct=max(spikes)[0],
           worst_block_at="%s, block 32" % max(spikes)[1])


# What a roll never touches, and what it rolls under Motion (the rest it rolls is Sound).
DICE_KEEP = ("Output", "Write", "Dice Mode")


def is_motion(name):
    return name in ("Rate", "Length", "Swing", "Pattern") or name.startswith("Step ")


def check_dice():
    """Dice pressed on Init, at eight different sample positions per mode: the patch changes
    where the mode says and nowhere else, the button springs back, every roll is distinct, sounds,
    stays finite and under 0 dBFS, and its level stays within 10 dB of Init's on the same input."""
    meta = params_meta()["params"]
    params = [p for p in meta if not is_viz(p)]
    init_stats, _, _, _ = host("dice_init")
    for mode in ("All", "Sound", "Motion", "Nudge"):
        start = {d["name"]: d for d in dump(["Dice Mode=" + mode])}
        worst, quiet, nonfinite, kept, wrong, spring, moved, step = -240.0, 0.0, 0, [], [], [], [], (0.0, "")
        levels, patches = [], set()
        for k in range(8):
            stats, x, after, _ = host("dice_%s_%d" % (mode.lower(), k), "%g:set:Dice=@1" % (0.05 + 0.0113 * k),
                                      sets=["Dice Mode=" + mode], dump_end=True)
            after = {d["name"]: d for d in after}
            worst = max(worst, stats["peak_db"])
            nonfinite += stats["nonfinite"]
            quiet = min(quiet, stats["rms_db"])
            levels.append(stats["rms_db"] - init_stats["rms_db"])
            changed = [p["name"] for p in params if abs(after[p["name"]]["value"] - start[p["name"]]["value"]) > 1e-6]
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
                                     for n in changed if meta[after[n]["index"]]["kind"] == "float"])
            patches.add(tuple(round(after[p["name"]]["value"], 6) for p in params))
        ok = nonfinite == 0 and worst < 0.0 and quiet > -50 and not kept and not wrong and not spring and \
            len(patches) == 8 and min(moved) >= 3 and max(abs(l) for l in levels) <= 10.0
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, quietest_rms_dbfs=quiet,
               init_vs_input_db=round(init_stats["rms_db"] - input_rms_db(), 1),
               level_vs_init_db=[round(min(levels), 1), round(max(levels), 1)], nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches), kept_moved=sorted(set(kept)) or 0,
               outside_mode=sorted(set(wrong))[:6] or 0,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))

    # Nudge from programs that sit outside the Dice's ranges (Depth 40 with Gate Len 100, Swing
    # 100, Dynamics +60 and -100): still a variation of that program, every knob within 0.25.
    step, levels = (0.0, ""), []
    names = params_meta()["programs"]
    for name in ("TREM Gentle Quarters", "GROOVE Hard Shuffle", "TREM Level Rider", "FX Transient Gate"):
        i = names.index(name)
        start = {d["name"]: d for d in dump(["Dice Mode=Nudge"], program=i)}
        ref, _, _, _ = host("nudge_ref_%d" % i, program=i)
        for k in range(4):
            stats, _, after, _ = host("nudge_%d_%d" % (i, k), "%g:set:Dice=@1" % (0.05 + 0.0113 * k),
                                      program=i, sets=["Dice Mode=Nudge"], dump_end=True)
            levels.append(stats["rms_db"] - ref["rms_db"])
            step = max([step] + [(abs(d["value"] - start[d["name"]]["value"]), "%s %s" % (name, d["name"]))
                                 for d in after
                                 if meta[d["index"]]["kind"] == "float" and not is_viz(meta[d["index"]])])
    report("dice_nudge_from_programs", step[0] <= 0.25 and max(abs(l) for l in levels) <= 10.0,
           largest_knob_step="%.3f %s" % step, level_vs_program_db=[round(min(levels), 1), round(max(levels), 1)])

    # The level floor, on sustained material (where a gate takes the most): a roll never leaves
    # less than -10 dB of the dry pad. Motion rolls from a short hard gate at full depth (a
    # sparse start that Motion may not lighten: it must find a denser rhythm), All rolls from Init
    # (a sparse rhythm under a deep, short gate gets a lighter Depth).
    dry = input_rms_db(pad_only=True)
    sparse = ["Depth=100", "Shape=100", "Gate Len=25"]
    lows = {}
    for mode, start, count in (("Motion", sparse, 12), ("All", [], 40)):
        for k in range(count):
            stats, _, _, _ = host("dice_floor_%s_%d" % (mode, k), "%g:set:Dice=@1" % (0.05 + 0.0113 * k),
                                  sets=start + ["Dice Mode=" + mode], pad_only=True)
            lows[mode] = min(lows.get(mode, 0.0), stats["rms_db"] - dry)
    report("dice_level_floor_sustained", min(lows.values()) > -10.5, floor_db=-10.0,
           lowest_motion_from_sparse_db=lows["Motion"], lowest_all_from_init_db=lows["All"])


def check_program_keeps_dice_mode():
    """A program change leaves Dice Mode where the player put it: programs stop before Dice."""
    names = params_meta()["programs"]
    bad = []
    for mode in ("Nudge", "Motion"):
        for target in (1, len(names) - 1, 0):
            _, _, after, _ = host("keep_mode_%s_%d" % (mode, target), "0.2:prog:%d" % target,
                                  sets=["Dice Mode=" + mode], dump_end=True, seconds=0.5)
            got = next(d for d in after if d["name"] == "Dice Mode")
            if got["display"] != mode:
                bad.append("%s -> %s: %s" % (mode, names[target], got["display"]))
    report("program_change_keeps_dice_mode", not bad, problems=bad or 0)


def check_dice_reports():
    """A roll reaches the host: every parameter it changed is reported, the button's return to
    Off included, never more than 12 in one 1/30 s tick. A Write pressed right after shares the
    same queue and is reported too."""
    meta = params_meta()["params"]
    start = {d["name"]: d["value"] for d in dump()}
    press = 0.5
    stats, _, after, reps = host("dice_reports", "%g:set:Dice=@1" % press, "%g:set:Write=@1" % (press + 0.01),
                                 dump_end=True, reports=True, seconds=1.5)
    changed = {d["index"] for d in after if not is_viz(meta[d["index"]]) and
               abs(d["value"] - start[d["name"]]) > 1e-6}
    first = int(press * SR)
    got = [(f, i) for f, i, _ in reps if f >= first and not is_viz(meta[i])]
    seen = {i for _, i in got}
    ticks = {}
    for f, _ in got:
        ticks[f] = ticks.get(f, 0) + 1
    names = {p["index"]: p["name"] for p in meta}
    missing = sorted(names[i] for i in (changed | {names_index(meta, "Dice"), names_index(meta, "Write")}) - seen)
    # The last value each parameter was reported with is the value it holds.
    last = {}
    for f, i, v in reps:
        last[i] = v
    stale = [names[i] for i in changed if abs(last.get(i, -1.0) - after[i]["value"]) > 1e-6]
    report("dice_and_write_reach_host", not missing and not stale and max(ticks.values()) <= 12,
           changed=len(changed), reported=len(seen), ticks=len(ticks), max_per_tick=max(ticks.values()),
           missing=missing or 0, stale=stale or 0)


def names_index(meta, name):
    return next(p["index"] for p in meta if p["name"] == name)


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


# Quick turns of the knobs that move the gate's window or its depth. In 1.0.0 they were read raw
# once a block, so a turn moved the window's edge past the playing position at once and only
# the 1 ms one-pole on g softened it: on this pad from Init, Gate Len 10 to 100 read 16.8,
# Dynamics +100 to -100 8.7 and Swing 0 to 100 4.9 (worst 1 ms frame of the 9 kHz band against
# its +-40 ms median).
KNOB_MOVES = [("Gate Len", 10, 100, 0), ("Gate Len", 100, 10, 0), ("Gate Len", 10, 100, 0.25),
              ("Swing", 0, 100, 0), ("Swing", 100, 0, 0), ("Dynamics", 100, -100, 0),
              ("Dynamics", -100, 100, 0), ("Dynamics", 0, -50, 0), ("Dynamics", -50, 0, 0)]


def check_knob_clicks():
    """KNOB_MOVES from Init on the pad, at blocks 32, 128 and 512. Then the detector's positive
    control: a step of -40 dB re the pad's RMS put into the clean output reads over the same
    limit, where it was put."""
    ats, secs = knob_moves(KNOB_MOVES, gap=0.35)
    for block in (32, 128, 512):
        _, x, _ = render("knob_clicks_b%d" % block, "--in", pad_input(), *ats, seconds=secs, block=block,
                         base=())
        r, t, lvl, _ = click_metric(x, 1.4, 800.0)
        report("knob_clicks_b%d" % block, r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl)
    planted = x.copy()
    planted[int(1.45 * SR):] += rms(x[int(1.4 * SR):]) * 10 ** (-40 / 20)
    r, t, _, _ = click_metric(planted, 1.4, 800.0)
    report("knob_clicks_detect_step_-40dB", r > 4.0 and abs(t - 1.45) < 0.005, worst_ratio=r, at_s=t)


CHECKS = {
    "steps": check_steps,
    "swing": check_swing,
    "clicks": check_clicks,
    "knobclicks": check_knob_clicks,
    "duck": check_duck,
    "write": check_write,
    "freerun": check_freerun,
    "stereo": check_stereo,
    "filter": check_filter,
    "recall": check_recall,
    "names": check_names,
    "distinct": check_distinct,
    "programs": check_programs,
    "cpu": check_cpu,
    "dice": check_dice,
    "dicemode": check_program_keeps_dice_mode,
    "dicereports": check_dice_reports,
}


def main():
    global OUT_DIR
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--keep", default="")
    a = ap.parse_args()
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="pulse_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Renders in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
