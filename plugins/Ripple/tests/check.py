#!/usr/bin/env python3
"""Ripple sound checks: renders scenarios through tools/render/render and measures them.

Run from anywhere with the workspace venv:
    .venv/bin/python -I plugins/Ripple/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

  sync      A click's first 8 repeats, synced, land on the grid: 1/8 at 120 bpm and 1/4D at
            93 bpm, at blocks 32, 128 and 512, each within 1 ms, each quieter than the last.
  tilt      Each band's echo of a click against the formula 0.1 + T + |Spread| T f_b, with f_b
            = 1 - b/23 falling and b/23 rising.
  steps     Steps cuts the spectrum into stripes: every band of a stripe arrives together, at
            T + Spread T (S - 1 - j) / S, so at Spread 100 the stripes sit on 1/S of the grid.
  scatter   Scatter places each band where its seeded hash says; another seed moves them.
  climb     Climb on a sine and on a harmonic tone: every partial moved by 2^(st/12), in cents.
  feedback  Feedback 100 % with noise, every colour at its extreme: bounded, finite, no DC, not
            growing, and decaying once the input stops.
  freeze    Freeze holds the loop's level for 20 s, closes the input, lets go, and a press in
            silence waits for the first echo.
  dry       Mix 0 is the input sample for sample, whatever the wet is doing; a mono input stays
            mono at Width 0 and widens with Width.
  clicks    Every continuous control jumped while the plugin sounds, every Shape, Steps, Seed,
            Sync, Division and Freeze change, and program changes, at blocks 32, 128 and 512,
            measured with the set's click detector and its positive controls.
  viz       The band frames place each band's echo where its delay is and light up with the
            wet; Viz Freeze and Viz Level read the engine; at most 8 band reports per tick.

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
from scipy.signal import butter, sosfilt, sosfiltfilt

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
RENDER = os.path.join(ROOT, "tools", "render", "render")
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
LIB = os.path.join(ROOT, "plugins", "Ripple", "build", "native",
                   "ripple.dylib" if sys.platform == "darwin" else "ripple.so")
SR = 44100
BPM = 120.0

OUT_DIR = None

# Everything that moves or colours the repeats turned off, so a measurement sees the delays
# alone: no drift, no width, no damp, no smear, no climb, the wet's cuts open.
STILL = ["--set", "Drift=0", "--set", "Width=0", "--set", "Damping=0", "--set", "Smear=0",
         "--set", "Climb=0", "--set", "Low Cut=20", "--set", "High Cut=20000", "--set", "Mix=100"]
# The engine's band edges in bins of a 1024-point transform (ripple_dsp.h kBandEdge).
EDGES = [0, 3, 5, 7, 9, 11, 14, 17, 20, 24, 29, 35, 42, 51, 62, 75, 91, 110, 133, 161, 195, 236, 286,
         346, 512]
BANDS = 24
CLICK_AT = 1.0      # the click input's one sample: late enough that every glide from Init has settled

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


def tone_input(name, partials, seconds=8.0):
    """A steady tone of (hz, amplitude) partials, the same on both sides."""
    path = os.path.join(OUT_DIR, name + ".wav")
    if not os.path.exists(path):
        t = np.arange(int(seconds * SR)) / SR
        y = sum(a * np.sin(2 * np.pi * f * t) for f, a in partials)
        write_wav(name, y, y)
    return path


def click_input(seconds=12.0):
    """One sample of 0.9 at CLICK_AT, the same on both sides."""
    path = os.path.join(OUT_DIR, "click.wav")
    if not os.path.exists(path):
        y = np.zeros(int(seconds * SR))
        y[int(CLICK_AT * SR)] = 0.9
        write_wav("click", y, y)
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


def envelope_db(x, window_ms=20.0, hop_ms=1.0):
    """The signal's level over time in dB, as a sliding RMS: one value per hop."""
    w, hop = int(window_ms * SR / 1000), int(hop_ms * SR / 1000)
    c = np.concatenate([[0.0], np.cumsum(np.square(x))])
    n = (len(x) - w) // hop
    e = np.sqrt((c[w + hop * np.arange(n)] - c[hop * np.arange(n)]) / w)
    return 20.0 * np.log10(np.maximum(e, 1e-12))


def second_levels(x, start, end):
    """RMS of both channels in dB, one value per whole second from start to end."""
    return np.array([db(rms(x[int(t * SR):int((t + 1) * SR)].ravel())) for t in range(int(start), int(end))])


# --------------------------------------------------------------------------- the delays


def repeats(x, period, count):
    """Where the click's repeats land against CLICK_AT + n period, in ms, and their levels."""
    errs, levels = [], []
    for n in range(1, count + 1):
        c = CLICK_AT + n * period
        a, b = int((c - 0.02) * SR), int((c + 0.02) * SR)
        seg = np.abs(x[a:b, 0])
        i = int(np.argmax(seg))
        errs.append(((a + i) / SR - c) * 1000.0)
        levels.append(db(seg[i]))
    return errs, levels


def check_sync():
    """The base delay is a time-domain delay with the STFT's latency taken out of it, so a synced
    echo is on the grid to the sample however many times it has gone round."""
    cases = [(120.0, "1/8", 0.5, (32, 128, 512)), (93.0, "1/4D", 1.5, (128,))]
    for bpm, div, beats, blocks in cases:
        period = 60.0 / bpm * beats
        for block in blocks:
            _, x = render("sync_%s_%g_b%d" % (div.replace("/", "-"), bpm, block), *STILL,
                          "--set", "Sync=1", "--set", "Division=" + div, "--set", "Spread=0",
                          "--set", "Feedback=60", "--bpm", str(bpm),
                          src=click_input(), seconds=CLICK_AT + 8 * period + 0.3, block=block)
            errs, levels = repeats(x, period, 8)
            falling = all(levels[k + 1] < levels[k] for k in range(7))
            worst = max(abs(e) for e in errs)
            report("sync_%s_%gbpm_b%d" % (div, bpm, block), worst <= 1.0 and falling,
                   max_error_ms=worst, errors_ms=[round(e, 3) for e in errs],
                   per_repeat_db=round((levels[-1] - levels[0]) / 7.0, 2))


def band_arrivals(x, t_from=CLICK_AT + 0.1):
    """Each band's echo time: the band's middle half band-passed (4th order, zero phase) and
    its envelope's peak after t_from. Bands 1..23 (band 0 is below 130 Hz and too narrow)."""
    bh = SR / 1024.0
    out = {}
    for b in range(1, BANDS):
        lo, hi = EDGES[b] * bh, EDGES[b + 1] * bh
        fl, fh = lo + 0.25 * (hi - lo), min(hi - 0.25 * (hi - lo), 20000.0)
        sos = butter(4, [fl, fh], "bandpass", fs=SR, output="sos")
        env = np.abs(sosfiltfilt(sos, x[:, 0]))
        a = int(t_from * SR)
        out[b] = (a + int(np.argmax(env[a:]))) / SR
    return out


# Bands 1..7 are 2 or 3 bins wide (86 to 130 Hz): an echo that narrow is smeared over the
# 23 ms window by the uncertainty principle, and any band pass that can see it rings as long, so
# their reading is good to a few ms. From band 8 (4 bins, 860 Hz up) the reading is the echo's.
NARROW = (1, 2, 3, 4, 5, 6, 7)
WIDE_MS, NARROW_MS = 0.5, 5.0


def arrival_errors(got, want):
    errs = {b: (got[b] - want[b]) * 1000.0 for b in got}
    wide = max(abs(e) for b, e in errs.items() if b not in NARROW)
    narrow = max(abs(errs[b]) for b in NARROW)
    return errs, wide, narrow


def check_tilt():
    """Tilt: band b's echo at T (1 + |Spread| f_b), f_b = 1 - b/23 falling (the lows later), b/23
    rising."""
    period = 0.25
    for spread in (40, -40, 100):
        _, x = render("tilt_%+d" % spread, *STILL, "--set", "Sync=0", "--set", "Time=250",
                      "--set", "Spread=%d" % spread, "--set", "Feedback=0", "--set", "Shape=Tilt",
                      src=click_input(), seconds=CLICK_AT + 0.9)
        f = {b: (1.0 - b / 23.0) if spread > 0 else b / 23.0 for b in range(1, BANDS)}
        want = {b: CLICK_AT + period + abs(spread) / 100.0 * period * f[b] for b in f}
        errs, wide, narrow = arrival_errors(band_arrivals(x), want)
        report("tilt_%+d" % spread, wide <= WIDE_MS and narrow <= NARROW_MS, max_error_ms_bands_8_23=wide,
               max_error_ms_bands_1_7=narrow, chirp_ms=round((max(want.values()) - min(want.values())) * 1000, 1))


def check_steps():
    """Steps: stripe j of S (j = b S / 24, the lowest stripe 0) at T + Spread T (S-1-j)/S falling,
    T + Spread T j/S rising. Synced at 1/8 and Spread 100, the stripes sit on 1/S of the grid."""
    period = 0.25
    for steps, spread in ((4, 100), (3, -100), (8, 60)):
        _, x = render("steps_%d_%+d" % (steps, spread), *STILL, "--set", "Sync=1", "--set", "Division=1/8",
                      "--set", "Shape=Steps", "--set", "Steps=%d" % steps, "--set", "Spread=%d" % spread,
                      "--set", "Feedback=0", src=click_input(), seconds=CLICK_AT + 0.9)
        stripe = {b: b * steps // BANDS for b in range(1, BANDS)}
        f = {b: ((steps - 1 - j) if spread > 0 else j) / steps for b, j in stripe.items()}
        want = {b: CLICK_AT + period + abs(spread) / 100.0 * period * f[b] for b in f}
        got = band_arrivals(x)
        errs, wide, narrow = arrival_errors(got, want)
        # The order: each stripe's median arrival steps the right way, by the right amount.
        times = [np.median([got[b] for b in stripe if stripe[b] == j]) for j in range(steps)]
        d = np.diff(times) * 1000.0
        step_ms = abs(spread) / 100.0 * period / steps * 1000.0
        ordered = bool(np.all(d < 0) if spread > 0 else np.all(d > 0))
        report("steps_%d_%+d" % (steps, spread), wide <= WIDE_MS and narrow <= NARROW_MS and ordered,
               max_error_ms_bands_8_23=wide, max_error_ms_bands_1_7=narrow, stripe_step_ms=round(step_ms, 2),
               measured_steps_ms=[round(float(v), 2) for v in d], ordered=ordered)


def scatter_value(seed, band):
    """ripple_dsp.h scatterValue, in Python."""
    m = 0xFFFFFFFF
    h = (seed * 0x9E3779B1 + band * 0x85EBCA77 + 0x27D4EB2F) & m
    h ^= h >> 15
    h = (h * 0x2C1B3C6D) & m
    h ^= h >> 12
    h = (h * 0x297A2D39) & m
    h ^= h >> 15
    return (h >> 8) / 16777216.0


def check_scatter():
    """Scatter: band b at T (1 + Spread r(seed, b)), r the seeded hash; Seed moves them."""
    period = 0.25
    got = {}
    for seed in (1, 2):
        _, x = render("scatter_%d" % seed, *STILL, "--set", "Sync=0", "--set", "Time=250",
                      "--set", "Shape=Scatter", "--set", "Seed=%d" % seed, "--set", "Spread=100",
                      "--set", "Feedback=0", src=click_input(), seconds=CLICK_AT + 0.9)
        want = {b: CLICK_AT + period + period * scatter_value(seed, b) for b in range(1, BANDS)}
        got[seed] = band_arrivals(x)
        errs, wide, narrow = arrival_errors(got[seed], want)
        report("scatter_seed_%d" % seed, wide <= WIDE_MS and narrow <= NARROW_MS, max_error_ms_bands_8_23=wide,
               max_error_ms_bands_1_7=narrow)
    moved = sum(1 for b in range(1, BANDS) if abs(got[1][b] - got[2][b]) > 0.005)
    report("scatter_seed_moves_bands", moved >= 15, bands_moved_over_5ms=moved, of_bands=BANDS - 1)


# --------------------------------------------------------------------------- climb


def peak_hz(x, near, span):
    """The frequency of the strongest component within near +- span, from a Hann-windowed,
    8x zero-padded transform with a parabola through the log magnitudes."""
    n = len(x)
    spec = np.abs(np.fft.rfft(x * np.hanning(n), 8 * n))
    f = np.fft.rfftfreq(8 * n, 1.0 / SR)
    m = (f > near - span) & (f < near + span)
    i = int(np.argmax(np.where(m, spec, 0.0)))
    a, b, c = np.log(spec[i - 1:i + 2] + 1e-30)
    p = 0.5 * (a - c) / (a - 2 * b + c)
    return (i + p) * SR / (8 * n), spec, f


def cents(a, b):
    return 1200.0 * np.log2(a / b)


def check_climb():
    """Climb moves each repeat by 2^(st/12) and keeps the partials harmonic: measured on a sine
    and on an eight-partial tone, first repeat alone (Feedback 0), in cents."""
    sine = tone_input("sine440", [(440.0, 0.3)])
    worst, purity = 0.0, -240.0
    for st in (7.0, -5.0, 12.0, -12.0, 0.25):
        _, x = render("climb_sine_%+g" % st, *STILL, "--set", "Spread=0", "--set", "Feedback=0",
                      "--set", "Climb=%g" % st, src=sine, seconds=8.0)
        want = 440.0 * 2.0 ** (st / 12.0)
        got, spec, f = peak_hz(x[2 * SR:7 * SR, 0], want, 30.0)
        worst = max(worst, abs(cents(got, want)))
        other = np.where(np.abs(f - got) > 30.0, spec, 0.0).max()
        purity = max(purity, db(other / spec.max()))
    report("climb_sine_cents", worst <= 1.0 and purity <= -30.0, worst_cents=worst,
           strongest_other_db=purity, steps="+7 -5 +12 -12 +0.25")

    tone = tone_input("harm220", [(220.0 * k, 0.25 / k) for k in range(1, 9)])
    for st in (7.0, -5.0):
        _, x = render("climb_harm_%+g" % st, *STILL, "--set", "Spread=0", "--set", "Feedback=0",
                      "--set", "Climb=%g" % st, src=tone, seconds=8.0)
        r = 2.0 ** (st / 12.0)
        errs = [cents(peak_hz(x[2 * SR:7 * SR, 0], 220.0 * k * r, 220.0 * k * r * 0.02)[0], 220.0 * k * r)
                for k in range(1, 9)]
        report("climb_harmonic_%+g" % st, max(abs(e) for e in errs) <= 2.0,
               worst_cents=max(abs(e) for e in errs), cents_per_partial=[round(float(e), 3) for e in errs])


# --------------------------------------------------------------------------- feedback, freeze


def check_feedback():
    """Feedback 100 % (loop gain 0.95) with noise for 12 s, every colour at its extreme: bounded
    under 0 dBFS, finite, no DC, not growing; once the noise stops at 12 s it decays."""
    noise = noise_input(seconds=12.0)
    cases = [("plain", []), ("damp-100", ["Damping=-100"]), ("damp+100", ["Damping=100"]),
             ("smear100", ["Smear=100"]), ("climb+12", ["Climb=12"]), ("climb-12", ["Climb=-12"]),
             ("climb+0.25", ["Climb=0.25"]),
             ("scatter_30ms", ["Shape=Scatter", "Spread=100", "Sync=0", "Time=30"]),
             ("steps16_drift", ["Shape=Steps", "Steps=16", "Spread=-100", "Drift=100", "Drift Rate=5",
                                "Width=100"])]
    worst = -240.0
    for tag, sets in cases:
        stats, x = render("fb_" + tag, "--set", "Feedback=100", "--set", "Mix=100",
                          *sum((["--set", s] for s in sets), []), src=noise, seconds=20.0)
        e = envelope_db(x[SR:12 * SR, 0], 1000.0, 250.0)
        half = len(e) // 2
        growth = float(e[half:].max() - e[:half].max())
        decay = db(rms(x[17 * SR:])) - db(rms(x[11 * SR:12 * SR]))
        worst = max(worst, stats["peak_db"])
        ok = stats["nonfinite"] == 0 and stats["peak_db"] < 0.0 and abs(stats["dc"]) < 0.001 \
            and growth < 2.0 and decay < -3.0
        report("feedback_" + tag, ok, peak_db=stats["peak_db"], rms_db=stats["rms_db"], dc=stats["dc"],
               growth_db=growth, decay_after_input_db=decay)
    report("feedback_worst_peak", worst < 0.0, peak_dbfs=worst)


def check_freeze():
    """Freeze holds what goes round: the level over 20 s, the input closed, the release, and a
    press in silence that waits for the first echo."""
    for tag, sets in (("init", []), ("scatter_climb", ["Shape=Scatter", "Spread=90", "Drift=60",
                                                       "Smear=50", "Climb=7"]),
                      ("tilt_still", ["Drift=0", "Width=0"])):
        _, x = render("freeze_hold_" + tag, "--set", "Mix=100", *sum((["--set", s] for s in sets), []),
                      "--at", "3:Freeze=1", src="drums", seconds=25.0)
        lv = second_levels(x, 5, 25)
        report("freeze_holds_20s_" + tag, float(lv.max() - lv.min()) <= 2.0 and abs(lv[-1] - lv[0]) <= 1.5,
               range_db=float(lv.max() - lv.min()), end_minus_start_db=float(lv[-1] - lv[0]),
               level_db=round(float(np.median(lv)), 1))

    # Closed: the same loop with the input stopped at 3.2 s is the same sound from 4.5 s on.
    _, a = render("freeze_open", "--set", "Mix=100", "--at", "3:Freeze=1", src="drums", seconds=10.0)
    _, b = render("freeze_cut", "--set", "Mix=100", "--at", "3:Freeze=1", "--in-len", "3.2",
                  src="drums", seconds=10.0)
    diff = db(rms((a - b)[int(4.5 * SR):].ravel())) - db(rms(a[int(4.5 * SR):].ravel()))
    report("freeze_closes_input", diff <= -80.0, input_leak_db=diff)

    # Released at 20 s: Feedback is Init's 45 % again and the loop dies away.
    _, x = render("freeze_release", "--set", "Mix=100", "--at", "3:Freeze=1", "--at", "20:Freeze=0",
                  "--in-len", "3.2", src="drums", seconds=25.0)
    held, after = db(rms(x[18 * SR:20 * SR].ravel())), db(rms(x[23 * SR:25 * SR].ravel()))
    report("freeze_releases", after - held <= -30.0, held_db=held, three_s_later_db=after)

    # A press in silence: Freeze on from the start, a 220 Hz burst from 1 to 2 s; the first echo
    # is caught and held. Drift 0: a lone partial straddles two bands, and with Drift on their
    # delays wander apart and back, so its level breathes by a few dB, which is Drift's doing.
    t = np.arange(16 * SR) / SR
    y = np.where((t >= 1.0) & (t < 2.0), 0.2 * np.sin(2 * np.pi * 220 * t) * np.sin(np.pi * (t - 1.0)), 0.0)
    src = write_wav("burst", y, y)
    _, x = render("freeze_waits", "--set", "Mix=100", "--set", "Freeze=1", "--set", "Drift=0", src=src,
                  seconds=16.0)
    lv = second_levels(x, 4, 16)
    report("freeze_waits_for_echo", float(lv.min()) > -40.0 and float(lv.max() - lv.min()) <= 2.0,
           level_db=round(float(np.median(lv)), 1), range_db=float(lv.max() - lv.min()))


def check_dry():
    """Mix 0 is the input sample for sample (no latency: the STFT's sits inside Time), whatever
    goes round; Width 0 keeps a mono input mono, Smear, Drift and Climb included."""
    noise = noise_input()
    _, inp = wavfile.read(noise)
    for tag, sets in (("init", []), ("busy", ["Feedback=100", "Climb=12", "Smear=100", "Drift=100",
                                              "Shape=Scatter", "Output=0"])):
        worst = 0.0
        for block in (32, 128, 512):
            _, x = render("dry_%s_b%d" % (tag, block), "--set", "Mix=0", *sum((["--set", s] for s in sets), []),
                          "--at", "2:Freeze=1", src=noise, seconds=8.0, block=block)
            worst = max(worst, float(np.abs(x - inp[:len(x)]).max()))
        report("dry_mix0_bit_exact_" + tag, worst == 0.0, max_sample_diff=worst, blocks="32 128 512")

    mono = []
    for width in (0, 100):
        _, x = render("mono_w%d" % width, "--set", "Mix=100", "--set", "Width=%d" % width,
                      "--set", "Smear=60", "--set", "Drift=60", "--set", "Climb=7", "--set", "Shape=Scatter",
                      src="drums", seconds=8.0)
        seg = x[2 * SR:]
        mono.append((float(np.abs(seg[:, 0] - seg[:, 1]).max()), float(np.corrcoef(seg[:, 0], seg[:, 1])[0, 1])))
    report("mono_width0_mono_width100_wide", mono[0][0] == 0.0 and mono[1][1] < 0.9,
           width0_max_side=mono[0][0], width100_lr_correlation=mono[1][1])


# --------------------------------------------------------------------------- clicks

SWEEPS = ["--set", "Sync=0", "--set", "Feedback=60",
          "--at", "2.0:Time=400", "--at", "2.6:Time=180", "--at", "3.2:Time=190",
          "--at", "3.8:Spread=-80", "--at", "4.4:Spread=90", "--at", "5.0:Feedback=95",
          "--at", "5.6:Feedback=10", "--at", "6.2:Damping=-100", "--at", "6.8:Damping=100",
          "--at", "7.4:Climb=7", "--at", "8.0:Climb=-12", "--at", "8.6:Climb=0",
          "--at", "9.2:Smear=100", "--at", "9.8:Smear=0", "--at", "10.4:Drift=100",
          "--at", "11.0:Drift Rate=5", "--at", "11.6:Width=100", "--at", "12.2:Low Cut=800",
          "--at", "12.8:High Cut=600", "--at", "13.4:Low Cut=20", "--at", "13.8:High Cut=20000",
          "--at", "14.2:Output=-12", "--at", "14.6:Mix=40"]
MODES = ["--set", "Sync=0", "--set", "Feedback=60",
         "--at", "2.0:Shape=Scatter", "--at", "3.0:Seed=50", "--at", "4.0:Shape=Steps",
         "--at", "5.0:Steps=12", "--at", "6.0:Steps=2", "--at", "7.0:Shape=Tilt",
         "--at", "8.0:Sync=1", "--at", "9.0:Division=1/4", "--at", "10.0:Division=1/16",
         "--at", "11.0:Freeze=1", "--at", "12.5:Freeze=0", "--at", "13.5:Sync=0",
         "--at", "14.0:Time=1500"]


def check_clicks():
    """Every continuous control jumped while the plugin sounds, and every switch, at three block
    sizes: nothing broadband appears that the smooth input did not have."""
    sine = write_wav("click_tone", *(2 * [0.4 * np.sin(2 * np.pi * 220.0 * np.arange(int(16 * SR)) / SR)]))
    control = None
    for label, src, hz in (("sine", sine, 600.0), ("pad", pad_input(), 1100.0)):
        for block in (32, 128, 512):
            for tag, ats in (("sweeps", SWEEPS), ("switches", MODES)):
                _, x = render("clicks_%s_%s_b%d" % (label, tag, block), "--set", "Mix=100", *ats,
                              src=src, seconds=15.0, block=block)
                r, t, lvl, jump = click_metric(x, 1.9, hz)
                report("clicks_%s_%s_b%d" % (label, tag, block), r < 4.0, worst_ratio=r, at_s=t,
                       level_db_re_rms=lvl, jump_vs_slope=jump)
                if (label, block, tag) == ("pad", 128, "switches"):
                    control = x

    # Program changes while the pad sounds: each ducks the wet for 10 ms while the plugin clears.
    names = params_meta()["programs"]
    picks = [i for i in range(1, len(names), max(1, len(names) // 10))][:10] or [0]
    events = ["%g:prog:%d" % (2.0 + 0.6 * k, i) for k, i in enumerate(picks)]
    _, x, _, _ = host("clicks_programs", *events, seconds=2.0 + 0.6 * len(picks) + 0.5,
                      infile=wav_as_f32(pad_input()))
    r, t, lvl, jump = click_metric(x, 1.9, 1100.0)
    report("clicks_program_changes", r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl,
           programs=len(picks))

    # Positive control (the set's, from Helix): the detector has to see a 0.1 dB gain step and a
    # one-sample tick 60 dB under the signal, put into a render that passed. A click test that
    # cannot fail is not a test.
    at = int(7.5 * SR)
    stepped = control.copy()
    stepped[at:] *= 0.98855
    ticked = control.copy()
    ticked[at, 0] += 1e-3
    for label, x in (("gain_step_0.1dB", stepped), ("one_sample_1e-3", ticked)):
        r, t, lvl, jump = click_metric(x, 1.9, 1100.0)
        report("clicks_detects_" + label, r > 5.0 and abs(t - 7.5) < 0.05, worst_ratio=r, at_s=t)


# --------------------------------------------------------------------------- the screen


def band_frame(v):
    """A Viz Echo value as (place 0..15, brightness 0..3)."""
    f = int(round(v * 63.0))
    return f // 4, f % 4


def check_viz():
    """The screen reads the engine: each band's place is its delay over the base delay (16
    places), its brightness rises with the wet; Viz Freeze is the freeze; Viz Level moves."""
    meta = params_meta()["params"]
    vb = [next(p["index"] for p in meta if p["name"] == "Viz Echo %d" % (b + 1)) for b in range(BANDS)]
    _, _, after, reps = host("viz_tilt", sets=["Shape=Tilt", "Spread=100", "Drift=0", "Width=0", "Mix=100"],
                             dump_end=True, reports=True, seconds=3.0)
    by = {d["index"]: d["value"] for d in after}
    places = [band_frame(by[vb[b]])[0] for b in range(BANDS)]
    want = [int(round(15 * (1.0 - b / 23.0))) for b in range(BANDS)]
    lit = sum(1 for b in range(BANDS) if band_frame(by[vb[b]])[1] > 0)
    report("viz_places_follow_tilt", max(abs(p - w) for p, w in zip(places, want)) <= 1 and lit >= 12,
           places=places, lit_bands=lit)

    ticks = {}
    for f, i, _ in reps:
        if i in vb:
            ticks[f] = ticks.get(f, 0) + 1
    inside = all(0.0 <= v <= 1.0 for _, i, v in reps if i in vb)
    report("viz_band_reports_per_tick", max(ticks.values()) <= 8 and inside, max_per_tick=max(ticks.values()),
           ticks=len(ticks), inside_0_1=inside)

    _, _, after, _ = host("viz_freeze", "1.0:set:Freeze=@1", sets=["Mix=100"], dump_end=True, seconds=3.0)
    by = {d["name"]: d["value"] for d in after}
    report("viz_freeze_and_level", by["Viz Freeze"] > 0.99 and by["Viz Level"] > 0.0,
           viz_freeze=round(by["Viz Freeze"], 3), viz_level=round(by["Viz Level"], 3))


def check_cpu():
    """The budget in docs/DESIGN.md: under 0.3 % on this harness for Init, under 0.6 % for the
    costliest program and the heaviest settings. Medians of three runs (one run can read high)."""
    names = params_meta()["programs"]
    once = [(render("cpu_prog_%d" % i, "--program", str(i), seconds=6.0)[0]["cpu_pct"], i)
            for i in range(len(names))]
    heaviest = max(once)[1]
    worst = ["--set", "Climb=12", "--set", "Smear=100", "--set", "Feedback=100", "--set", "Drift=100",
             "--set", "Drift Rate=5", "--set", "Width=100", "--set", "Damping=50", "--set", "Low Cut=200",
             "--set", "High Cut=5000", "--set", "Spread=100", "--set", "Shape=Scatter", "--set", "Mix=100"]
    # A pattern crossfade reads every band twice; a Seed change every 60 ms keeps one running.
    reseed = sum((["--at", "%.2f:Seed=%d" % (0.3 + 0.06 * k, 1 + k % 99)] for k in range(90)), [])
    cases = [("init", ["--program", "0"], 0.30),
             ("heaviest_program", ["--program", str(heaviest)], 0.60),
             ("worst_settings", worst, 0.60),
             ("worst_crossfading", worst + reseed, 0.60)]
    for label, args, budget in cases:
        runs = [render("cpu_%s_%d" % (label, k), *args, seconds=6.0)[0]["cpu_pct"] for k in range(3)]
        med = float(np.median(runs))
        extra = {"program": names[heaviest]} if label == "heaviest_program" else {}
        report("cpu_" + label, med <= budget, median_pct=med, runs=[round(v, 4) for v in runs],
               budget_pct=budget, **extra)


# --------------------------------------------------------------------------- the bank


FX_HOST_SRC = os.path.join(HERE, "fx_host.cpp")
PARAMS_JSON = os.path.join(ROOT, "plugins", "Ripple", "build", "params.json")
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
        max(len(n) for n in names) <= 24 and 5 <= len(blocks) <= 10 and len(set(names)) == len(names) and \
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
# program is Mix (the wet replaces the dry) and Damping, the cuts and Climb taking energy out.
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
DICE_KEEP = ("Output", "Mix", "Dice Mode", "Freeze", "Low Cut", "High Cut")
MOTION = ("Sync", "Time", "Division", "Drift", "Drift Rate", "Width")
# From Init these continuous ranges always move: Spread, Feedback, Damping, Seed (Sound); Time,
# Drift Rate, Width (Motion; Drift rests at Init's 0 a fifth of the time).
MIN_MOVED = {"All": 6, "Sound": 3, "Motion": 3, "Nudge": 4}
# Programs outside the Dice's ranges (Feedback 80 and Time 30 ms, Feedback 75, Smear 80,
# Damping -100).
NUDGE_FROM = ("FX Laser Comb", "CLIMB Sagging Loop", "SMEAR Fog Bank", "FX Thin Air")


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
    if NUDGE_FROM:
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
        for target in (1 if len(names) > 1 else 0, len(names) - 1, 0):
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
    "sync": check_sync,
    "tilt": check_tilt,
    "steps": check_steps,
    "scatter": check_scatter,
    "climb": check_climb,
    "feedback": check_feedback,
    "freeze": check_freeze,
    "dry": check_dry,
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
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="ripple_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Renders in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
