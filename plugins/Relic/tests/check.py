#!/usr/bin/env python3
"""Relic sound checks: renders scenarios through tools/render/render and measures them; the
program bank, Init and the Dice play a fixed input through tests/fx_host.cpp.

Run from anywhere with the workspace venv:
    .venv/bin/python -I plugins/Relic/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

  accuracy  echoes of a click land on the loop length (1 bar at 120 and 90 bpm, 0.5 s free)
            to the sample, each pass Feedback lower
  hold      a held loop with no wear keeps its level for 60 s; with full Darken and
            Saturation its highs fall away pass by pass while its lows keep their level
  fade      Fade 100 % takes 3 dB off every pass
  dropouts  dropouts stay at the same place on the loop and deepen pass by pass; Restore
            takes them away
  capture   Capture records one loop when input comes and holds it, at a steady level, with
            no click at the seam on any pass
  clicks    no click on Record, Capture, Restore, Length, Sync, Speed, Reverse, Smear, Tone
            and Wear moves, on a sine and on a smooth pad
  speed     Speed 50 % plays a held loop an octave down, 200 % an octave up
  reverse   Reverse plays a held rising sweep falling
  wow       Wow and Flutter move the pitch by the documented amounts, at their rates
  feedback  Feedback 100 % with every part of the wear at full, Smear and Level +12 dB, 60 s of
            drums: finite and under 0 dBFS
  smear     Smear spreads a held loop's transients pass by pass and keeps its level
  hiss      the hiss rises as the tape ages, from fresh to worn
  init      program 0 is Init and equals the defaults; Init's wet signal is clearly there;
            a program change keeps the Dice Mode
  recall    every program loads all its values whatever was loaded before, the same values set
            by name land the same, and both render the same samples
  programs  every program on the fixed input: finite, under 0 dBFS, no DC, the wet signal not
            silent, the output level within LOUDNESS_DB of the bank median; Init and a handful at
            blocks 32 and 512
  distinct  every pair of programs differs in at least two parameters
  cpu       Init and the costliest programs measured again with tools/render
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
LIB = os.path.join(ROOT, "plugins", "Relic", "build", "native", "relic.dylib" if sys.platform == "darwin" else "relic.so")
SR = 44100

OUT_DIR = None
results = []

# Everything that wears or moves the loop turned off: the measurements start from a clean tape.
CLEAN = ["--set", "Wear=0", "--set", "Wow=0", "--set", "Flutter=0", "--set", "Tone=0", "--set", "Smear=0"]


def render(name, *args, seconds=8.0, block=128):
    """Render with the harness; returns (stats dict, stereo float array [n, 2])."""
    path = os.path.join(OUT_DIR, name + ".wav")
    cmd = [RENDER, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path] + list(args)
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

    def f(v):
        if isinstance(v, float):
            return "%.4g" % v
        if isinstance(v, (list, tuple)):
            return "[" + " ".join(f(u) for u in v) + "]"
        return str(v)
    print("%-34s %s  %s" % (name, "PASS" if ok else "FAIL", ", ".join("%s=%s" % (k, f(v)) for k, v in numbers.items())),
          flush=True)


def click_metric(x, t_from, max_hz, t_to=None):
    """Click detector for smooth test signals (Cryo's), scanning t_from..t_to.

    A click is a step: broadband energy that smooth material does not have. The output is high
    passed at 9 kHz and cut into 1 ms frames; each frame's peak is compared with the median of the
    frames within +-40 ms. Frames quieter than -70 dB below the signal RMS are ignored. Returns
    (worst local ratio, its time, its level in dB re signal RMS, jump ratio): the jump ratio is the
    largest sample step over the steepest slope a sine at max_hz with the signal's peak can have.
    """
    sos = butter(4, 9000, "hp", fs=SR, output="sos")
    a = int(t_from * SR)
    b = int(t_to * SR) if t_to else len(x)
    seg = x[a:b]
    hp = np.abs(sosfilt(sos, x, axis=0)[a:b]).max(axis=1)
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
    return float(ratio[i]), t_from + i * frame / SR, db(f[i] / sig), float(jump)


_PAD = None


def fade_in(t):
    """A 50 ms raised-cosine onset: the loop keeps whatever it hears, a corner at 0 s included,
    and replays it on every pass, so a test input must start smoothly."""
    return 0.5 - 0.5 * np.cos(np.pi * np.clip(t / 0.05, 0.0, 1.0))


def pad_input(seconds=30.0):
    """A smooth chord: four sines (G3 B3 D4 G4), 0.07 each, slowly swelling (Cryo's), faded in.
    Nothing above 400 Hz, so whatever the click detector's 9 kHz high pass finds is made by the
    plugin. Longer than every render that plays it."""
    global _PAD
    if _PAD is None:
        _PAD = os.path.join(OUT_DIR, "pad.wav")
        t = np.arange(int(seconds * SR)) / SR
        swell = 0.85 + 0.15 * np.sin(2 * np.pi * 0.3 * t)
        y = sum(0.07 * np.sin(2 * np.pi * f * t + k) for k, f in enumerate((196.0, 246.94, 293.66, 392.0)))
        y = (y * swell * fade_in(t)).astype(np.float32)
        wavfile.write(_PAD, SR, np.stack([y, np.roll(y, 37)], axis=1))
    return _PAD


def sine_input(hz, seconds=30.0):
    """The harness's sine (0.25), faded in."""
    t = np.arange(int(seconds * SR)) / SR
    return wav("sine%d" % hz, 0.25 * np.sin(2 * np.pi * hz * t) * fade_in(t))


def wav(name, y):
    path = os.path.join(OUT_DIR, name + ".wav")
    y = np.asarray(y, dtype=np.float32)
    if y.ndim == 1:
        y = np.stack([y, y], axis=1)
    wavfile.write(path, SR, y)
    return path


def band_db(x, lo, hi):
    """Level of x (mono) in the band lo..hi Hz, dB (Hann-windowed spectrum: a filter started
    mid-signal would ring with the lows and hide quiet highs)."""
    w = np.hanning(len(x))
    s = np.abs(np.fft.rfft(x * w)) ** 2 / (np.sum(w ** 2) * len(x) / 2.0)
    f = np.fft.rfftfreq(len(x), 1.0 / SR)
    return 10.0 * np.log10(max(float(s[(f >= lo) & (f < hi)].sum()), 1e-24))


def inst_freq(y, smooth_s=0.02):
    ph = np.unwrap(np.angle(hilbert(y)))
    f = np.diff(ph) * SR / (2 * np.pi)
    k = max(1, int(smooth_s * SR))
    return np.convolve(f, np.ones(k) / k, mode="same")


# ------------------------------------------------------------------------------- the loop itself

def echo_peaks(y, t0, period, count):
    """Times (samples, parabolic) and levels (dB) of the click's echoes, one per period."""
    found = []
    for k in range(1, count + 1):
        expect = t0 + k * period
        a, b = int(expect - 600), int(expect + 600)
        seg = np.abs(y[a:b])
        i = int(np.argmax(seg))
        frac = 0.0
        if 0 < i < len(seg) - 1:
            ym, y0, yp = seg[i - 1], seg[i], seg[i + 1]
            den = ym - 2 * y0 + yp
            frac = 0.5 * (ym - yp) / den if den != 0 else 0.0
        found.append((a + i + frac - expect, db(seg[i])))
    return found


def check_accuracy():
    for label, extra, bpm, period_s in (("1bar_120", [], 120, 2.0), ("1bar_90", [], 90, 8.0 / 3.0),
                                         ("free_0.5s", ["--set", "Sync=0", "--set", "Time=0.5"], 120, 0.5)):
        seconds = 0.2 + 3.4 * period_s
        _, x = render("accuracy_" + label, *CLEAN, "--set", "Mix=100", "--set", "Feedback=60", "--in", "click",
                      "--bpm", str(bpm), *extra, seconds=seconds)
        y = x[:, 0]
        # The harness's click is one sample at 0.1 s.
        peaks = echo_peaks(y, round(0.1 * SR), period_s * SR, 3)
        errs = [p[0] for p in peaks]
        steps = [peaks[k + 1][1] - peaks[k][1] for k in range(len(peaks) - 1)]
        ok = max(abs(e) for e in errs) <= 1.0 and all(abs(s - db(0.6)) < 0.5 for s in steps)
        report("echo_on_loop_" + label, ok, err_samples=[round(e, 2) for e in errs],
               pass_step_db=[round(s, 2) for s in steps], expected_step_db=round(db(0.6), 2))


def check_hold():
    # Drums for 3 s, Hold at 3.0 s (the last bar is the loop), 60 s.
    _, x = render("hold_clean", *CLEAN, "--set", "Mix=100", "--in", "drums", "--in-len", "3.2", "--at",
                  "3.0:Record=Hold", seconds=62.0)
    period = 2 * SR
    levels = [db(rms(x[a:a + period])) for a in range(int(5 * SR), int(61 * SR) - period, period)]
    report("hold_no_wear_60s_level", max(levels) - min(levels) <= 0.3, spread_db=max(levels) - min(levels),
           level_db=float(np.mean(levels)), passes=len(levels))

    _, x = render("hold_worn", *CLEAN, "--set", "Mix=100", "--set", "Wear=100", "--set", "Darken=100",
                  "--set", "Saturation=100", "--set", "Dropouts=0", "--set", "Hiss=0", "--in", "drums",
                  "--in-len", "3.2", "--at", "3.0:Record=Hold", seconds=62.0)
    m = x[:, 0]
    first, last = m[int(5 * SR):int(9 * SR)], m[int(57 * SR):int(61 * SR)]
    lo = band_db(last, 40, 150) - band_db(first, 40, 150)
    hi = band_db(last, 4000, 12000) - band_db(first, 4000, 12000)
    whole = db(rms(last)) - db(rms(first))
    report("hold_worn_duller_not_quieter", abs(lo) <= 2.0 and hi <= -20.0 and whole >= -6.0, lows_db=lo, highs_db=hi,
           whole_db=whole)


def check_fade():
    _, x = render("fade", *CLEAN, "--set", "Mix=100", "--set", "Fade=100", "--in", pad_input(), "--in-len", "3.2",
                  "--at", "3.0:Record=Hold", seconds=14.0)
    period = 2 * SR
    levels = [db(rms(x[a:a + period])) for a in range(int(5 * SR), int(13 * SR) - period + 1, period)]
    steps = np.diff(levels)
    report("fade_3db_per_pass", all(abs(s + 3.0) < 0.5 for s in steps), steps_db=[round(s, 2) for s in steps])


def check_dropouts():
    # A steady pad held with heavy dropouts: the envelope's dips recur at the same place in every
    # pass and deepen. Then Restore: the spots fade out (new recordings are whole again).
    _, x = render("dropouts", *CLEAN, "--set", "Mix=100", "--set", "Wear=100", "--set", "Dropouts=100",
                  "--set", "Darken=0", "--set", "Saturation=0", "--set", "Hiss=0", "--in", pad_input(),
                  "--in-len", "3.2", "--at", "3.0:Record=Hold", seconds=40.0)
    env = np.abs(hilbert(x[:, 0]))
    k = int(0.005 * SR)
    env = np.convolve(env, np.ones(k) / k, mode="same")
    period = 2 * SR
    passes = [env[a:a + period] for a in range(int(20 * SR), int(40 * SR) - period + 1, period)]
    # Reference: the same loop without dropouts.
    _, ref = render("dropouts_ref", *CLEAN, "--set", "Mix=100", "--in", pad_input(), "--in-len", "3.2",
                    "--at", "3.0:Record=Hold", seconds=24.0)
    renv = np.convolve(np.abs(hilbert(ref[:, 0])), np.ones(k) / k, mode="same")[int(20 * SR):int(22 * SR)]
    gains = [20 * np.log10(np.maximum(p, 1e-9) / np.maximum(renv, 1e-9)) for p in passes]
    where = [int(np.argmin(g)) for g in gains]
    depth = [float(np.min(g)) for g in gains]
    same = max(where) - min(where) <= int(0.01 * SR)
    deeper = depth[-1] < depth[0] - 3.0
    report("dropouts_stay_and_deepen", same and deeper and depth[0] < -3.0, where_s=[round(w / SR, 3) for w in where],
           depth_db=[round(d, 1) for d in depth])


def check_capture():
    # Capture from the start: the first loop of the pad is recorded when it begins, then held;
    # the input stops at 2.6 s. Every pass after has the same level and no click at its seam.
    _, x = render("capture", *CLEAN, "--set", "Mix=100", "--set", "Record=Capture", "--in", pad_input(),
                  "--in-len", "2.6", seconds=14.0)
    period = 2 * SR
    levels = [db(rms(x[a:a + period])) for a in range(int(2.5 * SR), int(14 * SR) - period + 1, period)]
    r, t, lvl, jump = click_metric(x, 2.2, 800.0)
    report("capture_holds_one_loop", max(levels) - min(levels) <= 0.3 and levels[0] > -30, spread_db=max(levels) - min(levels),
           level_db=float(np.mean(levels)))
    report("capture_seam_no_click", r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl, jump_vs_slope=jump)

    # A press of Capture while Always plays: the next loop is replaced, the seam smooth again.
    _, x = render("capture_press", *CLEAN, "--set", "Mix=100", "--in", sine_input(220), "--at", "3.3:Capture=1",
                  "--at", "6.0:Record=Hold", seconds=14.0)
    r, t, lvl, jump = click_metric(x, 2.0, 440.0)
    report("capture_press_no_click", r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl, jump_vs_slope=jump)


def check_clicks():
    ats = ["--at", "2.5:Record=Hold", "--at", "3.7:Record=Always", "--at", "4.9:Record=Hold", "--at", "5.5:Restore=1",
           "--at", "6.1:Capture=1", "--at", "7.3:Length=2/1", "--at", "8.2:Length=1/2", "--at", "9.1:Length=1/1",
           "--at", "10.0:Sync=0", "--at", "11.0:Time=1.9", "--at", "11.6:Sync=1", "--at", "12.4:Speed=50",
           "--at", "13.6:Speed=100", "--at", "14.5:Reverse=1", "--at", "16.3:Reverse=0", "--at", "17.0:Smear=80",
           "--at", "18.2:Smear=0", "--at", "19.0:Tone=-80", "--at", "19.6:Tone=60", "--at", "20.2:Wear=100",
           "--at", "20.8:Wear=0", "--at", "21.3:Feedback=100", "--at", "21.9:Fade=100", "--at", "22.4:Record=Capture"]
    for inp, hz in (("sine:220", 440.0), ("pad", 800.0)):
        for wear in ("0", "60"):
            _, x = render("clicks_%s_w%s" % (inp.replace(":", ""), wear), "--set", "Mix=100", "--set", "Wear=" + wear,
                          "--set", "Dropouts=0", "--set", "Hiss=0", "--in", src(inp), *ats, seconds=24.0)
            r, t, lvl, jump = click_metric(x, 2.0, hz)
            report("clicks_%s_wear%s" % (inp, wear), r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl,
                   jump_vs_slope=jump)


def check_speed():
    for label, pct, ratio in (("50", 50, 0.5), ("200", 200, 2.0)):
        _, x = render("speed_" + label, *CLEAN, "--set", "Mix=100", "--in", "sine:440", "--in-len", "2.5",
                      "--at", "2.2:Record=Hold", "--at", "4.0:Speed=%d" % pct, seconds=9.0)
        f = inst_freq(x[int(6.5 * SR):int(8.5 * SR), 0])
        med = float(np.median(f[int(0.1 * SR):-int(0.1 * SR)]))
        cents = 1200 * np.log2(med / (440.0 * ratio))
        report("speed_%s_pitch" % label, abs(cents) < 10, played_hz=med, expected_hz=440.0 * ratio, err_cents=cents)


def check_reverse():
    t = np.arange(int(2.3 * SR)) / SR
    sweep = 0.25 * np.sin(2 * np.pi * (300 * t + 0.5 * 300 * t ** 2 / 2.0))   # 300 Hz rising 150 Hz a second
    path = wav("sweep", sweep)
    _, fwd = render("reverse_off", *CLEAN, "--set", "Mix=100", "--in", path, "--in-len", "2.3",
                    "--at", "2.05:Record=Hold", seconds=9.0)
    _, rev = render("reverse_on", *CLEAN, "--set", "Mix=100", "--in", path, "--in-len", "2.3",
                    "--at", "2.05:Record=Hold", "--at", "3.0:Reverse=1", seconds=9.0)

    def slope(y):
        # The median of the frequency's rate of change: the loop's wrap is one jump in it.
        f = inst_freq(y, 0.03)[int(0.1 * SR):-int(0.1 * SR)]
        return float(np.median(np.diff(f[::441])) * 100.0)
    s_fwd = slope(fwd[int(6.1 * SR):int(8.0 * SR), 0])
    # The reverse head reads one loop per chunk; take the middle of a chunk.
    s_rev = slope(rev[int(5.0 * SR):int(8.9 * SR), 0])
    report("reverse_plays_backwards", s_fwd > 100 and s_rev < -100, forward_hz_per_s=s_fwd, reverse_hz_per_s=s_rev)


def check_wow():
    for label, sets, lo, hi in (("wow100", ["--set", "Wow=100", "--set", "Wow Rate=0.6"], 15.0, 80.0),
                                ("flutter100", ["--set", "Flutter=100", "--set", "Flutter Rate=7"], 2.0, 14.0)):
        _, x = render("wow_" + label, *CLEAN, "--set", "Mix=100", "--set", "Feedback=0", *sets, "--in", "sine:1000",
                      seconds=14.0)
        f = inst_freq(x[int(2.5 * SR):int(13.5 * SR), 0], 0.004 if "flutter" in label else 0.02)[int(0.1 * SR):-int(0.1 * SR)]
        cents = 1200 * np.log2(f / 1000.0)
        dev = float(np.percentile(np.abs(cents), 99.5))
        spec = np.abs(np.fft.rfft((cents - cents.mean()) * np.hanning(len(cents))))
        fr = np.fft.rfftfreq(len(cents), 1.0 / SR)
        band = (fr > 0.05) & (fr < 30)
        top = float(fr[band][np.argmax(spec[band])])
        ok = lo < dev < hi and (label == "wow100" or abs(top - 7.0) < 1.5)
        report("pitch_%s" % label, ok, peak_dev_cents=dev, rms_cents=float(np.std(cents)), strongest_hz=top)


def check_feedback():
    stats, x = render("fb100_all", "--in", "drums", "--set", "Feedback=100", "--set", "Mix=100", "--set", "Wear=100",
                      "--set", "Darken=100", "--set", "Saturation=100", "--set", "Dropouts=100", "--set", "Hiss=100",
                      "--set", "Smear=100", "--set", "Level=12", seconds=60.0)
    ok = stats["nonfinite"] == 0 and stats["peak_db"] < 0.0
    report("fb100_60s_drums_everything_on", ok, peak_db=stats["peak_db"], last10s_rms_db=db(rms(x[-10 * SR:])))
    stats, x = render("fb100_clean", *CLEAN, "--in", "drums", "--set", "Feedback=100", "--set", "Mix=100",
                      "--set", "Level=12", seconds=60.0)
    report("fb100_60s_drums_clean", stats["nonfinite"] == 0 and stats["peak_db"] < 0.0, peak_db=stats["peak_db"],
           last10s_rms_db=db(rms(x[-10 * SR:])))


def check_smear():
    _, x = render("smear", *CLEAN, "--set", "Mix=100", "--set", "Smear=100", "--in", "drums", "--in-len", "3.2",
                  "--at", "3.0:Record=Hold", seconds=40.0)
    m = x[:, 0]

    def spread(seg):
        # How far the hits stand above the gaps: the 5 ms RMS envelope's 95th over its 20th
        # percentile. A smeared loop fills its gaps in, pass by pass.
        k = int(0.005 * SR)
        n = len(seg) // k
        env = 20.0 * np.log10(np.sqrt((seg[:n * k].reshape(n, k) ** 2).mean(axis=1)) + 1e-9)
        return float(np.percentile(env, 95) - np.percentile(env, 20))
    early, late = m[int(5 * SR):int(7 * SR)], m[int(37 * SR):int(39 * SR)]
    c0, c1 = spread(early), spread(late)
    lvl = db(rms(late)) - db(rms(early))
    report("smear_spreads_keeps_level", c1 < c0 - 3.0 and abs(lvl) < 2.0, env_spread_early_db=c0,
           env_spread_late_db=c1, level_change_db=lvl)


def check_hiss():
    _, x = render("hiss", "--set", "Mix=100", "--set", "Wear=100", "--set", "Hiss=100", "--set", "Dropouts=0",
                  "--set", "Sync=0", "--set", "Time=0.5", "--in", "silence", seconds=30.0)
    a, b = db(rms(x[int(0.5 * SR):int(2 * SR)])), db(rms(x[int(25 * SR):int(30 * SR)]))
    report("hiss_rises_with_age", b > a + 8 and -42 < b < -30, fresh_dbfs=a, worn_dbfs=b)


# ------------------------------------------------------------------------------------ bank and dice
#
# These play a fixed input through tests/fx_host.cpp, which sets and reads parameters by their
# exact normalized values.

SECONDS = 14.0
# The output level of every program within this many dB of the bank median.
LOUDNESS_DB = 6.0
# A roll's output RMS within this many dB of Init's on the same input.
DICE_RMS_DB = 10.0

SOUND = {"Sync", "Length", "Time", "Feedback", "Fade", "Wear", "Darken", "Dropouts", "Saturation", "Hiss", "Speed",
         "Smear", "Tone"}
MOTION = {"Wow", "Wow Rate", "Flutter", "Flutter Rate", "Reverse"}
KEEP = {"Output", "Mix", "Level", "Record", "Capture", "Restore", "Dice Mode"}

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
    """The fixed input, SECONDS at 120 bpm: a drum loop (kick, snare, eighth hats) over a held
    Cmaj7 pad of band-limited saws, slightly detuned between the channels, peaking at -6 dBFS
    (Cryo's, longer: a loop of 8 s, the longest a Dice roll makes at 120 bpm, is heard)."""
    global INPUT, INPUT_X
    INPUT = os.path.join(OUT_DIR, "input.f32")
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
    with open(os.path.join(ROOT, "plugins", "Relic", "build", "params.json")) as f:
        return json.load(f)


def is_viz(p):
    return not p["automatable"]


def as_sets(values):
    """A dump as --set arguments: every parameter but the Viz ones, by its exact normalized value."""
    return ["%s=@%.9g" % (d["name"], d["value"]) for d in values if not d["name"].startswith("Viz")]


def by_name(values):
    return {d["name"]: d for d in values}


def plain(d):
    """A dumped parameter's plain value, read from its display text ("45%", "+12", "1.50 s")."""
    m = re.match(r"^([+-]?[0-9.]+)\s*(s|ms|%|dB|st|Hz)?$", d["display"].strip())
    if not m:
        return d["display"]
    return float(m.group(1))


def seg(x, t0, t1):
    return x[int(t0 * SR):int(t1 * SR)]


def wet_of(x, mix_pct, out_db=0.0):
    """The wet signal: out = (dry + (wet - dry) x Mix) x Output, the dry not delayed."""
    m = mix_pct / 100.0
    g = 10 ** (out_db / 20)
    return (x / g - (1.0 - m) * INPUT_X[:len(x)]) / max(m, 1e-6)


def check_init():
    names = meta()["programs"]
    report("program_0_named_init", names[0] == "Init", program_0=names[0])
    defaults, p0 = dump(), dump(program=0)
    off = [d["name"] for d, e in zip(defaults, p0) if not d["name"].startswith("Viz") and abs(d["value"] - e["value"]) > 1e-7]
    report("program_0_equals_defaults", not off, differing=off or 0)
    stats, x = run("init")
    wet = wet_of(x, plain(by_name(p0)["Mix"]))
    rel = db(rms(seg(wet, 2.5, SECONDS))) - db(rms(seg(INPUT_X, 2.5, SECONDS)))
    # The fixed input repeats every bar, as Init's loop does: its passes add up in phase, to
    # 1 / (1 - 0.6), +8 dB, at the most.
    report("init_wet_clearly_audible", -12.0 < rel < 6.0 and stats["peak_db"] < 0, wet_vs_input_db=rel,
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
    in_db = db(rms(seg(INPUT_X, 2.5, SECONDS)))
    levels, wets, failures = [], [], []
    for i, name in enumerate(names):
        stats, x = run("prog_%d" % i, program=i)
        p = by_name(dump(program=i))
        wet = wet_of(x, plain(p["Mix"]), plain(p["Output"]))
        out_db = db(rms(seg(x, 2.5, SECONDS))) - in_db
        wet_db = db(rms(seg(wet, 2.5, SECONDS))) - in_db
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
           worst_peak_dbfs=max(s["peak"] for s in PROGRAM_STATS.values()), quietest_wet_vs_input_db=min(wets))
    report("programs_loudness_window", not outside, output_vs_input_db_median=med,
           spread=[min(levels) - med, max(levels) - med], window_db=LOUDNESS_DB, outside=outside or 0,
           wet_vs_input_db=[min(wets), float(np.median(wets)), max(wets)])

    pick = [0] + sorted(PROGRAM_STATS, key=lambda i: -PROGRAM_STATS[i]["cpu"])[:5]
    worst, bad = -240.0, []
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
    report("programs_distinct", not close, pairs=len(names) * (len(names) - 1) // 2, fewest_differences=fewest[0],
           closest=fewest[1], failures=close[:3] or 0)


def cpu_of(program, runs=3):
    """tools/render's CPU figure on its drum loop, as verify_all measures it: the best of `runs`."""
    best = None
    for k in range(runs):
        cmd = [RENDER, LIB, "--program", str(program), "--in", "drums", "--in-len", "5", "--seconds", "8",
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
    patch changes where the mode says and nowhere else, the button springs back, and the result
    sounds within DICE_RMS_DB of Init."""
    m = meta()
    params = [p for p in m["params"] if not is_viz(p)]
    _, xi = run("dice_init_ref")
    init_db = db(rms(seg(xi, 2.5, SECONDS)))
    in_db = db(rms(seg(INPUT_X, 2.5, SECONDS)))
    for mode in ("All", "Sound", "Motion", "Nudge"):
        start = by_name(dump(["Dice Mode=" + mode]))
        worst, quiet, nonfinite, kept, wrong, spring, moved, step = -240.0, 0.0, 0, [], [], [], [], (0.0, "")
        rel = []
        patches = set()
        for k in range(8):
            t = 0.3 + 0.0113 * k
            stats, x = run("dice_%s_%d" % (mode.lower(), k), ["Dice Mode=" + mode], ["%.4f:set:Dice=@1" % t],
                           dump_end=True)
            after = by_name(stats["params"])
            worst = max(worst, stats["peak_db"])
            nonfinite += stats["nonfinite"]
            quiet = min(quiet, db(rms(seg(wet_of(x, plain(after["Mix"])), 2.5, SECONDS))) - in_db)
            rel.append(db(rms(seg(x, 2.5, SECONDS))) - init_db)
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
            patches.add(tuple(round(after[p["name"]]["value"], 6) for p in params))
        ok = nonfinite == 0 and worst < 0.0 and quiet > -30.0 and not kept and not wrong and not spring and \
            len(patches) == 8 and max(abs(r) for r in rel) <= DICE_RMS_DB
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, quietest_wet_vs_input_db=quiet, nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches), rms_vs_init_db=[min(rel), max(rel)],
               kept_moved=sorted(set(kept)) or 0, outside_mode=sorted(set(wrong))[:6] or 0,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))

    # 200 rolls of All on the fixed input: the spread of the output level against Init.
    levels = []
    for k in range(40):
        stats, x = run("dice_spread_%d" % k, ["Dice Mode=All"], ["%.4f:set:Dice=@1" % (0.05 + 0.0071 * k)],
                       seconds=SECONDS)
        levels.append(db(rms(seg(x, 2.5, SECONDS))) - init_db)
    report("dice_all_40_rolls_level", max(abs(v) for v in levels) <= DICE_RMS_DB, rms_vs_init_db=[min(levels), max(levels)],
           median_db=float(np.median(levels)))

    st, _ = run("dice_recalled", ["Dice=@1"], seconds=0.5, dump_end=True)
    after = by_name(st["params"])
    moved = [p["name"] for p in params if p["name"] != "Dice" and abs(after[p["name"]]["value"] - p["default"]) > 1e-5]
    report("dice_recalled_on_is_not_a_press", after["Dice"]["value"] == 0.0 and not moved, moved=moved or 0)

    # Capture and Restore spring back like Dice.
    st, _ = run("buttons_spring", events=["0.1:set:Capture=@1", "0.2:set:Restore=@1"], seconds=0.4, dump_end=True)
    after = by_name(st["params"])
    report("capture_restore_spring_back", after["Capture"]["value"] == 0.0 and after["Restore"]["value"] == 0.0,
           capture=after["Capture"]["value"], restore=after["Restore"]["value"])


def src(name):
    if name == "pad":
        return pad_input()
    if name.startswith("sine:"):
        return sine_input(int(name[5:]))
    return name


CHECKS = {
    "accuracy": check_accuracy,
    "hold": check_hold,
    "fade": check_fade,
    "dropouts": check_dropouts,
    "capture": check_capture,
    "clicks": check_clicks,
    "speed": check_speed,
    "reverse": check_reverse,
    "wow": check_wow,
    "feedback": check_feedback,
    "smear": check_smear,
    "hiss": check_hiss,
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
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="relic_check_")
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
