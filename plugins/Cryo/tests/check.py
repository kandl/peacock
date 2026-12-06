#!/usr/bin/env python3
"""Cryo sound checks: renders scenarios through tools/render/render and measures them; the
program bank, Init and the Dice play a fixed input through tests/fx_host.cpp.

Run from anywhere with the workspace venv:
    .venv/bin/python -I plugins/Cryo/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

  init      program 0 is Init and equals the defaults; Init's wet signal is clearly there;
            a program change keeps the Dice Mode
  recall    every program loads all its values whatever was loaded before, the same values set
            by name land the same, and both render the same samples
  programs  every program on the fixed input: finite, under 0 dBFS, no DC, the wet signal not
            silent, the output level within LOUDNESS_DB of the bank median, and with a Freeze
            toggle; Init and a handful at blocks 32/128/512; FREEZE programs hold when frozen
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
from scipy.io import wavfile
from scipy.ndimage import median_filter
from scipy.signal import butter, hilbert, sosfilt

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Cryo", "build", "native", "cryo.dylib" if sys.platform == "darwin" else "cryo.so")
SR = 44100

OUT_DIR = None


# The defaults before Init (Character Tape, Ping Pong On): the render() checks below were
# written against them and keep measuring the same thing. Later --set arguments win.
LEGACY = ["--set", "Character=Tape", "--set", "Ping Pong=1"]


def render(name, *args, seconds=8.0, block=128):
    """Render with the harness from the old defaults; returns (stats dict, stereo float array [n, 2])."""
    path = os.path.join(OUT_DIR, name + ".wav")
    cmd = [RENDER, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path] + LEGACY + list(args)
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


# Common settings for measurements: everything that colours or spreads the echo turned off.
CLEAN = ["--set", "Character=Clean", "--set", "Ping Pong=0", "--set", "Diffuse=0", "--set", "Tone=0"]

results = []


def report(name, ok, **numbers):
    results.append((name, ok, numbers))

    def f(v):
        if isinstance(v, float):
            return "%.4g" % v
        if isinstance(v, (list, tuple)):
            return "[" + " ".join(f(u) for u in v) + "]"
        return str(v)
    print("%-32s %s  %s" % (name, "PASS" if ok else "FAIL", ", ".join("%s=%s" % (k, f(v)) for k, v in numbers.items())),
          flush=True)


def click_metric(x, t_from, max_hz):
    """Click detector for smooth test signals, scanning everything from t_from on.

    A click is a step: broadband energy that smooth material does not have. The output is high
    passed at 9 kHz and cut into 1 ms frames; each frame's peak is compared with the median of the
    frames within +-40 ms. Frames quieter than -70 dB below the signal RMS are ignored (numerical
    floor). Returns (worst local ratio, its time, its level in dB re signal RMS, jump ratio), where
    jump ratio is the largest sample-to-sample step divided by the steepest slope a sine at max_hz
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


_PAD = None


def pad_input():
    """A smooth chord: four sines (G3 B3 D4 G4), 0.07 each, slowly swelling, 12 s.

    The harness's own chord is built from saw-like partials whose edges are themselves broadband
    steps every cycle, which the click detector cannot tell from a click. This pad has nothing
    above 400 Hz, so anything the 9 kHz high pass finds is made by the plugin.
    """
    global _PAD
    if _PAD is None:
        _PAD = os.path.join(OUT_DIR, "pad.wav")
        t = np.arange(int(12 * SR)) / SR
        swell = 0.85 + 0.15 * np.sin(2 * np.pi * 0.3 * t)
        y = sum(0.07 * np.sin(2 * np.pi * f * t + k) for k, f in enumerate((196.0, 246.94, 293.66, 392.0)))
        y = (y * swell).astype(np.float32)
        wavfile.write(_PAD, SR, np.stack([y, np.roll(y, 37)], axis=1))
    return _PAD


def check_delay_accuracy():
    # Click at 0.1 s; echoes every 1/8D = 0.375 s at 120 bpm.
    for char in ("Clean", "Tape"):
        args = CLEAN + ["--set", "Character=" + char, "--set", "Mix=100", "--set", "Feedback=50",
                        "--in", "click", "--bpm", "120"]
        _, x = render("accuracy_" + char, *args, seconds=2.0)
        y = x[:, 0]
        errs = []
        for k in (1, 2, 3):
            expect = 0.1 * SR + k * 0.375 * SR
            a, b = int(expect - 600), int(expect + 600)
            seg = np.abs(y[a:b])
            i = int(np.argmax(seg))
            # parabolic peak interpolation on the envelope
            if 0 < i < len(seg) - 1:
                ym, y0, yp = seg[i - 1], seg[i], seg[i + 1]
                den = ym - 2 * y0 + yp
                frac = 0.5 * (ym - yp) / den if den != 0 else 0.0
            else:
                frac = 0.0
            errs.append((a + i + frac) - expect)
        worst = max(abs(e) for e in errs)
        limit = 2.0 if char == "Clean" else 45.0   # Tape: wow moves the head by up to 0.82 ms (36 samples)
        report("delay_1/8D_120bpm_" + char, worst <= limit,
               err_samples=[round(e, 2) for e in errs], worst_ms=worst / SR * 1000.0)


def check_frozen_level():
    # Drums for 2 s, freeze at 2.0 s, input silent from 2.0 s, watch 20 s of loop.
    for prog_args, label in ((["--set", "Mix=100"], "Dotted"), (["--set", "Mix=100", "--set", "Speed=Rev 1x"], "Rev1x"),
                             (["--set", "Mix=100", "--set", "Slice=1/4"], "Slice1-4")):
        _, x = render("frozen_level_" + label, "--in", "drums", "--in-len", "2.0", "--at", "2.0:Freeze=1",
                      *prog_args, seconds=24.0)
        period = int(round(0.375 * SR)) * 4   # whole loops per window
        start = int(3.0 * SR)
        levels = []
        while start + period <= int(23.0 * SR):
            levels.append(db(rms(x[start:start + period])))
            start += period
        spread = max(levels) - min(levels)
        report("frozen_20s_level_" + label, spread <= 1.0, spread_db=spread, level_db=float(np.mean(levels)),
               windows=len(levels))


def check_clicks():
    # Freeze in, slice changes, speed changes, freeze out. The scan runs to the end of the render so
    # the seam where writing paused is checked when it reaches the read head one period later.
    ats = ["--at", "2.0:Freeze=1", "--at", "3.0:Slice=1/4", "--at", "3.7:Slice=1/16", "--at", "4.4:Slice=1/2",
           "--at", "5.1:Speed=Rev 1x", "--at", "5.8:Speed=2x", "--at", "6.5:Speed=1/2x", "--at", "7.2:Freeze=0",
           "--at", "7.9:Freeze=1", "--at", "8.3:Division=1/4", "--at", "9.5:Freeze=0"]
    for inp, hz in (("sine:220", 440.0), ("pad", 800.0)):
        for char in ("Clean", "Tape"):
            _, x = render("clicks_freeze_%s_%s" % (inp.replace(":", ""), char), "--in", src(inp), "--set", "Mix=100",
                          "--set", "Character=" + char, *ats, seconds=11.0)
            r, t, lvl, jump = click_metric(x, 1.9, hz)
            report("clicks_freeze_%s_%s" % (inp, char), r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl,
                   jump_vs_slope=jump)

    # Reverse and Pitch toggles, Character changes, Ping Pong toggle on the live delay.
    ats = ["--at", "2.0:Reverse=1", "--at", "3.0:Reverse=0", "--at", "4.0:Pitch=12", "--at", "5.0:Pitch=-7",
           "--at", "6.0:Pitch=0", "--at", "7.0:Character=Lo-Fi", "--at", "7.5:Character=Clean", "--at",
           "8.0:Ping Pong=0", "--at", "8.5:Diffuse=80"]
    for inp, hz in (("sine:220", 440.0), ("pad", 800.0)):
        _, x = render("clicks_live_" + inp.replace(":", ""), "--in", src(inp), "--set", "Mix=100", *ats, seconds=10.0)
        r, t, lvl, jump = click_metric(x, 1.9, hz)
        report("clicks_rev_pitch_char_" + inp, r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl,
               jump_vs_slope=jump)

    # Delay time: a small step glides (tempo-like, Doppler bend), big steps crossfade to the new time.
    ats = ["--at", "2.0:Time=400", "--at", "3.0:Time=150", "--at", "4.0:Sync=1", "--at", "5.0:Division=1/16"]
    for inp, hz in (("sine:220", 880.0), ("pad", 800.0)):
        _, x = render("clicks_time_" + inp.replace(":", ""), "--in", src(inp), "--set", "Mix=100", "--set", "Sync=0",
                      "--set", "Time=375", *ats, seconds=6.5)
        r, t, lvl, jump = click_metric(x, 1.9, hz)
        report("clicks_time_glide_" + inp, r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl, jump_vs_slope=jump)


def repeat_pitch(y, k, target):
    a, b = int((0.5 * k + 0.08) * SR), int((0.5 * k + 0.26) * SR)
    seg = y[a:b] * np.hanning(b - a)
    spec = np.abs(np.fft.rfft(seg, 1 << 16)) ** 2
    f = np.fft.rfftfreq(1 << 16, 1.0 / SR)
    band = (f > target / 2 ** (1 / 6)) & (f < target * 2 ** (1 / 6))
    wide = (f > target / 2 ** 0.5) & (f < target * 2 ** 0.5)
    centroid = float(2 ** (np.sum(spec[wide] * np.log2(f[wide])) / np.sum(spec[wide])))
    return centroid, float(spec[band].sum() / spec.sum())


def check_pitch_octave():
    # Burst, Pitch +-12, echoes every 1/4 = 0.5 s. Repeat 1 is the played pitch (the input is written
    # unshifted), repeat 2 is one octave away, repeat 3 two octaves.
    for label, semis, f0 in (("+12", 12, 440.0), ("-12", -12, 880.0)):
        args = CLEAN + ["--set", "Mix=100", "--set", "Feedback=70", "--set", "Pitch=%d" % semis,
                        "--set", "Division=1/4", "--in", "sine:%g" % f0, "--in-len", "0.3"]
        _, x = render("pitch_" + label, *args, seconds=2.2)
        targets = [f0, f0 * 2 ** (semis / 12), f0 * 2 ** (2 * semis / 12)]
        found, fractions = zip(*(repeat_pitch(x[:, 0], k + 1, t) for k, t in enumerate(targets)))
        cents = [1200 * np.log2(fc / t) for fc, t in zip(found, targets)]
        # Pass on energy: > 90 % of each repeat inside the 1/3 octave around its target. The centroid
        # is informational: the shifter's 40 ms window adds sidebands at multiples of 25 Hz, which
        # pull a centroid around 200 Hz by tens of cents without moving the pitch.
        ok = min(fractions) > 0.9
        report("pitch_%s_cascade" % label, ok, centroid_hz=[round(v, 1) for v in found],
               centroid_err_cents=[round(c, 1) for c in cents], energy_in_third_octave=[round(v, 3) for v in fractions])


def check_feedback_bounded():
    for label, extra in (("Clean", ["--set", "Character=Clean"]), ("Tape", []), ("Lo-Fi", ["--set", "Character=Lo-Fi"]),
                         ("Pitch+12_Diff", ["--set", "Pitch=12", "--set", "Diffuse=100"]),
                         ("Pitch-12_Diff", ["--set", "Pitch=-12", "--set", "Diffuse=100"])):
        # Continuous drums into 100 % feedback for 60 s: the worst build-up.
        stats, x = render("fb100_" + label, "--in", "drums", "--set", "Feedback=100", "--set", "Mix=100", *extra,
                          seconds=60.0)
        late = db(rms(x[-10 * SR:]))
        ok = stats["nonfinite"] == 0 and stats["peak_db"] < 0.0
        report("fb100_60s_drums_" + label, ok, peak_db=stats["peak_db"], last10s_rms_db=late)
    # Sustain: drums for 1.5 s then silence; Clean at 100 % should hold its level.
    _, x = render("fb100_sustain", "--in", "drums", "--in-len", "1.5", "--set", "Feedback=100", "--set", "Mix=100",
                  "--set", "Character=Clean", "--set", "Ping Pong=0", seconds=60.0)
    a = db(rms(x[2 * SR:12 * SR]))
    b = db(rms(x[50 * SR:60 * SR]))
    report("fb100_sustain_clean", abs(b - a) < 3.0 and b > -40, rms_2_12s_db=a, rms_50_60s_db=b)


def check_ping_pong():
    # Mono drums, wet only: left and right should carry alternating repeats (low correlation).
    _, x = render("pingpong", "--in", "drums", "--in-len", "0.3", "--set", "Mix=100", "--set", "Character=Clean",
                  seconds=3.0)
    seg = x[int(0.3 * SR):]
    c = float(np.corrcoef(seg[:, 0], seg[:, 1])[0, 1])
    bal = db(rms(seg[:, 0])) - db(rms(seg[:, 1]))
    report("pingpong_mono_width", abs(c) < 0.3, lr_correlation=c, lr_balance_db=bal)


def check_tape_character():
    # First repeat of a 1 kHz sine through Tape: wow (pitch deviation) and harmonic content at -6 dBFS.
    _, x = render("tape_wow", "--in", "sine:1000", "--set", "Mix=100", "--set", "Feedback=0", "--set", "Ping Pong=0",
                  seconds=6.0)
    y = x[int(1.0 * SR):, 0]
    ph = np.unwrap(np.angle(hilbert(y)))
    inst = np.diff(ph) * SR / (2 * np.pi)
    k = int(0.02 * SR)
    inst = np.convolve(inst, np.ones(k) / k, mode="valid")[int(0.2 * SR):-int(0.2 * SR)]   # drop Hilbert edges
    cents = 1200 * np.log2(inst / 1000.0)
    dev = float(np.max(np.abs(cents)))
    report("tape_wow_first_repeat", 1.0 < dev < 10.0, peak_dev_cents=dev, rms_dev_cents=float(np.std(cents)))

    for label, char in (("Tape", "Tape"), ("Clean", "Clean"), ("Lo-Fi", "Lo-Fi")):
        # 0.5 amplitude sine (-6 dBFS); measure the first repeat's harmonics.
        path = os.path.join(OUT_DIR, "sine500_half.wav")
        t = np.arange(int(3 * SR)) / SR
        s = (0.5 * np.sin(2 * np.pi * 500 * t)).astype(np.float32)
        wavfile.write(path, SR, np.stack([s, s], axis=1))
        _, x = render("thd_" + label, "--in", path, "--set", "Mix=100", "--set", "Feedback=0", "--set", "Ping Pong=0",
                      "--set", "Character=" + char, seconds=3.0)
        y = x[int(1.0 * SR):int(2.5 * SR), 0] * np.blackman(int(1.5 * SR))
        spec = np.abs(np.fft.rfft(y)) ** 2
        f = np.fft.rfftfreq(len(y), 1.0 / SR)
        def band(fc):
            m = (f > fc - 20) & (f < fc + 20)
            return spec[m].sum()
        fund = band(500)
        harm = sum(band(500 * h) for h in range(2, 9))
        thd = 10 * np.log10(harm / fund + 1e-20)
        level = 10 * np.log10(fund / band(500) + 1e-20)
        out_db = db(rms(x[int(1.0 * SR):int(2.5 * SR), 0]) * np.sqrt(2))
        report("character_%s_-6dBFS" % label, True, thd_db=float(thd), repeat_peak_db=out_db,
               h2_db=float(10 * np.log10(band(1000) / fund + 1e-20)), h3_db=float(10 * np.log10(band(1500) / fund + 1e-20)))

    # Lo-Fi band limit (contract: 300 Hz..4 kHz). White noise in, first repeat out: the output
    # spectrum is the response. Pass: the -3 dB edges within half an octave of 300 Hz and 4 kHz,
    # and one octave outside each edge at least 9 dB down.
    _, x = render("lofi_band", "--in", "noise", "--set", "Mix=100", "--set", "Feedback=0", "--set", "Character=Lo-Fi",
                  "--set", "Ping Pong=0", seconds=6.0)
    y = x[SR:, 0]
    nfft = 8192
    segs = [y[i:i + nfft] * np.hanning(nfft) for i in range(0, len(y) - nfft, nfft // 2)]
    spec = np.mean([np.abs(np.fft.rfft(sg)) ** 2 for sg in segs], axis=0)
    f = np.fft.rfftfreq(nfft, 1.0 / SR)
    def level(fc):   # 1/6-octave band average, dB
        m = (f > fc / 2 ** (1 / 12)) & (f < fc * 2 ** (1 / 12))
        return 10 * np.log10(spec[m].mean())
    grid = 2 ** np.arange(np.log2(60), np.log2(16000), 1 / 24)
    lv = np.array([level(g) for g in grid])
    top = lv.max()
    above = grid[lv > top - 3]
    lo_edge, hi_edge = float(above.min()), float(above.max())
    lo_oct = level(lo_edge / 2) - top
    hi_oct = level(hi_edge * 2) - top
    ok = (abs(np.log2(lo_edge / 300)) <= 0.5 and abs(np.log2(hi_edge / 4000)) <= 0.5
          and lo_oct <= -9 and hi_oct <= -9)
    report("lofi_band_300_4k", ok, minus3db_low_hz=lo_edge, minus3db_high_hz=hi_edge,
           octave_below_db=float(lo_oct), octave_above_db=float(hi_oct))


# ------------------------------------------------------------------------------------ bank and dice
#
# These play a fixed input through tests/fx_host.cpp, which sets and reads parameters by their
# exact normalized values, from the current defaults (Init).

SECONDS = 6.0
# The output level of every program within this many dB of the bank median. Mix stays between
# 30 and 70 % across the bank; the dry path alone moves the output by about 3 dB over that
# range, so 6 dB leaves room for a loud wet signal but not for a broken one.
LOUDNESS_DB = 6.0
# A roll's output RMS within this many dB of Init's on the same input (the brief's bound).
DICE_RMS_DB = 10.0

# The Dice groups, as the README documents them.
SOUND = {"Sync", "Time", "Division", "Feedback", "Tone", "Character", "Diffuse"}
MOTION = {"Pitch", "Reverse", "Ping Pong", "Slice", "Speed"}
KEEP = {"Output", "Mix", "Freeze", "Dice Mode"}

HOST = None
INPUT = None
INPUT_X = None
KEEP_RENDERS = False


def build_host():
    global HOST
    HOST = os.path.join(OUT_DIR, "fx_host")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(SDK, "framework"),
                    os.path.join(HERE, "fx_host.cpp"), "-o", HOST], check=True)


def make_input():
    """The fixed input, 6 s at 120 bpm: a drum loop (kick, snare, eighth hats) over a held
    Cmaj7 pad of band-limited saws, slightly detuned between the channels, peaking at -6 dBFS.
    Deterministic; the same as Iris's."""
    global INPUT, INPUT_X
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
    INPUT_X = x


def run(name, sets=(), events=(), program=None, seconds=SECONDS, block=128, dump_end=False, inp=None):
    """Plays the fixed input (or the raw file inp, or nothing with inp=False); returns (stats,
    stereo float64 [n, 2]). With dump_end, stats["params"] holds every parameter as the render
    left it."""
    path = os.path.join(OUT_DIR, name + ".f32")
    cmd = [HOST, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path]
    if inp is not False:
        cmd += ["--in", inp or INPUT]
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
    with open(os.path.join(ROOT, "plugins", "Cryo", "build", "params.json")) as f:
        return json.load(f)


def is_viz(p):
    return not p["automatable"]          # the Viz parameters are the only ones a host cannot automate


def as_sets(values):
    """A dump as --set arguments: every parameter but the Viz ones, by its exact normalized value."""
    return ["%s=@%.9g" % (d["name"], d["value"]) for d in values if not d["name"].startswith("Viz")]


def by_name(values):
    return {d["name"]: d for d in values}


def plain(d):
    """A dumped parameter's plain value, read from its display text ("45%", "+12", "1.50 s")."""
    m = re.match(r"^([+-]?[0-9.]+)\s*(s|ms|%|dB|st)?$", d["display"].strip())
    if not m:
        return d["display"]
    v = float(m.group(1))
    return v * 1000.0 if m.group(2) == "s" else v


def seg(x, t0, t1):
    return x[int(t0 * SR):int(t1 * SR)]


def wet_of(x, mix_pct):
    """The wet signal: Cryo mixes linearly, out = dry + (wet - dry) x Mix (Output 0 dB, no latency)."""
    m = mix_pct / 100.0
    return (x - (1.0 - m) * INPUT_X[:len(x)]) / m


def check_init():
    names = meta()["programs"]
    report("program_0_named_init", names[0] == "Init", program_0=names[0])
    defaults, p0 = dump(), dump(program=0)
    off = [d["name"] for d, e in zip(defaults, p0) if not d["name"].startswith("Viz") and abs(d["value"] - e["value"]) > 1e-7]
    report("program_0_equals_defaults", not off, differing=off or 0)
    stats, x = run("init")
    wet = wet_of(x, plain(by_name(p0)["Mix"]))
    rel = db(rms(seg(wet, 1, SECONDS))) - db(rms(seg(INPUT_X, 1, SECONDS)))
    report("init_wet_clearly_audible", -12.0 < rel < 3.0 and stats["peak_db"] < 0, wet_vs_input_db=rel,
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
    names = meta()["programs"]
    in_db = db(rms(seg(INPUT_X, 1, SECONDS)))
    levels, wets, failures, toggles = [], [], [], []
    for i, name in enumerate(names):
        stats, x = run("prog_%d" % i, program=i)
        p = by_name(dump(program=i))
        wet = wet_of(x, plain(p["Mix"]))
        out_db = db(rms(seg(x, 1, SECONDS))) - in_db
        wet_db = db(rms(seg(wet, 1, SECONDS))) - in_db
        dc = db(np.abs(x.mean(axis=0)).max())
        ok = stats["nonfinite"] == 0 and stats["peak_db"] < 0.0 and dc < -40.0 and wet_db > -30.0
        if not ok:
            failures.append((i, name, stats["peak_db"], round(wet_db, 1), round(dc, 1)))
        # Freeze in at 2 s and out at 4 s, as a player would.
        st, _ = run("prog_%d_freeze" % i, program=i, events=["2.0:set:Freeze=1", "4.0:set:Freeze=0"])
        if st["nonfinite"] or st["peak_db"] >= 0.0:
            toggles.append((i, name, st["peak_db"]))
        levels.append(out_db)
        wets.append(wet_db)
        PROGRAM_STATS[i] = {"cpu": stats["cpu_pct"], "peak": max(stats["peak_db"], st["peak_db"]), "out_db": out_db,
                            "wet_db": wet_db}
    med = float(np.median(levels))
    outside = [(names[i], round(v - med, 1)) for i, v in enumerate(levels) if abs(v - med) > LOUDNESS_DB]
    report("programs_sound", not failures and not toggles, programs=len(names), failures=failures[:4] or 0,
           freeze_toggle_failures=toggles[:4] or 0, worst_peak_dbfs=max(s["peak"] for s in PROGRAM_STATS.values()),
           quietest_wet_vs_input_db=min(wets))
    report("programs_loudness_window", not outside, output_vs_input_db_median=med,
           spread=[min(levels) - med, max(levels) - med], window_db=LOUDNESS_DB, outside=outside or 0,
           wet_vs_input_db=[min(wets), float(np.median(wets)), max(wets)])

    # Init and a handful (the heaviest DSP: pitch with diffusion, reverse, Lo-Fi, the longest
    # feedback) at the other block sizes.
    pick = ["Init", "PITCH Falling Snow", "WASH Shimmer Wash", "REVERSE Rising Reverse", "LOFI Toy Reverse",
            "WASH Endless Hall"]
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
    # the loop still plays in the last second.
    cut = INPUT_X.copy()
    cut[int(3.5 * SR):] = 0.0
    path = os.path.join(OUT_DIR, "input_cut.f32")
    cut.astype(np.float32).tofile(path)
    quiet, worst, bad = 0.0, -240.0, []
    for i, name in enumerate(names):
        if not name.startswith("FREEZE "):
            continue
        stats, x = run("freeze_%d" % i, program=i, events=["3.0:set:Freeze=1"], inp=path)
        late = db(rms(seg(x, 5.0, 6.0))) - in_db
        quiet = min(quiet, late)
        worst = max(worst, stats["peak_db"])
        if stats["nonfinite"] or stats["peak_db"] >= 0.0 or late < -30.0:
            bad.append((name, round(late, 1)))
    report("freeze_programs_hold", not bad, programs=sum(n.startswith("FREEZE ") for n in names),
           quietest_frozen_vs_input_db=quiet, worst_peak_dbfs=worst, failures=bad or 0)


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
    report("programs_distinct", not close, pairs=len(names) * (len(names) - 1) // 2, fewest_differences=fewest[0],
           closest=fewest[1], failures=close[:3] or 0)


def cpu_of(program, runs=3):
    """tools/render's CPU figure on its drum loop, as the README measures it: the best of `runs`."""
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


def pitched_feedback_ok(p):
    return plain(p["Pitch"]) == 0 or plain(p["Feedback"]) <= 55.5


def check_dice():
    """Dice pressed while the input plays, at a different sample each time: in every mode the
    patch changes where the mode says and nowhere else, something you can hear changes (not
    only Slice or Speed, silent while unfrozen), the button springs back, pitched repeats stay
    under 55 % Feedback, and the result sounds within DICE_RMS_DB of Init."""
    m = meta()
    params = [p for p in m["params"] if not is_viz(p)]
    _, xi = run("dice_init_ref")
    init_db = db(rms(seg(xi, 1.5, SECONDS)))
    in_db = db(rms(seg(INPUT_X, 1.5, SECONDS)))
    for mode in ("All", "Sound", "Motion", "Nudge"):
        start = by_name(dump(["Dice Mode=" + mode]))
        worst, quiet, nonfinite, kept, wrong, spring, moved, step = -240.0, 0.0, 0, [], [], [], [], (0.0, "")
        rel, pitched, heard = [], [], []
        patches = set()
        for k in range(8):
            t = 0.5 + 0.0113 * k
            stats, x = run("dice_%s_%d" % (mode.lower(), k), ["Dice Mode=" + mode], ["%.4f:set:Dice=@1" % t],
                           dump_end=True)
            after = by_name(stats["params"])
            worst = max(worst, stats["peak_db"])
            nonfinite += stats["nonfinite"]
            quiet = min(quiet, db(rms(seg(wet_of(x, plain(after["Mix"])), 1.5, SECONDS))) - in_db)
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
            heard.append(len([n for n in changed if n not in ("Slice", "Speed")]))   # silent unless frozen
            if mode == "Nudge":
                step = max([step] + [(abs(after[n]["value"] - start[n]["value"]), n)
                                     for n in changed if m["params"][after[n]["index"]]["kind"] == "float"])
            if not pitched_feedback_ok(after):
                pitched.append((plain(after["Pitch"]), plain(after["Feedback"])))
            patches.add(tuple(round(after[p["name"]]["value"], 6) for p in params))
        ok = nonfinite == 0 and worst < 0.0 and quiet > -30.0 and not kept and not wrong and not spring and \
            len(patches) == 8 and min(heard) >= 1 and max(abs(r) for r in rel) <= DICE_RMS_DB and not pitched
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, quietest_wet_vs_input_db=quiet, nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], fewest_heard=min(heard), distinct=len(patches), rms_vs_init_db=[min(rel), max(rel)],
               kept_moved=sorted(set(kept)) or 0, outside_mode=sorted(set(wrong))[:6] or 0,
               pitched_feedback_over_55=pitched or 0,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))

    # The pitched-feedback fix from patches that invite it: Motion rolls on a 75 % wash leave
    # the repeats unpitched if they would climb; Sound rolls on Falling Snow (-12 st) keep
    # Feedback at 55 % or less.
    for label, prog, mode in (("motion_on_smear", "WASH Ambient Smear", "Motion"),
                              ("sound_on_snow", "PITCH Falling Snow", "Sound")):
        i = m["programs"].index(prog)
        bad, pitched_rolls = [], 0
        for k in range(8):
            stats, _ = run("dice_%s_%d" % (label, k), ["Dice Mode=" + mode], ["%.4f:set:Dice=@1" % (0.3 + 0.0171 * k)],
                           program=i, seconds=0.6, dump_end=True)
            a = by_name(stats["params"])
            pitched_rolls += plain(a["Pitch"]) != 0
            if not pitched_feedback_ok(a):
                bad.append((plain(a["Pitch"]), plain(a["Feedback"])))
        report("dice_clamp_" + label, not bad, rolls=8, pitched_after=pitched_rolls, over_55=bad or 0)

    # Nudge from programs whose knobs sit outside the Dice ranges (Feedback 80 %, Diffuse 100 %,
    # Time 15 ms, Tone -75 %): still a variation, every knob within 0.25.
    steps = []
    for prog in ("WASH Endless Hall", "SLAP Metallic", "WASH Under Water", "WASH Ambient Smear"):
        i = m["programs"].index(prog)
        start = by_name(dump(["Dice Mode=Nudge"], program=i))
        for k in range(4):
            stats, _ = run("dice_nudge_p%d_%d" % (i, k), ["Dice Mode=Nudge"], ["%.4f:set:Dice=@1" % (0.3 + 0.0137 * k)],
                           program=i, seconds=0.6, dump_end=True)
            after = by_name(stats["params"])
            steps += [(abs(after[p["name"]]["value"] - start[p["name"]]["value"]), "%s %s" % (prog, p["name"]))
                      for p in params if p["kind"] == "float"]
    worst = max(steps)
    report("dice_nudge_from_programs", worst[0] <= 0.25, rolls=16, largest_knob_step="%.3f %s" % worst)

    # Motion from Init, unfrozen: about one draw in seven moves only Slice and Speed, which are
    # silent until Freeze; a press must still change what you hear.
    start = by_name(dump(["Dice Mode=Motion"]))
    silent = 0
    for k in range(24):
        stats, _ = run("dice_heard_%d" % k, ["Dice Mode=Motion"], ["%.4f:set:Dice=@1" % (0.05 + 0.0093 * k)],
                       seconds=0.3, dump_end=True)
        after = by_name(stats["params"])
        silent += all(abs(after[n]["value"] - start[n]["value"]) < 1e-6 for n in MOTION - {"Slice", "Speed"})
    report("dice_motion_always_heard", silent == 0, rolls=24, only_slice_or_speed=silent)

    st, _ = run("dice_recalled", ["Dice=@1"], seconds=0.5, dump_end=True)
    after = by_name(st["params"])
    moved = [p["name"] for p in params if p["name"] != "Dice" and abs(after[p["name"]]["value"] - p["default"]) > 1e-5]
    report("dice_recalled_on_is_not_a_press", after["Dice"]["value"] == 0.0 and not moved, moved=moved or 0)


def src(name):
    return pad_input() if name == "pad" else name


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


# Tone through 0 both ways, to and from 0, quickly. Tone colours what is written into the delay,
# so a click comes out an echo later. In 1.0.0 the tilt's coefficients stepped once a block: on
# this pad at Mix 100 and block 512, Tone -100 to +100 read 250 and +100 to -100 41 (worst 1 ms
# frame of the 9 kHz band against its +-40 ms median).
KNOB_MOVES = [("Tone", 0, -50, 0), ("Tone", -50, 0, 0), ("Tone", 0, 50, 0), ("Tone", 50, 0, 0),
              ("Tone", -100, 100, 0), ("Tone", 100, -100, 0), ("Tone", -100, 100, 0.25),
              ("Tone", 100, -100, 0.25), ("Tone", 30, -30, 1.0)]


def check_knob_clicks():
    """KNOB_MOVES from Init (Clean, Ping Pong off) at Mix 100 on the pad, at blocks 32, 128 and
    512, scanned to the end so every echo is heard. Then the detector's positive control: a step
    of -40 dB re the pad's RMS put into the clean output reads over the same limit."""
    ats, secs = knob_moves(KNOB_MOVES)
    for block in (32, 128, 512):
        _, x = render("knob_clicks_b%d" % block, "--in", src("pad"), "--set", "Character=Clean",
                      "--set", "Ping Pong=0", "--set", "Mix=100", *ats, seconds=secs, block=block)
        r, t, lvl, _ = click_metric(x, 1.4, 800.0)
        report("knob_clicks_b%d" % block, r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl)
    planted = x.copy()
    planted[int(1.45 * SR):] += rms(x[int(1.4 * SR):]) * 10 ** (-40 / 20)
    r, t, _, _ = click_metric(planted, 1.4, 800.0)
    report("knob_clicks_detect_step_-40dB", r > 4.0 and abs(t - 1.45) < 0.005, worst_ratio=r, at_s=t)


CHECKS = {
    "accuracy": check_delay_accuracy,
    "frozen": check_frozen_level,
    "clicks": check_clicks,
    "knobclicks": check_knob_clicks,
    "pitch": check_pitch_octave,
    "feedback": check_feedback_bounded,
    "pingpong": check_ping_pong,
    "character": check_tape_character,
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
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="cryo_check_")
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
