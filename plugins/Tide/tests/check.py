#!/usr/bin/env python3
"""Tide sound checks: renders scenarios through tools/render/render and tests/fx_host.cpp, and
measures them.

Run from anywhere with the workspace venv:
    .venv/bin/python -I plugins/Tide/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

The checks, and what each one is really asking:

  cutoff      Is the knob the filter? The ladder's -12 dB point at resonance 0 sits on Cutoff A
              (the shared core's own accuracy), measured as a transfer function on noise.
  comb        Does the comb ring at its cutoff, at every colour? Pitch of its ring on noise.
  sweep       The free LFO moves the cutoff at LFO Rate, by LFO>Cut A octaves.
  sync        Synced, one LFO cycle per division at the host tempo, its phase the song position
              (Viz LFO against the transport), and the same audio at blocks of 32, 128 and 512.
  spread      Spread 0 keeps the sides identical; Spread 100 puts them an octave apart and their
              LFOs half a cycle apart.
  routing     Serial, Parallel and Stereo do what they say on a low-pass A and a high-pass B, and
              an Off filter makes all three routings the same sound, sample for sample.
  follower    Env>Cut opens the filter on every hit (positive) or closes it (negative).
  drift       Drift moves the cutoff without a period; at depth 0 nothing moves.
  latency     With both filters Off Tide is a wire one sample long, at any Mix.
  bounded     Drive, resonance and every resonance depth at their ends, both filters howling,
              30 s of full-scale noise and square: finite, under 0 dBFS, no DC.
  selfosc     The ladder at full resonance with no input sings a sine at its cutoff.
  reslevel    Each type's level on the bank's input stays within a window from resonance 0 to 100.
  clicks      Every control moved by hand on a smooth pad, type and routing switches included,
              and a few programs left running, make no click; the detector sees a real one.
  recall      Every program, dumped out of the plugin, equals the same values set by name, value
              for value and sample for sample; program 0 is Init and equals the defaults.
  names       Init, then category blocks of tagged names, 24 characters at most.
  distinct    Every pair of programs differs in at least two parameters.
  programs    Every program on a drum loop over a pad: finite, under 0 dBFS, not silent, no DC,
              inside the bank's loudness window; one per category also at blocks 32 and 512.
  cpu         Init, the costliest program and the worst settings within the budget.
  dice        Each Dice Mode moves only its group, never Output, Mix or Dice Mode, springs back,
              and every roll sounds within 10 dB of Init.
  dicemode    A program change leaves Dice Mode alone.
  dicereports A roll reaches the host, within the 12-per-tick budget.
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
from scipy.signal import butter, csd, lfilter, sosfilt, welch

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Tide", "build", "native",
                   "tide.dylib" if sys.platform == "darwin" else "tide.so")
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
SR = 44100
BPM = 120.0

# The checks of the filter itself start from a still filter: no LFO, nothing else moving.
STILL = ["LFO>Cut A=0", "LFO>Cut B=0"]

OUT_DIR = None


def render(name, *args, seconds=8.0, block=128, base=STILL, traces=()):
    """Render with the harness; returns (stats, stereo float64 [n, 2]) or, with traces, also the
    traced values [(t, {name: value})]. `base` is set first, so the scenario's own --set wins."""
    path = os.path.join(OUT_DIR, name + ".wav")
    cmd = [RENDER, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path] + \
        sum((["--set", v] for v in base), []) + list(args) + sum((["--trace", t] for t in traces), [])
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("render failed: %s\n%s" % (" ".join(cmd), p.stderr))
    stats = json.loads(p.stdout.strip().splitlines()[-1])
    sr, x = wavfile.read(path)
    assert sr == SR
    x = x.astype(np.float64)
    if not traces:
        return stats, x
    tr = []
    for line in p.stderr.splitlines():
        m = re.match(r"t=\s*([\d.]+)\s+(.*)", line)
        if m:
            tr.append((float(m.group(1)), {k.strip(): float(v) for k, v in re.findall(r"([^=]+?)=([-\d.]+)", m.group(2))}))
    return stats, x, tr


def db(x):
    return 20.0 * np.log10(max(float(x), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


results = []


def report(name, ok, **numbers):
    results.append((name, ok, numbers))
    fmt = ", ".join("%s=%s" % (k, ("%.4g" % v) if isinstance(v, float) else v) for k, v in numbers.items())
    print("%-34s %s  %s" % (name, "PASS" if ok else "FAIL", fmt), flush=True)


def centroid_track(y, hop=0.01, win=2048):
    """Spectral centroid in Hz of one channel every `hop` seconds."""
    h, n = int(hop * SR), len(y)
    w = np.hanning(win)
    f = np.fft.rfftfreq(win, 1.0 / SR)
    out = []
    for a in range(0, n - win, h):
        sp = np.abs(np.fft.rfft(y[a:a + win] * w))
        out.append(float((sp * f).sum() / max(sp.sum(), 1e-12)))
    return np.array(out)


def period_s(track, hop=0.01, lo=0.1, hi=5.0):
    """The period of a track by its autocorrelation's first peak, parabolic, in seconds."""
    t = track - track.mean()
    ac = np.correlate(t, t, "full")[len(t) - 1:]
    # The first peak after the autocorrelation has gone negative: the period, not lag 0.
    a, b = max(int(lo / hop), int(np.argmax(ac < 0))), int(hi / hop)
    i = a + int(np.argmax(ac[a:b]))
    y0, y1, y2 = ac[i - 1], ac[i], ac[i + 1]
    d = 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2) if (y0 - 2 * y1 + y2) != 0 else 0.0
    return (i + d) * hop


# --------------------------------------------------------------------------- the filter


def transfer_db(x_in, x_out, nper=8192):
    f, pxy = csd(x_in, x_out, fs=SR, nperseg=nper)
    _, pxx = welch(x_in, fs=SR, nperseg=nper)
    return f, 20.0 * np.log10(np.maximum(np.abs(pxy / pxx), 1e-12))


def crossing(f, h, level):
    """The first frequency where the response falls through `level` dB, interpolated in log f."""
    for i in range(1, len(h)):
        if h[i - 1] >= level > h[i]:
            a = (h[i - 1] - level) / (h[i - 1] - h[i])
            return float(np.exp(np.log(f[i - 1]) + a * (np.log(f[i]) - np.log(f[i - 1]))))
    return float("nan")


def check_cutoff():
    """LP 24 at resonance 0: the -12 dB point (the response at the cutoff of four poles) on the
    knob, to within 2 % from 100 Hz to 8 kHz. The bank's 2 Hz DC blocker is taken out of the
    measured response first: its skirt reaches into the band under 100 Hz the reference is read
    from, and it is not the ladder."""
    _, dry = render("cut_dry", "--in", "noise", "--set", "Mix=0", seconds=6.0)
    errs = []
    for hz in (100, 300, 1000, 3000, 8000):
        _, wet = render("cut_%d" % hz, "--in", "noise", "--set", "Resonance A=0", "--set", "Cutoff A=%d" % hz,
                        seconds=6.0)
        f, h = transfer_db(dry[SR:, 0], wet[SR:, 0], 16384)
        h = h - 10.0 * np.log10(f ** 2 / (f ** 2 + 2.0 ** 2) + 1e-30)
        ref = float(np.median(h[(f > 5) & (f < hz / 8.0)])) if hz >= 100 else 0.0
        errs.append(crossing(f[f > 5], h[f > 5] - ref, -12.0) / hz - 1.0)
    report("cutoff_ladder_lp24", max(abs(e) for e in errs) < 0.02,
           err_pct=[round(100 * e, 2) for e in errs])


def impulse_input():
    path = os.path.join(OUT_DIR, "impulse.wav")
    if not os.path.exists(path):
        y = np.zeros(4 * SR, dtype=np.float32)
        y[int(0.1 * SR)] = 0.5
        wavfile.write(path, SR, np.stack([y, y], axis=1))
    return path


def comb_pitch(y, hz):
    """(fundamental, harmonic spacing) of a comb's ring, in cents against hz, from its impulse
    response. The fundamental is the spectral peak within a fifth of hz (Hann window, 16 x zero
    padding, parabolic on the log spectrum); the spacing is the lag of the autocorrelation's peak
    near one period, which the harmonics above the fundamental set."""
    n = len(y)
    sp = np.abs(np.fft.rfft(y * np.hanning(n), 16 * n))
    f = np.fft.rfftfreq(16 * n, 1.0 / SR)
    m = (f > hz / 1.5) & (f < hz * 1.5)
    i = int(np.argmax(np.where(m, sp, 0.0)))
    l0, l1, l2 = np.log(sp[i - 1:i + 2])
    f0 = f[i] + 0.5 * (l0 - l2) / (l0 - 2 * l1 + l2) * (f[1] - f[0])
    ac = np.fft.irfft(np.abs(np.fft.rfft(y, 2 * n)) ** 2)[:n]
    lag0 = SR / hz
    a, b = int(lag0 * 0.85), int(lag0 * 1.15) + 2
    j = a + int(np.argmax(ac[a:b]))
    y0, y1, y2 = ac[j - 1], ac[j], ac[j + 1]
    lag = j + 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2)
    return 1200.0 * np.log2(f0 / hz), 1200.0 * np.log2(lag0 / lag)


def check_comb():
    """The comb's ring at resonance 85 %, 55 Hz to 1760 Hz, from its impulse response. A bright
    comb (Morph 0) is heard by the spacing of its harmonics, a dark one (Morph 100) by its
    fundamental: each within 10 cents of Cutoff A by the measure it is heard by, and the colour
    between within 25 by both."""
    rows, worst = {}, {0: 0.0, 50: 0.0, 100: 0.0}
    for morph in (0, 50, 100):
        row = []
        for hz in (55, 110, 220, 440, 880, 1760):
            _, x = render("comb_%d_%d" % (morph, hz), "--in", impulse_input(), "--set", "Type A=Comb",
                          "--set", "Cutoff A=%d" % hz, "--set", "Resonance A=85", "--set", "Morph A=%d" % morph,
                          seconds=3.0)
            fund, spacing = comb_pitch(x[int(0.1 * SR):, 0], hz)
            row.append("%+.0f/%+.0f" % (fund, spacing))
            heard = {0: abs(spacing), 100: abs(fund), 50: max(abs(fund), abs(spacing))}[morph]
            worst[morph] = max(worst[morph], heard)
        rows[morph] = " ".join(row)
    report("comb_in_tune", worst[0] < 10 and worst[100] < 10 and worst[50] < 25,
           worst_cents_by_colour={k: round(float(v), 1) for k, v in worst.items()},
           bright_fund_spacing=rows[0], mid=rows[50], dark=rows[100])


def check_sweep():
    """Free LFO, 0.5 Hz, 2 octaves: the brightness rises and falls every 2 s, by 4 octaves of
    centroid swing (the cutoff's 4) within half an octave."""
    _, x = render("sweep", "--in", "noise", "--set", "Resonance A=0", "--set", "Cutoff A=800",
                  "--set", "LFO Rate=0.5", "--set", "LFO>Cut A=2", seconds=10.0, base=())
    c = np.log2(centroid_track(x[SR:, 0]))
    per = period_s(c)
    swing = float(np.percentile(c, 98) - np.percentile(c, 2))
    report("sweep_free_lfo", abs(per - 2.0) < 0.04 and 3.0 < swing < 4.5, period_s=per, centroid_swing_oct=swing)


def check_sync():
    # One cycle per division: 1/4 at 120 bpm is 0.5 s, 1/1 (one bar) 2 s.
    for div, want in (("1/4", 0.5), ("1/1", 2.0)):
        _, x = render("sync_%s" % div.replace("/", "_").replace(" ", ""), "--in", "noise",
                      "--set", "Resonance A=0", "--set", "LFO Sync=1", "--set", "LFO Div=" + div,
                      "--set", "LFO>Cut A=2", seconds=10.0, base=())
        per = period_s(np.log2(centroid_track(x[SR:, 0])))
        report("sync_period_" + div.replace(" ", "").replace("/", "_"), abs(per / want - 1.0) < 0.01,
               period_s=per, want_s=want)
    # The phase is the song position: Viz LFO against t / 2 s on a 1/1 LFO, at every block size,
    # and the same audio at every block size (the LFO is locked to the bar, not to the blocks).
    outs, worst = [], 0.0
    for block in (32, 128, 512):
        _, x, tr = render("sync_lock_b%d" % block, "--in", "noise", "--set", "LFO Sync=1", "--set", "LFO Div=1/1",
                          "--set", "LFO>Cut A=2", seconds=6.0, block=block, base=(), traces=("Viz LFO",))
        outs.append(x)
        for t, v in tr[2:]:
            want = (t / 2.0) % 1.0
            d = abs(((v["Viz LFO"] - want) + 0.5) % 1.0 - 0.5)
            worst = max(worst, d)
    diff = max(float(np.abs(outs[0] - o).max()) for o in outs[1:])
    # Viz LFO is published 30 times a second and read at block ends: 1/30 s is 0.017 of a 2 s bar.
    report("sync_locked_to_bar", worst < 0.03 and diff == 0.0, viz_phase_err_cycles=worst, max_diff_across_blocks=diff)


def check_spread():
    _, x = render("spread_0", "--in", "sine:220", "--set", "Resonance A=40", "--set", "LFO>Cut A=2",
                  "--set", "LFO Rate=0.5", "--set", "Spread=0", seconds=6.0, base=())
    d0 = float(np.abs(x[:, 0] - x[:, 1]).max())
    # Spread 100 still: the right side's cutoff an octave above the left's.
    _, x = render("spread_100_still", "--in", "noise", "--set", "Resonance A=0", "--set", "Cutoff A=700",
                  "--set", "Spread=100", seconds=6.0)
    cl, cr = (np.median(np.log2(centroid_track(x[SR:, c]))) for c in (0, 1))
    # Spread 100 moving: the two sides' sweeps half a cycle apart.
    _, x = render("spread_100_lfo", "--in", "noise", "--set", "Resonance A=0", "--set", "Cutoff A=700",
                  "--set", "LFO Rate=0.5", "--set", "LFO>Cut A=2", "--set", "Spread=100", seconds=10.0, base=())
    tl, tr = (np.log2(centroid_track(x[SR:, c])) for c in (0, 1))
    corr = float(np.corrcoef(tl, tr)[0, 1])
    report("spread", d0 == 0.0 and 0.6 < cr - cl < 1.2 and corr < -0.8, spread0_max_lr_diff=d0,
           spread100_centroid_r_minus_l_oct=float(cr - cl), spread100_sweep_lr_corr=corr)


def check_routing():
    """A low-pass at 300 Hz, B the ladder's high-pass end at 3 kHz, on noise."""
    ab = ["--set", "Resonance A=0", "--set", "Cutoff A=300", "--set", "Type B=LP 24", "--set", "Morph B=100",
          "--set", "Resonance B=0", "--set", "Cutoff B=3000"]

    def bands(x, c):
        f, p = welch(x[SR:, c], fs=SR, nperseg=8192)
        return 10 * np.log10(p[(f > 60) & (f < 200)].mean()), 10 * np.log10(p[(f > 6000) & (f < 12000)].mean())

    _, s = render("route_serial", "--in", "noise", *ab, "--set", "Routing=Serial", seconds=5.0)
    _, p = render("route_parallel", "--in", "noise", *ab, "--set", "Routing=Parallel", seconds=5.0)
    _, t = render("route_stereo", "--in", "noise", *ab, "--set", "Routing=Stereo", seconds=5.0)
    serial_vs_parallel = db(rms(s[SR:])) - db(rms(p[SR:]))
    pl, ph = bands(p, 0)
    tl_lo, tl_hi = bands(t, 0)
    tr_lo, tr_hi = bands(t, 1)
    # The high-pass end carries a +6 dB makeup (tide_dsp.h), so on white noise its band is louder.
    ok = serial_vs_parallel < -15.0 and abs(pl - ph) < 10.0 and tl_lo - tl_hi > 30.0 and tr_hi - tr_lo > 30.0
    report("routing_serial_parallel_stereo", ok, serial_vs_parallel_db=serial_vs_parallel,
           parallel_low_minus_high_db=pl - ph, stereo_left_low_minus_high_db=tl_lo - tl_hi,
           stereo_right_high_minus_low_db=tr_hi - tr_lo)

    # B Off: the routing no longer matters, to the sample. A Off: B alone, likewise.
    for off, keep in (("Type B=Off", "A"), ("Type A=Off", "B")):
        xs = [render("route_off_%s_%s" % (keep, r), "--in", "chord", *ab, "--set", off, "--set", "Routing=" + r,
                     "--set", "Type B=SVF" if keep == "B" else "Morph B=100", seconds=3.0)[1]
              for r in ("Serial", "Parallel", "Stereo")]
        d = max(float(np.abs(xs[0] - o).max()) for o in xs[1:])
        report("routing_%s_alone_any_routing" % keep, d == 0.0, max_diff=d)


def bursts_input():
    """Noise in bursts: 250 ms at -12 dBFS, 250 ms at -70 dBFS, for 8 s. One spectrum, two levels,
    so any change of brightness between them is the follower's."""
    path = os.path.join(OUT_DIR, "bursts.wav")
    if not os.path.exists(path):
        rng = np.random.default_rng(3)
        n = 8 * SR
        env = np.where((np.arange(n) // (SR // 4)) % 2 == 0, 0.25, 0.25 * 10 ** (-58 / 20))
        y = (rng.uniform(-1, 1, n) * env * np.sqrt(3)).astype(np.float32)
        wavfile.write(path, SR, np.stack([y, y], axis=1))
    return path


def check_follower():
    """Noise bursts through LP 24: +4 octaves of Env>Cut A from 200 Hz makes the bursts brighter
    than the gaps; -4 octaves from 4 kHz makes them darker (the ducking filter)."""
    for depth, cut in ((4, 200), (-4, 4000)):
        _, x = render("follow_%d" % depth, "--in", bursts_input(), "--set", "Resonance A=20", "--set", "Cutoff A=%d" % cut,
                      "--set", "Env>Cut A=%d" % depth, "--set", "Attack=2", "--set", "Release=20", seconds=8.0)
        cen = np.log2(centroid_track(x[:, 0], hop=0.025, win=2048))
        t = np.arange(len(cen)) * 0.025 + 2048 / 2 / SR
        phase = (t % 0.5) / 0.5
        loud, quiet = (phase > 0.2) & (phase < 0.45), (phase > 0.7) & (phase < 0.95)
        diff = float(cen[loud].mean() - cen[quiet].mean())
        ok = diff > 1.5 if depth > 0 else diff < -1.5
        report("follower_%s" % ("opens" if depth > 0 else "ducks"), ok, centroid_burst_minus_gap_oct=diff)


def check_drift():
    tracks = {}
    for depth in (0, 2):
        _, x = render("drift_%d" % depth, "--in", "noise", "--set", "Resonance A=0", "--set", "Cutoff A=800",
                      "--set", "Drift>Cut A=%d" % depth, "--set", "Drift Rate=0.5", seconds=20.0)
        tracks[depth] = np.log2(centroid_track(x[SR:, 0], hop=0.05, win=8192))
    # Depth 0 leaves only the estimator's own scatter on noise.
    still = float(np.std(tracks[0]))
    moving = float(np.std(tracks[2]))
    t = tracks[2] - tracks[2].mean()
    ac = np.correlate(t, t, "full")[len(t) - 1:]
    ac /= ac[0]
    # No period: past its first 2 s the autocorrelation never comes back above 0.5.
    recur = float(ac[40:300].max())
    report("drift_wanders", moving > 0.3 and moving > 4.0 * still and recur < 0.5, std_oct_depth0=still,
           std_oct_depth2=moving, autocorr_after_1s=recur)


def check_latency():
    for mix in (100, 50, 0):
        _, x = render("latency_%d" % mix, "--in", "chord", "--set", "Type A=Off", "--set", "Mix=%d" % mix, seconds=3.0)
        _, d = render("latency_ref", "--in", "chord", "--set", "Type A=Off", "--set", "Mix=0", seconds=3.0)
        report("latency_wire_mix_%d" % mix, float(np.abs(x - d).max()) < 1e-7, max_diff=float(np.abs(x - d).max()))
    # The Mix 0 reference itself is the input one sample late: its first sample is silence.
    report("latency_one_sample", float(np.abs(d[0]).max()) == 0.0, first_sample=float(np.abs(d[0]).max()))


def check_bounded():
    """The worst corner: Comb A and Scream B in series, both howling, Drive 100, every resonance
    depth pushing up, a fast square LFO, 30 s of noise; then a full-scale square."""
    worst = ["--set", "Type A=Comb", "--set", "Type B=Scream", "--set", "Resonance A=100", "--set", "Resonance B=100",
             "--set", "Drive=100", "--set", "LFO>Res=100", "--set", "Env>Res=100", "--set", "Drift>Res=100",
             "--set", "LFO Shape=Square", "--set", "LFO Rate=8", "--set", "LFO>Cut A=4", "--set", "LFO>Cut B=-4",
             "--set", "Env>Cut A=6", "--set", "Spread=100", "--set", "Mix=100"]
    for src in ("noise", "drums", "sine:55"):
        st, x = render("bounded_" + src.replace(":", ""), "--in", src, *worst, seconds=30.0, base=())
        dc = db(np.abs(x.mean(axis=0)).max())
        report("bounded_" + src.replace(":", ""), st["nonfinite"] == 0 and st["peak_db"] < 0.0 and dc < -40.0,
               peak_dbfs=st["peak_db"], rms_dbfs=st["rms_db"], dc_dbfs=dc)
    for routing in ("Parallel", "Stereo"):
        st, x = render("bounded_ladders_" + routing, "--in", "noise", "--set", "Type B=LP 12", "--set", "Routing=" + routing,
                       "--set", "Resonance A=100", "--set", "Resonance B=100", "--set", "Drive=100",
                       "--set", "LFO>Res=100", seconds=20.0)
        report("bounded_ladders_" + routing.lower(), st["nonfinite"] == 0 and st["peak_db"] < 0.0,
               peak_dbfs=st["peak_db"], rms_dbfs=st["rms_db"])


def check_selfosc():
    errs = []
    for hz in (110, 440, 1760):
        _, x = render("selfosc_%d" % hz, "--in", "silence", "--set", "Resonance A=100", "--set", "Cutoff A=%d" % hz,
                      seconds=6.0)
        y = x[4 * SR:, 0]
        sp = np.abs(np.fft.rfft(y * np.hanning(len(y)), 8 * len(y)))
        f = np.fft.rfftfreq(8 * len(y), 1.0 / SR)
        errs.append((1200 * np.log2(f[int(np.argmax(sp))] / hz), db(rms(y))))
    report("selfosc_ladder_sings_in_tune", max(abs(c) for c, _ in errs) < 10 and all(-40 < l < -6 for _, l in errs),
           cents=[round(c, 1) for c, _ in errs], rms_dbfs=[round(l, 1) for _, l in errs])


# --------------------------------------------------------------------------- the bank's input

FX_HOST_SRC = os.path.join(HERE, "fx_host.cpp")
PARAMS_JSON = os.path.join(ROOT, "plugins", "Tide", "build", "params.json")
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


def test_input():
    """The fixed input of the bank and Dice checks, interleaved float32: a drum loop (kick, snare,
    closed hats) over a sustained Cmaj7 saw pad, 120 bpm, deterministic (Helix's)."""
    path = os.path.join(OUT_DIR, "input.f32")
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
    (0.5 * drums[:, None] + pad).astype(np.float32).tofile(path)
    return path


def input_rms_db():
    x = np.fromfile(test_input(), dtype=np.float32).reshape(-1, 2).astype(np.float64)
    return db(rms(x.ravel()))


def host(name, *args, program=None, sets=(), block=128, dump_end=False, reports=False, seconds=IN_SECONDS, inp=None):
    """fx_host on the fixed input. Returns (stats, stereo float64 [n, 2], params after the render or
    None, automation reports or None)."""
    out = os.path.join(OUT_DIR, name + ".f32")
    cmd = [build_fx_host(), LIB, "--in", inp or test_input(), "--seconds", str(seconds), "--block", str(block),
           "--out", out]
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


# A type's level on the bank's input against its level at resonance 0. Below the howl the filter's
# level follows its input and the end gains hold it within RES_WINDOW_DB; once it sings, the tone
# has a level of its own whatever the input, so its distance from an input-driven reference
# depends on the input: there the window is SING_WINDOW_DB (README, "Level against resonance").
RES_WINDOW_DB = 6.0
SING_WINDOW_DB = 11.0
RES_BELOW = (0, 30, 60, 80, 85)
RES_SINGING = (88, 90, 95, 100)


def check_reslevel():
    """Every type at its low-pass end, its middle and its far end, resonance 0 to 100 %, at 400 Hz
    and 2 kHz on the bank's input."""
    bad, below, singing = [], [], []
    for t in ("LP 24", "LP 12", "SVF", "Scream", "Comb"):
        for morph in (0, 50, 100):
            for cut in (400, 2000):
                lv = []
                for r in RES_BELOW + RES_SINGING:
                    st, _, _, _ = host("rl", sets=["Type A=" + t, "Morph A=%d" % morph, "Cutoff A=%d" % cut,
                                                   "LFO>Cut A=0", "Resonance A=%d" % r], seconds=4.0)
                    lv.append(st["rms_db"])
                rel = np.array(lv) - lv[0]
                lo, hi = rel[: len(RES_BELOW)], rel[len(RES_BELOW):]
                tag = "%s m%d %d" % (t, morph, cut)
                below.append((float(np.abs(lo).max()), "%s: %+.1f..%+.1f" % (tag, lo.min(), lo.max())))
                singing.append((float(np.abs(hi).max()), "%s: %+.1f..%+.1f" % (tag, hi.min(), hi.max())))
                if np.abs(lo).max() > RES_WINDOW_DB:
                    bad.append("below " + below[-1][1])
                if np.abs(hi).max() > SING_WINDOW_DB:
                    bad.append("singing " + singing[-1][1])
    report("resonance_level_window", not bad, below_window_db=RES_WINDOW_DB, singing_window_db=SING_WINDOW_DB,
           outside=bad or 0, widest_below=max(below)[1], widest_singing=max(singing)[1])


# --------------------------------------------------------------------------- clicks


def click_metric(x, t_from, max_hz):
    """Helix's click detector (see its check.py): the output high-passed at 9 kHz in 1 ms frames,
    each frame's peak against the 90th percentile of the frames within +-250 ms; and the largest
    sample step against the steepest slope a sine at max_hz with the signal's peak can have."""
    sos = butter(4, 9000, "hp", fs=SR, output="sos")
    a = int(t_from * SR)
    seg = x[a:]
    hp = np.abs(sosfilt(sos, x, axis=0)[a:]).max(axis=1)
    frame = SR // 1000
    n = len(hp) // frame
    f = hp[: n * frame].reshape(n, frame).max(axis=1)
    half = 250
    window = np.lib.stride_tricks.sliding_window_view(np.pad(f, half, mode="edge"), 2 * half + 1)[:n]
    ref = np.percentile(window, 90.0, axis=1)
    sig = rms(seg)
    floor = sig * 10 ** (-70 / 20)
    ratio = np.where(f > floor, f / np.maximum(ref, floor), 0.0)
    i = int(np.argmax(ratio))
    peak = np.abs(seg).max()
    jump = np.abs(np.diff(seg, axis=0)).max() / (2 * np.pi * max_hz / SR * peak)
    return float(ratio[i]), t_from + i / 1000.0, db(f[i] / sig), float(jump)


_PAD = None


def pad_input():
    """A smooth chord: four sines (G3 B3 D4 G4), 0.07 each, slowly swelling, 16 s, as WAV (render)
    and as float32 (fx_host). Nothing above 400 Hz, so whatever the 9 kHz high-pass finds the
    plugin made."""
    global _PAD
    if _PAD is None:
        _PAD = os.path.join(OUT_DIR, "pad.wav")
        t = np.arange(int(16 * SR)) / SR
        swell = 0.85 + 0.15 * np.sin(2 * np.pi * 0.3 * t)
        y = sum(0.07 * np.sin(2 * np.pi * f * t + k) for k, f in enumerate((196.0, 246.94, 293.66, 392.0)))
        y = (y * swell).astype(np.float32)
        st = np.stack([y, np.roll(y, 37)], axis=1)
        wavfile.write(_PAD, SR, st)
        st.astype(np.float32).tofile(_PAD.replace(".wav", ".f32"))
    return _PAD


def moves(*pairs):
    return sum((["--at", "%.2f:%s" % (t, v)] for t, v in pairs), [])


def check_clicks():
    # Resonance is high everywhere here: a moved cutoff under a ringing peak is where a step
    # would show. The pad sits low, so the filters' peaks stay in the band they colour.
    base = ["--set", "Resonance A=70", "--set", "Resonance B=60", "--set", "Cutoff A=900", "--set", "Cutoff B=500",
            "--set", "Mix=100"]
    scenes = {
        "cutoff": moves((2, "Cutoff A=100"), (3, "Cutoff A=8000"), (4, "Cutoff A=300"), (5, "Resonance A=95"),
                        (6, "Resonance A=0"), (7, "Resonance A=80"), (8, "Morph A=50"), (9, "Morph A=100"),
                        (10, "Morph A=0"), (11, "Drive=100"), (12, "Drive=0")),
        "types": moves((2, "Type A=LP 12"), (3, "Type A=SVF"), (4, "Type A=Scream"), (5, "Type A=Comb"),
                       (6, "Type A=Off"), (7, "Type A=LP 24"), (8, "Type B=SVF"), (9, "Type B=Comb"),
                       (10, "Type B=Scream"), (11, "Type B=Off")),
        "routing": moves((1.5, "Type B=SVF"), (2, "Routing=Parallel"), (3, "Routing=Stereo"), (4, "Routing=Serial"),
                         (5, "Routing=Stereo"), (6, "Routing=Parallel"), (7, "Spread=100"), (8, "Spread=0"),
                         (9, "Mix=0"), (10, "Mix=100"), (11, "Output=-12"), (12, "Output=0")),
        # Both filters on the LFO, 1.5 octaves each way: every LFO control moved under a jumping
        # shape, then the depths pushed to -3 octaves and +60 % resonance under a smooth one. A
        # jumping shape at that depth drives a self-oscillating peak six octaves in 10 ms: a zap,
        # which is the sound, not a click (README, "LFO").
        "lfo": ["--set", "Type B=LP 12", "--set", "LFO>Cut A=1.5", "--set", "LFO>Cut B=-1.5"] +
               moves((2, "LFO Rate=6"), (3, "LFO Shape=Square"), (4, "LFO Shape=Saw Up"), (5, "LFO Phase=180"),
                     (6, "LFO Sync=1"), (7, "LFO Div=1/16"), (8, "LFO Div=4/1"), (8.5, "LFO Shape=S&H"),
                     (9, "LFO Sync=0"), (9.5, "LFO Shape=Sine"), (10, "LFO>Cut A=-3"), (11, "LFO>Res=60"),
                     (12, "LFO Shape=Drift")),
        # Drift Rate 2: faster, the drift's quick component (7 x the rate) flutters a resonance
        # this high in and out of self-oscillation, a crackle that is the sound of the setting.
        "follow": moves((2, "Env>Cut A=5"), (3, "Sensitivity=100"), (4, "Env>Res=50"), (5, "Env>Cut A=-5"),
                        (6, "Drift>Cut A=3"), (7, "Drift Rate=2"), (8, "Drift>Res=80"), (9, "Env>Cut A=0"),
                        (10, "Drift>Cut A=0")),
    }
    control = None
    for name, mv in scenes.items():
        _, x = render("clicks_" + name, "--in", pad_input(), *base, *mv, seconds=13.0, base=STILL)
        r, t, lvl, jump = click_metric(x, 1.4, 1200.0)
        report("clicks_" + name, r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl, jump_vs_slope=jump)
        if name == "types":
            control = x

    # Program changes on the pad, through every category's first program and back to Init.
    names = params_meta()["programs"]
    firsts = sorted({n.split(" ")[0]: i for i, n in reversed(list(enumerate(names)))}.values())
    ev = ["%.2f:prog:%d" % (1.5 + 0.8 * k, i) for k, i in enumerate(firsts[1:] + [0])]
    _, x, _, _ = host("clicks_programs", *ev, seconds=1.5 + 0.8 * len(firsts) + 1.0, inp=pad_input().replace(".wav", ".f32"))
    r, t, lvl, jump = click_metric(x, 1.4, 1200.0)
    report("clicks_program_changes", r < 4.0, programs=len(firsts), worst_ratio=r, at_s=t, level_db_re_rms=lvl)

    # Positive control (as Helix's): a 0.04 dB gain step and a -66 dBFS one-sample tick must be seen,
    # at 2.5 s, where A is a ringing LP 12 (the comb's brighter floor later would hide the step).
    at = int(2.5 * SR)
    stepped = control.copy()
    stepped[at:] *= 0.995
    ticked = control.copy()
    ticked[at, 0] += 1e-3
    for label, x in (("gain_step_0.04dB", stepped), ("one_sample_1e-3", ticked)):
        r, t, lvl, jump = click_metric(x, 1.4, 1200.0)
        report("clicks_detects_" + label, r > 5.0 and abs(t - 2.5) < 0.05, worst_ratio=r, at_s=t)


# --------------------------------------------------------------------------- the bank


def check_recall():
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
    names = params_meta()["programs"]
    tags = [n.split(" ")[0] for n in names[1:]]
    blocks = [t for k, t in enumerate(tags) if k == 0 or tags[k - 1] != t]
    well_formed = all(re.fullmatch(r"[A-Z]+ \S.*", n) for n in names[1:])
    ok = names[0] == "Init" and well_formed and len(blocks) == len(set(blocks)) and \
        max(len(n) for n in names) <= 24 and 6 <= len(blocks) <= 10 and len(set(names)) == len(names) and \
        len(names) >= 65
    report("program_names", ok, programs=len(names), longest=max(len(n) for n in names),
           categories=", ".join("%s %d" % (t, tags.count(t)) for t in blocks))


def check_distinct():
    names = params_meta()["programs"]
    meta = [p for p in params_meta()["params"] if not is_viz(p)]
    allp = params_meta()["params"]
    vals = [np.array([d["value"] for d in dump(program=i) if not is_viz(allp[d["index"]])]) for i in range(len(names))]
    worst = (99, "")
    for i in range(len(vals)):
        for j in range(i):
            apart = [p["name"] for p, a, b in zip(meta, vals[i], vals[j]) if abs(a - b) > 1e-6]
            if len(apart) < worst[0]:
                worst = (len(apart), "%s / %s" % (names[j], names[i]))
    report("programs_distinct", worst[0] >= 2, closest_pair=worst[1], params_apart=worst[0])


# A program sits within this many dB of the bank's median level on the fixed input. A filter
# that keeps only a band, or a comb that rings, moves the level by design; 9 dB keeps a program
# change from being a jump in loudness (Helix's window).
LOUDNESS_WINDOW_DB = 9.0


def check_programs():
    names = params_meta()["programs"]
    ref = input_rms_db()
    levels, bad = [], []
    for i, name in enumerate(names):
        stats, x, _, _ = host("prog_%d" % i, program=i)
        dc = db(np.abs(x.mean(axis=0)).max())
        levels.append(stats["rms_db"] - ref)
        if not (stats["nonfinite"] == 0 and stats["peak_db"] < 0.0 and stats["rms_db"] > -60.0 and dc < -50.0):
            bad.append("%s peak %.1f rms %.1f dc %.1f" % (name, stats["peak_db"], stats["rms_db"], dc))
    med = float(np.median(levels))
    out = [(round(l - med, 1), n) for l, n in zip(levels, names) if abs(l - med) > LOUDNESS_WINDOW_DB]
    order = np.argsort(levels)
    report("programs_all_sound", not bad, programs=len(names), problems=bad or 0)
    report("programs_loudness_window", not out, median_vs_input_db=med, window_db=LOUDNESS_WINDOW_DB,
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
            if not (stats["nonfinite"] == 0 and stats["peak_db"] < 0.0 and stats["rms_db"] > -60.0):
                bad.append("%s b%d peak %.1f" % (names[i], block, stats["peak_db"]))
    report("programs_block_matrix", not bad, programs=[names[i] for i in picks], problems=bad or 0)


def check_cpu():
    names = params_meta()["programs"]
    cpus = []
    for i in range(len(names)):
        stats, _ = render("cpu_%d" % i, "--program", str(i), "--in", "drums", seconds=8.0, base=())
        cpus.append((stats["cpu_pct"], i))
    worst = max(cpus)
    # Every model running at once: both filters crossfading between two types on every block is
    # not reachable, so the heaviest steady state is Comb against Scream, plus every source.
    stats, _ = render("worst_case", "--in", "drums", "--set", "Type A=Comb", "--set", "Type B=Scream",
                      "--set", "Routing=Parallel", "--set", "Resonance A=90", "--set", "Drive=100", "--set", "Spread=100",
                      "--set", "LFO Shape=Drift", "--set", "LFO Rate=8", "--set", "Env>Cut A=3", "--set", "Drift>Cut B=2",
                      seconds=8.0, base=())
    report("cpu_budget", cpus[0][0] < 0.30 and worst[0] < 0.60 and stats["cpu_pct"] < 0.60, init_pct=cpus[0][0],
           worst_program_pct=worst[0], worst_program=names[worst[1]], worst_settings_pct=stats["cpu_pct"])


# --------------------------------------------------------------------------- dice

DICE_KEEP = ("Output", "Mix", "Dice Mode")
MOTION = ("LFO Sync", "LFO Rate", "LFO Div", "LFO Shape", "LFO Phase", "LFO>Cut A", "LFO>Cut B", "LFO>Res",
          "Attack", "Release", "Sensitivity", "Env>Cut A", "Env>Cut B", "Env>Res",
          "Drift Rate", "Drift>Cut A", "Drift>Cut B", "Drift>Res")
MIN_MOVED = {"All": 12, "Sound": 5, "Motion": 7, "Nudge": 10}


def check_dice():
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
               level_vs_init_db=[round(min(levels), 1), round(max(levels), 1)], nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches), kept_moved=sorted(set(kept)) or 0,
               outside_mode=sorted(set(wrong))[:6] or 0,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))

    levels = []
    for k in range(40):
        stats, _, _, _ = host("dice_wide_%d" % k, "%g:set:Dice=@1" % (0.05 + 0.0113 * k))
        levels.append((stats["rms_db"] - init_stats["rms_db"], stats["peak_db"]))
    report("dice_all_40_rolls", max(l for l, _ in levels) <= 10.0 and min(l for l, _ in levels) >= -10.0 and
           max(p for _, p in levels) < 0.0, level_vs_init_db=[round(min(l for l, _ in levels), 1),
                                                             round(max(l for l, _ in levels), 1)],
           worst_peak_dbfs=max(p for _, p in levels))


def check_program_keeps_dice_mode():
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
    "cutoff": check_cutoff,
    "comb": check_comb,
    "sweep": check_sweep,
    "sync": check_sync,
    "spread": check_spread,
    "routing": check_routing,
    "follower": check_follower,
    "drift": check_drift,
    "latency": check_latency,
    "bounded": check_bounded,
    "selfosc": check_selfosc,
    "reslevel": check_reslevel,
    "clicks": check_clicks,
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
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="tide_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Renders in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
