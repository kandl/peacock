#!/usr/bin/env python3
"""Prism sound checks: renders scenarios through tools/render/render and tests/fx_host and
measures them.

Run from anywhere with the workspace venv:
    .venv/bin/python -I plugins/Prism/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

The checks, and what each one is really asking:

  latency   Mix 0 is the input 2560 samples late, to the sample; Mix 100 with Blur at its
            shortest and no Drift gives the input back (the phase vocoder's identity).
  pitch     Pitch puts a tone where the semitones say, and nothing of the original is left.
  shift     Shift moves a tone by Hz.
  stretch   Stretch moves partial k of a 220 Hz saw to 220 k^(1 + s), s = Stretch x |Stretch| / 2.
  thin      Thin 100 leaves the fundamental of a saw and little else; Thin 0 leaves it whole.
  tilt      Tilt tilts by 6 dB an octave about 1 kHz and keeps the loudness.
  drift     Drift 0 holds a tone's pitch; Drift wanders it as far as the cents say, no further.
  blur      A burst's tail falls 60 dB in Blur's time; turning Blur keeps the level about even.
  freeze    Freeze holds a level steady, alive (no hop-rate buzz), let go into Blur's tail;
            pressed in silence, it waits for sound.
  sync      Blur Sync sets Blur from the host tempo; Retrig recaptures on every division.
  bounded   Feedback 100 % under the settings that push the loop hardest: bounded, steady, finite.
  clicks    No control, Freeze press or program change clicks.
  stereo    Spread 0 keeps a mono input mono, Freeze and Drift included; Spread 100 widens it.
  viz       The screen's bands show where the sound is; Viz Freeze and Viz Level move.
  recall    Every program, dumped out of the plugin, equals the same values set by name, value
            for value and sample for sample; program 0 is Init and equals the defaults.
  names     Init, then category blocks of tagged names, 24 characters at most.
  distinct  Every pair of programs differs in at least two parameters.
  programs  Every program on a drum loop over a pad: finite, under 0 dBFS, not silent, no DC,
            inside the bank's loudness window; one per category at blocks 32 and 512.
  cpu       Init, the costliest program and the worst settings within the budget.
  dice      Each Dice Mode moves only its group, never Output, Mix, Freeze or Dice Mode, springs
            back, and every roll sounds within 10 dB of Init.
  dicemode  A program change leaves Dice Mode alone.
  dicereports  A roll reaches the host, within the 12-per-tick budget.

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
LIB = os.path.join(ROOT, "plugins", "Prism", "build", "native",
                   "prism.dylib" if sys.platform == "darwin" else "prism.so")
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
PARAMS_JSON = os.path.join(ROOT, "plugins", "Prism", "build", "params.json")
FX_HOST_SRC = os.path.join(HERE, "fx_host.cpp")
SR = 44100
BPM = 120.0
LATENCY = 2560
HOP = 512

OUT_DIR = None


def render(name, *args, seconds=8.0, block=128, bpm=None):
    """Render with the harness; returns (stats dict, stereo float array [n, 2])."""
    path = os.path.join(OUT_DIR, name + ".wav")
    cmd = [RENDER, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path] + list(args)
    if bpm:
        cmd += ["--bpm", str(bpm)]
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("render failed: %s\n%s" % (" ".join(cmd), p.stderr))
    stats = json.loads(p.stdout.strip().splitlines()[-1])
    sr, x = wavfile.read(path)
    assert sr == SR
    return stats, x.astype(np.float64)


def write_wav(name, y):
    """A test input: mono or [n, 2] float, written once into the output folder."""
    path = os.path.join(OUT_DIR, name + ".wav")
    if not os.path.exists(path):
        y = np.asarray(y, dtype=np.float32)
        if y.ndim == 1:
            y = np.stack([y, y], axis=1)
        wavfile.write(path, SR, y)
    return path


def db(x):
    return 20.0 * np.log10(max(float(x), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


results = []


def report(name, ok, **numbers):
    results.append((name, ok, numbers))
    fmt = ", ".join("%s=%s" % (k, ("%.4g" % v) if isinstance(v, float) else v) for k, v in numbers.items())
    print("%-30s %s  %s" % (name, "PASS" if ok else "FAIL", fmt), flush=True)


def spectrum(y, nfft=1 << 20):
    sp = np.abs(np.fft.rfft(y * np.hanning(len(y)), nfft))
    return np.fft.rfftfreq(nfft, 1.0 / SR), sp


def peak_near(fr, sp, fc, half=15.0):
    m = (fr > fc - half) & (fr < fc + half)
    i = int(np.argmax(sp[m]))
    return float(sp[m][i]), float(fr[m][i])


def env_db(x, win):
    """Mean power of both channels in windows of `win` seconds: (centre times, dB)."""
    n = int(win * SR)
    y = np.mean(np.square(x), axis=1)
    m = len(y) // n
    e = y[:m * n].reshape(m, n).mean(axis=1)
    return (np.arange(m) + 0.5) * win, 10.0 * np.log10(e + 1e-20)


def band_db(y, lo, hi):
    return db(rms(sosfilt(butter(4, [lo, hi], "bp", fs=SR, output="sos"), y)))


BASE = ["--set", "Mix=100", "--set", "Blur=10", "--set", "Drift=0"]   # the bare transform


# --------------------------------------------------------------------------- the transform


def check_latency():
    # An impulse comes out exactly the reported latency late, dry and wet.
    _, c = render("lat_click", "--set", "Mix=0", "--in", "click", seconds=1.0)
    at = int(np.argmax(np.abs(c[:, 0])))
    want = int(0.1 * SR) + LATENCY
    _, cw = render("lat_click_wet", *BASE, "--in", "click", seconds=1.0)
    atw = int(np.argmax(np.abs(cw[:, 0])))
    report("latency_2560_samples", at == want and abs(atw - want) <= 2, dry_click_at=at - int(0.1 * SR),
           wet_click_at=atw - int(0.1 * SR), reported=LATENCY)

    sos = butter(4, [60, 16000], "bp", fs=SR, output="sos")
    errs = []
    for inp in ("chord", "drums", "noise", "pluck", "sine:440"):
        _, w = render("ident_wet", *BASE, "--in", inp, seconds=5.0)
        _, d = render("ident_dry", "--set", "Mix=0", "--in", inp, seconds=5.0)
        e = sosfilt(sos, (w - d)[SR:], axis=0)
        r = sosfilt(sos, d[SR:], axis=0)
        errs.append(round(db(rms(e)) - db(rms(r)), 1))
    report("identity_wet_equals_dry", max(errs) < -45.0, inputs="chord drums noise pluck sine",
           error_db=errs)


def check_pitch():
    errs, residues, others, levels = [], [], [], []
    for st, f0 in ((12, 440), (7, 440), (-12, 440), (-5, 660), (24, 300), (-24, 2000), (0.5, 1000)):
        want = f0 * 2 ** (st / 12)
        _, x = render("pitch_%g_%d" % (st, f0), *BASE, "--set", "Pitch=%g" % st, "--in", "sine:%d" % f0,
                      seconds=3.0)
        fr, sp = spectrum(x[SR:, 0])
        a, at = peak_near(fr, sp, want)
        b, _ = peak_near(fr, sp, f0) if abs(want - f0) > 30 else (0.0, 0.0)
        far = np.abs(fr - want) > 30
        errs.append(round(at - want, 2))
        residues.append(round(db(b / a), 1) if b else -200.0)
        others.append(round(db(sp[far].max() / a), 1))
        levels.append(round(db(rms(x[SR:, 0])) - db(0.25 / np.sqrt(2)), 1))
    report("pitch_places_tones", max(abs(e) for e in errs) < 0.5 and max(residues) < -40 and max(others) < -40
           and max(abs(v) for v in levels) < 1.5, freq_err_hz=errs, original_db=max(residues),
           worst_other_db=max(others), level_db=levels)


def check_shift():
    errs, others = [], []
    for hz, f0 in ((100, 440), (-300, 1000), (999, 200), (-150, 3000)):   # 999: Shift's top end
        _, x = render("shift_%d_%d" % (hz, f0), *BASE, "--set", "Shift=%d" % hz, "--in", "sine:%d" % f0, seconds=3.0)
        fr, sp = spectrum(x[SR:, 0])
        a, at = peak_near(fr, sp, f0 + hz)
        errs.append(round(at - f0 - hz, 2))
        others.append(round(db(sp[np.abs(fr - f0 - hz) > 30].max() / a), 1))
    report("shift_moves_by_hz", max(abs(e) for e in errs) < 0.5 and max(others) < -40, freq_err_hz=errs,
           worst_other_db=others)


def saw220():
    t = np.arange(4 * SR) / SR
    y = sum(np.sin(2 * np.pi * 220 * k * t) / k for k in range(1, 60) if 220 * k < 16000) * 0.2
    return write_wav("saw220", y)


def check_stretch():
    worst = {}
    for amount in (50, 100, -50, -100):
        s = 0.5 * (amount / 100) * abs(amount / 100)
        _, x = render("stretch_%d" % amount, *BASE, "--set", "Stretch=%d" % amount, "--in", saw220(), seconds=3.0)
        fr, sp = spectrum(x[SR:, 0])
        # Searched within 0.4 of the distance to the next partial (Stretch -100 packs them tight).
        errs = [peak_near(fr, sp, 220 * k * k ** s, min(40.0, 0.4 * 220 * ((k + 1) ** (1 + s) - k ** (1 + s))))[1]
                - 220 * k * k ** s for k in (1, 2, 3, 4, 6, 8, 12)]
        worst[amount] = round(max(abs(e) for e in errs), 2)
    report("stretch_moves_partials", max(worst.values()) < 1.5, worst_err_hz_by_stretch=worst)


def check_thin():
    lv = {}
    for amount in (0, 100):
        _, x = render("thin_%d" % amount, *BASE, "--set", "Thin=%d" % amount, "--in", saw220(), seconds=3.0)
        fr, sp = spectrum(x[SR:, 0])
        a1 = peak_near(fr, sp, 220)[0]
        lv[amount] = [round(db(peak_near(fr, sp, 220 * k)[0] / a1), 1) for k in range(1, 13)]
    whole = max(abs(v + db(k)) for k, v in zip(range(1, 13), lv[0])) < 0.5
    report("thin_keeps_the_strongest", whole and lv[100][1] < -15 and lv[100][7] < -50,
           thin0_partial2_8=[lv[0][1], lv[0][7]], thin100_partial2_8=[lv[100][1], lv[100][7]])


def check_tilt():
    slopes = {}
    for amount in (-100, 0, 100):
        _, x = render("tilt_%d" % amount, *BASE, "--set", "Tilt=%d" % amount, "--in", "noise", seconds=4.0)
        y = x[SR:, 0]
        slopes[amount] = band_db(y, 7000, 9000) - band_db(y, 110, 140)
    rel = {k: round(v - slopes[0], 1) for k, v in slopes.items() if k}
    report("tilt_6db_per_octave", 30 < rel[100] < 40 and -40 < rel[-100] < -30, slope_change_125hz_to_8khz_db=rel)
    levels = []
    for inp in ("drums", "chord", "noise"):
        _, x0 = render("tilt_lv0", *BASE, "--in", inp, seconds=6.0)
        for amount in (-100, 100):
            _, x = render("tilt_lv", *BASE, "--set", "Tilt=%d" % amount, "--in", inp, seconds=6.0)
            levels.append(round(db(rms(x[SR:])) - db(rms(x0[SR:])), 1))
    report("tilt_keeps_loudness", max(abs(v) for v in levels) < 2.0, level_change_db=levels)


def cents_track(y, f0):
    """A tone's pitch in cents against f0, in 20 ms steps."""
    z = hilbert(sosfilt(butter(2, [f0 * 0.8, f0 * 1.25], "bp", fs=SR, output="sos"), y))
    f = np.diff(np.unwrap(np.angle(z))) * SR / (2 * np.pi)
    n = int(0.02 * SR)
    f = np.convolve(f, np.ones(n) / n, "valid")[::n][5:-5]
    return 1200 * np.log2(np.maximum(f, 1.0) / f0)


def check_drift():
    out = {}
    for cents, rate in ((0, 0.25), (50, 0.25), (200, 1.0)):
        _, x = render("drift_%d" % cents, "--set", "Mix=100", "--set", "Blur=10", "--set", "Drift=%d" % cents,
                      "--set", "Drift Rate=%g" % rate, "--in", "sine:1000", seconds=21.0)
        c = cents_track(x[SR:, 0], 1000)
        out[cents] = (round(float(c.std()), 1), round(float(np.abs(c).max()), 1))
    ok = out[0][1] < 2.0 and 15 < out[50][1] < 60 and 80 < out[200][1] < 230
    report("drift_wanders_as_far_as_set", ok, std_max_cents_by_drift=out)


def check_blur():
    rts = {}
    for blur in (400, 1000, 4000, 15000):
        _, x = render("blur_%d" % blur, "--set", "Mix=100", "--set", "Drift=0", "--set", "Blur=%d" % blur,
                      "--in", "noise", "--in-len", "2", seconds=3.0 + blur / 1000 * 0.7)
        t, e = env_db(x, 0.02)
        i0 = int(np.searchsorted(t, 2.15))
        j = int(np.argmax(e[i0:] < e[i0] - 30))
        rts[blur] = round(2 * (t[i0 + j] - t[i0]) * 1000.0 / blur, 3)
    report("blur_tail_falls_60db_in_blur", all(0.85 < v < 1.15 for v in rts.values()),
           rt60_over_blur=rts)
    spread = {}
    for inp in ("drums", "chord", "noise", "pluck"):
        _, d = render("blur_dry", "--set", "Mix=0", "--in", inp, seconds=10.0)
        ref = db(rms(d[2 * SR:]))
        lv = []
        for blur in (10, 300, 2000, 30000):
            _, x = render("blur_lv", "--set", "Mix=100", "--set", "Drift=0", "--set", "Blur=%d" % blur,
                          "--in", inp, seconds=10.0)
            lv.append(round(db(rms(x[2 * SR:])) - ref, 1))
        spread[inp] = lv
    report("blur_keeps_level", max(abs(v) for l in spread.values() for v in l) < 4.5,
           level_vs_dry_db_at_10_300_2000_30000ms=spread)


def hop_am_db(y):
    """The envelope's modulation at the hop rate (86 Hz), dB against its mean."""
    e = np.abs(y)
    sp = np.abs(np.fft.rfft(e * np.hanning(len(e))))
    fr = np.fft.rfftfreq(len(e), 1.0 / SR)
    return db(sp[np.abs(fr - SR / HOP) < 1.0].max() / sp[0])


def check_freeze():
    rows, bad = [], []
    for inp in ("chord", "drums", "noise", "sine:440"):
        _, x = render("freeze_" + inp.replace(":", ""), "--set", "Mix=100", "--at", "2:Freeze=1", "--in", inp,
                      "--in-len", "3", "--at", "12:Freeze=0", "--set", "Blur=5000", seconds=15.0)
        t, e = env_db(x, 2.0)
        hold = e[(t > 4) & (t < 12)]
        t5, e5 = env_db(x, 0.5)
        live = e5[(t5 > 1.5) & (t5 < 2.0)].mean()
        held = e5[(t5 > 4) & (t5 < 12)].mean()
        after = e5[(t5 > 13.5) & (t5 < 14.0)].mean()
        am = hop_am_db(x[5 * SR:11 * SR, 0])
        rows.append("%s span %.2f held %+.1f am %.0f tail %+.1f" % (inp, hold.max() - hold.min(), held - live, am,
                                                                     after - held))
        # Released at 12 s into Blur's 5 s tail: 1.5 to 2 s later it has fallen 18 to 24 dB.
        if not (hold.max() - hold.min() < 3.0 and -9 < held - live < 4 and am < -25 and -32 < after - held < -12):
            bad.append(inp)
    report("freeze_holds_alive_releases", not bad, problems=bad or 0, measured="; ".join(rows))

    # Pressed in silence: waits for the sound, then holds it after the sound has gone.
    y = np.zeros(int(6 * SR))
    rng = np.random.default_rng(3)
    y[2 * SR:4 * SR] = 0.2 * rng.uniform(-1, 1, 2 * SR)
    _, x = render("freeze_silence", "--set", "Mix=100", "--set", "Freeze=1", "--in", write_wav("burst", y),
                  seconds=8.0)
    t, e = env_db(x, 0.5)
    live = 10 * np.log10(np.mean(np.square(y[2 * SR:4 * SR])))
    held = e[(t > 5) & (t < 8)]
    report("freeze_waits_for_sound", abs(held.mean() - live) < 6 and held.max() - held.min() < 2,
           held_vs_input_db=round(float(held.mean() - live), 1), span_db=round(float(held.max() - held.min()), 2))


def check_sync():
    rts = []
    for div, bpm, want in (("1/4", 120, 0.5), ("1/1", 90, 60 / 90 * 4), ("1/8", 140, 60 / 140 / 2)):
        _, x = render("bsync_%s_%d" % (div.replace("/", "_"), bpm), "--set", "Mix=100", "--set", "Drift=0",
                      "--set", "Blur Sync=1", "--set", "Blur Div=" + div, "--set", "Blur=30000", "--in", "noise",
                      "--in-len", "2", seconds=2.5 + want * 1.2, bpm=bpm)
        t, e = env_db(x, 0.01)
        i0 = int(np.searchsorted(t, 2.12))
        j = int(np.argmax(e[i0:] < e[i0] - 30))
        rts.append(round(2 * (t[i0 + j] - t[i0]) / want, 3))
    report("blur_sync_sets_blur_in_beats", all(0.85 < v < 1.2 for v in rts), rt60_over_division=rts)

    # Retrig: a new tone every 1/8 s; Freeze on with Retrig 1/4 must hold, through each beat,
    # the tone that started on the beat.
    tones = np.array([300, 357, 412, 466, 523, 587, 659, 740, 830, 932, 1046, 1175, 1318, 1480, 1661, 1865] * 3)
    t = np.arange(int(6 * SR)) / SR
    idx = np.minimum((t / 0.125).astype(int), len(tones) - 1)
    y = 0.2 * np.sin(2 * np.pi * np.cumsum(tones[idx]) / SR)
    src = write_wav("steps", y)
    for bpm in (120, 90):
        beat = 60.0 / bpm
        _, x = render("retrig_%d" % bpm, "--set", "Mix=100", "--set", "Blur=10", "--set", "Drift=0",
                      "--set", "Freeze=1", "--set", "Retrig=1/4", "--in", src, seconds=5.5, bpm=bpm)
        wrong, n = [], 0
        for b in range(1, int(5.0 / beat) - 1):
            a0 = int((b * beat + LATENCY / SR + 0.12) * SR)
            a1 = int(((b + 1) * beat + LATENCY / SR - 0.02) * SR)
            fr, sp = spectrum(x[a0:a1, 0], 1 << 18)
            got = fr[np.argmax(sp)]
            want = tones[int((b * beat + 0.02) / 0.125)]
            n += 1
            if abs(1200 * np.log2(got / want)) > 30:
                wrong.append("beat %d: %.0f Hz, want %.0f" % (b, got, want))
        report("retrig_1_4_at_%d_bpm" % bpm, not wrong, beats=n, wrong=wrong or 0)


def check_bounded():
    cases = (("pitch_up", ["--set", "Pitch=12", "--set", "Blur=30000"]),
             ("tilt_up_shift", ["--set", "Tilt=100", "--set", "Shift=500"]),
             ("tilt_down_long", ["--set", "Tilt=-100", "--set", "Blur=30000"]),
             ("squeeze", ["--set", "Stretch=-100", "--set", "Blur=4000"]),
             ("swell", ["--set", "Swell=100", "--set", "Blur=30000", "--set", "Tilt=100"]),
             ("everything", ["--set", "Stretch=100", "--set", "Pitch=12", "--set", "Blur=30000", "--set", "Drift=200",
                             "--set", "Thin=50"]))
    rows, bad = [], []
    for label, sets in cases:
        for inp in ("noise", "drums"):
            st, x = render("bounded_%s_%s" % (label, inp), "--set", "Mix=100", "--set", "Feedback=100", "--in", inp,
                           *sets, seconds=30.0)
            a, b = db(rms(x[2 * SR:7 * SR])), db(rms(x[25 * SR:]))
            rows.append("%s/%s %.1f dBFS %+.1f dB" % (label, inp, st["peak_db"], b - a))
            if st["nonfinite"] or st["peak_db"] > 4.0 or b - a > 6.0:
                bad.append(label + "/" + inp)
    report("feedback_100_bounded", not bad, problems=bad or 0, peak_and_growth="; ".join(rows))


# --------------------------------------------------------------------------- clicks


def click_metric(x, t_from, max_hz):
    """Click detector for smooth test signals (from Helix's checks): the output high passed at
    9 kHz in 1 ms frames, each frame's peak against the 90th percentile of the frames within
    +-250 ms, frames 95 dB under the signal's RMS ignored (Helix's checks stop at 70; Prism's
    output is clean enough above 9 kHz to look 25 dB deeper). Returns (worst ratio, its time, its
    level re RMS, the largest sample step over the steepest slope of a sine at max_hz)."""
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
    floor = sig * 10 ** (-95 / 20)
    ratio = np.where(f > floor, f / np.maximum(ref, floor), 0.0)
    i = int(np.argmax(ratio))
    peak = np.abs(seg).max()
    jump = np.abs(np.diff(seg, axis=0)).max() / (2 * np.pi * max_hz / SR * peak)
    return float(ratio[i]), t_from + i / 1000.0, db(f[i] / sig), float(jump)


def pad_signal(seconds=14.0):
    """Four sines (G3 B3 D4 G4) slowly swelling, nothing above 400 Hz: whatever the 9 kHz high
    pass finds was made by the plugin."""
    t = np.arange(int(seconds * SR)) / SR
    swell = 0.85 + 0.15 * np.sin(2 * np.pi * 0.3 * t)
    y = sum(0.07 * np.sin(2 * np.pi * f * t + k) for k, f in enumerate((196.0, 246.94, 293.66, 392.0)))
    y = y * swell
    return np.stack([y, np.roll(y, 37)], axis=1)


def pad_wav():
    return write_wav("pad", pad_signal())


MOVES = {
    "blur": ["2:Blur=30000", "3:Blur=10", "4:Blur=2000", "5:Swell=100", "6:Swell=0", "7:Blur=100",
             "8:Blur Sync=1", "9:Blur Div=1/16", "10:Blur Sync=0"],
    "pitch": ["2:Pitch=12", "3:Pitch=-7", "4:Pitch=0.3", "5:Shift=400", "6:Shift=-800", "7:Shift=0",
              "8:Stretch=100", "9:Stretch=-100", "10:Stretch=0"],
    "colour": ["2:Thin=100", "3:Thin=0", "4:Tilt=100", "5:Tilt=-100", "6:Tilt=0", "7:Drift=200",
               "8:Drift Rate=8", "9:Spread=0", "10:Drift=0"],
    "level": ["2:Feedback=100", "3:Feedback=0", "4:Mix=0", "5:Mix=100", "6:Output=-24", "7:Output=12",
              "8:Output=0", "9:Spread=100", "10:Mix=50"],
    "freeze": ["2:Freeze=1", "3.5:Freeze=0", "4.2:Freeze=1", "5:Retrig=1/16", "7:Retrig=1/2", "8:Freeze=0",
               "8.6:Freeze=1", "9:Freeze=0", "10:Blur=30000"],
}


def check_clicks():
    control = None
    for label, moves in MOVES.items():
        for inp, hz in (("sine:220", 440.0), ("pad", 800.0)):
            args = ["--set", "Mix=100", "--set", "Blur=800", "--in", pad_wav() if inp == "pad" else inp]
            for m in moves:
                args += ["--at", m]
            _, x = render("clicks_%s_%s" % (label, inp.replace(":", "")), *args, seconds=11.0)
            r, t, lvl, jump = click_metric(x, 1.9, hz)
            report("clicks_%s_%s" % (label, inp.replace(":", "")), r < 4.0, worst_ratio=r, at_s=t,
                   level_db_re_rms=lvl, jump_vs_slope=jump)
            if label == "pitch" and inp == "pad":
                control = x

    # Positive control: a 0.04 dB gain step and a single -66 dBFS sample must both be found.
    at = int(5.5 * SR)
    stepped = control.copy()
    stepped[at:] *= 0.995
    ticked = control.copy()
    ticked[at, 0] += 1e-3
    for label, x in (("gain_step_0.04dB", stepped), ("one_sample_1e-3", ticked)):
        r, t, lvl, jump = click_metric(x, 1.9, 800.0)
        report("clicks_detects_" + label, r > 5.0 and abs(t - 5.5) < 0.05, worst_ratio=r, at_s=t)

    # Program changes: every program in turn on the pad, one a second (fx_host).
    names = params_meta()["programs"]
    pad = os.path.join(OUT_DIR, "pad.f32")
    if not os.path.exists(pad):
        pad_signal(14.0).astype(np.float32).tofile(pad)
    picks = list(range(1, len(names), max(1, len(names) // 12)))[:12]
    events = ["%g:prog:%d" % (1.0 + k, p) for k, p in enumerate(picks)]
    _, x, _, _ = host("clicks_programs", *events, inp=pad, seconds=float(len(picks) + 1.5))
    r, t, lvl, jump = click_metric(x, 0.9, 800.0)
    report("clicks_program_changes", r < 4.0, programs=len(picks), worst_ratio=r, at_s=t, level_db_re_rms=lvl)


# --------------------------------------------------------------------------- stereo and screen


def check_stereo():
    worst = 0.0
    for sets in ([], ["--at", "2:Freeze=1"], ["--set", "Drift=200", "--set", "Blur=5000", "--set", "Pitch=7"]):
        _, x = render("stereo_spread0", "--set", "Mix=100", "--set", "Spread=0", "--in", "pluck", *sets, seconds=6.0)
        worst = max(worst, float(np.abs(x[:, 0] - x[:, 1]).max()))
    _, x = render("stereo_spread100", "--set", "Mix=100", "--set", "Spread=100", "--set", "Drift=60", "--in", "pluck",
                  "--at", "2:Freeze=1", seconds=6.0)
    c = float(np.corrcoef(x[3 * SR:, 0], x[3 * SR:, 1])[0, 1])
    report("spread_0_mono_spread_100_wide", worst == 0.0 and c < 0.8, spread0_max_side=worst,
           spread100_lr_correlation=round(c, 3))


def check_viz():
    meta = params_meta()["params"]
    idx = {p["name"]: p["index"] for p in meta}
    sine = os.path.join(OUT_DIR, "sine1k.f32")
    if not os.path.exists(sine):
        y = 0.25 * np.sin(2 * np.pi * 1000 * np.arange(4 * SR) / SR)
        np.stack([y, y], axis=1).astype(np.float32).tofile(sine)
    _, _, after, reps = host("viz", "2:set:Freeze=1", inp=sine, seconds=4.0, reports=True, dump_end=True)
    bands = [after[idx["Viz Band %d" % (b + 1)]]["value"] for b in range(24)]
    edges = np.round(2.0 * (930.0 / 2.0) ** (np.arange(25) / 24.0)) * SR / 2048.0
    want = int(np.searchsorted(edges, 1000.0)) - 1
    top = int(np.argmax(bands))
    frz = max([v for f, i, v in reps if i == idx["Viz Freeze"]] or [0.0])
    lvl = max([v for f, i, v in reps if i == idx["Viz Level"]] or [0.0])
    report("viz_bands_freeze_level", abs(top - want) <= 1 and frz > 0.99 and lvl > 0.5,
           loudest_band=top + 1, band_of_1khz=want + 1, viz_freeze_max=frz, viz_level_max=lvl)


# --------------------------------------------------------------------------- bank

IN_SECONDS = 8.0


def params_meta():
    with open(PARAMS_JSON) as f:
        return json.load(f)


def is_viz(p):
    return not p["automatable"]


def build_fx_host():
    path = os.path.join(OUT_DIR, "fx_host")
    if not os.path.exists(path):
        subprocess.run(["clang++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-I" + os.path.join(SDK, "framework"),
                        FX_HOST_SRC, "-o", path], check=True)
    return path


def test_input():
    """The fixed input of the bank and Dice checks: a drum loop (kick, snare, closed hats) over a
    sustained Cmaj7 saw pad, 120 bpm, deterministic, interleaved float32."""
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


def host(name, *args, program=None, sets=(), block=128, dump_end=False, reports=False, seconds=IN_SECONDS,
         inp=None):
    """fx_host on the fixed input (or `inp`). Returns (stats, stereo float64 [n, 2], params after the
    render or None, automation reports or None)."""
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
    meta = params_meta()["params"]
    return ["%s=@%.9g" % (d["name"], d["value"]) for d, p in zip(values, meta) if not is_viz(p)]


def nonviz_diff(a, b):
    meta = params_meta()["params"]
    return [x["name"] for x, y, p in zip(a, b, meta) if not is_viz(p) and abs(x["value"] - y["value"]) > 1e-6]


def check_recall():
    """Every program traced out of the plugin equals the same values set by name, value for value
    and sample for sample; program 0 is Init and equals the defaults."""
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
        max(len(n) for n in names) <= 24 and 5 <= len(blocks) <= 9 and len(set(names)) == len(names) and \
        len(names) >= 65
    report("program_names", ok, programs=len(names), longest=max(len(n) for n in names),
           categories=", ".join("%s %d" % (t, tags.count(t)) for t in blocks))


def check_distinct():
    names = params_meta()["programs"]
    meta = [p for p in params_meta()["params"] if not is_viz(p)]
    vals = [np.array([d["value"] for d in dump(program=i) if not is_viz(params_meta()["params"][d["index"]])])
            for i in range(len(names))]
    worst = (99, "")
    for i in range(len(vals)):
        for j in range(i):
            apart = [p["name"] for p, a, b in zip(meta, vals[i], vals[j]) if abs(a - b) > 1e-6]
            if len(apart) < worst[0]:
                worst = (len(apart), "%s / %s" % (names[j], names[i]))
    report("programs_distinct", worst[0] >= 2, closest_pair=worst[1], params_apart=worst[0])


# A program sits within this many dB of the bank's median level on the fixed input.
LOUDNESS_WINDOW_DB = 6.0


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
    """The render harness's CPU figure for every program on drums at a 128 block, and for the
    heaviest settings the plugin allows."""
    names = params_meta()["programs"]
    cpus = []
    for i in range(len(names)):
        stats, _ = render("cpu_%d" % i, "--program", str(i), "--in", "drums", seconds=8.0)
        cpus.append((stats["cpu_pct"], i))
    worst = max(cpus)
    stats, _ = render("worst_case", "--in", "noise", "--set", "Mix=100", "--set", "Feedback=100",
                      "--set", "Drift=200", "--set", "Stretch=60", "--set", "Pitch=7", "--set", "Thin=40",
                      "--set", "Tilt=50", "--set", "Freeze=1", "--set", "Retrig=1/16", "--set", "Blur=5000",
                      "--set", "Spread=100", seconds=8.0)
    report("cpu_budget", cpus[0][0] < 0.30 and worst[0] < 0.60 and stats["cpu_pct"] < 0.60, init_pct=cpus[0][0],
           worst_program_pct=worst[0], worst_program=names[worst[1]], worst_settings_pct=stats["cpu_pct"])


# --------------------------------------------------------------------------- dice

DICE_KEEP = ("Output", "Mix", "Freeze", "Dice Mode")
MOTION = ("Drift", "Drift Rate", "Spread", "Retrig")
# Seven Sound rules rest at Init's value part of the time, and a value at rest stays put in a
# Nudge five times in six: from Init a Nudge reliably moves Blur and the three Motion knobs.
MIN_MOVED = {"All": 5, "Sound": 3, "Motion": 2, "Nudge": 4}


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

    # Many more All rolls at Mix 100: the level stays bounded whatever Feedback and Blur land on.
    levels = []
    for k in range(40):
        stats, _, _, _ = host("dice_wide_%d" % k, "%g:set:Dice=@1" % (0.05 + 0.0113 * k), sets=["Mix=100"])
        levels.append((stats["rms_db"] - init_stats["rms_db"], stats["peak_db"]))
    report("dice_all_40_rolls_mix100", max(l for l, _ in levels) <= 10.0 and min(l for l, _ in levels) >= -10.0 and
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
    "latency": check_latency,
    "pitch": check_pitch,
    "shift": check_shift,
    "stretch": check_stretch,
    "thin": check_thin,
    "tilt": check_tilt,
    "drift": check_drift,
    "blur": check_blur,
    "freeze": check_freeze,
    "sync": check_sync,
    "bounded": check_bounded,
    "clicks": check_clicks,
    "stereo": check_stereo,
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
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="prism_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Renders in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
