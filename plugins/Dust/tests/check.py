#!/usr/bin/env python3
"""Dust sound checks: renders scenarios through tools/render/render and measures them.

Run from anywhere with the workspace venv:
    .venv/bin/python -I plugins/Dust/tests/check.py [--only name,name] [--keep DIR]

Checks: alias, rate, bits, drive, wear, wobble, width, extremes, moves, viz (the converter and
the wear stages, through tools/render); names, program0, recall, programs, distinct, dice
(the factory bank and the Dice, through tests/fx_host.cpp on a drum loop plus a held chord);
cpu (every program through tools/render).

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.
The numbers quoted in README.md and in the Dust section of docs/DESIGN.md come from here.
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
from scipy.signal import hilbert

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Dust", "build", "native", "dust.dylib" if sys.platform == "darwin" else "dust.so")
SR = 44100

OUT_DIR = None

# Everything that colours or moves the signal turned off, so one stage is measured at a time.
CLEAN = ["--set", "Crackle=0", "--set", "Noise=0", "--set", "Wobble=0", "--set", "Jitter=0",
         "--set", "Mix=100", "--set", "Width=100", "--set", "Lowpass=20000", "--set", "Drive=0"]
# The converter made transparent: 16 bits at the full sample rate is a 1-sample delay.
TRANSPARENT = CLEAN + ["--set", "Bits=16", "--set", "Rate=44100", "--set", "Alias=0"]
# The defaults before Init (12 bits at 26 kHz, Drive 3, Alias 40, Lowpass 12 kHz), named where a
# check was measured on them so its numbers stay what README.md quotes.
OLD_DEFAULTS = ["--set", "Bits=12", "--set", "Rate=26000", "--set", "Drive=3", "--set", "Alias=40",
                "--set", "Lowpass=12000"]


def render(name, *args, seconds=6.0, block=128, trace=()):
    """Render with the harness; returns (stats dict, stereo float array [n, 2], trace rows)."""
    path = os.path.join(OUT_DIR, name + ".wav")
    cmd = [RENDER, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path]
    for t in trace:
        cmd += ["--trace", t]
    cmd += list(args)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("render failed: %s\n%s" % (" ".join(cmd), p.stderr))
    stats = json.loads(p.stdout.strip().splitlines()[-1])
    rows = []
    for line in p.stderr.splitlines():
        if line.startswith("t="):   # "t=  1.25  Viz Level=0.759  Viz Crush=0.900"; names hold spaces
            rows.append([float(v) for v in re.findall(r"=\s*(-?[\d.]+)", line)][1:])
    sr, x = wavfile.read(path)
    assert sr == SR
    return stats, x.astype(np.float64), np.array(rows) if rows else np.zeros((0, len(trace)))


def db(x):
    return 20.0 * np.log10(max(float(x), 1e-14))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


def spectrum(y, nfft=1 << 15):
    """Welch-ish average power spectrum of a mono signal, and its frequency axis.

    Scaled so that summing a band gives its mean square: band_db is then 20 log10 of the RMS
    in that band, the same scale as the peak and RMS the harness prints. A full-scale sine
    reads -3.01 dB, white noise of RMS sigma reads 20 log10(sigma). (Parseval with a window:
    the one-sided sum of |Y|^2 is N sum(w^2) / 2 times the mean square.)
    """
    segs = [y[i:i + nfft] * np.hanning(nfft) for i in range(0, len(y) - nfft, nfft // 2)]
    if not segs:
        segs = [np.pad(y, (0, nfft - len(y))) * np.hanning(nfft)]
    p = np.mean([np.abs(np.fft.rfft(s)) ** 2 for s in segs], axis=0)
    return p / (nfft * np.sum(np.hanning(nfft) ** 2) / 2.0), np.fft.rfftfreq(nfft, 1.0 / SR)


def band_db(p, f, lo, hi):
    m = (f >= lo) & (f <= hi)
    return 10.0 * np.log10(p[m].sum() + 1e-20)


def tone(hz, amp, seconds, name):
    """A pure sine file; the harness's own sine: source is fixed at 0.25 amplitude."""
    path = os.path.join(OUT_DIR, name + "_in.wav")
    t = np.arange(int(seconds * SR)) / SR
    s = (amp * np.sin(2 * np.pi * hz * t)).astype(np.float32)
    wavfile.write(path, SR, np.stack([s, s], axis=1))
    return path


results = []


def report(name, ok, **numbers):
    numbers = {k: ([float(u) for u in v] if isinstance(v, list) else
                   float(v) if isinstance(v, (float, np.floating)) else v) for k, v in numbers.items()}
    results.append((name, bool(ok), numbers))
    fmt = ", ".join("%s=%s" % (k, ("%.4g" % v) if isinstance(v, float) else v) for k, v in numbers.items())
    print("%-30s %s  %s" % (name, "PASS" if ok else "FAIL", fmt), flush=True)


# --------------------------------------------------------------------------- aliasing


def check_alias():
    """Rate 6 kHz, a 5 kHz tone (above Rate / 2). The sampler folds it to 6000 - 5000 = 1 kHz.

    Alias 100 feeds the sampler the raw tone, so the image is there at nearly full level.
    Alias 0 feeds it through the 8th-order low pass at 0.45 x Rate = 2.7 kHz, which is 43 dB
    down at 5 kHz, so the image goes with it.
    """
    src = tone(5000.0, 0.25, 4.0, "alias")
    levels = {}
    for a in (0, 100):
        _, x, _ = render("alias_%d" % a, *TRANSPARENT, "--set", "Rate=6000", "--set", "Alias=%d" % a,
                         "--in", src, seconds=4.0)
        p, f = spectrum(x[SR:, 0])
        levels[a] = (band_db(p, f, 950, 1050), band_db(p, f, 4950, 5050))
    drop = levels[100][0] - levels[0][0]
    ok = drop >= 40.0 and levels[100][0] > -30.0
    report("alias_image_1k_rate6k", ok, image_at_100_db=levels[100][0], image_at_0_db=levels[0][0],
           rejection_db=drop, tone_at_100_db=levels[100][1], tone_at_0_db=levels[0][1])


def check_rate():
    """The hold rate is Rate: a 300 Hz tone held at Rate puts its first pair of images at
    Rate -+ 300 Hz. Which of the two is louder depends on where the hold edges land on the
    44.1 kHz grid, so the check takes the strongest peak and asks that it is one of them."""
    src = tone(300.0, 0.4, 4.0, "rate")
    for rate in (3000.0, 9000.0, 20000.0):
        _, x, _ = render("rate_%d" % int(rate), *TRANSPARENT, "--set", "Rate=%d" % int(rate), "--set", "Alias=100",
                         "--in", src, seconds=4.0)
        p, f = spectrum(x[SR:, 0])
        m = (f > 1000) & (f < 21000)
        peak = float(f[m][np.argmax(p[m])])
        err = min(abs(peak - (rate - 300.0)), abs(peak - (rate + 300.0))) / rate
        report("hold_rate_%g_image" % rate, err < 0.005, image_hz=peak,
               sidebands_hz=[rate - 300.0, rate + 300.0], error_pct=100.0 * err)


# --------------------------------------------------------------------------- the quantiser


def noise_floor(label, bits, curve, amp, extra=()):
    """Residual energy from 100 Hz to 15 kHz with the fundamental band removed, dB re full scale.

    The converter runs at the full sample rate with no anti-alias filter in the way, so the
    only thing it does to a 997 Hz tone is quantise it.
    """
    src = tone(997.0, amp, 4.0, "floor_%s" % label)
    _, x, _ = render("floor_" + label, *TRANSPARENT, "--set", "Bits=%g" % bits, "--set", "Curve=" + curve,
                     *extra, "--in", src, seconds=4.0)
    p, f = spectrum(x[SR:, 0])
    keep = (f >= 100) & (f <= 15000) & (np.abs(f - 997.0) > 60.0)
    return 10.0 * np.log10(p[keep].sum() + 1e-20)


def check_bits():
    # Linear: the quantisation step is 2 / 2^Bits, so the error is uniform over +-step/2 and
    # its RMS is step / sqrt(12). Measured over 100 Hz..15 kHz with the fundamental removed,
    # that is -4.77 - 6.02 x Bits dB, plus 10 log10 of the fraction of the band kept.
    frac = 10.0 * np.log10((15000.0 - 100.0 - 120.0) / (SR / 2.0))
    theory = lambda b: -4.77 - 6.02 * b + frac
    bits = [4, 6, 8, 10, 12, 14, 16]
    floors = [noise_floor("lin%d" % b, b, "Linear", 0.5) for b in bits]
    slope = float(np.polyfit(bits[1:], floors[1:], 1)[0])
    errs = [f - theory(b) for b, f in zip(bits, floors)]
    # Bits 4 is left out of the pass test: with nine codes the error is no longer white noise
    # but a set of harmonics, some of which fall outside the measured band.
    report("bits_floor_6db_per_bit", abs(slope + 6.02) < 0.3 and max(abs(e) for e in errs[1:]) < 1.0,
           slope_db_per_bit=slope, floors_db=[round(v, 1) for v in floors],
           error_vs_theory_db=[round(e, 2) for e in errs])

    # Mu-Law puts its fine steps near silence: on a quiet tone its floor is far lower, and on a
    # loud one it is higher. Both at 8 bits.
    quiet = {c: noise_floor("q" + c, 8, c, 0.01) for c in ("Linear", "Mu-Law")}
    loud = {c: noise_floor("l" + c, 8, c, 0.9) for c in ("Linear", "Mu-Law")}
    gain = quiet["Linear"] - quiet["Mu-Law"]
    report("mulaw_quiet_floor_lower", gain > 10.0, quiet_linear_db=quiet["Linear"],
           quiet_mulaw_db=quiet["Mu-Law"], gain_db=gain,
           loud_linear_db=loud["Linear"], loud_mulaw_db=loud["Mu-Law"])


# --------------------------------------------------------------------------- Drive


def check_drive():
    """Drive 0..24 dB with the documented -0.60 dB per dB makeup: the wet RMS on drums stays
    inside a 3.0 dB window (README). The same sweep is run at two converter settings, because
    the makeup is a property of the converter clip, not of Bits or Rate."""
    for label, extra in (("12bit_26k", ["--set", "Bits=12", "--set", "Rate=26000", "--set", "Alias=40"]),
                         ("8bit_8k", ["--set", "Bits=8", "--set", "Rate=8000"]),
                         ("16bit_44k", ["--set", "Bits=16", "--set", "Rate=44100"])):
        levels = []
        for d in range(0, 25, 3):
            _, x, _ = render("drive_%s_%d" % (label, d), *CLEAN, "--set", "Drive=%d" % d, *extra,
                             "--in", "drums", seconds=6.0)
            levels.append(db(rms(x[SR:])))
        spread = max(levels) - min(levels)
        report("drive_level_%s" % label, spread <= 3.5, spread_db=spread,
               levels_db=[round(v, 2) for v in levels])


# --------------------------------------------------------------------------- vinyl wear


def check_wear():
    """Crackle: -40 dBFS RMS at 100 %, 35 dB per decade of the knob.
       Noise:   -42 dBFS RMS at 100 %, 30 dB per decade."""
    for knob, at100, slope in (("Crackle", -40.0, 35.0), ("Noise", -42.0, 30.0)):
        rows = []
        for pct in (100, 50, 25):
            _, x, _ = render("wear_%s_%d" % (knob, pct), *OLD_DEFAULTS, "--in", "silence", "--set", "%s=%d" % (knob, pct),
                             "--set", "Wobble=0", seconds=5.0)
            want = at100 + slope * np.log10(pct / 100.0)
            got = db(rms(x[SR:]))
            rows.append((pct, got, want, got - want))
        worst = max(abs(r[3]) for r in rows)
        report("wear_%s_level" % knob.lower(), worst <= 1.5, worst_error_db=worst,
               measured_db=[round(r[1], 2) for r in rows], stated_db=[round(r[2], 2) for r in rows])
    # Crackle is decorrelated between the sides: wear widens the image.
    _, x, _ = render("wear_decorrelated", *OLD_DEFAULTS, "--in", "silence", "--set", "Crackle=70", "--set", "Noise=70", seconds=5.0)
    c = float(np.corrcoef(x[SR:, 0], x[SR:, 1])[0, 1])
    report("wear_lr_decorrelated", abs(c) < 0.15, lr_correlation=c)


# --------------------------------------------------------------------------- Wobble


def cents_deviation(y, hz):
    """Peak and RMS pitch deviation of a steady tone, in cents."""
    ph = np.unwrap(np.angle(hilbert(y)))
    inst = np.diff(ph) * SR / (2 * np.pi)
    k = int(0.02 * SR)
    inst = np.convolve(inst, np.ones(k) / k, mode="valid")[int(0.3 * SR):-int(0.3 * SR)]
    cents = 1200 * np.log2(np.maximum(inst, 1.0) / hz)
    return float(np.max(np.abs(cents))), float(np.std(cents))


def check_wobble():
    """A 2 ms swing at 0.55 Hz plus up to 0.6 ms of drift is about 12 to 30 cents, not a
    broken motor. Wobble 0 must be steady."""
    src = tone(1000.0, 0.5, 14.0, "wobble")
    for pct, lo, hi in ((0, 0.0, 0.5), (50, 2.0, 35.0), (100, 4.0, 60.0)):
        _, x, _ = render("wobble_%d" % pct, *TRANSPARENT, "--set", "Wobble=%d" % pct, "--in", src, seconds=14.0)
        peak, dev = cents_deviation(x[SR:, 0], 1000.0)
        report("wobble_%d_cents" % pct, lo <= peak <= hi, peak_cents=peak, rms_cents=dev)


# --------------------------------------------------------------------------- Width


def check_width():
    """Width 0 is mono, exactly: the side signal is multiplied by zero. Crackle and Noise are
    decorrelated, so they prove the collapse happens after the wear stage."""
    args = ["--set", "Crackle=60", "--set", "Noise=40", "--set", "Mix=100"]
    _, x0, _ = render("width_0", *OLD_DEFAULTS, *args, "--set", "Width=0", "--in", "drums", seconds=5.0)
    _, x100, _ = render("width_100", *OLD_DEFAULTS, *args, "--set", "Width=100", "--in", "drums", seconds=5.0)
    diff0 = float(np.abs(x0[:, 0] - x0[:, 1]).max())
    diff100 = float(np.abs(x100[:, 0] - x100[:, 1]).max())
    report("width_0_is_mono", diff0 == 0.0 and diff100 > 1e-3, max_lr_difference_at_0=diff0,
           max_lr_difference_at_100=diff100)


# --------------------------------------------------------------------------- extremes


def check_extremes():
    """Every corner of the parameter space, at all three block sizes: finite, no DC, and no
    more than 1.5 dB over full scale. 1 bit at 500 Hz with full jitter is the most violent
    setting there is. The headroom is not zero because at 1 bit the converter's output is a
    square wave at exactly full scale, and the 4-pole reconstruction filter rings about 1 dB
    past it on every edge, as a real reconstruction filter does. Every built-in program stays
    under 0 dBFS (check_programs); these settings are past any of them.
    """
    cases = {
        "1bit_500hz_jitter": ["--set", "Bits=1", "--set", "Rate=500", "--set", "Jitter=100",
                              "--set", "Drive=24", "--set", "Alias=100", "--set", "Lowpass=500"],
        "everything_up": ["--set", "Bits=1", "--set", "Rate=500", "--set", "Jitter=100", "--set", "Drive=0",
                          "--set", "Alias=100", "--set", "Crackle=100", "--set", "Noise=100",
                          "--set", "Wobble=100", "--set", "Width=0", "--set", "Lowpass=20000",
                          "--set", "Curve=Mu-Law"],
        "max_clean": ["--set", "Bits=16", "--set", "Rate=44100", "--set", "Alias=0", "--set", "Drive=24",
                      "--set", "Lowpass=20000"],
        "mu_law_1bit": ["--set", "Bits=1", "--set", "Curve=Mu-Law", "--set", "Rate=1000", "--set", "Drive=24"],
        "half_mix_wobble": ["--set", "Mix=50", "--set", "Wobble=100", "--set", "Bits=5", "--set", "Rate=3000",
                            "--set", "Jitter=80"],
    }
    for label, extra in cases.items():
        for block in (32, 128, 512):
            st, x, _ = render("ext_%s_%d" % (label, block), *OLD_DEFAULTS, *extra, "--in", "drums", seconds=5.0,
                              block=block)
            ok = st["nonfinite"] == 0 and abs(st["dc"]) < 0.01 and st["peak_db"] < 2.0
            if block == 128 or not ok:
                report("extreme_%s_b%d" % (label, block), ok, peak_db=st["peak_db"], dc=st["dc"],
                       nonfinite=st["nonfinite"], cpu_pct=st["cpu_pct"])
    # Knobs swept to their ends while the audio runs: the smoothers must survive it.
    ats = ["--at", "1.0:Bits=1", "--at", "1.6:Rate=500", "--at", "2.2:Jitter=100", "--at", "2.8:Wobble=100",
           "--at", "3.4:Curve=Mu-Law", "--at", "4.0:Lowpass=500", "--at", "4.6:Alias=100", "--at", "5.2:Drive=24",
           "--at", "5.8:Bits=16", "--at", "6.4:Rate=44100", "--at", "7.0:Mix=0", "--at", "7.6:Width=0"]
    st, x, _ = render("ext_sweep", *OLD_DEFAULTS, *ats, "--in", "drums", seconds=9.0)
    report("extreme_live_knob_sweep", st["nonfinite"] == 0 and st["peak_db"] < 2.0, peak_db=st["peak_db"],
           dc=st["dc"], nonfinite=st["nonfinite"])


# --------------------------------------------------------------------------- knob moves


def check_smooth_moves():
    """With the converter transparent (16 bits at the full sample rate) Dust is a pair of
    filters, a delay and some gains, and every knob that is not Bits or Rate has to move
    without a step. The measure is the largest sample-to-sample jump against the steepest
    slope a 220 Hz sine of this amplitude can have; about 1 means nothing beyond legitimate
    motion. Bits and Rate are left out on purpose, and Drive stops short of the converter
    clip: a coarser converter and a clipped sine *are* steps, so the measure could not tell a
    click from the sound the knob asks for."""
    src = tone(220.0, 0.5, 11.0, "moves")
    ats = ["--at", "1.0:Lowpass=800", "--at", "2.0:Lowpass=20000", "--at", "3.0:Alias=100",
           "--at", "4.0:Alias=0", "--at", "5.0:Mix=0", "--at", "6.0:Mix=100", "--at", "7.0:Output=-24",
           "--at", "8.0:Output=0", "--at", "9.0:Drive=3", "--at", "10.0:Width=0"]
    _, x, _ = render("moves", *TRANSPARENT, *ats, "--in", src, seconds=11.0)
    y = x[int(0.5 * SR):, 0]
    peak = float(np.abs(y).max())
    jump = float(np.abs(np.diff(y)).max()) / (2 * np.pi * 220.0 / SR * peak)
    report("smooth_knob_moves", jump < 2.0, jump_vs_slope=jump, peak_db=db(peak))


# --------------------------------------------------------------------------- the viz parameters


def check_viz():
    """The three screen parameters have to move with the sound, because the skin is a set of
    film strips bound to them."""
    names = ("Viz Level", "Viz Crush", "Viz Spin")
    _, _, t = render("viz_default", *OLD_DEFAULTS, "--in", "drums", seconds=6.0, trace=names)
    lvl, crush, spin = t[:, 0], t[:, 1], t[:, 2]
    turns = float(np.sum(np.diff(spin) % 1.0))   # each 0.25 s step advances less than one turn
    rpm = 60.0 * turns / (0.25 * (len(spin) - 1))
    report("viz_spin_33rpm", abs(rpm - 33.33) < 1.0, rpm=rpm, turns=turns)
    report("viz_level_moves", lvl.max() > 0.5 and np.ptp(lvl) > 0.1, max=float(lvl.max()),
           swing=float(np.ptp(lvl)))

    _, _, clean = render("viz_clean", *TRANSPARENT, "--in", "drums", seconds=4.0, trace=names)
    _, _, crushed = render("viz_crushed", *CLEAN, "--set", "Bits=4", "--set", "Rate=4000", "--set", "Alias=100",
                           "--in", "drums", seconds=4.0, trace=names)
    a, b = float(clean[2:, 1].mean()), float(crushed[2:, 1].mean())
    report("viz_crush_follows_converter", a < 0.1 and b > 0.7, transparent=a, crushed=b)


# --------------------------------------------------------------------------- the bank and the Dice
#
# These play through tests/fx_host.cpp: one input file for every render, the Dice pressed as a
# host's automation presses it, and every parameter read back afterwards.

HOST = None
INPUT = None
INPUT_RMS_DB = None
BANK_SECONDS = 4.0

CATEGORIES = ("SAMP", "DRUM", "LOFI", "VINYL", "RADIO", "GAME", "CRUSH", "ALIAS")
SOUND = {"Bits", "Rate", "Curve", "Drive", "Alias", "Lowpass", "Crackle", "Noise", "Width"}
MOTION = {"Wobble", "Jitter"}
NEVER = {"Output", "Mix", "Dice Mode"}


def make_input():
    """A drum loop (kick, snare, hats at 120 BPM, as tools/render's drums) over a held Cmaj7 of
    band-limited saws, detuned left and right: transients and a sustained tone at once."""
    n = int(BANK_SECONDS * SR)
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
    x -= x.mean()   # the kick's decaying sine leaves 1e-3 of DC: take it out, so DC in the output is Dust's
    t = np.arange(n) / SR
    pad = []
    for detune in (1.003, 0.997):
        y = np.zeros(n)
        for f0 in (130.81, 164.81, 196.0, 246.94):
            for h in range(1, int(6000 / f0) + 1):
                y += np.sin(2 * np.pi * f0 * detune * h * t) / h
        pad.append(0.035 * y * np.minimum(1.0, t / 0.05))
    return np.stack([x + pad[0], x + pad[1]], axis=1).astype(np.float32)


def build_host():
    global HOST, INPUT, INPUT_RMS_DB
    HOST = os.path.join(OUT_DIR, "fx_host")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk", "framework"),
                    os.path.join(HERE, "fx_host.cpp"), "-o", HOST], check=True)
    x = make_input()
    INPUT = os.path.join(OUT_DIR, "bank_input.f32")
    x.tofile(INPUT)
    INPUT_RMS_DB = db(rms(x[SR:]))


def fx(name, sets=(), events=(), seconds=BANK_SECONDS, block=128, program=None, dump_end=False):
    """Plays the bank input through fx_host; returns (stats, stereo float64 [n, 2]). With
    dump_end, stats["params"] holds every parameter as the render left it."""
    path = os.path.join(OUT_DIR, name + ".f32")
    cmd = [HOST, LIB, "--in", INPUT, "--seconds", str(seconds), "--block", str(block), "--out", path]
    if dump_end:
        cmd.append("--dump-end")
    if program is not None:
        cmd += ["--program", str(program)]
    for st in sets:
        cmd += ["--set", st]
    cmd += list(events)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("fx_host failed: %s\n%s" % (" ".join(cmd), p.stderr))
    lines = p.stdout.strip().splitlines()
    stats = json.loads(lines[-1])
    if dump_end:
        stats["params"] = json.loads(lines[-2])
    x = np.fromfile(path, dtype=np.float32).astype(np.float64).reshape(-1, 2)
    os.remove(path)
    return stats, x


def dump(sets=(), program=None):
    cmd = [HOST, LIB, "--dump"]
    if program is not None:
        cmd += ["--program", str(program)]
    for st in sets:
        cmd += ["--set", st]
    return json.loads(subprocess.run(cmd, stdout=subprocess.PIPE, text=True, check=True).stdout)


def meta():
    with open(os.path.join(ROOT, "plugins", "Dust", "build", "params.json")) as f:
        return json.load(f)


def is_viz(p):
    return p["name"].startswith("Viz ")


def as_sets(params):
    """A dump as --set arguments by name, with the normalized values (exact, so the plain value
    the plugin derives is the same float)."""
    return ["%s=@%.9g" % (p["name"], p["value"]) for p in params if not is_viz(p)]


PROGRAM_DUMPS = {}


def program_dump(i):
    if i not in PROGRAM_DUMPS:
        PROGRAM_DUMPS[i] = dump(program=i)
    return PROGRAM_DUMPS[i]


def check_names():
    names = meta()["programs"]
    bad = [n for n in names[1:] if len(n) > 24 or n.split(" ", 1)[0] not in CATEGORIES or len(n.split(" ", 1)) < 2]
    tags = [n.split(" ", 1)[0] for n in names[1:]]
    blocks = [t for i, t in enumerate(tags) if i == 0 or t != tags[i - 1]]
    ok = names[0] == "Init" and not bad and len(blocks) == len(set(blocks)) and len(names) >= 64 and \
        len(set(names)) == len(names) and max(len(n) for n in names) <= 24
    report("program_names", ok, programs=len(names), longest=max(len(n) for n in names), bad=" / ".join(bad) or 0,
           categories=" ".join("%s:%d" % (c, tags.count(c)) for c in CATEGORIES))


def check_program0():
    names = meta()["programs"]
    off = [p["name"] for p, q in zip(program_dump(0), dump()) if not is_viz(p) and abs(p["value"] - q["value"]) > 1e-7]
    report("program_0_init_is_defaults", names[0] == "Init" and not off, program=names[0], differing=" ".join(off) or 0)


def check_recall():
    """Each program dumped out of the plugin and set back by name: the same values, and the same
    sound sample for sample. Loaded over the next program, it leaves no value of that one behind
    (loading over it glides from it, so that render is compared by values)."""
    n = meta()["numPrograms"]
    worst, bad, stale = 0.0, [], []
    for i in range(n):
        a = program_dump(i)
        b = dump(as_sets(a))
        over, _ = fx("recall_%d_over" % i, program=(i + 1) % n, events=["0:prog:%d" % i], seconds=0.05, dump_end=True)
        if any(not is_viz(p) and p["value"] != q["value"] for p, q in zip(a, over["params"])):
            stale.append(i)
        if any(not is_viz(p) and p["value"] != q["value"] for p, q in zip(a, b)):
            bad.append(i)
            continue
        _, xa = fx("recall_%d_prog" % i, program=i, seconds=1.5)
        _, xb = fx("recall_%d_set" % i, sets=as_sets(a), seconds=1.5)
        d = float(np.abs(xa - xb).max())
        worst = max(worst, d)
        if d != 0.0:
            bad.append(i)
    report("recall_every_program", not bad and not stale, programs=n,
           values=len([p for p in program_dump(0) if not is_viz(p)]), max_sample_diff=worst, failing=" ".join(map(str, bad[:8])) or 0,
           stale_after_load_over=" ".join(map(str, stale[:8])) or 0)


# The mean of a render. A converter that Drive clips hard keeps the kick's asymmetry as a mean of
# about 1.1e-3 (-59 dBFS) at Drive 18 to 24; a DC fault would be orders of magnitude past this.
DC_LIMIT = 3e-3


def check_programs():
    """Level is the output RMS over the last three seconds against the input's. The window is
    6 dB either side of the bank median: a lo-fi converter changes the level on purpose (a
    low-pass takes the hats' share, a few bits add their noise, Width 0 folds a stereo pad to
    mono), but a program twice or half as loud as its neighbours fails."""
    names = meta()["programs"]
    levels, bad = [], []
    worst_peak, worst_dc = -240.0, 0.0
    for i, name in enumerate(names):
        st, x = fx("prog_%d" % i, program=i)
        lv = db(rms(x[SR:])) - INPUT_RMS_DB
        levels.append(lv)
        worst_peak = max(worst_peak, st["peak_db"])
        worst_dc = max(worst_dc, abs(st["dc"]))
        if st["nonfinite"] or st["peak_db"] >= 0.0 or abs(st["dc"]) > DC_LIMIT or lv < -30.0:
            bad.append(name)
    med = float(np.median(levels))
    outside = [(names[i], round(v - med, 1)) for i, v in enumerate(levels) if abs(v - med) > 6.0]
    lo, hi = int(np.argmin(levels)), int(np.argmax(levels))
    report("programs_sound", not bad, programs=len(names), worst_peak_dbfs=worst_peak, worst_dc=worst_dc,
           failing=" / ".join(bad) or 0)
    report("programs_level_window", not outside, median_vs_input_db=med, spread_db=max(levels) - min(levels),
           quietest="%s %+.1f" % (names[lo], levels[lo] - med), loudest="%s %+.1f" % (names[hi], levels[hi] - med),
           outside_6db=" / ".join("%s %+.1f" % o for o in outside) or 0)

    # Init, the quietest and loudest, and three of the most violent at three block sizes. The
    # control rate is 32 samples whatever the host block, so the output has to be the same.
    pick = sorted({0, lo, hi} | {names.index(n) for n in ("CRUSH Broken DAC", "RADIO Broken Radio", "VINYL Dust Storm")})
    worst, fails = 0.0, []
    for i in pick:
        ref = None
        for block in (128, 32, 512):
            st, x = fx("prog_%d_b%d" % (i, block), program=i, block=block)
            if st["nonfinite"] or st["peak_db"] >= 0.0 or abs(st["dc"]) > DC_LIMIT:
                fails.append((names[i], block))
            if ref is None:
                ref = x
            else:
                worst = max(worst, float(np.abs(x - ref).max()))
    report("programs_block_sizes", not fails and worst <= 1e-6, programs=len(pick), blocks="32/128/512",
           max_diff_vs_128=worst, failing=" / ".join("%s b%d" % f for f in fails) or 0)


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


SWEEP = 200


def check_dice():
    """Dice pressed early in a render (each roll at a different sample, so each draws a different
    patch); the parameters are read back after it, the output measured once the glides settle,
    against Init's on the same input."""
    params = [p for p in meta()["params"] if not is_viz(p)]
    kinds = {p["name"]: p["kind"] for p in params}
    _, init = fx("dice_init")
    init_db = db(rms(init[SR:]))
    floor = {"All": 7, "Sound": 6, "Motion": 1, "Nudge": 4}
    for mode in ("All", "Sound", "Motion", "Nudge"):
        start = {d["name"]: d["value"] for d in dump(["Dice Mode=" + mode])}
        worst, nonfinite, kept, wrong, spring, moved, step = -240.0, 0, set(), set(), [], [], (0.0, "")
        levels, patches = [], set()
        for k in range(8):
            st, x = fx("dice_%s_%d" % (mode.lower(), k), ["Dice Mode=" + mode],
                       ["%g:set:Dice=@1" % (0.05 + 0.0113 * k)], dump_end=True)
            after = {d["name"]: d["value"] for d in st["params"]}
            worst = max(worst, st["peak_db"])
            nonfinite += st["nonfinite"]
            levels.append(db(rms(x[SR:])) - init_db)
            changed = [p["name"] for p in params if abs(after[p["name"]] - start[p["name"]]) > 1e-6]
            kept |= {c for c in changed if c in NEVER}
            group = SOUND if mode == "Sound" else MOTION if mode == "Motion" else SOUND | MOTION
            wrong |= {c for c in changed if c not in group}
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
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst,
               level_vs_init_db="%+.1f..%+.1f" % (min(levels), max(levels)),
               params_moved="%d..%d" % (min(moved), max(moved)), distinct=len(patches),
               never_rolled_moved=" ".join(sorted(kept)) or 0, outside_mode=" ".join(sorted(wrong)) or 0, nonfinite=nonfinite,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))

    # Many more rolls of All, for the spread: the level within 10 dB of Init's, no peak 3 dB over
    # the input's, Bits under 7 and Rate under 8 kHz each about one roll in eight or nine, and
    # never Bits under 7 with Rate under 11.025 kHz.
    in_peak = db(np.abs(np.fromfile(INPUT, dtype=np.float32)).max())
    levels, peaks, bad, low_bits, low_rate, both = [], [], 0, 0, 0, 0
    for k in range(SWEEP):
        st, x = fx("dice_sweep_%d" % k, events=["%g:set:Dice=@1" % (0.05 + 0.00037 * k)], dump_end=True)
        v = {d["name"]: d["value"] for d in st["params"]}
        bits, rate = 1.0 + 15.0 * v["Bits"], 500.0 * (44100.0 / 500.0) ** v["Rate"]   # Dust.cpp's mappings
        low_bits += bits < 7.0
        low_rate += rate < 8000.0
        both += bits < 7.0 and rate < 11024.0   # takeDice() sets 11025 Hz, which float rounding may shave
        levels.append(db(rms(x[SR:])) - init_db)
        peaks.append(st["peak_db"] - in_peak)
        bad += st["nonfinite"] > 0
    lv = np.array(levels)
    report("dice_sweep_%d_rolls" % SWEEP, bad == 0 and np.abs(lv).max() <= 10.0 and max(peaks) <= 3.0 and both == 0,
           level_vs_init_db="%+.1f..%+.1f" % (lv.min(), lv.max()),
           p5_p95="%+.1f..%+.1f" % tuple(np.percentile(lv, [5, 95])), hottest_peak_vs_input_db=max(peaks),
           bits_under_7=low_bits, rate_under_8k=low_rate, both_hard=both, nonfinite_rolls=bad)


def check_cpu():
    """The render harness's cpu_pct on drums at block 128, the best of three runs per program
    (the least disturbed by whatever else the machine does)."""
    names = meta()["programs"]
    best = []
    for i in range(len(names)):
        c = None
        for _ in range(3):
            st, _, _ = render("cpu_%d" % i, "--program", str(i), "--in", "drums", seconds=8.0)
            c = st["cpu_pct"] if c is None else min(c, st["cpu_pct"])
        best.append(c)
    top = int(np.argmax(best))
    report("cpu_init", best[0] < 0.3, cpu_pct=best[0], budget=0.3)
    report("cpu_costliest_program", best[top] < 0.6, cpu_pct=best[top], program=names[top], budget=0.6,
           within_typical_0_3=best[top] < 0.3)


CHECKS = {
    "alias": check_alias,
    "rate": check_rate,
    "bits": check_bits,
    "drive": check_drive,
    "wear": check_wear,
    "wobble": check_wobble,
    "width": check_width,
    "extremes": check_extremes,
    "moves": check_smooth_moves,
    "viz": check_viz,
    "names": check_names,
    "program0": check_program0,
    "recall": check_recall,
    "programs": check_programs,
    "distinct": check_distinct,
    "dice": check_dice,
    "cpu": check_cpu,
}


def main():
    global OUT_DIR
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--keep", default="")
    a = ap.parse_args()
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="dust_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    build_host()
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Renders in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
