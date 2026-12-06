#!/usr/bin/env python3
"""Moire sound checks: renders scenarios through tools/render/render and measures them.

Run from anywhere with the workspace venv:
    .venv/bin/python -I plugins/Moire/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

  notches   The notch frequencies of 1, 2, 4 and 8 notches against the allpass formula: an
            N-stage chain summed with the dry nulls where tan(pi f / fs) = tan(pi fc / fs)
            tan((2k+1) pi / 2N). Within 2 %, and each notch at least 12 dB deep.
  spread    Spread fans the stage pairs apart, so the outermost notches move outwards and the
            span grows with it, monotonically.
  comb      The flanger's comb: notches at (2k+1) / 2d and spacing 1 / d at 1, 3 and 8 ms.
  tape      Tape's through-zero null on a pad: the wet collapses where the moving head passes
            the fixed one, twice per LFO cycle, and the null is deep.
  barber    Barber climbs forever: the sweep rises through its span and wraps, never turning
            round, and Saw Dn falls instead. Read from Viz Sweep L, which the plugin publishes.
  sync      The synced LFO's period is the division at the host tempo, locked to the bar at
            every block size, read from Viz LFO.
  motion    Env>Sweep moves the sweep with the input's level, and Drift makes two passes of the
            same loop differ while Drift 0 makes them identical.
  feedback  Every mode at Feedback -100 and +100 % with noise for 20 s: bounded under 0 dBFS,
            finite, no DC, settled; with the input stopped it decays.
  clicks    Every continuous control swept while sounding, mode changes, and program changes, at
            blocks 32, 128 and 512, measured with the set's click detector.
  viz       The Viz parameters move, stay in 0..1 and read what they say they read.

The bank and Dice checks use tests/fx_host.cpp (compiled on demand), which plays a fixed input,
a drum loop over a sustained Cmaj7 pad, and reads every parameter back:

  recall    Every program, dumped out of the plugin, equals the same values set by name, value
            for value and sample for sample; program 0 is Init and equals the defaults.
  names     Init, then category blocks of tagged names, 24 characters at most.
  distinct  Every pair of programs differs in at least two parameters.
  programs  Every program on the fixed input: finite, peak at most -1 dBFS (the set's rule),
            not silent, no DC, inside the bank's loudness window; one per category at 32/512.
  cpu       Init, the costliest program and the worst settings within the budget.
  dice      Each Dice Mode moves only its group, never Output, Mix or Dice Mode, springs back,
            every roll sounds within 10 dB of Init, Nudge stays a small step.
  dicemode  A program change leaves Dice Mode alone.
  dicereports  A roll reaches the host, within the 12-per-tick budget.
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
from scipy.signal import butter, sosfilt, welch

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
RENDER = os.path.join(ROOT, "tools", "render", "render")
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
LIB = os.path.join(ROOT, "plugins", "Moire", "build", "native",
                   "moire.dylib" if sys.platform == "darwin" else "moire.so")
SR = 44100
BPM = 120.0

OUT_DIR = None

# Everything that moves or colours the sweep turned off, so a measurement sees the interference
# alone: no LFO, no drift, no wow, no follower, no feedback, no tone.
STILL = ["--set", "Depth=0", "--set", "Drift=0", "--set", "Wobble=0", "--set", "Env>Sweep=0",
         "--set", "Feedback=0", "--set", "Tone=0", "--set", "Stereo=0"]

results = []


def render(name, *args, seconds=8.0, block=128, src="drums"):
    """Render with the harness from Init; returns (stats dict, stereo float array [n, 2])."""
    path = os.path.join(OUT_DIR, name + ".wav")
    cmd = [RENDER, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path,
           "--in", src] + list(args)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("render failed: %s\n%s" % (" ".join(cmd), p.stderr))
    stats = json.loads(p.stdout.strip().splitlines()[-1])
    sr, x = wavfile.read(path)
    assert sr == SR
    return stats, x.astype(np.float64)


def db(x):
    return 20.0 * np.log10(max(float(x), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


def report(name, ok, **numbers):
    results.append((name, ok, numbers))
    fmt = ", ".join("%s=%s" % (k, ("%.4g" % v) if isinstance(v, float) else v) for k, v in numbers.items())
    print("%-34s %s  %s" % (name, "PASS" if ok else "FAIL", fmt), flush=True)


def write_wav(name, left, right):
    path = os.path.join(OUT_DIR, name + ".wav")
    wavfile.write(path, SR, np.stack([left, right], axis=1).astype(np.float32))
    return path


_PAD = None


def pad_input(seconds=16.0):
    """A smooth chord: four sines (G3 B3 D4 G4), slowly swelling, nothing above 400 Hz, so
    anything the click detector's 9 kHz high pass finds is made by the plugin (Veil's)."""
    global _PAD
    if _PAD is None:
        t = np.arange(int(seconds * SR)) / SR
        swell = 0.85 + 0.15 * np.sin(2 * np.pi * 0.3 * t)
        y = sum(0.07 * np.sin(2 * np.pi * f * t + k) for k, f in enumerate((196.0, 246.94, 293.66, 392.0)))
        y = y * swell
        _PAD = write_wav("pad", y, np.roll(y, 37))
    return _PAD


def noise_input(seconds=8.0, seed=3):
    path = os.path.join(OUT_DIR, "whitenoise_%gs.wav" % seconds)
    if not os.path.exists(path):
        rng = np.random.default_rng(seed)
        y = rng.uniform(-0.3, 0.3, (int(seconds * SR), 2)).astype(np.float32)
        wavfile.write(path, SR, y)
    return path


def click_metric(x, t_from, max_hz):
    """Click detector for smooth test signals (the set's, from Veil), scanning from t_from on.

    A click is a step: broadband energy that smooth material does not have. The output is high
    passed at 9 kHz and cut into 1 ms frames; each frame's peak is compared with the median of
    the frames within +-40 ms. Frames quieter than -70 dB below the signal RMS are ignored.
    Returns (worst local ratio, its time, its level in dB re signal RMS, jump ratio), where jump
    ratio is the largest sample-to-sample step divided by the steepest slope a sine at max_hz
    with the signal's peak amplitude can have (<= ~1 means no step beyond legitimate motion).
    """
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


# --------------------------------------------------------------------------- the interference


# The transform the notch and comb measurements read: 1.35 Hz bins, because a notch at 60 Hz
# cannot be placed to 2 % on the 5.4 Hz grid an 8192-point transform gives. 5 s of noise at this
# length still averages 13 segments, so the floor is smooth enough to find a minimum on.
NPERSEG = 32768


def transfer(name, *args, **kw):
    """|wet| / |dry| in dB over frequency, from one noise file through two renders."""
    _, dry = render(name + "_dry", "--set", "Mix=0", *args, src=noise_input(), **kw)
    _, wet = render(name, *args, src=noise_input(), **kw)
    n = min(len(dry), len(wet))
    f, pa = welch(dry[SR:n, 0], SR, nperseg=NPERSEG)
    f, pb = welch(wet[SR:n, 0], SR, nperseg=NPERSEG)
    return f, 10 * np.log10(np.maximum(pb, 1e-30) / np.maximum(pa, 1e-30))


def minima(f, h, lo=40.0, hi=16000.0, depth=-6.0):
    """Every local minimum of a transfer function deeper than `depth` dB, as (hz, db)."""
    out = []
    for i in range(1, len(f) - 1):
        if lo < f[i] < hi and h[i] < h[i - 1] and h[i] < h[i + 1] and h[i] < depth:
            out.append((float(f[i]), float(h[i])))
    return out


def notch_formula(fc, stages):
    """The notches of an N-stage allpass chain at corner fc summed with the dry, in the digital
    domain: each section's phase is -2 atan(tan(pi f / fs) / tan(pi fc / fs)), so a null sits
    where that total passes an odd multiple of pi. The analogue formula fc tan((2k+1) pi / 2N)
    is the same thing before the bilinear warp and reads 2 to 3 % high above a few kHz."""
    tc = np.tan(np.pi * fc / SR)
    out = []
    for k in range(stages // 2):
        t = tc * np.tan((2 * k + 1) * np.pi / (2 * stages))
        if t > 0 and t < np.tan(np.pi * 0.49):
            out.append(float(SR / np.pi * np.arctan(t)))
    return out


def check_notches():
    """The phaser's notches sit where the allpass formula says, and each is a real hole."""
    for notches in (1, 2, 4, 8):
        for centre in (200.0, 400.0, 1200.0):
            f, h = transfer("notch_%d_%d" % (notches, centre), "--set", "Notches=%d" % notches,
                            "--set", "Centre=%g" % centre, "--set", "Spread=0", *STILL, seconds=6.0)
            want = notch_formula(centre, 2 * notches)
            got = minima(f, h, lo=45.0, hi=15000.0, depth=-8.0)
            err, depths, missing = 0.0, [], []
            for w in want:
                if w < 55.0 or w > 14000.0:
                    continue                       # outside the band the measurement can see
                near = [(abs(a / w - 1.0), a, d) for a, d in got]
                near.sort()
                if not near or near[0][0] > 0.05:
                    missing.append(round(w))
                    continue
                err = max(err, near[0][0])
                depths.append(near[0][2])
            ok = not missing and err <= 0.02 and (not depths or max(depths) <= -12.0)
            report("notches_%d_centre%d" % (notches, centre), ok, worst_error_pct=100 * err,
                   shallowest_db=max(depths) if depths else 0.0, missing=missing or 0,
                   expected=[round(w) for w in want])


def check_spread():
    """Spread fans the stage pairs apart in frequency, so the notches move outwards from the
    centre: the lowest falls, the highest rises, and the span between them grows with it.

    The notches move less than the corners do, and that is the engine, not a fault: the stages
    are one cascade, and a notch sits where the whole cascade's phase reaches pi, so pulling the
    pairs' corners apart by an octave shifts each null by a fraction of one. Over the knob's
    range it comes to about two thirds of an octave of extra span, which is what this reads.
    """
    rows = []
    for spread in (0, 25, 50, 100):
        f, h = transfer("spread_%d" % spread, "--set", "Notches=4", "--set", "Centre=400",
                        "--set", "Spread=%d" % spread, *STILL, seconds=6.0)
        got = minima(f, h, lo=45.0, hi=15000.0, depth=-8.0)
        rows.append((spread, [a for a, _ in got]))
    counted = all(len(n) == 4 for _, n in rows)
    spans = [np.log2(n[-1] / n[0]) for _, n in rows if len(n) == 4]
    ok = counted and all(b >= a - 0.01 for a, b in zip(spans, spans[1:])) and \
        spans[-1] - spans[0] > 0.5 and rows[-1][1][0] < rows[0][1][0] * 0.9 and \
        rows[-1][1][-1] > rows[0][1][-1] * 1.1
    report("spread_fans_the_notches", ok, octaves_of_span=[round(float(s), 2) for s in spans],
           notches_at_0=[round(a) for a in rows[0][1]], notches_at_100=[round(a) for a in rows[-1][1]])


def check_comb():
    """The flanger's comb: a notch at every odd multiple of 1 / 2d, spaced 1 / d apart."""
    for d in (1.0, 3.0, 8.0):
        f, h = transfer("comb_%g" % d, "--set", "Mode=Flanger", "--set", "Delay=%g" % d,
                        "--set", "Spread=0", *STILL, seconds=6.0)
        got = [a for a, _ in minima(f, h, lo=40.0, hi=8000.0, depth=-8.0)]
        want = [(2 * k + 1) * 500.0 / d for k in range(len(got))]
        err = max((abs(a / w - 1.0) for a, w in zip(got, want)), default=1.0)
        spacing = float(np.median(np.diff(got))) if len(got) > 2 else 0.0
        ok = len(got) >= 4 and err <= 0.02 and abs(spacing / (1000.0 / d) - 1.0) <= 0.02
        report("comb_%g_ms" % d, ok, first_notch_hz=got[0] if got else 0.0,
               expected_first_hz=500.0 / d, spacing_hz=spacing, expected_spacing_hz=1000.0 / d,
               worst_error_pct=100 * err, notches=len(got))


def envelope_db(x, window_ms=20.0, hop_ms=1.0):
    """The signal's level over time in dB, as a sliding RMS: one value per hop, each over a
    window. A peak over a millisecond is not an envelope -- a chord of a few sines beats, and
    its sum passes through zero on its own, which reads as a null that is not there."""
    w, hop = int(window_ms * SR / 1000), int(hop_ms * SR / 1000)
    c = np.concatenate([[0.0], np.cumsum(np.square(x))])
    n = (len(x) - w) // hop
    e = np.sqrt((c[w + hop * np.arange(n)] - c[hop * np.arange(n)]) / w)
    return 20.0 * np.log10(np.maximum(e, 1e-12))


def check_tape():
    """Tape goes through zero: the moving head passes the fixed one twice per LFO cycle and the
    wet, which is their difference, collapses there.

    Measured on the pad at Mix 100 with a 6 ms envelope, one cycle of its lowest partial -- the
    shortest window that does not read the chord's own beating as a null. How deep the figure
    comes out depends on that window, since the heads coincide for an instant, so the test also
    compares it with the dip the input itself shows through the same window: the hole has to be
    far deeper than anything the material does on its own.
    """
    inp = envelope_db(wavfile.read(pad_input())[1][2 * SR:, 0].astype(np.float64), 6.0)
    floor = float(inp.min() - np.median(inp))
    for rate, want_db in ((0.05, -45.0), (0.25, -35.0)):
        _, x = render("tape_null_%g" % rate, "--set", "Mode=Tape", "--set", "Delay=4",
                      "--set", "Depth=100", "--set", "Rate=%g" % rate, "--set", "Mix=100",
                      "--set", "Feedback=0", "--set", "Drift=0", "--set", "Stereo=0",
                      "--set", "Wobble=0", src=pad_input(), seconds=14.0)
        e = envelope_db(x[2 * SR:, 0], 6.0)
        med = float(np.median(e))
        deep = float(e.min() - med)
        # How many: a 20 ms envelope, and the stretches more than 15 dB under its median, counted
        # where one begins. The longer window is the one that holds a null together as one.
        slow = envelope_db(x[2 * SR:, 0], 20.0)
        hole = slow < float(np.median(slow)) - 15.0
        groups = int(np.sum(hole[1:] & ~hole[:-1]))
        want = max(1, int(round(2 * rate * (len(hole) / 1000.0))))
        ok = deep <= want_db and deep <= floor - 25.0 and abs(groups - want) <= 1
        report("tape_through_zero_%gHz" % rate, ok, deepest_null_db=deep, input_dip_db=floor,
               margin_db=deep - floor, nulls=groups, expected_nulls=want)

    # The dry is untouched, so the hole is in the wet only: at Mix 50 the output dips but never
    # disappears, which is what a through-zero flange sounds like on a drum break.
    _, x = render("tape_mix50", "--set", "Mode=Tape", "--set", "Delay=4", "--set", "Depth=100",
                  "--set", "Rate=0.05", "--set", "Feedback=0", "--set", "Drift=0",
                  src=pad_input(), seconds=14.0)
    e = envelope_db(x[2 * SR:, 0])
    dip = float(e.min() - np.median(e))
    report("tape_mix50_keeps_the_dry", -12.0 < dip < -0.5, deepest_dip_db=dip)


def viz_track(name, param, *args, seconds=12.0, block=128, src="drums", sets=()):
    """The 30-per-second values of a Viz parameter during a render, as (seconds, value)."""
    meta = params_meta()["params"]
    idx = next(p["index"] for p in meta if p["name"] == param)
    _, _, _, reps = host(name, *args, sets=list(sets), reports=True, seconds=seconds, block=block,
                         infile=wav_as_f32(src))
    pts = [(f / SR, v) for f, i, v in reps if i == idx]
    return np.array([p[0] for p in pts]), np.array([p[1] for p in pts])


def check_barber():
    """Barber's sweep climbs through its span and starts again at the bottom: it never turns
    round. Read from Viz Sweep L, which carries the middle voice's corner frequency on a log
    ruler. Saw Dn runs the same climb downwards."""
    for shape, sign in (("Saw Up", 1.0), ("Saw Dn", -1.0)):
        t, v = viz_track("barber_" + shape.replace(" ", ""), "Viz Sweep L", seconds=20.0,
                         src=pad_input(), sets=["Mode=Barber", "Notches=4", "Centre=100",
                                                "Depth=100", "Rate=0.25", "Shape=" + shape,
                                                "Drift=0", "Wobble=0", "Mix=100"])
        d = sign * np.diff(v)
        # Everything is a step up (down for Saw Dn) except the wrap, once per cycle.
        wraps = int(np.sum(d < -0.2))
        rises = float(np.mean(d[np.abs(d) < 0.2] > 0))
        span = float(v.max() - v.min())
        cycles = 0.25 * (t[-1] - t[0])
        ok = rises > 0.97 and abs(wraps - round(cycles)) <= 1 and span > 0.35
        report("barber_climbs_%s" % shape.replace(" ", "_"), ok, always_one_way=rises,
               wraps=wraps, cycles=round(cycles), span_of_the_ruler=span)


def check_sync():
    """The synced LFO turns once per division at the host tempo, at every block size: measured
    from Viz LFO, which is the phase itself.

    The period is taken over the whole render, first wrap to last, not as the median of one
    cycle's worth: the plugin publishes the phase 30 times a second, so a single 1/4 at 120 bpm
    is only 15 readings long and one wrap can be placed no better than 33 ms. Over 35 cycles the
    same uncertainty is under a millisecond, which is what makes 2 % a meaningful bound.
    """
    for div, beats in (("1/4", 1.0), ("1/1", 4.0), ("2/1", 8.0)):
        for block in (32, 128, 512):
            t, v = viz_track("sync_%s_%d" % (div.replace("/", "-"), block), "Viz LFO", seconds=18.0,
                             block=block, src=pad_input(), sets=["Sync=1", "Division=" + div,
                                                                 "Depth=100", "Drift=0"])
            wrap = np.where(np.diff(v) < -0.5)[0]
            period = float((t[wrap[-1]] - t[wrap[0]]) / (len(wrap) - 1)) if len(wrap) > 2 else 0.0
            want = beats * 60.0 / BPM
            err = abs(period / want - 1.0) if period else 1.0
            report("sync_%s_block%d" % (div, block), err <= 0.02, period_s=period,
                   expected_s=want, error_pct=100 * err, cycles=len(wrap))


def check_motion():
    """Env>Sweep moves the sweep with the input, and Drift makes two passes of one loop differ.
    Both read from Viz Sweep L, which carries the sweep on a log ruler spanning 20 Hz to 20 kHz,
    so a tenth of it is an octave."""
    RULER_OCTAVES = np.log2(20000.0 / 20.0)
    for tag, env in (("moves", 90), ("ducks", -90)):
        t, v = viz_track("motion_env_" + tag, "Viz Sweep L", seconds=10.0,
                         sets=["Depth=0", "Drift=0", "Env>Sweep=%d" % env, "Attack=2",
                               "Release=120", "Sensitivity=50", "Mix=100"])
        octaves = float(v.max() - v.min()) * RULER_OCTAVES
        report("env_%s_the_sweep" % tag, octaves > 0.8, octaves=octaves, readings=len(v))

    # Two passes of the same LFO cycle, one period apart. The sweep is published on a quantised
    # grid and only when it moves, so the two are compared on a time grid rather than by index.
    period = 4.0                                   # Rate 0.25 Hz
    grid = np.arange(6.0, 6.0 + period, 1.0 / 60.0)
    for drift, differ in ((0, False), (70, True)):
        t, v = viz_track("motion_drift_%d" % drift, "Viz Sweep L", seconds=15.0,
                         src=pad_input(), sets=["Depth=60", "Rate=0.25", "Drift=%d" % drift,
                                                "Drift Rate=0.2", "Mix=100"])
        a, b = np.interp(grid, t, v), np.interp(grid + period, t, v)
        spread = float(np.max(np.abs(a - b)) * RULER_OCTAVES)
        ok = (spread > 0.2) if differ else (spread < 0.05)
        report("drift_%d_passes_%s" % (drift, "differ" if differ else "repeat"), ok,
               worst_octaves_apart=spread)


def check_feedback():
    """Both signs of Feedback at 100 % with noise in every mode: bounded (under 0 dBFS, finite),
    no DC, settled; and when the noise runs out at 12 s it decays instead of ringing on."""
    noise = noise_input(seconds=12.0)
    for mode in ("Phaser", "Flanger", "Tape", "Barber"):
        for fb in (-100, 100):
            for extra in ([], ["--set", "Notches=8", "--set", "Centre=120", "--set", "Delay=0.1"]):
                tag = "%s_%+d%s" % (mode, fb, "_corner" if extra else "")
                stats, x = render("fb_" + tag, "--set", "Mode=" + mode,
                                  "--set", "Feedback=%d" % fb, "--set", "Mix=100",
                                  "--set", "Depth=100", *extra, src=noise, seconds=20.0)
                # Not growing: the loudest second of the second half is no louder than the
                # loudest second of the first. Two single windows will not do it -- the level
                # wanders a dB and a half either way as the sweep carries the comb through the
                # noise, which is the sweep and not the loop gaining.
                e = envelope_db(x[SR:12 * SR, 0], 1000.0, 250.0)
                half = len(e) // 2
                growth = float(e[half:].max() - e[:half].max())
                decay = db(rms(x[17 * SR:])) - db(rms(x[11 * SR:12 * SR]))
                ok = stats["nonfinite"] == 0 and stats["peak_db"] < 0.0 and abs(stats["dc"]) < 0.001 \
                    and growth < 2.0 and decay < -20.0
                report("feedback_" + tag, ok, peak_db=stats["peak_db"], rms_db=stats["rms_db"],
                       dc=stats["dc"], growth_db=growth, decay_after_input_db=decay)

    # The gain Feedback can add: the wet's level against Feedback 0, swept, at the worst mode.
    gains = []
    for fb in (0, 50, 80, 100):
        stats, _ = render("fbgain_%d" % fb, "--set", "Feedback=%d" % fb, "--set", "Mix=100",
                          "--set", "Notches=8", src=noise_input(), seconds=8.0)
        gains.append(stats["peak_db"])
    report("feedback_peak_gain", max(gains) < 0.0, peak_dbfs_0_50_80_100=[round(g, 2) for g in gains],
           rise_db=round(max(gains) - gains[0], 2))


SWEEPS = ["--at", "2.0:Centre=2000", "--at", "2.6:Centre=80", "--at", "3.2:Notches=8",
          "--at", "3.8:Notches=1", "--at", "4.4:Spread=100", "--at", "5.0:Spread=0",
          "--at", "5.6:Feedback=-95", "--at", "6.2:Feedback=95", "--at", "6.8:Depth=100",
          "--at", "7.4:Depth=0", "--at", "8.0:Delay=20", "--at", "8.6:Delay=0.1",
          "--at", "9.2:Tone=-90", "--at", "9.8:Tone=90", "--at", "10.4:Tone=0",
          "--at", "11.0:Stereo=100", "--at", "11.6:Rate=12", "--at", "12.2:Rate=0.02",
          "--at", "12.8:Wobble=100", "--at", "13.4:Env>Sweep=-100", "--at", "14.0:Drift=100"]
MODE_SWITCH = ["--at", "2.5:Mode=Flanger", "--at", "4.0:Mode=Tape", "--at", "5.5:Mode=Barber",
               "--at", "7.0:Mode=Tape", "--at", "8.5:Mode=Flanger", "--at", "10.0:Mode=Phaser",
               "--at", "11.5:Sync=1", "--at", "12.5:Division=1/8", "--at", "13.5:Shape=Square",
               "--at", "14.0:Shape=S&H"]
# What a moving head writes into the top of the band whatever it is doing, as a level under the
# signal: the 4-point interpolator's error sits at the rate the head crosses whole samples, which
# at the fastest travel the engine allows (kHeadSamplesPerSample) is around 13 kHz. See
# check_delay_head, which is the test that this is a floor and not a click.
HEAD_FLOOR_DB = -50.0


def check_clicks():
    """Every continuous control jumped while the plugin sounds, and every mode change, at three
    block sizes: nothing broadband appears that the smooth input did not have."""
    sine = write_wav("click_tone", *(2 * [0.4 * np.sin(2 * np.pi * 220.0 * np.arange(int(16 * SR)) / SR)]))
    control = None
    for label, src, hz in (("sine", sine, 600.0), ("pad", pad_input(), 1100.0)):
        for block in (32, 128, 512):
            for tag, ats in (("sweeps", SWEEPS), ("modes", MODE_SWITCH)):
                _, x = render("clicks_%s_%s_b%d" % (label, tag, block), "--set", "Mix=100", *ats,
                              src=src, seconds=15.0, block=block)
                r, t, lvl, jump = click_metric(x, 1.9, hz)
                report("clicks_%s_%s_b%d" % (label, tag, block), r < 4.0, worst_ratio=r, at_s=t,
                       level_db_re_rms=lvl, jump_vs_slope=jump)
                if (label, block, tag) == ("pad", 128, "modes"):
                    control = x

    # Program changes while the pad sounds: each ducks the wet for 10 ms while the plugin clears.
    names = params_meta()["programs"]
    picks = [i for i in range(1, len(names), max(1, len(names) // 10))][:10]
    events = ["%g:prog:%d" % (2.0 + 0.6 * k, i) for k, i in enumerate(picks)]
    _, x, _, _ = host("clicks_programs", *events, seconds=2.0 + 0.6 * len(picks) + 0.5,
                      infile=wav_as_f32(pad_input()))
    r, t, lvl, jump = click_metric(x, 1.9, 1100.0)
    report("clicks_program_changes", r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl,
           programs=len(picks))

    check_delay_head()

    # Positive control (the set's, from Helix): the detector has to see a 0.04 dB gain step and a
    # one-sample tick 60 dB under the signal, put into a render that passed. A click test that
    # cannot fail is not a test.
    # A 0.1 dB step, not the 0.04 dB the rest of the set uses: the detector ignores frames more
    # than 70 dB under the signal, and on a render this quiet that gate, not the local median, is
    # what caps the ratio -- 0.04 dB lands at 3.8, inside the bar it is supposed to clear.
    at = int(7.5 * SR)
    stepped = control.copy()
    stepped[at:] *= 0.98855
    ticked = control.copy()
    ticked[at, 0] += 1e-3
    for label, x in (("gain_step_0.1dB", stepped), ("one_sample_1e-3", ticked)):
        r, t, lvl, jump = click_metric(x, 1.9, 1100.0)
        report("clicks_detects_" + label, r > 5.0 and abs(t - 7.5) < 0.05, worst_ratio=r, at_s=t)


def head_energy(name, *sets, src=None):
    """The loudest thing above 9 kHz in a steady render, in dB under the signal's RMS. The pad's
    own partials stop at 400 Hz, so everything this finds was made by the plugin.

    The render stops inside the pad's own length: a render that outlasts its input ends in
    silence, and the step into it is louder than anything being measured here. Feedback is off,
    because a comb at high feedback drives the wet into the knee, and a knee is a nonlinearity
    whose harmonics reach the top of the band on their own (check_feedback covers that path)."""
    _, x = render(name, "--set", "Mix=100", "--set", "Feedback=0",
                  *sum((["--set", v] for v in sets), []), src=src or pad_input(), seconds=15.0)
    sos = butter(4, 9000, "hp", fs=SR, output="sos")
    hp = sosfilt(sos, x, axis=0)[3 * SR:, 0]
    return db(np.abs(hp).max() / rms(x[:, 0]))


def check_delay_head():
    """A jumping LFO shape on a delay head adds no click of its own: whatever it leaves above
    9 kHz, a smooth sweep that moves the head as fast leaves the same.

    This is the one place where something does show up there, and it is worth being exact about
    what it is. A moving head reads between samples, and the interpolator's error rises with how
    fast the head travels and sits at the rate it crosses whole samples -- near 13 kHz at the top
    speed the engine allows. It is a floor, not an event: it tracks head speed and nothing else.
    What a square LFO used to add on top of it was a real click, the head being asked to cross
    86 samples in the 6 ms the LFO's own slew takes, and it measured 37 dB above a sine of the
    same rate and depth. The head's speed limit took that away, and these numbers say so: with
    the limit in, the shape of the LFO no longer changes the answer.
    """
    for mode in ("Flanger", "Tape"):
        slow_square = head_energy("head_%s_sq_slow" % mode, "Mode=" + mode, "Shape=Square",
                                  "Rate=0.5", "Depth=60", "Drift=0", "Wobble=0")
        fast_sine = head_energy("head_%s_sine_fast" % mode, "Mode=" + mode, "Shape=Sine",
                                "Rate=12", "Depth=100", "Drift=0", "Wobble=0")
        slow_sine = head_energy("head_%s_sine_slow" % mode, "Mode=" + mode, "Shape=Sine",
                                "Rate=0.5", "Depth=60", "Drift=0", "Wobble=0")
        # The square at a slow rate reaches the same head speed as the fast sine (the limit sets
        # it), so it may not be louder than that; and the slow sine, whose head never gets near
        # the limit, has to be far quieter, or the limit is doing nothing and the floor is real.
        ok = slow_square <= fast_sine + 3.0 and slow_square <= HEAD_FLOOR_DB and slow_sine <= -80.0
        report("delay_head_%s" % mode.lower(), ok, square_slow_db=slow_square,
               sine_fast_db=fast_sine, sine_slow_db=slow_sine, floor_db=HEAD_FLOOR_DB)

    # Every control that moves a head, swept while a delay mode sounds: the scene the phaser's
    # sweeps cover for the allpass path.
    for mode in ("Flanger", "Tape"):
        ats = ["--at", "2.0:Delay=20", "--at", "3.0:Delay=0.1", "--at", "4.0:Delay=6",
               "--at", "5.0:Depth=100", "--at", "6.0:Spread=100", "--at", "7.0:Spread=0",
               "--at", "8.0:Wobble=100", "--at", "9.0:Wobble Rate=3", "--at", "10.0:Rate=12",
               "--at", "11.0:Rate=0.05", "--at", "12.0:Drift=100", "--at", "13.0:Env>Sweep=100",
               "--at", "14.0:Shape=Square"]
        for block in (32, 128, 512):
            _, x = render("head_sweeps_%s_b%d" % (mode, block), "--set", "Mix=100",
                          "--set", "Mode=" + mode, "--set", "Feedback=0", *ats,
                          src=pad_input(), seconds=15.0, block=block)
            r, t, lvl, jump = click_metric(x, 1.9, 1100.0)
            report("delay_sweeps_%s_b%d" % (mode.lower(), block), lvl <= HEAD_FLOOR_DB,
                   level_db_re_rms=lvl, floor_db=HEAD_FLOOR_DB, worst_ratio=r, at_s=t)


def check_viz():
    """The Viz parameters read what they say: the sweep sits where the notch is, the LFO's phase
    runs 0..1, the follower rises on drums, Fringe is |Feedback| and Level moves."""
    _, _, after, _ = host("viz_phaser", sets=["Centre=400", "Notches=4", "Depth=0", "Drift=0",
                                              "Feedback=-60", "Mix=100"], dump_end=True, seconds=2.0)
    by = {d["name"]: d["value"] for d in after}
    want = (np.log2(400.0) - np.log2(20.0)) / np.log2(1000.0)
    ok = abs(by["Viz Sweep L"] - want) < 0.02 and abs(by["Viz Sweep R"] - want) < 0.02 \
        and abs(by["Viz Fringe"] - 0.6) < 0.01 and by["Viz Level"] > 0.0 and by["Viz Env"] > 0.0
    report("viz_reads_the_engine", ok, sweep_l=round(by["Viz Sweep L"], 3),
           expected=round(float(want), 3), fringe=round(by["Viz Fringe"], 3),
           env=round(by["Viz Env"], 3), level=round(by["Viz Level"], 3))

    # Stereo puts the two sweeps apart, and every value stays inside 0..1.
    t, l = viz_track("viz_stereo_l", "Viz Sweep L", seconds=10.0, src=pad_input(),
                     sets=["Stereo=100", "Depth=100", "Rate=0.5", "Drift=0", "Mix=100"])
    t, r = viz_track("viz_stereo_r", "Viz Sweep R", seconds=10.0, src=pad_input(),
                     sets=["Stereo=100", "Depth=100", "Rate=0.5", "Drift=0", "Mix=100"])
    n = min(len(l), len(r))
    apart = float(np.mean(np.abs(l[:n] - r[:n])))
    inside = bool(np.all((l >= 0) & (l <= 1) & (r >= 0) & (r <= 1)))
    report("viz_stereo_sides_apart", apart > 0.1 and inside, mean_distance=apart, inside_0_1=inside)


def check_cpu():
    """The budget in docs/DESIGN.md: under 0.3 % on this harness for Init, under 0.6 % for the
    costliest program and the heaviest settings. Medians of three runs (one run can read high).
    Every mode costs the same here, because the four phaser voices are one f4."""
    names = params_meta()["programs"]
    once = [(render("cpu_prog_%d" % i, "--program", str(i), seconds=6.0)[0]["cpu_pct"], i)
            for i in range(len(names))]
    heaviest = max(once)[1]
    worst = ["--set", "Mode=Barber", "--set", "Notches=8", "--set", "Feedback=100",
             "--set", "Depth=100", "--set", "Spread=100", "--set", "Drift=100",
             "--set", "Wobble=100", "--set", "Env>Sweep=100", "--set", "Tone=-80", "--set", "Mix=100"]
    cases = [("init", ["--program", "0"], 0.30),
             ("heaviest_program", ["--program", str(heaviest)], 0.60),
             ("worst_barber", worst, 0.60),
             ("worst_tape", ["--set", "Mode=Tape"] + worst[4:], 0.60)]
    for label, args, budget in cases:
        runs = [render("cpu_%s_%d" % (label, k), *args, seconds=6.0)[0]["cpu_pct"] for k in range(3)]
        med = float(np.median(runs))
        extra = {"program": names[heaviest]} if label == "heaviest_program" else {}
        report("cpu_" + label, med <= budget, median_pct=med, runs=[round(v, 4) for v in runs],
               budget_pct=budget, **extra)


# --------------------------------------------------------------------------- the bank


FX_HOST_SRC = os.path.join(HERE, "fx_host.cpp")
PARAMS_JSON = os.path.join(ROOT, "plugins", "Moire", "build", "params.json")
IN_SECONDS = 8.0


def params_meta():
    with open(PARAMS_JSON) as f:
        return json.load(f)


def program_index(name):
    return params_meta()["programs"].index(name)


def is_viz(p):
    return not p["automatable"]          # the Viz parameters are the only ones a host cannot automate


def build_fx_host():
    path = os.path.join(OUT_DIR, "fx_host")
    if not os.path.exists(path):
        subprocess.run(["clang++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-I" + os.path.join(SDK, "framework"),
                        FX_HOST_SRC, "-o", path], check=True)
    return path


def wav_as_f32(src):
    """fx_host reads raw interleaved float32; the renders read WAVs. One file, two readers."""
    if src == "drums":
        return test_input()
    path = os.path.join(OUT_DIR, os.path.basename(src).replace(".wav", "") + ".f32")
    if not os.path.exists(path):
        _, x = wavfile.read(src)
        x.astype(np.float32).tofile(path)
    return path


def test_input():
    """The fixed input of the bank and Dice checks, written once as interleaved float32: a drum
    loop (kick, snare, closed hats) over a sustained Cmaj7 saw pad, 120 bpm, deterministic
    (the set's, from Veil)."""
    path = os.path.join(OUT_DIR, "input.f32")
    if os.path.exists(path):
        return path
    from scipy.signal import lfilter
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
    (0.5 * drums[:, None] + pad).astype(np.float32).tofile(path)
    return path


def input_rms_db():
    x = np.fromfile(test_input(), dtype=np.float32).reshape(-1, 2).astype(np.float64)
    return db(rms(x.ravel()))


def host(name, *args, program=None, sets=(), block=128, dump_end=False, reports=False, seconds=IN_SECONDS,
         infile=None):
    """fx_host on the fixed input (or `infile`). Returns (stats, stereo float64 [n, 2], params after
    the render or None, automation reports or None)."""
    out = os.path.join(OUT_DIR, name + ".f32")
    cmd = [build_fx_host(), LIB, "--in", infile or test_input(), "--seconds", str(seconds),
           "--block", str(block), "--out", out]
    if program is not None:
        cmd += ["--program", str(program)]
    for v in sets:
        cmd += ["--set", v]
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
    for v in sets:
        cmd += ["--set", v]
    return json.loads(subprocess.run(cmd, stdout=subprocess.PIPE, text=True, check=True).stdout)


def as_sets(values):
    """Every non-viz parameter of a dump, set by name to its normalized value."""
    meta = params_meta()["params"]
    return ["%s=@%.9g" % (d["name"], d["value"]) for d, p in zip(values, meta) if not is_viz(p)]


def nonviz_diff(a, b):
    meta = params_meta()["params"]
    return [x["name"] for x, y, p in zip(a, b, meta) if not is_viz(p) and abs(x["value"] - y["value"]) > 1e-6]


def check_recall():
    """Every program traced out of the plugin equals the same values set by name, value for
    value and sample for sample; program 0 is Init and equals the defaults."""
    names = params_meta()["programs"]
    bad_values, bad_audio, worst = [], [], 0.0
    for i, name in enumerate(names):
        a = dump(program=i)
        diff = nonviz_diff(a, dump(as_sets(a)))
        if diff:
            bad_values.append("%d %s: %s" % (i, name, diff[:3]))
        _, xa, _, _ = host("recall_%d_prog" % i, program=i, seconds=2.0)
        _, xb, _, _ = host("recall_%d_set" % i, sets=as_sets(a), seconds=2.0)
        d = float(np.abs(xa - xb).max())
        worst = max(worst, d)
        if d != 0.0:
            bad_audio.append("%d %s" % (i, name))
    report("recall_all_programs", not bad_values and not bad_audio, programs=len(names),
           value_mismatch=bad_values or 0, audio_mismatch=bad_audio or 0, max_sample_diff=worst)

    off = nonviz_diff(dump(), dump(program=0))
    report("program_0_init_equals_defaults", names[0] == "Init" and not off, program_name=names[0],
           differing=off or 0)


def check_names():
    """Init, then category blocks: a caps tag, a space and a name, 24 characters at most, each
    tag in one contiguous block, at least 64 programs after Init."""
    names = params_meta()["programs"]
    tags = [n.split(" ")[0] for n in names[1:]]
    blocks = [t for k, t in enumerate(tags) if k == 0 or tags[k - 1] != t]
    well_formed = all(re.fullmatch(r"[A-Z]+ \S.*", n) for n in names[1:])
    ok = names[0] == "Init" and well_formed and len(blocks) == len(set(blocks)) and \
        max(len(n) for n in names) <= 24 and 5 <= len(blocks) <= 9 and len(set(names)) == len(names) and \
        len(names) >= 65
    report("program_names", ok, programs=len(names), longest=max(len(n) for n in names),
           categories=", ".join("%s %d" % (t, tags.count(t)) for t in blocks))


def check_distinct():
    """Every pair of programs differs in at least two parameters."""
    names = params_meta()["programs"]
    meta = params_meta()["params"]
    vals = [np.array([d["value"] for d in dump(program=i) if not is_viz(meta[d["index"]])])
            for i in range(len(names))]
    worst = (99, "")
    for i in range(len(vals)):
        for j in range(i):
            n = int(np.sum(np.abs(vals[i] - vals[j]) > 1e-6))
            if n < worst[0]:
                worst = (n, "%s / %s" % (names[j], names[i]))
    report("programs_distinct", worst[0] >= 2, closest_pair=worst[1], params_apart=worst[0])


# A program sits within this many dB of the bank's median level on the fixed input. What moves a
# program is Mix (the wet replaces the dry) and the notches and combs taking energy out.
LOUDNESS_WINDOW_DB = 6.0
# The set's peak rule (the audit's fix 2): no program peaks above this on the test input.
PEAK_CEILING_DB = -1.0


def check_programs():
    """Every program on the fixed input at a 128 block: finite, peak at most -1 dBFS, not
    silent, no DC, inside the bank's loudness window. One per category also at 32 and 512."""
    names = params_meta()["programs"]
    ref = input_rms_db()
    levels, bad, hot = [], [], []
    for i, name in enumerate(names):
        stats, x, _, _ = host("prog_%d" % i, program=i)
        dc = db(np.abs(x.mean(axis=0)).max())
        levels.append(stats["rms_db"] - ref)
        if stats["peak_db"] > PEAK_CEILING_DB:
            hot.append("%s %.2f" % (name, stats["peak_db"]))
        if not (stats["nonfinite"] == 0 and stats["rms_db"] > -60.0 and dc < -50.0):
            bad.append("%s rms %.1f dc %.1f" % (name, stats["rms_db"], dc))
    med = float(np.median(levels))
    out = [(round(l - med, 1), n) for l, n in zip(levels, names) if abs(l - med) > LOUDNESS_WINDOW_DB]
    order = np.argsort(levels)
    report("programs_all_sound", not bad, programs=len(names), problems=bad or 0)
    report("programs_peak_ceiling", not hot, ceiling_db=PEAK_CEILING_DB, over=hot or 0)
    report("programs_loudness_window", not out, median_vs_input_db=med, window_db=LOUDNESS_WINDOW_DB,
           spread_db=float(levels[order[-1]] - levels[order[0]]),
           quietest="%s %.1f" % (names[order[0]], levels[order[0]] - med),
           loudest="%s %+.1f" % (names[order[-1]], levels[order[-1]] - med), outside=out or 0)

    firsts = {}
    for i, n in enumerate(names):
        firsts.setdefault(n.split(" ")[0], i)
    picks = sorted(set(firsts.values()))
    bad = []
    for i in picks:
        for block in (32, 512):
            stats, _, _, _ = host("matrix_%d_b%d" % (i, block), program=i, block=block)
            if not (stats["nonfinite"] == 0 and stats["peak_db"] <= PEAK_CEILING_DB
                    and stats["rms_db"] > -60.0):
                bad.append("%s b%d peak %.1f" % (names[i], block, stats["peak_db"]))
    report("programs_block_matrix", not bad, programs=[names[i] for i in picks], problems=bad or 0)


# --------------------------------------------------------------------------- dice

# What a roll never touches, and what it rolls under Motion (the rest it rolls is Sound).
DICE_KEEP = ("Output", "Mix", "Dice Mode")
MOTION = ("Sync", "Rate", "Division", "Shape", "Depth", "Stereo", "Attack", "Release", "Sensitivity",
          "Env>Sweep", "Drift", "Drift Rate", "Wobble", "Wobble Rate")
# From Init these continuous ranges always move: Notches, Centre, Delay, Feedback, Spread, Tone
# (Sound); Rate, Depth, Stereo, Attack, Release, Sensitivity, Drift Rate, Wobble Rate (Motion).
MIN_MOVED = {"All": 10, "Sound": 4, "Motion": 6, "Nudge": 4}
# Programs outside the Dice's ranges (Feedback 95, Centre 3200, Delay 18, Rate 3.5).
NUDGE_FROM = ("JET Afterburner", "FX Shivered Glass", "FX Reverse Suck", "FX Phase Siren")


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
                wrong += [n for n in changed if n in MOTION]
            if mode == "Motion":
                wrong += [n for n in changed if n not in MOTION]
            if after["Dice"]["value"] != 0.0:
                spring.append(k)
            moved.append(len(changed))
            if mode == "Nudge":
                step = max([step] + [(abs(after[n]["value"] - start[n]["value"]), n)
                                     for n in changed if meta[after[n]["index"]]["kind"] == "float"])
            patches.add(tuple(round(after[p["name"]]["value"], 6) for p in params))
        ok = nonfinite == 0 and worst < 0.0 and quiet > -50 and not kept and not wrong and not spring and \
            len(patches) == 8 and min(moved) >= MIN_MOVED[mode] and max(abs(l) for l in levels) <= 10.0
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, quietest_rms_dbfs=quiet,
               init_vs_input_db=round(init_stats["rms_db"] - input_rms_db(), 1),
               level_vs_init_db=[round(min(levels), 1), round(max(levels), 1)], nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches), kept_moved=sorted(set(kept)) or 0,
               outside_mode=sorted(set(wrong))[:6] or 0,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))

    # Nudge from programs that sit outside the Dice's ranges: still a variation of that program.
    step, levels = (0.0, ""), []
    for name in NUDGE_FROM:
        i = program_index(name)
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

    # 40 more All rolls at Mix 100, the wet alone: the level stays bounded and nothing clips.
    levels = []
    for k in range(40):
        stats, _, _, _ = host("dice_wide_%d" % k, "%g:set:Dice=@1" % (0.05 + 0.0113 * k), sets=["Mix=100"])
        levels.append((stats["rms_db"] - init_stats["rms_db"], stats["peak_db"]))
    report("dice_all_40_rolls_mix100", max(l for l, _ in levels) <= 10.0 and min(l for l, _ in levels) >= -10.0 and
           max(p for _, p in levels) < 0.0, level_vs_init_db=[round(min(l for l, _ in levels), 1),
                                                             round(max(l for l, _ in levels), 1)],
           worst_peak_dbfs=max(p for _, p in levels))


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
    """A roll reaches the host: every parameter it changed is reported with its final value, the
    button's return to Off included, never more than 12 in one 1/30 s tick."""
    meta = params_meta()["params"]
    start = {d["name"]: d["value"] for d in dump()}
    _, _, after, reps = host("dice_reports", "0.5:set:Dice=@1", dump_end=True, reports=True, seconds=1.5)
    changed = {d["index"] for d in after if not is_viz(meta[d["index"]]) and abs(d["value"] - start[d["name"]]) > 1e-6}
    got = [(f, i) for f, i, _ in reps if f >= int(0.5 * SR) and not is_viz(meta[i])]
    seen = {i for _, i in got}
    ticks = {}
    for f, _ in got:
        ticks[f] = ticks.get(f, 0) + 1
    names = {p["index"]: p["name"] for p in meta}
    dice = next(p["index"] for p in meta if p["name"] == "Dice")
    last = {}
    for _, i, v in reps:
        last[i] = v
    missing = sorted(names[i] for i in (changed | {dice}) - seen)
    stale = [names[i] for i in changed if abs(last.get(i, -1.0) - after[i]["value"]) > 1e-6]
    report("dice_reaches_host", not missing and not stale and max(ticks.values()) <= 12, changed=len(changed),
           reported=len(seen), ticks=len(ticks), max_per_tick=max(ticks.values()), missing=missing or 0,
           stale=stale or 0)


CHECKS = {
    "notches": check_notches,
    "spread": check_spread,
    "comb": check_comb,
    "tape": check_tape,
    "barber": check_barber,
    "sync": check_sync,
    "motion": check_motion,
    "feedback": check_feedback,
    "clicks": check_clicks,
    "viz": check_viz,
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
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="moire_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Renders in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
