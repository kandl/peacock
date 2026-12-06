#!/usr/bin/env python3
"""Helix sound checks: renders scenarios through tools/render/render and measures them.

Run from anywhere with the workspace venv:
    .venv/bin/python -I plugins/Helix/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

The checks, and what each one is really asking:

  image     Is it a single-sideband shifter? A tone at f must come out at f + Shift (Up) with
            the other sideband at f - Shift at least 40 dB down.
  subsonic  A downward shift must not leave rumble under 20 Hz: a tone moved to 5 Hz sits 20 dB
            under the same tone moved to 200 Hz, and 40 Hz passes.
  bounded   Feedback 100 % with noise into it for 30 s: no runaway, no NaN, no DC.
  sync      Sync 1/1 at 120 bpm must turn the spiral once per bar, a 2 s sweep period.
  barber    The barber-pole program's comb peaks must keep sliding the same way for 20 s, at
            one comb spacing per 1 / Shift seconds.
  clicks    Shift and Delay moves must not click.
  knobclicks  Tone turned quickly through and to 0 at blocks 32, 128 and 512 must not click.
  stereo    Stereo 0 keeps the sides identical; Stereo 100 pulls them apart.
  recall    Every program, dumped out of the plugin, equals the same values set by name; program
            0 is Init; the eight programs of earlier versions kept their values.
  names     Init, then category blocks of tagged names, 24 characters at most.
  distinct  Every pair of programs differs in at least two parameters.
  programs  Every program on a drum loop over a pad: finite, under 0 dBFS, not silent, no DC,
            inside the bank's loudness window; Init and one per category at blocks 32/128/512.
  cpu       The costliest program and the worst settings within the budget.
  dice      Each Dice Mode moves only its group, never Output, Mix or Dice Mode, springs back,
            and every roll sounds within 10 dB of Init; Nudge from programs outside the Dice's
            ranges stays a small step.
  dicemode  A program change leaves Dice Mode alone.
  dicereports  A roll reaches the host, within the 12-per-tick budget.

The sound checks before `recall` were written against the defaults before Init (Feedback 70,
Stereo 50), so render() sets those by name.

tests/fx_host.cpp (compiled on demand) plays a fixed input and reads every parameter back,
which the render harness cannot.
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
from scipy.signal import butter, hilbert, lfilter, sosfilt

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Helix", "build", "native",
                   "helix.dylib" if sys.platform == "darwin" else "helix.so")
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
SR = 44100
BPM = 120.0

# The defaults before Init; the sound checks were written against them.
OLD_DEFAULTS = ["Feedback=70", "Stereo=50"]

OUT_DIR = None


def render(name, *args, seconds=8.0, block=128, base=OLD_DEFAULTS):
    """Render with the harness; returns (stats dict, stereo float array [n, 2]). `base` is set
    first, so the scenario's own --set and --program win over it."""
    path = os.path.join(OUT_DIR, name + ".wav")
    cmd = [RENDER, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path] + \
        sum((["--set", v] for v in base), []) + list(args)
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


results = []


def report(name, ok, **numbers):
    results.append((name, ok, numbers))
    fmt = ", ".join("%s=%s" % (k, ("%.4g" % v) if isinstance(v, float) else v) for k, v in numbers.items())
    print("%-30s %s  %s" % (name, "PASS" if ok else "FAIL", fmt), flush=True)


# --------------------------------------------------------------------------- sidebands


def spectrum(y, nfft=None):
    n = len(y)
    w = y * np.hanning(n)
    nfft = nfft or 1 << int(np.ceil(np.log2(n)))
    sp = np.abs(np.fft.rfft(w, nfft))
    return np.fft.rfftfreq(nfft, 1.0 / SR), sp


def peak_near(fr, sp, fc, half=25.0):
    """Peak level and its frequency in a band around fc (|fc|: a negative sideband folds)."""
    fc = abs(fc)
    m = (fr > max(fc - half, 0.0)) & (fr < fc + half)
    if not m.any():
        return 1e-30, 0.0
    i = int(np.argmax(sp[m]))
    return float(sp[m][i]), float(fr[m][i])


def check_image():
    """Feedback 0, Mix 100: the wet output is the shifter alone."""
    for direction, sign in (("Up", 1), ("Down", -1)):
        tones = (100, 150, 220, 440, 1000, 2200, 5000, 10000) if sign > 0 else (220, 440, 1000, 2200, 5000, 10000)
        rejections, errors = [], []
        for f0 in tones:
            _, x = render("image_%s_%d" % (direction, f0), "--in", "sine:%d" % f0, "--set", "Mix=100",
                          "--set", "Feedback=0", "--set", "Sync=0", "--set", "Shift=100",
                          "--set", "Direction=" + direction, seconds=3.0)
            fr, sp = spectrum(x[SR:, 0])
            want, at = peak_near(fr, sp, f0 + sign * 100)
            img, _ = peak_near(fr, sp, f0 - sign * 100)
            rejections.append(db(img / max(want, 1e-30)))
            errors.append(at - (f0 + sign * 100))
        ok = max(rejections) <= -40.0 and max(abs(e) for e in errors) < 2.0
        report("image_%s_100Hz" % direction, ok, tones_hz=list(tones),
               worst_image_db=max(rejections), best_image_db=min(rejections),
               worst_freq_err_hz=max(abs(e) for e in errors))

    # The contract's band ends: 40 Hz and 15 kHz.
    rej = []
    for f0 in (40, 15000):
        _, x = render("image_edge_%d" % f0, "--in", "sine:%d" % f0, "--set", "Mix=100", "--set", "Feedback=0",
                      "--set", "Sync=0", "--set", "Shift=100", "--set", "Direction=Up", seconds=3.0)
        fr, sp = spectrum(x[SR:, 0])
        want, _ = peak_near(fr, sp, f0 + 100)
        img, _ = peak_near(fr, sp, f0 - 100)
        rej.append(db(img / max(want, 1e-30)))
    report("image_band_edges", max(rej) <= -40.0, at_40hz_db=rej[0], at_15khz_db=rej[1])

    # A big shift with no feedback is pure ring-modulation-like transposition: one tone in,
    # one tone out. Checks that the shifter stays clean far from the default setting.
    _, x = render("image_big_shift", "--in", "sine:1000", "--set", "Mix=100", "--set", "Feedback=0",
                  "--set", "Sync=0", "--set", "Shift=1500", "--set", "Direction=Up", seconds=3.0)
    fr, sp = spectrum(x[SR:, 0])
    want, at = peak_near(fr, sp, 2500)
    img, _ = peak_near(fr, sp, -500)
    report("image_1500Hz_shift", db(img / want) <= -40.0, out_hz=at, image_db=db(img / want))


def check_subsonic():
    """A downward shift lands whatever sat just above Shift Hz just above 0 Hz: a 105 Hz tone
    shifted down 100 Hz is a 5 Hz tone, rumble the speakers cannot play but the headroom pays
    for. The wet output's high pass must hold it 20 dB under the same tone landing at 200 Hz,
    and leave 40 Hz within 4 dB."""
    def wet_level(f_in, f_out, shift):
        _, x = render("subsonic_%d" % f_in, "--in", "sine:%d" % f_in, "--set", "Mix=100", "--set", "Feedback=0",
                      "--set", "Sync=0", "--set", "Shift=%d" % shift, "--set", "Direction=Down", seconds=4.0)
        fr, sp = spectrum(x[2 * SR:, 0])
        return peak_near(fr, sp, f_out, half=3.0)[0]
    ref = wet_level(300, 200, 100)
    at5 = db(wet_level(105, 5, 100) / ref)
    at40 = db(wet_level(140, 40, 100) / ref)
    report("subsonic_down_shift", at5 <= -20.0 and at40 >= -4.0, out_5hz_db=at5, out_40hz_db=at40)


# --------------------------------------------------------------------------- the loop


def check_bounded():
    # 30 s of continuous noise into Feedback 100 %: the worst build-up there is.
    for label, extra in (("flat", []), ("dark", ["--set", "Tone=-100"]), ("thin", ["--set", "Tone=100"]),
                         ("short", ["--set", "Delay=0.5"]), ("long", ["--set", "Delay=1000"]),
                         ("big_shift", ["--set", "Shift=900"]), ("down", ["--set", "Direction=Down"])):
        stats, x = render("fb100_" + label, "--in", "noise", "--set", "Feedback=100", "--set", "Mix=100",
                          "--set", "Sync=0", *extra, seconds=30.0)
        mid = db(rms(x[10 * SR:15 * SR]))
        late = db(rms(x[25 * SR:30 * SR]))
        # Bounded means it has stopped growing by the end, which is the last two adjacent
        # windows, not 12.5 s against 27.5 s. At Delay 1000 ms the loop goes round once a
        # second, so 30 s is only 30 passes and it is still filling: the level climbs 1.0, 0.7,
        # 0.4, 0.1, 0.0 dB over successive windows. That is convergence. Growth that never
        # settles would still be caught here, because it would show up between the last two.
        settle = db(rms(x[25 * SR:30 * SR])) - db(rms(x[20 * SR:25 * SR]))
        # "no DC": the mean offset, plus the energy below 20 Hz as an absolute level. Absolute,
        # not as a fraction of the output: the fraction rises simply because Tone at -100 takes
        # the top off everything else, which is the knob doing its job. What matters is whether
        # there is subsonic energy loud enough to eat headroom or move a woofer. It is not
        # tested for growth -- a 2.5 s window holds only a few cycles at these frequencies, so
        # the level scatters over 13 dB between windows with no trend, and any threshold tight
        # enough to mean something would be inside that scatter. The settle test above watches
        # for accumulation on the full band, where the estimate is good to 0.1 dB.
        sos = butter(4, 20, "lp", fs=SR, output="sos")
        sub = db(rms(sosfilt(sos, x[5 * SR:, 0])))
        ok = (stats["nonfinite"] == 0 and stats["peak_db"] < 0.0 and abs(stats["dc"]) < 0.001
              and settle < 0.5 and sub < -30.0)
        report("fb100_30s_noise_" + label, ok, peak_db=stats["peak_db"], dc=stats["dc"],
               rms_10_15s_db=mid, rms_25_30s_db=late, settle_db=settle, below_20hz_dbfs=sub)

    # Feedback 100 % with the input taken away: it must decay, not hold or grow.
    stats, x = render("fb100_decay", "--in", "noise", "--in-len", "2.0", "--set", "Feedback=100",
                      "--set", "Mix=100", "--set", "Sync=0", seconds=30.0)
    a, b = db(rms(x[3 * SR:5 * SR])), db(rms(x[25 * SR:30 * SR]))
    report("fb100_decays_after_input", b < a and stats["nonfinite"] == 0, rms_3_5s_db=a, rms_25_30s_db=b)


# --------------------------------------------------------------------------- sweep rate


def parabolic(c, i):
    """Sub-sample offset of a peak at index i of c."""
    if 0 < i < len(c) - 1:
        den = c[i - 1] - 2 * c[i] + c[i + 1]
        return 0.5 * (c[i - 1] - c[i + 1]) / den if den != 0 else 0.0
    return 0.0


def beat_hz(y, lo=0.1, hi=8.0):
    """Dominant modulation rate of a signal's amplitude envelope, in Hz."""
    env = np.abs(hilbert(y))
    env = env - env.mean()
    n = len(env)
    sp = np.abs(np.fft.rfft(env * np.hanning(n)))
    fr = np.fft.rfftfreq(n, 1.0 / SR)
    m = (fr > lo) & (fr < hi)
    off = int(np.argmax(m))
    i = int(np.argmax(sp[m]))
    return float(fr[off + i] + parabolic(sp[off:off + m.sum()], i) * (fr[1] - fr[0]))


def _frames(y, t0, t1, band, step, win):
    hz_per_bin = SR / win
    lo, hi = int(band[0] / hz_per_bin), int(band[1] / hz_per_bin)
    out = []
    for t in np.arange(t0, t1 - win / SR, step):
        a = int(t * SR)
        sp = np.abs(np.fft.rfft(y[a:a + win] * np.hanning(win)))[lo:hi]
        out.append(sp - sp.mean())
    return out, hz_per_bin


def comb_drift(y, t0, t1, band=(300.0, 6000.0), step=0.5, win=16384, maxlag=40):
    """How fast and which way the loop's comb peaks slide, in Hz per second.

    Successive magnitude spectra are cross-correlated in linear frequency; the lag that lines
    them up is the drift. Calibrated against synthetic frames of known drift: unbiased to
    within 1.5 % on a noise input. Returns (drifts per window, Hz per bin).
    """
    frames, hz_per_bin = _frames(y, t0, t1, band, step, win)
    drifts = []
    lags = np.arange(-maxlag, maxlag + 1)
    for p, q in zip(frames, frames[1:]):
        c = [float(np.dot(p[maxlag:-maxlag], q[maxlag + k:len(q) - maxlag + k])) for k in lags]
        i = int(np.argmax(c))
        drifts.append((lags[i] + parabolic(c, i)) * hz_per_bin / step)
    return np.array(drifts), hz_per_bin


def comb_spacing(y, t0, t1, band=(300.0, 6000.0), step=0.5, win=16384, lo_hz=40.0, hi_hz=500.0):
    """The spacing of the loop's comb peaks in Hz, from the autocorrelation of each spectrum.

    Autocorrelations are averaged, not spectra: the comb moves, so averaging spectra would
    smear it away. The spacing is 1 / (the loop's effective delay), which is the Delay setting
    plus the group delay of the phase-difference network at these frequencies.
    """
    frames, hz_per_bin = _frames(y, t0, t1, band, step, win)
    lo, hi = int(lo_hz / hz_per_bin), int(hi_hz / hz_per_bin)
    acc = np.zeros(hi - lo)
    for p in frames:
        f = p / max(float(np.sqrt(np.dot(p, p))), 1e-20)
        acc += [float(np.dot(f[:len(f) - k], f[k:])) for k in range(lo, hi)]
    i = int(np.argmax(acc))
    return (lo + i + parabolic(acc, i)) * hz_per_bin


def check_sync():
    # Sync 1/1 at 120 bpm is one bar = 2 s, so Shift is 0.5 Hz and the wet sits 0.5 Hz above the
    # dry: at Mix 50 the two beat against each other once every 2 s.
    for bpm, div, want in ((120.0, "1/1", 2.0), (120.0, "1/2", 1.0), (90.0, "1/1", 4 * 60 / 90)):
        _, x = render("sync_%g_%s" % (bpm, div.replace("/", "-")), "--in", "sine:1000", "--set", "Sync=1",
                      "--set", "Division=" + div, "--set", "Feedback=0", "--set", "Mix=50",
                      "--set", "Stereo=0", "--bpm", str(bpm), seconds=16.0)
        f = beat_hz(x[SR:, 0])
        period = 1.0 / f if f > 0 else 0.0
        report("sync_%s_at_%gbpm" % (div, bpm), abs(period - want) < 0.05 * want,
               sweep_period_s=period, want_s=want)

    # The same statement measured on the loop itself: the comb peaks move one whole comb spacing
    # every 1 / Shift seconds. Measuring the spacing rather than assuming 1 / Delay is the point:
    # the loop also contains the phase-difference network, whose group delay widens the spacing.
    _, x = render("sync_comb", "--in", "noise", "--set", "Sync=1", "--set", "Division=1/1",
                  "--set", "Feedback=85", "--set", "Mix=100", "--set", "Delay=6", "--bpm", "120",
                  seconds=14.0)
    d, _ = comb_drift(x[:, 0], 2.0, 14.0)
    spacing = comb_spacing(x[:, 0], 2.0, 14.0)
    turns = float(np.median(d)) / spacing          # spacings per second, must equal Shift
    report("sync_comb_turns_per_s", abs(turns / 0.5 - 1.0) < 0.1 and (d > 0).all(),
           spacings_per_s=turns, want_shift_hz=0.5, comb_spacing_hz=spacing,
           loop_delay_ms=1000.0 / spacing, drift_hz_per_s=float(np.median(d)),
           windows_up=int((d > 0).sum()), windows=len(d))


def check_barber():
    """The barber pole: Endless Rise and Endless Fall for 20 s."""
    for name, label, sign in (("SWEEP Endless Rise", "Endless_Rise", 1), ("SWEEP Endless Fall", "Endless_Fall", -1)):
        prog = program_index(name)
        _, x = render("barber_%d" % prog, "--program", str(prog), "--in", "noise", "--set", "Mix=100",
                      seconds=22.0, base=())
        d, hz_bin = comb_drift(x[:, 0], 1.5, 21.5)
        spacing = comb_spacing(x[:, 0], 1.5, 21.5)
        turns = float(np.median(d)) / spacing
        same = int((np.sign(d) == sign).sum())
        ok = same == len(d) and abs(abs(turns) / 0.2 - 1.0) < 0.1
        report("barber_%s_20s" % label, ok, spacings_per_s=turns, want_shift_hz=sign * 0.2,
               comb_spacing_hz=spacing, loop_delay_ms=1000.0 / spacing,
               drift_hz_per_s=float(np.median(d)), windows_same_way=same, windows=len(d),
               hz_per_bin=float(hz_bin))

    # Long delay: each repeat lands one Shift higher than the one before. Spiral Echoes is 25 Hz
    # at 375 ms. The wet has already been through the shifter once, so repeat k sits at
    # f + (k + 1) x Shift.
    _, x = render("barber_echoes", "--program", str(program_index("ECHO Spiral Echoes")), "--in", "sine:1000",
                  "--in-len", "0.25", "--set", "Mix=100", seconds=4.0, base=())
    found = []
    for k in range(4):
        a = int((0.08 + k * 0.375) * SR)
        fr, sp = spectrum(x[a:a + int(0.2 * SR), 0], nfft=1 << 17)
        _, at = peak_near(fr, sp, 1000 + 25 * (k + 1), half=15.0)
        found.append(at)
    errs = [f - (1000 + 25 * (k + 1)) for k, f in enumerate(found)]
    steps = [b - a for a, b in zip(found, found[1:])]
    report("echoes_climb_25hz", max(abs(e) for e in errs) < 4.0, repeat_hz=[round(f, 1) for f in found],
           err_hz=[round(e, 2) for e in errs], step_hz=[round(s, 2) for s in steps])


# --------------------------------------------------------------------------- clicks


def click_metric(x, t_from, max_hz):
    """Click detector for smooth test signals, scanning everything from t_from on.

    A click is a step: broadband energy that smooth material does not have. The output is high
    passed at 9 kHz and cut into 1 ms frames, and each frame's peak is compared with the 90th
    percentile of the frames within +-250 ms. Frames quieter than -70 dB below the signal RMS
    are ignored.

    The reference is a high percentile of a long window rather than a local median because a
    click is an isolated event -- one frame in five hundred, which cannot move a 90th percentile
    -- while the loop has a noise floor of its own that recurs on every pass. At high feedback
    the recursive filters' float32 rounding error circulates and comes back once per loop delay,
    so with Delay at 6 ms there is a six-sample burst every 6 ms. It measures about -93 dBFS and
    the waveform through it is smooth to the sample, but against a local median it looked like a
    click, because the median is taken over 81 ms and the bursts are 6 ms apart. A percentile
    over half a second sees them for what they are: the floor, not an event.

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
    half = 250
    window = np.lib.stride_tricks.sliding_window_view(
        np.pad(f, half, mode="edge"), 2 * half + 1)[:n]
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
    """A smooth chord: four sines (G3 B3 D4 G4), 0.07 each, slowly swelling, 14 s.

    The harness's own chord is built from saw-like partials whose edges are themselves broadband
    steps every cycle, which the click detector cannot tell from a click. This pad has nothing
    above 400 Hz, so anything the 9 kHz high pass finds was made by the plugin.
    """
    global _PAD
    if _PAD is None:
        _PAD = os.path.join(OUT_DIR, "pad.wav")
        t = np.arange(int(14 * SR)) / SR
        swell = 0.85 + 0.15 * np.sin(2 * np.pi * 0.3 * t)
        y = sum(0.07 * np.sin(2 * np.pi * f * t + k) for k, f in enumerate((196.0, 246.94, 293.66, 392.0)))
        y = (y * swell).astype(np.float32)
        wavfile.write(_PAD, SR, np.stack([y, np.roll(y, 37)], axis=1))
    return _PAD


def src(name):
    return pad_input() if name == "pad" else name


def check_clicks():
    # Shift moves, by hand and by Sync, plus a Direction flip at a large shift.
    shift_moves = ["--at", "2.0:Shift=0.05", "--at", "3.0:Shift=8", "--at", "4.0:Shift=120",
                   "--at", "5.0:Direction=Down", "--at", "6.0:Shift=0.2", "--at", "7.0:Sync=1",
                   "--at", "8.0:Division=1/16", "--at", "9.0:Division=2/1", "--at", "10.0:Sync=0"]
    for inp, hz in (("sine:220", 440.0), ("pad", 800.0)):
        _, x = render("clicks_shift_" + inp.replace(":", ""), "--in", src(inp), "--set", "Mix=100",
                      "--set", "Sync=0", "--set", "Feedback=60", *shift_moves, seconds=11.0)
        r, t, lvl, jump = click_metric(x, 1.9, hz)
        report("clicks_shift_" + inp, r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl,
               jump_vs_slope=jump)

    # Delay moves across the whole range, including the 1 s -> 6 ms collapse that the crossfade
    # in helix::DelayGlide exists for.
    delay_moves = ["--at", "2.0:Delay=0.5", "--at", "3.0:Delay=40", "--at", "4.0:Delay=1000",
                   "--at", "6.0:Delay=6", "--at", "7.0:Delay=7", "--at", "8.0:Delay=250",
                   "--at", "9.0:Delay=3"]
    for inp, hz in (("sine:220", 440.0), ("pad", 800.0)):
        _, x = render("clicks_delay_" + inp.replace(":", ""), "--in", src(inp), "--set", "Mix=100",
                      "--set", "Sync=0", "--set", "Shift=0.5", "--set", "Feedback=80",
                      *delay_moves, seconds=11.0)
        r, t, lvl, jump = click_metric(x, 1.9, hz)
        report("clicks_delay_" + inp, r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl,
               jump_vs_slope=jump)

    # Everything else a hand can move: Feedback, Tone across its whole range, Stereo, Mix.
    colour_moves = ["--at", "2.0:Feedback=95", "--at", "3.0:Tone=-100", "--at", "4.0:Tone=100",
                    "--at", "5.0:Tone=0", "--at", "6.0:Stereo=100", "--at", "7.0:Stereo=0",
                    "--at", "8.0:Mix=0", "--at", "9.0:Mix=100", "--at", "10.0:Feedback=0"]
    control = None
    for inp, hz in (("sine:220", 440.0), ("pad", 800.0)):
        _, x = render("clicks_colour_" + inp.replace(":", ""), "--in", src(inp), "--set", "Mix=100",
                      "--set", "Sync=0", "--set", "Shift=0.5", *colour_moves, seconds=11.0)
        r, t, lvl, jump = click_metric(x, 1.9, hz)
        report("clicks_colour_" + inp, r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl,
               jump_vs_slope=jump)
        if inp == "pad":
            control = x

    # Positive control: every check above only says the detector found nothing, which is also
    # what a broken detector says. So put a click into the hardest render and insist it is seen.
    # A gain step of 0.995 is a step of 0.04 dB, far gentler than anything a parameter move
    # could produce, and a single sample of 1e-3 is a -66 dBFS tick. Both must clear the 4.0
    # limit the checks use, with margin.
    at = int(5.5 * SR)
    stepped = control.copy()
    stepped[at:] *= 0.995
    ticked = control.copy()
    ticked[at, 0] += 1e-3
    for label, x in (("gain_step_0.04dB", stepped), ("one_sample_1e-3", ticked)):
        r, t, lvl, jump = click_metric(x, 1.9, 800.0)
        report("clicks_detects_" + label, r > 5.0 and abs(t - 5.5) < 0.05, worst_ratio=r,
               at_s=t, level_db_re_rms=lvl, jump_vs_slope=jump)

    # Untouched: the loop itself must not tick as it runs. The floor for the two scans above.
    for name in ("SWEEP Endless Rise", "METAL Metal Ring", "JET Jet Stream"):
        prog = program_index(name)
        _, x = render("clicks_idle_p%d" % prog, "--program", str(prog), "--in", src("pad"),
                      "--set", "Mix=100", seconds=10.0, base=())
        r, t, lvl, jump = click_metric(x, 1.0, 800.0)
        report("clicks_idle_" + name.split(" ", 1)[1].replace(" ", "_").lower(), r < 4.0, worst_ratio=r, at_s=t,
               level_db_re_rms=lvl, jump_vs_slope=jump)


# --------------------------------------------------------------------------- stereo and programs


def check_stereo():
    for stereo, want in ((0, "mono"), (50, "half"), (100, "wide")):
        _, x = render("stereo_%d" % stereo, "--in", "sine:440", "--set", "Mix=100", "--set", "Sync=0",
                      "--set", "Shift=3", "--set", "Feedback=0", "--set", "Stereo=%d" % stereo,
                      seconds=6.0)
        seg = x[2 * SR:, :]
        c = float(np.corrcoef(seg[:, 0], seg[:, 1])[0, 1])
        bal = db(rms(seg[:, 0])) - db(rms(seg[:, 1]))
        # Stereo is a phase offset, so the two sides keep the same level at every setting.
        ok = abs(bal) < 0.5 and ((stereo == 0 and c > 0.999) or (stereo == 50 and abs(c) < 0.1)
                                 or (stereo == 100 and c < -0.999))
        report("stereo_%d_%s" % (stereo, want), ok, lr_correlation=c, lr_balance_db=bal)


# --------------------------------------------------------------------------- the bank


FX_HOST_SRC = os.path.join(HERE, "fx_host.cpp")
PARAMS_JSON = os.path.join(ROOT, "plugins", "Helix", "build", "params.json")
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
    """The fixed input of the bank and Dice checks, written once as interleaved float32: a drum
    loop (kick, snare, closed hats) over a sustained Cmaj7 saw pad, 120 bpm, deterministic."""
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


def host(name, *args, program=None, sets=(), block=128, dump_end=False, reports=False, seconds=IN_SECONDS):
    """fx_host on the fixed input. Returns (stats, stereo float64 [n, 2], params after the render or
    None, automation reports or None)."""
    out = os.path.join(OUT_DIR, name + ".f32")
    cmd = [build_fx_host(), LIB, "--in", test_input(), "--seconds", str(seconds), "--block", str(block),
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


# The eight programs of earlier versions, with their old values (Output 0 dB in all of them),
# restated here independently of Helix.cpp so that the two have to agree.
LEGACY = (
    ("SWEEP Endless Rise",   (50, 0, 0.2, "1/1", "Up", 70, 6, 0, 50)),
    ("SWEEP Endless Fall",   (50, 0, 0.2, "1/1", "Down", 70, 6, 0, 50)),
    ("SYNC Slow Barber",     (55, 1, 0.2, "2/1", "Down", 78, 9, -15, 70)),
    ("ECHO Spiral Echoes",   (45, 0, 25.0, "1/1", "Up", 72, 375, -20, 60)),
    ("METAL Metal Ring",     (100, 0, 180.0, "1/1", "Up", 38, 2.5, 0, 30)),
    ("DETUNE Wide Detune",   (50, 0, 0.4, "1/1", "Up", 0, 6, 0, 100)),
    ("JET Jet Stream",       (60, 0, 1.5, "1/1", "Up", 86, 3.5, 10, 85)),
    ("SWEEP Down the Drain", (65, 0, 0.8, "1/1", "Down", 84, 14, -25, 60)),
)
LEGACY_NAMES = ("Mix", "Sync", "Shift", "Division", "Direction", "Feedback", "Delay", "Tone", "Stereo")


def check_recall():
    """Every program traced out of the plugin equals the same values set by name, value for
    value and sample for sample; program 0 is Init and equals the defaults; the programs of
    earlier versions kept their values."""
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

    bad = []
    for name, vals in LEGACY:
        if name not in names:
            bad.append(name + " missing")
            continue
        sets = ["%s=%s" % (k, v) for k, v in zip(LEGACY_NAMES, vals)] + ["Output=0"]
        d = nonviz_diff(dump(program=names.index(name)), dump(sets))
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


# The earlier bank shipped Endless Rise and Endless Fall as mirror images, apart only in
# Direction. Both keep their old values, so this one pair is allowed one parameter, and that
# parameter must be Direction.
MIRROR_PAIR = ("SWEEP Endless Rise", "SWEEP Endless Fall")


def check_distinct():
    """Every pair of programs differs in at least two parameters (the legacy mirror pair in
    Direction only)."""
    names = params_meta()["programs"]
    meta = [p for p in params_meta()["params"] if not is_viz(p)]
    vals = [np.array([d["value"] for d in dump(program=i) if not is_viz(params_meta()["params"][d["index"]])])
            for i in range(len(names))]
    worst, mirror = (99, ""), None
    for i in range(len(vals)):
        for j in range(i):
            apart = [p["name"] for p, a, b in zip(meta, vals[i], vals[j]) if abs(a - b) > 1e-6]
            if {names[i], names[j]} == set(MIRROR_PAIR):
                mirror = apart
            elif len(apart) < worst[0]:
                worst = (len(apart), "%s / %s" % (names[j], names[i]))
    report("programs_distinct", worst[0] >= 2 and mirror == ["Direction"], closest_pair=worst[1],
           params_apart=worst[0], mirror_pair_apart=mirror)


# A program sits within this many dB of the bank's median level on the fixed input. Mix and the
# loop's resonance move the level by design; 9 dB keeps a program change from being a jump in
# loudness while leaving the quiet detunes and the ringing jets their character.
LOUDNESS_WINDOW_DB = 9.0


# A downward shift moves whatever sits near Shift Hz to near 0 Hz. The band under 8 Hz must stay
# this far under the program's RMS (the input's sits 33 dB under): a tenth of its amplitude,
# where it costs no headroom worth naming. Before the wet output had its 20 Hz high pass,
# programs that turned a kick or a chord root into subsonic rumble measured 11 to 17 dB.
SUBSONIC_UNDER_DB = 20.0
SUBSONIC = butter(2, 8.0 / (SR / 2.0), "low", output="sos")


def subsonic_under_db(x):
    """How far the band under 8 Hz sits under the whole signal's RMS, in dB."""
    return db(rms(x.ravel())) - db(rms(sosfilt(SUBSONIC, x, axis=0).ravel()))


def check_programs():
    """Every program on the fixed input at a 128 block: finite, under 0 dBFS, not silent, no DC
    and no subsonic rumble, and inside the bank's loudness window. Init and one program per
    category also at blocks 32 and 512."""
    names = params_meta()["programs"]
    ref = input_rms_db()
    levels, bad, subs = [], [], []
    for i, name in enumerate(names):
        stats, x, _, _ = host("prog_%d" % i, program=i)
        dc = db(np.abs(x.mean(axis=0)).max())
        sub = subsonic_under_db(x)
        levels.append(stats["rms_db"] - ref)
        subs.append((sub, name))
        if not (stats["nonfinite"] == 0 and stats["peak_db"] < 0.0 and stats["rms_db"] > -60.0 and dc < -50.0
                and sub > SUBSONIC_UNDER_DB):
            bad.append("%s peak %.1f rms %.1f dc %.1f sub %.1f" % (name, stats["peak_db"], stats["rms_db"], dc, sub))
    med = float(np.median(levels))
    out = [(round(l - med, 1), n) for l, n in zip(levels, names) if abs(l - med) > LOUDNESS_WINDOW_DB]
    order = np.argsort(levels)
    report("programs_all_sound", not bad, programs=len(names), problems=bad or 0,
           least_subsonic_margin="%s %.1f dB" % (min(subs)[1], min(subs)[0]))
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
    """The render harness's CPU figure (the method this suite always used) for every program on
    drums at a 128 block, and for the heaviest settings the plugin allows."""
    names = params_meta()["programs"]
    cpus = []
    for i in range(len(names)):
        stats, _ = render("cpu_%d" % i, "--program", str(i), "--in", "drums", seconds=8.0, base=())
        cpus.append((stats["cpu_pct"], i))
    worst = max(cpus)
    stats, _ = render("worst_case", "--in", "drums", "--set", "Mix=100", "--set", "Feedback=100",
                      "--set", "Shift=2000", "--set", "Delay=0.5", "--set", "Tone=-100",
                      "--set", "Stereo=100", "--set", "Sync=0", seconds=8.0, base=())
    report("cpu_budget", cpus[0][0] < 0.30 and worst[0] < 0.60 and stats["cpu_pct"] < 0.60, init_pct=cpus[0][0],
           worst_program_pct=worst[0], worst_program=names[worst[1]], worst_settings_pct=stats["cpu_pct"])


# --------------------------------------------------------------------------- dice

# What a roll never touches, and what it rolls under Motion (the rest it rolls is Sound).
DICE_KEEP = ("Output", "Mix", "Dice Mode")
MOTION = ("Shift", "Direction", "Sync", "Division")
# Sound has four rules, and Stereo rests at Init's 0 a quarter of the time, so a Sound roll from
# Init may move three.
MIN_MOVED = {"All": 5, "Sound": 3, "Motion": 1, "Nudge": 4}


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

    # Nudge from programs that sit outside the Dice's ranges (a 375 or 900 ms echo, a 1200 Hz
    # shift, Feedback 96): still a variation of that program, every knob within 0.25.
    step, levels = (0.0, ""), []
    for name in ("ECHO Spiral Echoes", "ECHO Long Spiral", "METAL Alien Radio", "FX Frozen Wind"):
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

    # Many more All rolls from the loudest corner of the bank's own range (Mix 100): the level
    # stays bounded whatever Feedback and Delay land on.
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


# Tone through 0 both ways, to and from 0, quickly, at every block size (clicks_colour above runs
# at 128 only). In 1.0.0 the loop tilt's coefficients stepped once a block: on this pad at Mix
# 100 and block 512, Tone -100 to +100 read 13.5 (worst 1 ms frame of the 9 kHz band against its
# +-40 ms median).
KNOB_MOVES = [("Tone", 0, -50, 0), ("Tone", -50, 0, 0), ("Tone", 0, 50, 0), ("Tone", 50, 0, 0),
              ("Tone", -100, 100, 0), ("Tone", 100, -100, 0), ("Tone", -100, 100, 0.25),
              ("Tone", 100, -100, 0.25), ("Tone", 30, -30, 1.0)]


def check_knob_clicks():
    """KNOB_MOVES from Init at Mix 100 on the pad, at blocks 32, 128 and 512. Then the detector's
    positive control: a step of -40 dB re the pad's RMS put into the clean output reads over the
    same limit."""
    ats, secs = knob_moves(KNOB_MOVES)
    for block in (32, 128, 512):
        _, x = render("knob_clicks_b%d" % block, "--in", src("pad"), "--set", "Mix=100", *ats,
                      seconds=secs, block=block, base=())
        r, t, lvl, _ = click_metric(x, 1.4, 800.0)
        report("knob_clicks_b%d" % block, r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl)
    planted = x.copy()
    planted[int(1.45 * SR):] += rms(x[int(1.4 * SR):]) * 10 ** (-40 / 20)
    r, t, _, _ = click_metric(planted, 1.4, 800.0)
    report("knob_clicks_detect_step_-40dB", r > 4.0 and abs(t - 1.45) < 0.005, worst_ratio=r, at_s=t)


CHECKS = {
    "image": check_image,
    "subsonic": check_subsonic,
    "bounded": check_bounded,
    "sync": check_sync,
    "barber": check_barber,
    "clicks": check_clicks,
    "knobclicks": check_knob_clicks,
    "stereo": check_stereo,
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
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="helix_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Renders in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
