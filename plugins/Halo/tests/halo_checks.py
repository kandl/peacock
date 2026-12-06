#!/usr/bin/env python3
"""Halo sound checks: renders through tools/render/render and measures the output.

Run from anywhere (numpy + scipy needed):
    .venv/bin/python -I plugins/Halo/tests/halo_checks.py [check ...] [--work DIR] [--base LIB]

Checks: calib, rt60, shimmer, alias, bound, freeze, density, zipper, detune, voices, sync, step,
sub, wake, artifacts (the DSP), and init, recall, programs, distinct, cpu, dice (the bank and the
Dice, through tests/fx_host.cpp on a fixed input). With no check named, all but calib run. Each
prints its numbers and PASS/FAIL against its bar. Renders go to --work (default: a temp dir),
never into the repo.

--base LIB also measures an older Halo build (one with the single Interval parameter) in the
artifacts and sub checks, for before/after numbers; its rows are printed, not judged.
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
from scipy import signal
from scipy.io import wavfile

HERE = os.path.dirname(os.path.abspath(__file__))
W = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
LIB = os.path.join(W, "plugins", "Halo", "build", "native", "halo.dylib")
RENDER = os.path.join(W, "tools", "render", "render")
SDK = os.path.join(W, "vendor", "mpc-plugin-builder-sdk")
FS = 44100
WORK = None
BASE = None          # --base: an older build, measured for comparison only
FAILS = []

# The DSP checks were written against the defaults before Init (Decay 6 s, Mod Depth 30 %): every
# render that selects no program starts from them, so each check measures what it always did.
BEFORE_INIT = ["Decay=6", "Mod Depth=30"]


def render(name, *args, sets=(), ats=(), seconds=8.0, inp="drums", in_len=None, program=None, block=128, lib=None):
    out = os.path.join(WORK, name + ".wav")
    cmd = [RENDER, lib or LIB, "--in", inp, "--seconds", str(seconds), "--block", str(block), "--out", out]
    if in_len is not None:
        cmd += ["--in-len", str(in_len)]
    if program is not None:
        cmd += ["--program", str(program)]
    else:
        sets = BEFORE_INIT + list(sets)
    for s in sets:
        cmd += ["--set", s]
    for a in ats:
        cmd += ["--at", a]
    cmd += list(args)
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode not in (0, 1):
        sys.exit("render failed: %s\n%s" % (" ".join(cmd), r.stderr))
    stats = json.loads(r.stdout.strip().splitlines()[-1])
    _, x = wavfile.read(out)
    return x.astype(np.float64), stats


def check(name, ok, detail):
    print("  %-4s %s: %s" % ("PASS" if ok else "FAIL", name, detail))
    if not ok:
        FAILS.append(name)


def db(x):
    return 10.0 * np.log10(np.maximum(x, 1e-30))


def energy_env(x, win=0.05):
    """Mean-square envelope (both channels) in windows of `win` seconds -> (times, dB)."""
    m = x[:, 0] ** 2 + x[:, 1] ** 2
    n = int(win * FS)
    k = len(m) // n
    e = m[: k * n].reshape(k, n).mean(axis=1) * 0.5
    return (np.arange(k) + 0.5) * win, db(e)


def band(x, lo, hi):
    sos = signal.butter(4, [lo, hi], btype="bandpass", fs=FS, output="sos")
    return signal.sosfiltfilt(sos, x, axis=0)


def rt60_from(x, t_stop, lo=None, hi=None):
    """RT60 from the Schroeder integral of the tail after t_stop, fitted between -5 and -35 dB."""
    y = x if lo is None else band(x, lo, hi)
    m = (y[:, 0] ** 2 + y[:, 1] ** 2)[int(t_stop * FS):]
    sch = np.cumsum(m[::-1])[::-1]
    sch_db = db(sch / sch[0])
    t = np.arange(len(m)) / FS
    sel = (sch_db <= -5) & (sch_db >= -35)
    if sel.sum() < 100:
        return float("nan")
    slope, _ = np.polyfit(t[sel], sch_db[sel], 1)
    return -60.0 / slope


def spectrum(x, t0, t1):
    seg = x[int(t0 * FS):int(t1 * FS)].mean(axis=1)
    w = np.hanning(len(seg))
    sp = np.abs(np.fft.rfft(seg * w)) ** 2
    f = np.fft.rfftfreq(len(seg), 1.0 / FS)
    return f, sp


def band_energy(f, sp, fc, rel=0.03):
    sel = (f > fc * (1 - rel)) & (f < fc * (1 + rel))
    return sp[sel].sum()


# --------------------------------------------------------------------------- checks

def c_calib():
    """Tank energy gain A and shimmer energy per climb, for the constants in Halo.cpp."""
    print("calib: tank energy gain A (300-1500 Hz) and shimmer rung ratio")
    flat = ["Hi Damp=18000", "Low Cut=20", "Diffusion=0", "Mix=100", "Mod Depth=0", "Shimmer=0", "Pre-Delay=1"]
    for decay, size in [(2, 70), (6, 70), (30, 70), (6, 0), (6, 100)]:
        x, _ = render("calib_%g_%g" % (decay, size), sets=flat + ["Decay=%g" % decay, "Size=%g" % size],
                      inp="noise", in_len=0.5, seconds=min(4 + decay * 1.6, 60))
        f, sp_out = spectrum(x, 0, len(x) / FS)
        # input: 0.5 s of white noise at 0.2 peak (uniform) per channel -> mean square 0.2^2/3
        e_in = (0.2 ** 2 / 3.0) * 0.5 * FS
        seg = x.copy()
        e_out = (band(seg, 300, 1500) ** 2).sum(axis=0).mean()
        e_in_band = e_in * (1500 - 300) / (FS / 2)
        lm = 4643.0 * 0.2 * 5 ** (size / 100.0) / FS
        g2 = np.exp(-2 * 6.9078 / decay * lm)
        print("    decay %4.1f s size %3d%%: A_meas %.3f   1/(1-g^2) %.3f   ratio %.3f"
              % (decay, size, e_out / e_in_band, 1 / (1 - g2), (e_out / e_in_band) * (1 - g2)))
    # Rungs with a noise band (the shifter's two taps add with random phase, as on a real tail).
    noise = os.path.join(WORK, "band_300_450.wav")
    rng = np.random.default_rng(1)
    n = band(rng.standard_normal((FS, 2)), 300, 450)
    wavfile.write(noise, FS, (0.3 * n / np.abs(n).max()).astype(np.float32))
    for shim in (40, 100):
        x, _ = render("calib_rung_%d" % shim, sets=flat + ["Decay=6", "Shimmer=%d" % shim, "Voice A=Oct Up"],
                      inp=noise, seconds=14)
        e = [(band(x, 300 * 2 ** k, 450 * 2 ** k) ** 2).sum() for k in range(4)]
        print("    shimmer %3d%%: rung energy ratios (noise band 300-450 Hz) %.3f %.3f %.3f  (target rho %.2f)"
              % (shim, e[1] / e[0], e[2] / e[1], e[3] / e[2], 0.9 * shim / 100))


def c_rt60():
    print("rt60: measured RT60 vs Decay (Shimmer 0, Mix 100, noise burst)")
    for decay in (2.0, 10.0):
        x, _ = render("rt60_%g" % decay, sets=["Shimmer=0", "Mix=100", "Decay=%g" % decay],
                      inp="noise", in_len=1.0, seconds=1.0 + decay * 1.5)
        mid = rt60_from(x, 1.05, 500, 2000)
        broad = rt60_from(x, 1.05)
        check("RT60 at Decay %g s" % decay, abs(mid / decay - 1) < 0.15,
              "500-2000 Hz %.2f s (%.0f %% of setting), broadband %.2f s" % (mid, 100 * mid / decay, broad))
    x, _ = render("rt60_flat10", sets=["Shimmer=0", "Mix=100", "Decay=10", "Hi Damp=18000", "Low Cut=20"],
                  inp="noise", in_len=1.0, seconds=16)
    print("    Decay 10 s, Hi Damp 18 kHz, Low Cut 20 Hz: 125-250 Hz %.2f s, 500-2k %.2f s, 4-8k %.2f s"
          % (rt60_from(x, 1.05, 125, 250), rt60_from(x, 1.05, 500, 2000), rt60_from(x, 1.05, 4000, 8000)))
    x, _ = render("rt60_default", sets=["Shimmer=0", "Mix=100"], inp="noise", in_len=1.0, seconds=10)
    print("    Decay 6 s, defaults (Hi Damp 7 kHz, Low Cut 120 Hz): 60-120 Hz %.2f s, 125-250 Hz %.2f s, 500-2k %.2f s, 3-6k %.2f s, 7-12k %.2f s"
          % (rt60_from(x, 1.05, 60, 120), rt60_from(x, 1.05, 125, 250), rt60_from(x, 1.05, 500, 2000),
             rt60_from(x, 1.05, 3000, 6000), rt60_from(x, 1.05, 7000, 12000)))


def c_shimmer():
    print("shimmer: Oct Up with a 440 Hz sine, energy in the tail at 2x and 4x")
    for shim in (40, 100):
        x, _ = render("shim_oct_%d" % shim, sets=["Mix=100", "Shimmer=%d" % shim], inp="sine:440", in_len=2.0, seconds=10)
        f, sp = spectrum(x, 3.0, 8.0)
        e1, e2, e4 = (band_energy(f, sp, 440 * k) for k in (1, 2, 4))
        floor = np.median(sp[(f > 300) & (f < 4000)]) * (440 * 0.06) / (f[1] - f[0])
        check("Oct Up %d%%: 2x and 4x present" % shim, e2 > 100 * floor and e4 > 100 * floor,
              "tail 3-8 s: E(880)/E(440) %+.1f dB, E(1760)/E(440) %+.1f dB, 1760 Hz %.0f dB above the median floor"
              % (db(e2 / e1), db(e4 / e1), db(e4 / floor)))
    for intv, ratios in [("5th Up", (1.4983, 2.2449)), ("Oct Dn", (0.5, 0.25)), ("2 Oct Up", (4.0,)), ("Oct+5 Up", (2.9966,)),
                         ("4th Up", (1.3348, 1.7818)), ("4th Dn", (0.7492,)), ("5th Dn", (0.6674, 0.4454)), ("2 Oct Dn", (0.25,))]:
        x, _ = render("shim_%s" % intv.replace(" ", "").replace("+", "p"), sets=["Mix=100", "Shimmer=60", "Voice A=" + intv],
                      inp="sine:440", in_len=2.0, seconds=10)
        f, sp = spectrum(x, 3.0, 8.0)
        e1 = band_energy(f, sp, 440)
        print("    %-8s " % intv + "  ".join("E(%.0f)/E(440) %+.1f dB" % (440 * r, db(band_energy(f, sp, 440 * r, 0.02) / e1)) for r in ratios))


def c_alias():
    print("alias: Hi Damp 18 kHz, Shimmer 100 %, high sines; the shifted copy of f would fold back to fs - r f")
    for voice, r, hz in (("Oct Up", 2, 15000), ("Oct Up", 2, 19000), ("2 Oct Up", 4, 7000), ("2 Oct Up", 4, 9000),
                         ("Oct+5 Up", 3, 9000)):
        x, _ = render("alias_%s_%d" % (voice.replace(" ", "").replace("+", "p"), hz),
                      sets=["Mix=100", "Shimmer=100", "Hi Damp=18000", "Decay=6", "Voice A=" + voice],
                      inp="sine:%d" % hz, in_len=2.0, seconds=8)
        f, sp = spectrum(x, 0.5, 6.0)
        e_in = band_energy(f, sp, hz, 0.01)
        alias = FS - r * hz
        e_al = band_energy(f, sp, alias, 0.02)
        check("%s, alias of %d Hz" % (voice, hz), db(e_al / e_in) < -40,
              "energy at the fold-back %d Hz is %.1f dB below the %d Hz tail" % (alias, -db(e_al / e_in), hz))


def c_bound():
    print("bound: Shimmer 100 %, Decay 30 s, 60 s renders (Low Cut 20 Hz and Mod Depth 0 for the pairs:")
    print("       the settings where a zero-shift path round two voices has the most to ring on)")
    cases = [(v, ["Voice A=" + v]) for v in ("Oct Up", "5th Up", "Oct+5 Up", "2 Oct Up", "Oct Dn", "Detune", "4th Up",
                                              "4th Dn", "5th Dn", "Oct+5 Dn", "2 Oct Dn")]
    cases += [("%s + %s" % (a, b), ["Voice A=" + a, "Voice B=" + b, "A/B Mix=50", "Low Cut=20", "Mod Depth=0"])
              for a, b in (("Oct Up", "Oct Dn"), ("5th Up", "5th Dn"), ("4th Up", "4th Dn"), ("2 Oct Up", "2 Oct Dn"),
                           ("Oct Up", "2 Oct Dn"), ("Oct Up", "Detune"))]
    cases += [("Oct Up + Oct Dn, Step 1/8", ["Voice A=Oct Up", "Voice B=Oct Dn", "A/B Mix=50", "Step=1/8"])]
    for label, sets in cases:
        for inp, in_len in (("chord", 6.0), ("drums", None)):
            x, st = render("bound_%s_%s" % ("".join(c for c in label if c.isalnum()), inp),
                           sets=["Shimmer=100", "Decay=30", "Size=100", "Mix=100"] + sets,
                           inp=inp, in_len=in_len, seconds=60)
            t, e = energy_env(x, 1.0)
            late, mid = e[-10:].max(), e[20:30].max()
            ok = st["nonfinite"] == 0 and st["peak_db"] < -0.9 and (late - mid) < 3.0
            check("%s / %s" % (label, inp), ok,
                  "peak %.1f dBFS, rms 20-30 s %.1f dB, 50-60 s %.1f dB (growth %+.1f dB)" % (st["peak_db"], mid, late, late - mid))


def c_freeze():
    print("freeze: chord into the tank, Freeze on at 3 s, input stops at 4 s, 25 s render")
    for label, sets in (("former defaults", []), ("Shimmer 0", ["Shimmer=0"]), ("Shimmer 100", ["Shimmer=100"]),
                        ("Detune 70", ["Voice A=Detune", "Shimmer=70"]), ("Oct Dn 60", ["Voice A=Oct Dn", "Shimmer=60"]),
                        ("Hi Damp 1 kHz", ["Hi Damp=1000"]),
                        ("Oct Up + Oct Dn 60", ["Voice B=Oct Dn", "A/B Mix=50", "Shimmer=60"]),
                        ("5th Up + Detune 70", ["Voice A=5th Up", "Voice B=Detune", "A/B Mix=50", "Shimmer=70"]),
                        ("Oct Up + 5th Up, Step 1/4", ["Voice B=5th Up", "A/B Mix=40", "Shimmer=60", "Step=1/4"])):
        x, st = render("freeze_" + "".join(c for c in label if c.isalnum()), sets=["Mix=100"] + sets, ats=["3:Freeze=1"],
                       inp="chord", in_len=4.0, seconds=25)
        # The bar is on 2 s windows: the level the ear follows. 0.5 s windows also show the
        # beating between the few tank modes that hold each partial; printed, not judged.
        t, e = energy_env(x, 2.0)
        hold = e[(t > 5.0) & (t < 25.0)]
        span = hold.max() - hold.min()
        t5, e5 = energy_env(x, 0.5)
        hold5 = e5[(t5 > 5.0) & (t5 < 25.0)]
        ref = e5[(t5 > 3.5) & (t5 < 4.0)].mean()
        f, sp = spectrum(x, 5, 7)
        f2, sp2 = spectrum(x, 22, 24)
        cen = lambda f, s: (f * s).sum() / s.sum()
        check("freeze hold, " + label, span < 3.0 and st["nonfinite"] == 0,
              "level 5-25 s in 2 s windows spans %.2f dB (%+.1f..%+.1f dB vs 3.5-4 s; 0.5 s windows span %.2f dB); "
              "centroid %.0f Hz -> %.0f Hz" % (span, hold.min() - ref, hold.max() - ref, hold5.max() - hold5.min(),
                                               cen(f, sp), cen(f2, sp2)))
    x, _ = render("freeze_release", sets=["Mix=100"], ats=["3:Freeze=1", "10:Freeze=0"], inp="chord", in_len=4.0, seconds=20)
    print("    release at 10 s: RT60 after release %.2f s (Decay 6 s)" % rt60_from(x, 10.1, 500, 2000))


def ned(x, win_ms=20):
    """Normalised echo density (Abel & Huang) of a mono signal per window, 1 = Gaussian."""
    n = int(win_ms * FS / 1000)
    hop = n // 2
    out_t, out_v = [], []
    for s in range(0, len(x) - n, hop):
        seg = x[s:s + n] * np.hanning(n)
        sd = np.sqrt((seg ** 2).sum() / (np.hanning(n) ** 2).sum())
        w = np.hanning(n)
        frac = (w * (np.abs(x[s:s + n]) > sd)).sum() / w.sum()
        out_t.append((s + n / 2) / FS)
        out_v.append(frac / 0.3173)
    return np.array(out_t), np.array(out_v)


def c_density():
    print("density: click at 0.1 s, Mix 100 %, normalised echo density (1.0 = Gaussian noise)")
    # The 20 ms NED of stationary noise itself dips to about 0.85 (estimator noise), so the bar
    # is on NED averaged over 50 ms (5 windows): noise stays above 0.9 there, while discrete
    # echoes or a sparse first trip sit near 0.5.
    rng = np.random.default_rng(3)
    sos = signal.butter(4, 7000, fs=FS, output="sos")
    _, vn = ned(signal.sosfilt(sos, rng.standard_normal(int(1.5 * FS))))
    print("    reference, Gaussian noise low passed at 7 kHz: 20 ms min %.2f, 50 ms mean min %.2f"
          % (vn[10:-10].min(), np.convolve(vn[10:-10], np.ones(5) / 5, mode="valid").min()))
    for size in (0, 35, 70, 100):
        x, _ = render("click_%d" % size, sets=["Mix=100", "Shimmer=0", "Size=%d" % size], inp="click", seconds=3)
        worst = []
        for ch in (0, 1):
            t, v = ned(x[:, ch])
            sel = (t > 0.2) & (t < 1.5)
            worst.append((np.convolve(v[sel], np.ones(5) / 5, mode="valid").min(), v[sel].min()))
        t, v = ned(x[:, 0])
        check("echo density Size %d%%" % size, min(w[0] for w in worst) > 0.8,
              "from 100 ms after the click, 50 ms mean NED min %.2f (20 ms windows min %.2f); first t with NED > 0.9: %.0f ms"
              % (min(w[0] for w in worst), min(w[1] for w in worst), 1000 * (t[np.argmax(v > 0.9)] - 0.1)))


def clickiness(x, t, guard=0.05):
    """Largest high-passed (>10 kHz) sample in a +-guard window around t, relative to the rest."""
    sos = signal.butter(4, 10000, btype="highpass", fs=FS, output="sos")
    h = np.abs(signal.sosfilt(sos, x.mean(axis=1)))
    i0, i1 = int((t - guard) * FS), int((t + 0.25) * FS)
    near = h[i0:i1].max()
    ref = np.percentile(h[int(1.0 * FS):], 99.9)
    return db(near ** 2 / ref ** 2)


def c_zipper():
    print("zipper: parameter jumps while a chord plays (Hi Damp 18 kHz so a click would show above 10 kHz)")
    base = ["Hi Damp=18000", "Mix=100"]
    cases = [
        ("Size 70->10->100", ["3:Size=10", "5:Size=100"], [3, 5]),
        ("Decay 6->30->0.3", ["3:Decay=30", "5:Decay=0.3"], [3, 5]),
        ("Shimmer 40->100->0", ["3:Shimmer=100", "5:Shimmer=0"], [3, 5]),
        ("Voice A Oct Up->Oct Dn->Detune", ["3:Voice A=Oct Dn", "5:Voice A=Detune"], [3, 5]),
        ("Voice B 2 Oct Up->2 Oct Dn at A/B 50", ["0:A/B Mix=50", "0:Voice B=2 Oct Up", "3:Voice B=2 Oct Dn", "5:Voice B=Detune"], [3, 5]),
        ("A/B Mix 0->100->30", ["3:A/B Mix=100", "5:A/B Mix=30"], [3, 5]),
        ("Pre-Delay 20->500->1", ["3:Pre-Delay=500", "5:Pre-Delay=1"], [3, 5]),
        ("Sync on, Division 1/16->1/2", ["3:Sync=1", "5:Division=1/2"], [3, 5]),
        ("Step Off->1/8->1/2", ["0:Shimmer=80", "3:Step=1/8", "5:Step=1/2"], [3, 5]),
        ("Freeze on 3 s, off 5 s", ["3:Freeze=1", "5:Freeze=0"], [3, 5]),
        ("Hi Damp 18k->1k, Low Cut 20->1000", ["3:Hi Damp=1000", "5:Low Cut=1000"], [3, 5]),
        ("Diffusion 75->0->100, Width 100->0", ["3:Diffusion=0", "5:Diffusion=100", "5:Width=0"], [3, 5]),
        ("Mix 35->100->0, Output 0->-24", ["3:Mix=0", "5:Output=-24"], [3, 5]),
    ]
    for label, ats, times in cases:
        x, st = render("zip_" + "".join(c for c in label if c.isalnum()), sets=base, ats=ats, inp="chord", seconds=7)
        worst = max(clickiness(x, t) for t in times)
        check("no click: " + label, worst < 6.0 and st["nonfinite"] == 0,
              "max >10 kHz level near the changes is %+.1f dB vs the 99.9th percentile elsewhere" % worst)


def c_detune():
    print("detune: 440 Hz sine, Mix 100 %, Mod Depth 0, the tail around 440 Hz per channel")
    def spec(x, ch, t0, t1):
        seg = x[int(t0 * FS):int(t1 * FS), ch]
        n = 1 << 21                                   # zero padded: 0.02 Hz bins
        sp = np.abs(np.fft.rfft(seg * np.hanning(len(seg)), n)) ** 2
        f = np.fft.rfftfreq(n, 1.0 / FS)
        return f, sp
    def glide(x, ch):
        """Shift in Hz that best lines up the 2.5-5.5 s spectrum with the 5.5-8.5 s one."""
        f, a = spec(x, ch, 2.5, 5.5)
        _, b = spec(x, ch, 5.5, 8.5)
        sel = (f > 420) & (f < 460)
        a, b = a[sel] / a[sel].sum(), b[sel] / b[sel].sum()
        df = f[1] - f[0]
        lags = np.arange(-int(4 / df), int(4 / df) + 1)
        score = [np.dot(a[max(0, -k):len(a) - max(0, k)], b[max(0, k):len(b) - max(0, -k)]) for k in lags]
        return lags[int(np.argmax(score))] * df
    def ratio(f, sp, hz):
        e = lambda c: sp[(f > c - 0.5) & (f < c + 0.5)].sum()
        return db(e(hz) / e(440.0))
    res = {}
    for label, sets in (("Shimmer 0", ["Shimmer=0"]), ("Detune 70", ["Voice A=Detune", "Shimmer=70"])):
        # Mod Depth 0: the line modulation's own Doppler sidebands would hide the copies.
        x, _ = render("detune_" + label.replace(" ", ""), sets=["Mix=100", "Mod Depth=0"] + sets,
                      inp="sine:440", in_len=2.0, seconds=10)
        row = []
        for ch in (0, 1):
            f, sp = spec(x, ch, 2.5, 8.5)
            row.append((glide(x, ch), ratio(f, sp, 442.04), ratio(f, sp, 437.97)))
        res[label] = row
        print("    %-10s " % label + "   ".join("%s: glide %+.2f Hz, E(+8 ct)/E(440) %+.1f dB, E(-8 ct)/E(440) %+.1f dB"
                                             % ("LR"[ch], *row[ch]) for ch in (0, 1)))
    d, z = res["Detune 70"], res["Shimmer 0"]
    worst = max(abs(r[0]) for r in d)
    check("Detune: no glide", worst < 0.3, "the tail's spectrum moves %.2f Hz (%.1f cents) between 2.5-5.5 s and 5.5-8.5 s"
          % (worst, 1200 * np.log2((440 + worst) / 440)))
    lift_l, lift_r = d[0][1] - z[0][1], d[1][2] - z[1][2]
    check("Detune: copies at +8 cents (L) and -8 cents (R)", lift_l > 3 and lift_r > 3,
          "vs Shimmer 0: L +8 cents %+.1f dB, R -8 cents %+.1f dB" % (lift_l, lift_r))


# --------------------------------------------------------------------------- voices, tempo, artifacts

def legacy(sets):
    """The same settings for a --base build: Voice A was Interval, with the old choice names."""
    names = {"5th Up": "Fifth", "Oct+5 Up": "Oct+5th", "2 Oct Up": "2 Oct"}
    out = []
    for s in sets:
        if s.startswith("Voice A="):
            v = s.split("=", 1)[1]
            s = "Interval=" + names.get(v, v)
        out.append(s)
    return out


def c_voices():
    print("voices: A Oct Up, B Oct Dn, a 440 Hz sine for 2 s, Shimmer 30 %, Mix 100 %, Mod Depth 0;")
    print("        energy in half-octave bands round each rung while the sine plays (0.5-2 s: the first climbs)")
    def bands(x, t0, t1):
        seg = x[int(t0 * FS):int(t1 * FS)]
        return {h: (band(seg, h * 2 ** -0.25, h * 2 ** 0.25) ** 2).sum() for h in (110, 220, 440, 880, 1760)}
    rows = {}
    for mix in (0, 50, 100):
        x, _ = render("voices_%d" % mix, sets=["Mix=100", "Shimmer=30", "Mod Depth=0", "Voice A=Oct Up",
                                                "Voice B=Oct Dn", "A/B Mix=%d" % mix],
                      inp="sine:440", in_len=2.0, seconds=6)
        rows[mix] = bands(x, 0.5, 2.0)
        late = bands(x, 3.0, 6.0)
        print("    A/B Mix %3d %%: %s   (3-6 s: %s)" % (mix, "  ".join("%d Hz %5.1f dB" % (h, db(v)) for h, v in rows[mix].items()),
                                                    "  ".join("%5.1f" % db(v) for v in late.values())))
    check("A/B Mix 0 %: voice A alone (up)", db(rows[0][880] / rows[0][220]) > 25,
          "880 Hz is %.1f dB above 220 Hz" % db(rows[0][880] / rows[0][220]))
    check("A/B Mix 100 %: voice B alone (down)", db(rows[100][220] / rows[100][880]) > 25,
          "220 Hz is %.1f dB above 880 Hz" % db(rows[100][220] / rows[100][880]))
    # Equal power: at 50 % each voice gets half the energy it has alone, -3 dB.
    da, dbb = db(rows[50][880] / rows[0][880]), db(rows[50][220] / rows[100][220])
    check("A/B Mix 50 %: up and down at once, each 3 dB under its solo level (equal power)",
          abs(da + 3) < 1.5 and abs(dbb + 3) < 1.5, "880 Hz %+.1f dB vs A alone, 220 Hz %+.1f dB vs B alone" % (da, dbb))


def onset(x, thresh=0.01):
    return np.argmax(np.abs(x).max(axis=1) > thresh) / FS


def c_sync():
    print("sync: a click at 0.1 s, Mix 100 %, Shimmer 0: when the wet starts (the onset blend has no delay of its own)")
    cases = [("Sync Off, Pre-Delay 250 ms", ["Pre-Delay=250"], 120, 0.250),
             ("Sync, 1/8 at 120 BPM", ["Sync=1", "Division=1/8"], 120, 0.250),
             ("Sync, 1/4 at 90 BPM", ["Sync=1", "Division=1/4"], 90, 60.0 / 90),
             ("Sync, 1/16T at 140 BPM", ["Sync=1", "Division=1/16T"], 140, 60.0 / 140 / 6),
             ("Sync, 1/8D at 100 BPM", ["Sync=1", "Division=1/8D"], 100, 0.75 * 60.0 / 100),
             ("Sync, 1/1 at 120 BPM", ["Sync=1", "Division=1/1"], 120, 2.0),
             ("Sync, 2/1 at 120 BPM (clamped to 2 s)", ["Sync=1", "Division=2/1"], 120, 2.0)]
    for label, sets, bpm, want in cases:
        x, _ = render("sync_" + "".join(c for c in label if c.isalnum()), "--bpm", str(bpm),
                      sets=["Mix=100", "Shimmer=0"] + sets, inp="click", seconds=want + 0.6)
        got = onset(x) - 0.1
        check(label, abs(got - want) < 0.001, "wet starts %.2f ms after the click (want %.2f ms)" % (1000 * got, 1000 * want))


def rung_onsets(x, f0, ratio, ks, thresh_db=-20.0, smooth=0.02):
    """Time each rung (f0 * ratio^k) first comes within thresh_db of its own peak (20 ms mean square)."""
    y = x.mean(axis=1)
    n = int(smooth * FS)
    out = []
    for k in ks:
        fc = f0 * ratio ** k
        sos = signal.butter(4, [fc * 0.94, fc * 1.06], btype="bandpass", fs=FS, output="sos")
        e = np.convolve(signal.sosfiltfilt(sos, y) ** 2, np.ones(n) / n, mode="same")
        out.append(np.argmax(e > e.max() * 10 ** (thresh_db / 10)) / FS)
    return out


def c_step():
    print("step: a 60 ms burst (3 notes, the mean is judged), Mix 100 %, Shimmer 100 %, Decay 2 s, Mod Depth 0:")
    print("      when each climb arrives (where its band first comes within 20 dB of its own peak). A short")
    print("      Decay keeps each rung a pulse; with a long one a rung keeps growing and its onset drifts late.")
    cases = [("Step Off", ["Voice A=Oct Up"], 120, None, 2.0, 1.0),
             ("Oct Up, Step 1/8 at 120 BPM", ["Voice A=Oct Up", "Step=1/8"], 120, 0.25, 2.0, 1.0),
             ("Oct Up, Step 1/4 at 100 BPM", ["Voice A=Oct Up", "Step=1/4"], 100, 0.6, 2.0, 1.0),
             ("Oct Up, Step 1/4 at 120 BPM, Size 0", ["Voice A=Oct Up", "Step=1/4", "Size=0"], 120, 0.5, 2.0, 1.0),
             ("Oct Up, Step 1/4 at 120 BPM, Size 100", ["Voice A=Oct Up", "Step=1/4", "Size=100"], 120, 0.5, 2.0, 1.0),
             ("5th Up, Step 1/4D at 120 BPM", ["Voice A=5th Up", "Step=1/4D"], 120, 0.75, 1.49830708, 1.0),
             ("Oct Dn, Step 1/4 at 120 BPM", ["Voice A=Oct Dn", "Step=1/4"], 120, 0.5, 0.5, 2.0)]
    for label, sets, bpm, want, ratio, octave in cases:
        gaps = []
        for f0 in (330.0, 440.0, 523.25):
            x, _ = render("step_%s_%d" % ("".join(c for c in label if c.isalnum()), f0), "--bpm", str(bpm),
                          sets=["Mix=100", "Shimmer=100", "Mod Depth=0", "Decay=2"] + sets,
                          inp="sine:%g" % (f0 * octave), in_len=0.06, seconds=4)
            gaps.append(np.diff(rung_onsets(x, f0 * octave, ratio, (0, 1, 2))))
        g = np.mean(gaps, axis=0)
        detail = "climbs %s ms apart, %.0f on average" % (", ".join("%.0f" % (1000 * v) for v in g), 1000 * g.mean())
        if want is None:
            print("    %s: %s (the loop's own time)" % (label, detail))
        else:
            # The mean of the two climbs is judged: one climb's onset moves with its envelope's
            # shape (a down shift stretches a burst, an up shift squeezes it), by up to ~40 ms.
            check(label, abs(g.mean() - want) < 0.03 and np.all(np.abs(g - want) < 0.05),
                  detail + " (want %.0f ms: mean within 30, each within 50)" % (1000 * want))


def c_sub():
    print("sub: falling voices, Shimmer 100 %, Decay 30 s, Low Cut 20 Hz (the tank keeps every low), chord for 6 s;")
    print("     share of the tail per octave. A pile-up is the bottom octave taking over as the tail goes on")
    print("     (the base build's Oct Dn: 20-40 Hz -11 dB of the tail at 6-10 s, -6 dB and the loudest at 20-30 s).")
    octaves = ((20, 40), (40, 80), (80, 160), (160, 320), (320, 640), (640, 1280), (1280, 20000))
    def shares(x, t0, t1):
        seg = x[t0 * FS:t1 * FS]
        tot = (seg ** 2).sum()
        return [db((band(seg, a, b) ** 2).sum() / tot) for a, b in octaves]
    def measure(name, sets, lib=None):
        x, st = render(name, sets=["Mix=100", "Shimmer=100", "Decay=30", "Low Cut=20", "Size=100"] + sets,
                       inp="chord", in_len=6.0, seconds=30, lib=lib)
        early, late = shares(x, 6, 10), shares(x, 20, 30)
        print("    %-9s 20-30 s: %s" % (name[4:], "  ".join("%d-%d %5.1f" % (a, b, v) for (a, b), v in zip(octaves, late))))
        return early, late, st
    for v in ("Oct Dn", "5th Dn", "Oct+5 Dn", "2 Oct Dn"):
        early, late, st = measure("sub_" + v.replace(" ", "").replace("+", "p"), ["Voice A=" + v])
        top = octaves[int(np.argmax(late))]
        check("%s: no sub-bass pile-up" % v,
              max(early[0], late[0]) < -20 and top[0] >= 80 and st["nonfinite"] == 0,
              "20-40 Hz is %.1f dB of the tail at 6-10 s, %.1f dB at 20-30 s; loudest octave %d-%d Hz"
              % (early[0], late[0], *top))
    if BASE:
        early, late, _ = measure("sub_base_OctDn", legacy(["Voice A=Oct Dn"]), lib=BASE)
        print("    base build, Oct Dn: 20-40 Hz is %.1f dB of the tail at 6-10 s, %.1f dB at 20-30 s" % (early[0], late[0]))


def c_wake():
    print("wake: a silent voice is not run; when it comes back it must not play what it heard before")
    print("      (B Oct Dn alone with a 440 Hz sine for 1 s, Decay 0.5 s; B silent from 1.5 s; back at 4 s,")
    print("      when the tank has long been silent; any 220 Hz then would be B's old ring)")
    x, st = render("wake", sets=["Mix=100", "Shimmer=50", "Decay=0.5", "Voice A=Oct Up", "Voice B=Oct Dn", "A/B Mix=100",
                                 "Diffusion=0"],
                   ats=["1.5:A/B Mix=0", "4:A/B Mix=100"], inp="sine:440", in_len=1.0, seconds=5)
    on = (band(x[int(0.5 * FS):int(1.0 * FS)], 200, 240) ** 2).mean()
    late = (band(x[int(4.0 * FS):int(5.0 * FS)], 200, 240) ** 2).mean()
    check("woken voice B plays nothing from before", db(late / on) < -90 and st["nonfinite"] == 0,
          "220 Hz after the wake is %.0f dB under 220 Hz while the sine played" % db(late / on))

def rung_metrics(y, fc, t0=3.0, t1=8.0):
    """For the partial near fc in y (mono): core = energy within 4 Hz of fc / within 100 Hz;
    rough = level modulation 15-100 Hz (dB re full modulation); line = strongest line of the
    level-modulation spectrum (2-100 Hz) over its median (dB): high means periodic."""
    seg = y[int(t0 * FS):int(t1 * FS)]
    sp = np.abs(np.fft.rfft(seg * np.hanning(len(seg)))) ** 2
    f = np.fft.rfftfreq(len(seg), 1.0 / FS)
    core = sp[np.abs(f - fc) <= 4].sum() / sp[np.abs(f - fc) <= 100].sum()
    sos = signal.butter(4, [max(fc - 100, 20), fc + 100], btype="bandpass", fs=FS, output="sos")
    e = np.abs(signal.hilbert(signal.sosfiltfilt(sos, y)))[int(t0 * FS):int(t1 * FS)]
    m = e / e.mean() - 1.0
    s2 = signal.butter(2, [15, 100], btype="bandpass", fs=FS, output="sos")
    rough = db(np.mean(signal.sosfiltfilt(s2, m) ** 2))
    msp = np.abs(np.fft.rfft(m * np.hanning(len(m)))) ** 2
    mf = np.fft.rfftfreq(len(m), 1.0 / FS)
    sel = (mf > 2) & (mf < 100)
    return core, rough, db(msp[sel].max() / np.median(msp[sel]))


def flatness(x, t0=3.0, t1=8.0, lo=300, hi=6000):
    f, p = signal.welch(x[int(t0 * FS):int(t1 * FS)].mean(axis=1), FS, nperseg=8192)
    sel = (f > lo) & (f < hi)
    return db(np.exp(np.mean(np.log(p[sel] + 1e-30))) / np.mean(p[sel]))


def c_artifacts():
    print("artifacts: 2 s sine bursts (4 notes, 220-440 Hz or 440-880 Hz), Mix 100 %, Shimmer 60 %, Mod Depth 0, the tail 3-8 s.")
    print("    core: energy within 4 Hz of the exact shifted pitch / within 100 Hz (1 = a clean tone, the old shifter")
    print("          put it in a pair of lines beside the pitch); rough: level modulation at 15-100 Hz, the buzz band;")
    print("    line: how periodic that modulation is (strongest line over the median). Rung 0 is the tank's own")
    print("          partial: its numbers are the bar. Flatness of 300 Hz-6 kHz is printed, not judged: it rises")
    print("          both for junk between the partials and for a smooth spread around each one.")
    def measure(lib, tag, voice, ratio, f0s, ks):
        rows = {k: [] for k in ks}
        flat = []
        for f0 in f0s:
            sets = ["Mix=100", "Mod Depth=0", "Shimmer=60", "Voice A=" + voice]
            x, _ = render("art_%s_%s_%d" % (tag, voice.replace(" ", ""), f0), sets=sets if lib is None else legacy(sets),
                          inp="sine:%g" % f0, in_len=2.0, seconds=10, lib=lib)
            flat.append(flatness(x))
            for k in ks:
                rows[k].append(rung_metrics(x.mean(axis=1), f0 * ratio ** k))
        return {k: np.mean(rows[k], axis=0) for k in ks}, float(np.mean(flat))
    for voice, ratio, f0s, ks in (("Oct Up", 2.0, (220.0, 277.18, 349.23, 440.0), (0, 1, 2, 3)),
                                  ("Oct Dn", 0.5, (440.0, 554.37, 698.46, 880.0), (0, 1, 2))):
        builds = [("new", None)] + ([("base", BASE)] if BASE else [])
        for tag, lib in builds:
            r, fl = measure(lib, tag, voice, ratio, f0s, ks)
            print("    %-4s %s: flatness %.1f dB" % (tag, voice, fl))
            for k in ks:
                print("         rung %d: core %.3f  rough %6.1f dB  line %5.1f dB" % (k, *r[k]))
            if tag == "new":
                own = r[0]
                for k in ks[1:3]:
                    check("%s rung %d: clean pitch, no buzz" % (voice, k),
                          r[k][0] > 0.2 and r[k][1] < own[1] + 6 and r[k][2] < own[2] + 6,
                          "core %.3f (bar 0.2), rough %.1f dB (bar %.1f), line %.1f dB (bar %.1f)"
                          % (r[k][0], r[k][1], own[1] + 6, r[k][2], own[2] + 6))


# --------------------------------------------------------------------------- the bank and the Dice
#
# These run through tests/fx_host.cpp (built into the work dir): exact normalized values in and
# out, parameter moves and program changes at exact samples, every parameter read back after a
# render. The input is fixed: BANK_IN_S seconds of a drum loop over a held Cmaj7 pad (peaks at
# -6 dBFS, as a mixed track sent to an insert), then silence, so a render holds the reverb under
# the playing and its tail.

BANK_IN_S = 5.0
BANK_S = 7.0
# Every program's output level (1-5 s, while the input plays) within this many dB of the bank
# median: a preset change never jumps the track's level by more. Mix runs 20 to 55 % across the
# bank and the wet fills in what the dry part loses; the bank measures -1.9..+2.5 dB.
LOUDNESS_DB = 4.0
DICE_RMS_DB = 10.0      # a roll's output RMS within this many dB of Init's (the brief's bound)
DICE_WET_DB = 8.0       # ... and its wet no more than this many dB over Init's: no swamped mix

# The Dice groups, as the README documents them; KEEP is never rolled.
SOUND = {"Decay", "Size", "Shimmer", "Voice A", "Voice B", "A/B Mix", "Pre-Delay", "Diffusion", "Hi Damp", "Low Cut",
         "Width", "Ducking", "Sync", "Division"}
MOTION = {"Mod Depth", "Mod Rate", "Step"}
KEEP = {"Output", "Mix", "Freeze", "Dice Mode"}
# Plain values from normalized ones, for the clamps (docs/DESIGN.md ranges).
RANGES = {"Decay": (0.3, 30.0, True), "Size": (0.0, 100.0, False), "Shimmer": (0.0, 100.0, False),
          "Mix": (0.0, 100.0, False), "Mod Depth": (0.0, 100.0, False), "Mod Rate": (0.05, 5.0, True)}

HOST = None
BANK_INPUT = None
BANK_X = None
PROGRAM_STATS = {}


def bank_setup():
    """Builds fx_host and writes the fixed input, once."""
    global HOST, BANK_INPUT, BANK_X
    if HOST:
        return
    HOST = os.path.join(WORK, "fx_host")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(SDK, "framework"),
                    os.path.join(HERE, "fx_host.cpp"), "-o", HOST], check=True)
    n = int(BANK_S * FS)
    m = int(BANK_IN_S * FS)
    t = np.arange(m) / FS
    rng = np.random.default_rng(7)
    x = np.zeros((n, 2))
    step = int(0.125 * FS)                      # an eighth at 120 bpm
    for k in range(m // step):
        a = k * step
        tt = np.arange(min(int(0.4 * FS), m - a)) / FS
        if k % 8 in (0, 3, 4):                 # kick: falling sine
            f = 45.0 + 90.0 * np.exp(-tt * 30.0)
            x[a:a + len(tt)] += (0.7 * np.sin(2 * np.pi * np.cumsum(f) / FS) * np.exp(-tt * 7.0))[:, None]
        if k % 8 in (2, 6):                    # snare: noise and a 185 Hz body
            body = 0.25 * np.sin(2 * np.pi * 185.0 * tt) * np.exp(-tt * 25.0)
            x[a:a + len(tt)] += (body + 0.3 * rng.standard_normal(len(tt)) * np.exp(-tt * 18.0))[:, None]
        hat = np.diff(rng.standard_normal(len(tt) + 1)) * 0.08 * np.exp(-tt * 60.0)
        x[a:a + len(tt), 0] += hat
        x[a:a + len(tt), 1] += 0.8 * hat
    env = np.minimum(1.0, t / 0.05) * np.minimum(1.0, (BANK_IN_S - t) / 0.05)
    for c, detune in ((0, 1.002), (1, 0.998)):
        for hz in (130.81, 164.81, 196.0, 246.94):
            f0 = hz * detune
            for h in range(1, int(8000 / f0)):
                x[:m, c] += 0.05 * env * np.sin(2 * np.pi * f0 * h * t + 0.3 * h) / h
    x *= 10 ** (-6.0 / 20) / np.abs(x).max()
    BANK_INPUT = os.path.join(WORK, "bank_input.f32")
    x.astype(np.float32).tofile(BANK_INPUT)
    BANK_X = x


def host(name, sets=(), events=(), program=None, seconds=BANK_S, block=128, dump_end=False, inp=None):
    """Renders the fixed input (or inp, a .f32 path; "" for silence); returns (stats, [n, 2]).
    With dump_end, stats["params"] holds every parameter as the render left it."""
    bank_setup()
    path = os.path.join(WORK, name + ".f32")
    cmd = [HOST, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path]
    inp = BANK_INPUT if inp is None else inp
    if inp:
        cmd += ["--in", inp]
    if dump_end:
        cmd.append("--dump-end")
    if program is not None:
        cmd += ["--program", str(program)]
    for s in sets:
        cmd += ["--set", s]
    cmd += list(events)
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode not in (0, 1):
        sys.exit("fx_host failed: %s\n%s" % (" ".join(cmd), p.stderr))
    lines = p.stdout.strip().splitlines()
    stats = json.loads(lines[-1])
    if dump_end:
        stats["params"] = json.loads(lines[-2])
    x = np.fromfile(path, dtype=np.float32).astype(np.float64).reshape(-1, 2)
    os.remove(path)
    return stats, x


def dump(sets=(), program=None):
    bank_setup()
    cmd = [HOST, LIB, "--dump"] + (["--program", str(program)] if program is not None else [])
    for s in sets:
        cmd += ["--set", s]
    return json.loads(subprocess.run(cmd, capture_output=True, text=True, check=True).stdout)


def meta():
    with open(os.path.join(W, "plugins", "Halo", "build", "params.json")) as f:
        return json.load(f)


def by_name(values):
    return {d["name"]: d for d in values}


def as_sets(values):
    """A dump as --set arguments: every parameter but the Viz one, by its exact normalized value."""
    return ["%s=@%.9g" % (d["name"], d["value"]) for d in values if not d["name"].startswith("Viz")]


def plain(d):
    lo, hi, log = RANGES[d["name"]]
    v = d["value"]
    return lo * (hi / lo) ** v if log else lo + v * (hi - lo)


def level(x):
    return db(np.mean(x ** 2)) if len(x) else -300.0


def part(x, t0, t1):
    return x[int(t0 * FS):int(t1 * FS)]


def wet_of(x, mix_pct):
    """The wet as heard: the output less the dry path ((1 - Mix) x input, Output 0 dB, no latency)."""
    return x - (1.0 - mix_pct / 100.0) * BANK_X[:len(x)]


def c_init():
    bank_setup()
    print("init: program 0 is Init, equal to the defaults; it sounds; browsing keeps the Dice Mode")
    names = meta()["programs"]
    check("program 0 named Init", names[0] == "Init", "program 0 is %r" % names[0])
    defaults, p0 = dump(), dump(program=0)
    off = [d["name"] for d, e in zip(defaults, p0) if not d["name"].startswith("Viz") and abs(d["value"] - e["value"]) > 1e-7]
    check("program 0 equals the defaults", not off, "differing: %s" % (off or "none"))
    st, x = host("init")
    wet = wet_of(x, plain(by_name(p0)["Mix"]))
    rel = level(part(wet, 1, BANK_IN_S)) - level(part(BANK_X, 1, BANK_IN_S))
    tail = level(part(x, BANK_IN_S + 0.5, BANK_S)) - level(part(BANK_X, 1, BANK_IN_S))
    check("Init: the reverb is clearly there", -15.0 < rel < 0.0 and tail > -40.0 and st["peak_db"] < 0.0,
          "wet %+.1f dB vs the input while it plays, tail 0.5-2 s after it %+.1f dB, peak %.1f dBFS" % (rel, tail, st["peak_db"]))
    # The core: Oct Up climbs. A 440 Hz sine for 2 s, the tail 2.5-5 s (Init's Decay is 4 s).
    x, _ = render("init_sine", program=0, inp="sine:440", in_len=2.0, seconds=5)
    f, sp = spectrum(x, 2.5, 5.0)
    e1, e2 = band_energy(f, sp, 440), band_energy(f, sp, 880)
    check("Init: the shimmer climbs an octave", db(e2 / e1) > -12.0, "tail E(880)/E(440) %+.1f dB" % db(e2 / e1))
    st, _ = host("dmode_kept", events=["0:set:Dice Mode=Motion", "0.01:prog:5", "0.02:prog:40"], seconds=0.05,
                 dump_end=True, inp="")
    kept = by_name(st["params"])["Dice Mode"]["display"]
    check("a program change keeps the Dice Mode", kept == "Motion", "Dice Mode after two program changes: %s" % kept)


def c_recall():
    print("recall: every program lands all its values over another one, the same values set by name land the")
    print("        same, and both render the same samples")
    names = meta()["programs"]
    n = len(names)
    bad_values, bad_audio, worst = [], [], 0.0
    for i in range(n):
        want = dump(program=i)
        st, _ = host("recall_over_%d" % i, program=(i + 1) % n, events=["0:prog:%d" % i], seconds=0.01, dump_end=True, inp="")
        by_set = dump(as_sets(want))
        for label, got in (("over", st["params"]), ("set", by_set)):
            wrong = [g["name"] for g, w in zip(got, want) if not g["name"].startswith("Viz") and g["value"] != w["value"]]
            if wrong:
                bad_values.append((names[i], label, wrong[:4]))
        _, xa = host("recall_prog_%d" % i, program=i, seconds=2.0)
        _, xb = host("recall_set_%d" % i, as_sets(want), seconds=2.0)
        diff = float(np.abs(xa - xb).max())
        worst = max(worst, diff)
        if diff != 0.0:
            bad_audio.append((names[i], diff))
    check("recall, %d programs" % n, not bad_values and not bad_audio,
          "value mismatches %s, audio mismatches %s, largest sample difference %g"
          % (bad_values[:3] or 0, bad_audio[:3] or 0, worst))


def c_programs():
    bank_setup()
    print("programs: the fixed input through every program: finite, under 0 dBFS, DC under -40 dBFS, the wet")
    print("          there, the output level within %g dB of the bank median (tail: 0.3-0.8 s after the input stops," % LOUDNESS_DB)
    print("          printed, not judged: a room is gone by then)")
    names = meta()["programs"]
    in_db = level(part(BANK_X, 1, BANK_IN_S))
    levels, wets, failures = [], [], []
    for i, name in enumerate(names):
        st, x = host("prog_%d" % i, program=i)
        mix = plain(by_name(dump(program=i))["Mix"])
        out_db = level(part(x, 1, BANK_IN_S)) - in_db
        wet_db = level(part(wet_of(x, mix), 1, BANK_IN_S)) - in_db
        tail_db = level(part(x, BANK_IN_S + 0.3, BANK_IN_S + 0.8)) - in_db
        dc = 20 * np.log10(max(np.abs(x.mean(axis=0)).max(), 1e-12))
        if not (st["nonfinite"] == 0 and st["peak_db"] < 0.0 and dc < -40.0 and wet_db > -30.0):
            failures.append((name, st["peak_db"], round(float(wet_db), 1), round(float(dc), 1)))
        levels.append(out_db)
        wets.append(wet_db)
        PROGRAM_STATS[i] = {"cpu": st["cpu_pct"], "peak": st["peak_db"]}
        print("    %2d %-24s peak %6.2f dBFS  out %+5.1f dB  wet %+5.1f dB  tail %+6.1f dB  cpu %.3f %%"
              % (i, name, st["peak_db"], out_db, wet_db, tail_db, st["cpu_pct"]))
    med = float(np.median(levels))
    outside = [(names[i], round(v - med, 1)) for i, v in enumerate(levels) if abs(v - med) > LOUDNESS_DB]
    check("every program sounds, %d programs" % len(names), not failures,
          "worst peak %.2f dBFS, quietest wet %+.1f dB vs the input; failures %s"
          % (max(s["peak"] for s in PROGRAM_STATS.values()), min(wets), failures[:4] or "none"))
    check("loudness window", not outside, "output %+.1f dB vs the input at the median, spread %+.1f..%+.1f dB "
          "(window %g dB); wet %+.1f / %+.1f / %+.1f dB (min / median / max); outside %s"
          % (med, min(levels) - med, max(levels) - med, LOUDNESS_DB, min(wets), float(np.median(wets)), max(wets),
             outside or "none"))

    # Init and a handful (the longest, the brightest climb, the deepest fall, a fast Step, the
    # shortest room) at the other block sizes.
    pick = ["Init", "WASH Infinite Bloom", "SHIM Bright Octaves", "DARK Abyss", "STEP Sixteenth Spiral", "ROOM Drum Booth"]
    worst, bad = -240.0, []
    for name in pick:
        i = names.index(name)
        for block in (32, 512):
            st, x = host("blocks_%d_%d" % (i, block), program=i, block=block)
            worst = max(worst, st["peak_db"])
            if st["nonfinite"] or st["peak_db"] >= 0.0 or 20 * np.log10(max(np.abs(x.mean(axis=0)).max(), 1e-12)) >= -40.0:
                bad.append((name, block))
    check("blocks of 32 and 512, %d programs" % len(pick), not bad, "worst peak %.2f dBFS, failures %s" % (worst, bad or "none"))

    # The FREEZE programs are made to be frozen: Freeze at 3 s while the input plays; 2 s after
    # the input stops the held chord still sounds.
    frozen = [(i, n) for i, n in enumerate(names) if n.startswith("FREEZE ")]
    quiet, worst, bad = 0.0, -240.0, []
    for i, name in frozen:
        st, x = host("freeze_%d" % i, program=i, events=["3.0:set:Freeze=1"])
        late = level(part(x, BANK_S - 1.0, BANK_S)) - in_db
        quiet = min(quiet, late)
        worst = max(worst, st["peak_db"])
        if st["nonfinite"] or st["peak_db"] >= 0.0 or late < -25.0:
            bad.append((name, round(late, 1)))
    check("FREEZE programs hold, %d programs" % len(frozen), not bad,
          "quietest frozen level %+.1f dB vs the input, 1-2 s after it stopped; worst peak %.2f dBFS; failures %s"
          % (quiet, worst, bad or "none"))


def c_distinct():
    print("distinct: every pair of programs differs in at least two parameters")
    names = meta()["programs"]
    vals = [[d["value"] for d in dump(program=i) if not d["name"].startswith("Viz")] for i in range(len(names))]
    fewest, close = (99, None), []
    for a, b in itertools.combinations(range(len(names)), 2):
        k = sum(1 for u, v in zip(vals[a], vals[b]) if abs(u - v) > 1e-6)
        if k < fewest[0]:
            fewest = (k, (names[a], names[b]))
        if k < 2:
            close.append((names[a], names[b], k))
    check("programs distinct", not close, "%d pairs, fewest differences %d (%s / %s); failures %s"
          % (len(names) * (len(names) - 1) // 2, fewest[0], fewest[1][0], fewest[1][1], close[:3] or "none"))


def c_cpu():
    print("cpu: tools/render, drums, 8 s, best of 3 (the least disturbed by whatever else the machine does):")
    print("     Init and the four programs the bank scan found costliest, at blocks of 128 and 32")
    names = meta()["programs"]
    if not PROGRAM_STATS:
        for i in range(len(names)):
            PROGRAM_STATS[i] = {"cpu": host("cpu_scan_%d" % i, program=i)[0]["cpu_pct"]}
    top = sorted((i for i in PROGRAM_STATS if i != 0), key=lambda i: -PROGRAM_STATS[i]["cpu"])[:4]
    res = {}
    for i in [0] + top:
        for block in (128, 32):
            res[i, block] = min(render("cpu_%d_%d" % (i, block), program=i, block=block)[1]["cpu_pct"] for _ in range(3))
            print("    %-24s block %3d: cpu %.3f %%" % (names[i], block, res[i, block]))
    worst = max(res, key=res.get)
    check("cpu Init (block 128) < 0.3 %", res[0, 128] < 0.3, "%.3f %%" % res[0, 128])
    check("cpu worst < 0.6 %", res[worst] < 0.6, "%.3f %% (%s, block %d)" % (res[worst], names[worst[0]], worst[1]))


def dice_limits(p):
    """What fixRoll keeps a fresh roll inside: (Decay over its Size limit, Shimmer over its Decay
    limit, Mod Depth x Rate over 50); each <= 0 when the clamp holds."""
    decay, size, shim = plain(p["Decay"]), plain(p["Size"]) / 100.0, plain(p["Shimmer"])
    shim_max = 80.0 - 25.0 * np.log(decay / 4.0) / np.log(3.0) if decay > 4.0 else 100.0
    return (decay - (1.5 + 10.5 * size * size), shim - shim_max, plain(p["Mod Depth"]) * plain(p["Mod Rate"]) - 50.0)


def c_dice():
    bank_setup()
    print("dice: Dice pressed while the input plays, at a different sample each time, 8 rolls per mode: only the")
    print("      mode's group moves, never %s; the button springs back; every roll finite, under 0 dBFS," % ", ".join(sorted(KEEP)))
    print("      sounding, distinct, its output within %g dB of Init's and its wet at most %g dB over Init's"
          % (DICE_RMS_DB, DICE_WET_DB))
    m = meta()
    params = [p for p in m["params"] if p["automatable"]]
    kind = {p["name"]: p["kind"] for p in params}
    _, xi = host("dice_init_ref")
    init_out = level(part(xi, 1.5, BANK_S))
    init_wet = level(part(wet_of(xi, 35.0), 1.5, BANK_S))
    in_db = level(part(BANK_X, 1.5, BANK_IN_S))
    for mode in ("All", "Sound", "Motion", "Nudge"):
        start = by_name(dump(["Dice Mode=" + mode]))
        worst, quiet, nonfinite, kept, wrong, spring, moved, step = -240.0, 0.0, 0, [], [], [], [], (0.0, "")
        rel, wet_rel, over = [], [], []
        patches = set()
        for k in range(8):
            t = 0.5 + 0.0113 * k
            st, x = host("dice_%s_%d" % (mode.lower(), k), ["Dice Mode=" + mode], ["%.4f:set:Dice=@1" % t], dump_end=True)
            after = by_name(st["params"])
            worst = max(worst, st["peak_db"])
            nonfinite += st["nonfinite"]
            wet = wet_of(x, plain(after["Mix"]))
            quiet = min(quiet, level(part(wet, 1.5, BANK_IN_S)) - in_db)
            rel.append(level(part(x, 1.5, BANK_S)) - init_out)
            wet_rel.append(level(part(wet, 1.5, BANK_S)) - init_wet)
            changed = [p["name"] for p in params if abs(after[p["name"]]["value"] - start[p["name"]]["value"]) > 1e-6]
            kept += [n for n in changed if n in KEEP]
            group = SOUND if mode == "Sound" else MOTION if mode == "Motion" else SOUND | MOTION
            wrong += [n for n in changed if n not in group and n != "Dice"]
            if after["Dice"]["value"] != 0.0:
                spring.append(k)
            moved.append(len(changed))
            if mode == "Nudge":
                step = max([step] + [(abs(after[n]["value"] - start[n]["value"]), n) for n in changed if kind[n] == "float"])
            else:
                over += [("Decay/Size", "Shimmer/Decay", "Mod")[j] for j, v in enumerate(dice_limits(after)) if v > 0.5]
            patches.add(tuple(round(after[p["name"]]["value"], 6) for p in params))
        ok = nonfinite == 0 and worst < 0.0 and quiet > -30.0 and not kept and not wrong and not spring and \
            len(patches) == 8 and min(moved) >= (1 if mode == "Motion" else 4) and \
            max(abs(r) for r in rel) <= DICE_RMS_DB and max(wet_rel) <= DICE_WET_DB and not over
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        check("dice " + mode, ok,
              "peak %.1f dBFS, quietest wet %+.1f dB vs the input, nonfinite %d, %d..%d parameters moved, %d distinct, "
              "output %+.1f..%+.1f dB and wet %+.1f..%+.1f dB vs Init, kept moved %s, outside the mode %s, clamps broken %s%s"
              % (worst, quiet, nonfinite, min(moved), max(moved), len(patches), min(rel), max(rel), min(wet_rel),
                 max(wet_rel), sorted(set(kept)) or "none", sorted(set(wrong)) or "none", sorted(set(over)) or "none",
                 ", largest knob step %.3f (%s)" % step if mode == "Nudge" else ""))

    # The clamps over many rolls, without audio: none is ever broken, and each one is needed
    # (some rolls sit exactly on its limit, so the check is not passing for want of a case).
    over, at = [], [0, 0, 0]
    for k in range(96):
        st, _ = host("dice_clamp_%d" % k, ["Dice Mode=All"], ["%.4f:set:Dice=@1" % (0.01 + 0.0007 * k)],
                     seconds=0.1, dump_end=True, inp="")
        lim = dice_limits(by_name(st["params"]))
        over += [(k, [round(v, 2) for v in lim])] if max(lim) > 0.5 else []
        at = [n + (abs(v) < 0.05) for n, v in zip(at, lim)]
    check("dice clamps over 96 All rolls", not over and min(at) > 0,
          "Decay within its Size limit, Shimmer within its Decay limit, Mod Depth x Rate within 50; rolls on each "
          "limit %d, %d, %d; broken %s" % (*at, over[:3] or "none"))

    # Nudge from programs whose knobs sit outside the Dice ranges (Decay 30 and 20 s, Pre-Delay
    # 250 ms, Mod Depth 70 %, Size 15 %): still a variation, every knob within 0.25 of its travel.
    steps = []
    names = m["programs"]
    for prog in ("WASH Infinite Bloom", "FREEZE Wide Hold", "WASH Slow Swell", "WASH Tape Haze", "ROOM Drum Booth"):
        i = names.index(prog)
        start = by_name(dump(["Dice Mode=Nudge"], program=i))
        for k in range(4):
            st, _ = host("dice_nudge_p%d_%d" % (i, k), ["Dice Mode=Nudge"], ["%.4f:set:Dice=@1" % (0.3 + 0.0137 * k)],
                         program=i, seconds=0.6, dump_end=True)
            after = by_name(st["params"])
            steps += [(abs(after[p["name"]]["value"] - start[p["name"]]["value"]), "%s %s" % (prog, p["name"]))
                      for p in params if p["kind"] == "float"]
    worst = max(steps)
    check("dice Nudge from programs", worst[0] <= 0.25, "20 rolls, largest knob step %.3f (%s)" % worst)

    # A project saved with Dice On loads without rolling.
    st, _ = host("dice_recalled", ["Dice=@1"], seconds=0.5, dump_end=True)
    after = by_name(st["params"])
    moved = [p["name"] for p in params if p["name"] != "Dice" and abs(after[p["name"]]["value"] - p["default"]) > 1e-5]
    check("a recalled Dice On is not a press", after["Dice"]["value"] == 0.0 and not moved,
          "Dice after load %g, moved %s" % (after["Dice"]["value"], moved or "none"))


CHECKS = {"calib": c_calib, "rt60": c_rt60, "shimmer": c_shimmer, "alias": c_alias, "bound": c_bound,
          "freeze": c_freeze, "density": c_density, "zipper": c_zipper, "detune": c_detune, "voices": c_voices,
          "sync": c_sync, "step": c_step, "sub": c_sub, "wake": c_wake, "artifacts": c_artifacts,
          "init": c_init, "recall": c_recall, "programs": c_programs, "distinct": c_distinct, "cpu": c_cpu,
          "dice": c_dice}


def main():
    global WORK, BASE
    ap = argparse.ArgumentParser()
    ap.add_argument("checks", nargs="*")
    ap.add_argument("--work")
    ap.add_argument("--base", help="an older Halo build to measure for comparison (artifacts, sub, alias)")
    a = ap.parse_args()
    BASE = a.base
    WORK = a.work or tempfile.mkdtemp(prefix="halo_checks_")
    os.makedirs(WORK, exist_ok=True)
    names = a.checks or [k for k in CHECKS if k != "calib"]
    for n in names:
        CHECKS[n]()
    print("\nwork dir: %s" % WORK)
    print("RESULT: %s" % ("FAIL (%s)" % ", ".join(FAILS) if FAILS else "PASS"))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
