#!/usr/bin/env python3
"""Swarm sound checks: renders scenarios through tools/render/render and measures them.

Run from anywhere with the workspace venv:
    .venv/bin/python -I plugins/Swarm/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

  level     The wet's loudness at 2, 4, 8 and 16 voices, Mix 100 %, on drums and on a chord,
            at Detune 0, 15 and 60 and Spread 100 and 0: within 1.5 dB (the brief's bar).
  pitch     2 voices at Spread 100 put one voice on each side: each side's pitch is exactly
            -Detune/2 and +Detune/2, from 110 Hz to 1760 Hz, with no envelope dip.
  smooth    8 voices on a sustained sine at Grain 0: everything the output holds sits at the
            eight pitches the voices are given; what is left over is the shifter's flutter.
  grain     The same measure at Grain 50 and 100: Grain makes it grainy, and monotonically so.
  width     Mono in comes out wide at Spread 100 and stays mono at Spread 0; a stereo input
            keeps its image (nothing of the left reaches the right).
  lowcut    A sine below Low Cut does not reach the wet.
  feedback  Feedback 100 % with noise for 30 s in every corner: bounded, no DC, settled; with
            the input stopped it always decays, and longer at higher Feedback.
  clicks    Voices, Detune, Smear, Spread, Grain, Interval and Int Level moved while sounding,
            at blocks 32 and 512, with and without feedback; program changes while sounding.
  viz       Viz Pitch and Viz Amp show the voices that sound and nothing else; Viz Level moves.

The bank and Dice checks use tests/fx_host.cpp (compiled on demand), which plays a fixed input,
a drum loop over a sustained Cmaj7 pad, and reads every parameter back:

  recall    Every program, dumped out of the plugin, equals the same values set by name, value
            for value and sample for sample; program 0 is Init and equals the defaults.
  names     Init, then category blocks of tagged names, 24 characters at most.
  distinct  Every pair of programs differs in at least two parameters.
  programs  Every program on the fixed input: finite, under 0 dBFS, not silent, no DC, inside
            the bank's loudness window; Init and one per category at blocks 32/128/512.
  cpu       Init, the costliest program and the worst settings within the budget.
  dice      Each Dice Mode moves only its group, never Output, Mix or Dice Mode, springs back,
            every roll sounds within 10 dB of Init, Nudge stays a small step (from programs too).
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
from scipy.signal import butter, hilbert, sosfilt
from scipy.signal.windows import blackmanharris

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
RENDER = os.path.join(ROOT, "tools", "render", "render")
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
LIB = os.path.join(ROOT, "plugins", "Swarm", "build", "native",
                   "swarm.dylib" if sys.platform == "darwin" else "swarm.so")
SR = 44100
BPM = 120.0

OUT_DIR = None

# Everything that colours, moves or adds to the wet turned off, so a measurement sees the
# voices only: no drift, no wow, no feedback, no interval cloud, no Tone, Low Cut at its floor.
CLEAN = ["--set", "Drift=0", "--set", "Wobble=0", "--set", "Feedback=0", "--set", "Int Level=0",
         "--set", "Tone=0", "--set", "Low Cut=20", "--set", "Mix=100"]

results = []


def render(name, *args, seconds=8.0, block=128):
    """Render with the harness from Init; returns (stats dict, stereo float array [n, 2])."""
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
    fmt = ", ".join("%s=%s" % (k, ("%.4g" % v) if isinstance(v, float) else v) for k, v in numbers.items())
    print("%-32s %s  %s" % (name, "PASS" if ok else "FAIL", fmt), flush=True)


def write_wav(name, left, right):
    path = os.path.join(OUT_DIR, name + ".wav")
    wavfile.write(path, SR, np.stack([left, right], axis=1).astype(np.float32))
    return path


_PAD = None


def pad_input():
    """A smooth chord: four sines (G3 B3 D4 G4), slowly swelling, 16 s, nothing above 400 Hz, so
    anything the click detector's 9 kHz high pass finds is made by the plugin (Veil's)."""
    global _PAD
    if _PAD is None:
        t = np.arange(int(16 * SR)) / SR
        swell = 0.85 + 0.15 * np.sin(2 * np.pi * 0.3 * t)
        y = sum(0.07 * np.sin(2 * np.pi * f * t + k) for k, f in enumerate((196.0, 246.94, 293.66, 392.0)))
        y = y * swell
        _PAD = write_wav("pad", y, np.roll(y, 37))
    return _PAD


def tone_input(name, hz, amp=0.5, seconds=14.0):
    t = np.arange(int(seconds * SR)) / SR
    y = amp * np.sin(2 * np.pi * hz * t)
    return write_wav(name, y, y)


def click_metric(x, t_from, max_hz):
    """Click detector for smooth test signals (Veil's), scanning everything from t_from on.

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


# --------------------------------------------------------------------------- the voices

# The detune of voice k of n, in units of Detune, restated from src/Swarm.cpp (detuneShape) so
# the two have to agree.
PAIR_JITTER = (0.0, 0.09, -0.07, 0.05, -0.1, 0.06, -0.04, 0.08)


def detune_shape(n, k):
    if n % 2 == 1 and k == n - 1:
        return 0.0
    p = k // 2
    a = 0.5 * (n - 1 - 2 * p) / (n - 1) * (1.0 + PAIR_JITTER[p])
    left = k % 2 == 0
    flat = (p % 2 == 0) == left
    return -a if flat else a


def check_level():
    """The voices are scaled to add as power and the plugin measures how far they do not (copies
    of a drum hit a few ms apart add partly as amplitude): the wet is as loud at 2 voices as at 16."""
    for src in ("drums", "chord"):
        for det in (0, 15, 60):
            for spread in (100, 0):
                levels = []
                for v in (2, 4, 8, 16):
                    _, x = render("level_%s_%d_%d_%d" % (src, det, spread, v), "--in", src,
                                  "--set", "Voices=%d Voices" % v, "--set", "Detune=%d" % det,
                                  "--set", "Spread=%d" % spread, *CLEAN, seconds=10.0)
                    levels.append(db(rms(x[2 * SR:])))
                spread_db = max(levels) - min(levels)
                report("level_%s_det%d_spread%d" % (src, det, spread), spread_db <= 1.5, spread_db=spread_db,
                       levels_2_4_8_16_db=[round(v, 2) for v in levels])
    # And the wet is as loud as the input: Mix moves the colour, not the level.
    for src in ("drums", "chord"):
        _, dry = render("level_dry_" + src, "--in", src, "--set", "Mix=0", seconds=10.0)
        _, wet = render("level_wet_" + src, "--in", src, *CLEAN, seconds=10.0)
        d = db(rms(wet[2 * SR:])) - db(rms(dry[2 * SR:]))
        report("level_wet_vs_dry_" + src, abs(d) <= 1.5, wet_minus_dry_db=d)

    # The Mix law. Every copy sits at its own pitch, so the wet is decorrelated from the dry and
    # the two add as power: a straight crossfade loses 3 dB in the middle, where the set's other
    # 50 % Mix effects lose 0.5 to 2.1. The equal-power law holds the level at every setting.
    for src in ("drums", "chord"):
        lv = []
        for mix in (0, 25, 50, 75, 100):
            _, x = render("mix_law_%s_%d" % (src, mix), "--in", src, *CLEAN[:-2],
                          "--set", "Mix=%d" % mix, seconds=10.0)
            lv.append(db(rms(x[2 * SR:])))
        worst = max(abs(v - lv[0]) for v in lv)
        report("mix_law_holds_level_" + src, worst <= 1.5, worst_vs_mix_0_db=worst,
               levels_0_25_50_75_100_db=[round(v, 2) for v in lv])


def inst_cents(y, hz, smooth_s=0.02):
    inst = np.diff(np.unwrap(np.angle(hilbert(y)))) * SR / (2 * np.pi)
    k = int(smooth_s * SR)
    inst = np.convolve(inst, np.ones(k) / k, mode="valid")[int(0.3 * SR):-int(0.3 * SR)]
    return 1200 * np.log2(inst / hz)


def check_pitch():
    """2 voices at Spread 100: the left channel is the flat voice alone, the right the sharp one,
    so each side's frequency is that voice's pitch, and its envelope shows any splice."""
    for hz, det in ((110, 100), (440, 15), (440, 100), (1760, 50), (220, 4)):
        src = tone_input("pitch_%d" % hz, hz)
        _, x = render("pitch_%d_%d" % (hz, det), "--in", src, "--set", "Voices=2 Voices", "--set", "Spread=100",
                      "--set", "Detune=%g" % det, "--set", "Smear=0", *CLEAN, seconds=12.0)
        got, dips = [], []
        for c in (0, 1):
            y = x[2 * SR:, c]
            got.append(float(np.median(inst_cents(y, hz))))
            env = np.abs(hilbert(y))[SR // 2:-SR // 2]
            k = int(0.01 * SR)
            env = np.convolve(env, np.ones(k) / k, mode="valid")
            dips.append(db(env.min() / np.median(env)))
        want = [-det / 2.0, det / 2.0]
        err = max(abs(g - w) for g, w in zip(got, want))
        report("pitch_%dHz_detune%d" % (hz, det), err <= 0.5 and min(dips) > -1.0, cents_l_r=[round(g, 2) for g in got],
               expected=want, worst_env_dip_db=min(dips))


def residual_db(x, hz, cents, near=1.5):
    """How much of a 16 s stretch of x is modulation faster than `near` Hz: the power more than
    that far from all the given pitches, within 0.5..2 x hz, over the power there, in dB.
    Slower than that is the beating itself and wow, not flutter. A Blackman-Harris window, so a
    pure sine's own leakage stays far below what this reads."""
    y = x[:, 0] + x[:, 1]
    n = 16 * SR
    y = y[-n:] * blackmanharris(n)
    sp = np.abs(np.fft.rfft(y)) ** 2
    f = np.fft.rfftfreq(n, 1.0 / SR)
    band = (f > 0.5 * hz) & (f < 2.0 * hz)
    close = np.zeros_like(band)
    for c in cents:
        close |= np.abs(f - hz * 2 ** (c / 1200.0)) <= near
    return 10 * np.log10(sp[band & ~close].sum() / sp[band].sum())


def smooth_case(name, hz, voices, det, grain, extra=()):
    src = tone_input("smooth_%d" % hz, hz, amp=0.3, seconds=22.0)
    _, x = render(name, "--in", src, "--set", "Voices=%d Voices" % voices, "--set", "Detune=%g" % det,
                  "--set", "Grain=%d" % grain, "--set", "Spread=0", *CLEAN, *extra, seconds=20.0)
    return residual_db(x, hz, [det * detune_shape(voices, k) for k in range(voices)])


def check_smooth():
    """The brief's bar for Grain's smooth end: no audible flutter on a sustained sine at 8 voices.
    Everything the shifter does wrong (a splice's dip, a phase step, a tap's jitter) modulates the
    voices and puts power more than 1.5 Hz away from the eight pitches. At Grain 0 it is at least
    45 dB down: as sidebands, an amplitude modulation of +-0.05 dB, where a 4 Hz modulation
    needs about +-0.2 dB to be heard."""
    for hz in (110, 220, 440, 1000, 2500):
        for det in (15, 60, 100):
            r = smooth_case("smooth_%d_%d" % (hz, det), hz, 8, det, 0)
            report("smooth_8v_%dHz_detune%d" % (hz, det), r <= -45.0, residual_db=r)


def check_grain():
    """Grain makes the same measure grow, steadily: the splices it forces are what grainy means,
    and at 100 % the modulation is as strong as the tone (within 20 dB)."""
    for hz in (220, 1000):
        rs = [smooth_case("grain_%d_%d" % (hz, g), hz, 8, 15, g) for g in (0, 10, 25, 50, 100)]
        ok = all(b > a for a, b in zip(rs, rs[1:])) and rs[-1] >= -20.0
        report("grain_%dHz_0_10_25_50_100" % hz, ok, residual_db=[round(r, 1) for r in rs])


def stereo(seg):
    """(correlation, side level re mid in dB) of a stereo segment."""
    c = float(np.corrcoef(seg[:, 0], seg[:, 1])[0, 1])
    mid, side = 0.5 * (seg[:, 0] + seg[:, 1]), 0.5 * (seg[:, 0] - seg[:, 1])
    return c, db(rms(side)) - db(rms(mid))


# Each slot's pan at Spread 100 %, restated from src/Swarm.cpp (kPairPan, slotPan).
PAIR_PAN = (1.0, 0.35, 0.7, 0.12, 0.85, 0.5, 0.22, 0.6)


def slot_pan(k):
    p = PAIR_PAN[k // 2]
    return -p if ((k // 2) % 2 == 0) == (k % 2 == 0) else p


def pan_correlation(n):
    """The correlation of the two sides that n unrelated voices at their pans make: what the
    geometry alone gives. Equal-power pans; 2 voices hard left and right give 0."""
    t = [(slot_pan(k) + 1.0) * np.pi / 4.0 for k in range(n)]
    gl, gr = np.cos(t), np.sin(t)
    return float(np.sum(gl * gr) / np.sqrt(np.sum(gl * gl) * np.sum(gr * gr)))


def check_width():
    """Mono in: Spread 100 makes the two sides different (each carries other voices, at other
    pitches) down to what the pans give by construction (the middle is filled, not a hole, so 8
    or 16 voices cannot read below about 0.6), and Spread 0 leaves them identical. Stereo in:
    every voice reads the left input into the left output and the right into the right, so a
    source panned hard left stays there. Measured above 300 Hz, where a drum's copies a few
    milliseconds apart stop being the same signal."""
    sos = butter(4, 300, "hp", fs=SR, output="sos")
    t = np.arange(int(10 * SR)) / SR
    y = sum(0.07 * np.sin(2 * np.pi * f * t + k) for k, f in enumerate((196.0, 246.94, 293.66, 392.0)))
    mono_pad = write_wav("mono_pad", y, y)
    for label, src in (("drums", "drums"), ("pad", mono_pad)):
        for v in (2, 8, 16):
            for spread in (100, 0):
                _, x = render("width_%s_%d_%d" % (label, v, spread), "--in", src, "--set", "Voices=%d Voices" % v,
                              "--set", "Spread=%d" % spread, *CLEAN, seconds=8.0)
                c, side = stereo(sosfilt(sos, x[2 * SR:], axis=0))
                geom = pan_correlation(v)
                ok = c <= geom + 0.05 if spread == 100 else c > 0.9999
                report("width_mono_in_%s_%dv_spread%d" % (label, v, spread), ok, corr_above_300hz=c,
                       pans_alone=round(geom, 3) if spread == 100 else 1.0, side_re_mid_db=side)
    t = np.arange(int(8 * SR)) / SR
    left = 0.3 * np.sin(2 * np.pi * 330 * t) * (0.6 + 0.4 * np.sin(2 * np.pi * 0.7 * t))
    src = write_wav("hard_left", left, np.zeros_like(left))
    for extra in ([], ["--set", "Feedback=60"], ["--set", "Int Level=80"]):
        _, x = render("image_left_%d" % len(extra), "--in", src, "--set", "Voices=16 Voices", "--set", "Spread=100",
                      *CLEAN, *extra, seconds=8.0)
        lr = db(rms(x[2 * SR:, 1])) - db(rms(x[2 * SR:, 0]))
        report("image_hard_left_stays_left" + ("_" + extra[1].split("=")[0].replace(" ", "") if extra else ""),
               lr < -60.0, right_re_left_db=lr)


def check_low_cut():
    """A sine below Low Cut does not reach the wet; above it, it does."""
    for cut, hz, limit in ((400, 100, 20.0), (800, 200, 20.0), (100, 1000, -1.0)):
        out = []
        for c in (20, cut):
            src = tone_input("lowcut_%d" % hz, hz, amp=0.3, seconds=8.0)
            _, x = render("lowcut_%d_%d" % (c, hz), "--in", src, *CLEAN, "--set", "Low Cut=%d" % c, seconds=6.0)
            out.append(db(rms(x[2 * SR:])))
        drop = out[0] - out[1]
        ok = drop >= limit if limit > 0 else abs(drop) <= 1.0
        report("lowcut_%dHz_at_%dHz" % (cut, hz), ok, attenuation_db=drop, open_db=out[0], cut_db=out[1])


def check_feedback():
    """Feedback 100 % with noise for 30 s in the corners that build the most: bounded (under
    0 dBFS, finite), no DC or rumble, and settled (no growth between the last two 5 s windows).
    Then the input stops after 2 s: it always decays, and it rings longer at higher Feedback."""
    corners = (("init", []), ("unison16", ["--set", "Voices=16 Voices", "--set", "Detune=0", "--set", "Drift=0",
                                           "--set", "Spread=0"]),
               ("wide16", ["--set", "Voices=16 Voices", "--set", "Detune=100", "--set", "Drift=100",
                           "--set", "Wobble=100"]),
               ("bright", ["--set", "Damping=0", "--set", "Tone=100"]),
               ("dark", ["--set", "Damping=100", "--set", "Tone=-100"]),
               ("grain", ["--set", "Voices=16 Voices", "--set", "Grain=100"]),
               ("interval", ["--set", "Voices=16 Voices", "--set", "Int Level=100", "--set", "Interval=Oct Up"]),
               ("smear", ["--set", "Smear=80", "--set", "Voices=16 Voices"]),
               ("two", ["--set", "Voices=2 Voices", "--set", "Detune=0", "--set", "Drift=0"]))
    sos = butter(4, 20, "lp", fs=SR, output="sos")
    for label, extra in corners:
        stats, x = render("fb100_" + label, "--in", "noise", "--set", "Feedback=100", "--set", "Mix=100", *extra,
                          seconds=30.0)
        settle = db(rms(x[25 * SR:])) - db(rms(x[20 * SR:25 * SR]))
        sub = db(rms(sosfilt(sos, x[5 * SR:, 0])))
        ok = stats["nonfinite"] == 0 and stats["peak_db"] < 0.0 and abs(stats["dc"]) < 0.001 and settle < 0.5 \
            and sub < -30.0
        report("fb100_30s_noise_" + label, ok, peak_db=stats["peak_db"], dc=stats["dc"],
               rms_25_30s_db=db(rms(x[25 * SR:])), settle_db=settle, below_20hz_dbfs=sub)
        stats, x = render("fb100_stop_" + label, "--in", "noise", "--in-len", "2.0", "--set", "Feedback=100",
                          "--set", "Mix=100", *extra, seconds=30.0)
        a, b = db(rms(x[int(2.2 * SR):3 * SR])), db(rms(x[25 * SR:]))
        report("fb100_decays_" + label, b < a - 40.0 and stats["nonfinite"] == 0, rms_2_3s_db=a, rms_25_30s_db=b)

    # How long a wash rings: the time from the input stopping until it is 40 dB down, at Init.
    # Longer with every step of Feedback, and at 100 % past 5 s (on noise the first 11 dB go at
    # once, as the cloud stops; the wash then falls about 4 dB a second), yet gone well within 30.
    rings = []
    for fb in (0, 50, 80, 100):
        _, x = render("ring_%d" % fb, "--in", "noise", "--in-len", "4.0", "--set", "Feedback=%d" % fb,
                      "--set", "Mix=100", seconds=34.0)
        e = x[:, 0] ** 2 + x[:, 1] ** 2
        w = SR // 20
        env = 10 * np.log10(e[: len(e) // w * w].reshape(-1, w).mean(axis=1) + 1e-30)
        ref = env[int(3.0 * 20):int(4.0 * 20)].mean()
        after = np.where(env[4 * 20:] < ref - 40.0)[0]
        rings.append(after[0] / 20.0 if len(after) else 30.0)
    ok = all(b > a for a, b in zip(rings, rings[1:])) and rings[-1] >= 5.0 and rings[-1] < 30.0
    report("feedback_ring_time_0_50_80_100", ok, seconds_to_minus40db=rings)


def check_clicks():
    """Every control that moves the cloud, moved while it sounds, at blocks 32 and 512: Voices up
    and down (faded), Detune, Smear and Spread jumps (smoothed), Grain, Interval (faded out,
    moved, faded in), Int Level, Tone through 0 both ways and Low Cut. And the same with the
    feedback loop running.

    Every render here runs with Output at -6 dB. The click detector looks for broadband energy
    the material does not have, and the wet's knee (swarm_dsp.h) is a saturating shoulder: the
    8-voice cloud of a 0.5 sine reaches past 0.7, so at Output 0 the top of every render sits in
    the shoulder and its harmonics, not a step, are the loudest thing above 9 kHz. Headroom keeps
    the whole signal under the knee, which is also the sharper test: the shoulder compresses a
    step on top of a loud signal, so a glitch shows up smaller with the knee working than
    without it."""
    out = ["--set", "Output=-6"]
    ats = ["--at", "2.0:Voices=16 Voices", "--at", "2.7:Voices=2 Voices", "--at", "3.4:Voices=5 Voices",
           "--at", "4.1:Detune=80", "--at", "4.8:Detune=3", "--at", "5.5:Smear=60", "--at", "6.2:Smear=0",
           "--at", "6.9:Spread=0", "--at", "7.6:Spread=100", "--at", "8.3:Int Level=70",
           "--at", "9.0:Interval=Oct Up", "--at", "9.7:Interval=5th Down", "--at", "10.4:Grain=40",
           "--at", "11.1:Grain=0", "--at", "11.8:Voices=8 Voices", "--at", "12.5:Int Level=0",
           "--at", "13.0:Tone=-40", "--at", "13.5:Tone=40", "--at", "14.0:Tone=0", "--at", "14.5:Low Cut=400"]
    sine = tone_input("click_tone", 220.0, seconds=16.0)
    for label, src, hz in (("sine", sine, 600.0), ("pad", pad_input(), 1100.0)):
        for block in (32, 512):
            _, x = render("clicks_%s_b%d" % (label, block), "--in", src, "--set", "Mix=100", *out, *ats,
                          seconds=15.0, block=block)
            r, t, lvl, jump = click_metric(x, 1.9, hz)
            report("clicks_%s_b%d" % (label, block), r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl,
                   jump_vs_slope=jump)
    _, x = render("clicks_feedback", "--in", pad_input(), "--set", "Mix=100", "--set", "Feedback=70", *out,
                  *ats, seconds=15.0)
    r, t, lvl, jump = click_metric(x, 1.9, 1100.0)
    report("clicks_pad_feedback70", r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl, jump_vs_slope=jump)

    # Mix itself, jumped across the equal-power law: both of its gains glide over 20 ms, so the
    # ends, the middle and the steps between them pass without a click.
    mixes = []
    for i, m in enumerate((100, 50, 0, 50, 100, 25, 75, 50, 0, 100, 50)):
        mixes += ["--at", "%.1f:Mix=%d" % (2.0 + 0.7 * i, m)]
    for block in (32, 512):
        _, x = render("clicks_mix_b%d" % block, "--in", pad_input(), "--set", "Drift=0", *out, *mixes,
                      seconds=11.0, block=block)
        r, t, lvl, jump = click_metric(x, 1.9, 1100.0)
        report("clicks_mix_b%d" % block, r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl, jump_vs_slope=jump)

    # Program changes while the pad sounds: each one ducks the wet for 10 ms while the plugin
    # clears, rather than stepping.
    pad = os.path.join(OUT_DIR, "pad.f32")
    _, p = wavfile.read(pad_input())
    p.astype(np.float32).tofile(pad)
    names = params_meta()["programs"]
    picks = [i for i in range(1, len(names), max(1, len(names) // 8))][:8]
    events = ["%g:prog:%d" % (2.0 + 0.6 * k, i) for k, i in enumerate(picks)]
    _, x, _, _ = host("clicks_programs", *events, seconds=2.0 + 0.6 * len(picks) + 0.5, infile=pad)
    r, t, lvl, jump = click_metric(x, 1.9, 1100.0)
    report("clicks_program_changes", r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl, programs=len(picks))


def check_viz():
    """After a second of sound the Viz parameters show the voices that sound: a pitch frame and a
    level for each, frame 0 for the silent ones, and a wet level."""
    frames = 41                                   # Viz Pitch frames 1..41 (src/Swarm.cpp), 21 the horizon
    for v in (8, 16, 3):
        _, _, after, _ = host("viz_%d" % v, sets=["Voices=%d Voices" % v, "Drift=0"], dump_end=True, seconds=1.5)
        by = {d["name"]: d["value"] for d in after}
        pitch = [by["Viz Pitch %d" % k] for k in range(1, 17)]
        amp = [by["Viz Amp %d" % k] for k in range(1, 17)]
        ok = all(p > 0 for p in pitch[:v]) and all(p == 0 for p in pitch[v:]) and \
            all(a > 0 for a in amp[:v]) and all(a == 0 for a in amp[v:]) and by["Viz Level"] > 0
        # the detune shape (Drift 0, so nothing else moves them): the flat voices draw below the
        # horizon, the sharp above, an odd count's centre voice on it
        signs = [int(np.sign(round(p * frames) - 21)) for p in pitch[:v]]
        want = [int(np.sign(detune_shape(v, k))) for k in range(v)]
        report("viz_%d_voices" % v, ok and signs == want, pitch_frames=[round(p * frames) for p in pitch],
               amp_on=sum(a > 0 for a in amp), level=round(by["Viz Level"], 3))


def check_cpu():
    """The budget in docs/DESIGN.md: under 0.3 % on this harness for Init, under 0.6 % for the
    costliest program and for the heaviest settings (16 voices and the interval cloud, every
    one splicing fast, feedback on). Medians of three runs (a single run can read high)."""
    names = params_meta()["programs"]
    once = [(render("cpu_prog_%d" % i, "--program", str(i), "--in", "drums", seconds=8.0)[0]["cpu_pct"], i)
            for i in range(len(names))]
    heaviest = max(once)[1]
    worst = ["--set", "Voices=16 Voices", "--set", "Detune=100", "--set", "Drift=100", "--set", "Wobble=100",
             "--set", "Int Level=100", "--set", "Interval=Oct Up", "--set", "Feedback=100", "--set", "Tone=-60",
             "--set", "Mix=100"]
    cases = [("init", ["--program", "0"], 0.30),
             ("heaviest_program", ["--program", str(heaviest)], 0.60),
             ("worst_grain0", worst + ["--set", "Grain=0"], 0.60),
             ("worst_grain100", worst + ["--set", "Grain=100"], 0.60)]
    for label, args, budget in cases:
        runs = [render("cpu_%s_%d" % (label, k), "--in", "drums", *args, seconds=8.0)[0]["cpu_pct"]
                for k in range(3)]
        med = float(np.median(runs))
        extra = {"program": names[heaviest]} if label == "heaviest_program" else {}
        report("cpu_" + label, med <= budget, median_pct=med, runs=[round(v, 4) for v in runs], budget_pct=budget,
               **extra)


# --------------------------------------------------------------------------- the bank


FX_HOST_SRC = os.path.join(HERE, "fx_host.cpp")
PARAMS_JSON = os.path.join(ROOT, "plugins", "Swarm", "build", "params.json")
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
    loop (kick, snare, closed hats) over a sustained Cmaj7 saw pad, 120 bpm, deterministic
    (Veil's)."""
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
    cmd = [build_fx_host(), LIB, "--in", infile or test_input(), "--seconds", str(seconds), "--block", str(block),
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


# A program sits within this many dB of the bank's median level on the fixed input (the
# brief's window). The wet is levelled to the input, so what moves a program is Mix 100 with Low
# Cut or Tone thinning the wet, and feedback building.
LOUDNESS_WINDOW_DB = 9.0

# Nothing limits Swarm's sum (the dry is never bent), so a hot input can leave hotter than it
# came: on the fixed input (a drum loop over a pad, -1.5 dBFS peak) a program's or a roll's peak
# stays within this many dB of the input's, what the equal-power law adds when a wet as loud as
# the dry lines up with it at Mix 50 (cos + sin = sqrt 2). The set's -1 dBFS rule is held by
# level, on the set's own signals at the set's levels (programs_set_peak_rule).
HOT_HEADROOM_DB = 3.0
PEAK_RULE_DBFS = -1.0


def input_peak_db():
    return db(np.abs(np.fromfile(test_input(), dtype=np.float32)).max())


def check_programs():
    """Every program on the fixed input at a 128 block: finite, within HOT_HEADROOM_DB of the
    input's peak, not silent, no DC, and inside the bank's loudness window. Init and one program
    per category also at blocks 32 and 512. And every program at or under -1 dBFS on the render
    harness's drum loop and pad, the signals and levels the set's peak rule is measured with."""
    names = params_meta()["programs"]
    ref = input_rms_db()
    ceiling = input_peak_db() + HOT_HEADROOM_DB
    levels, bad = [], []
    for i, name in enumerate(names):
        stats, x, _, _ = host("prog_%d" % i, program=i)
        dc = db(np.abs(x.mean(axis=0)).max())
        levels.append(stats["rms_db"] - ref)
        if not (stats["nonfinite"] == 0 and stats["peak_db"] <= ceiling and stats["rms_db"] > -60.0 and dc < -50.0):
            bad.append("%s peak %.1f rms %.1f dc %.1f" % (name, stats["peak_db"], stats["rms_db"], dc))
    med = float(np.median(levels))
    out = [(round(l - med, 1), n) for l, n in zip(levels, names) if abs(l - med) > LOUDNESS_WINDOW_DB]
    order = np.argsort(levels)
    report("programs_all_sound", not bad, programs=len(names), problems=bad or 0)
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
            if not (stats["nonfinite"] == 0 and stats["peak_db"] <= ceiling and stats["rms_db"] > -60.0):
                bad.append("%s b%d peak %.1f" % (names[i], block, stats["peak_db"]))
    report("programs_block_matrix", not bad, programs=[names[i] for i in picks], problems=bad or 0)

    # The set's rule, as the set measures it: 10 s, the input stopping at 8 (tools/verify_all.py).
    worst = {}
    for src in ("drums", "chord"):
        for i, name in enumerate(names):
            p = subprocess.run([RENDER, LIB, "--program", str(i), "--in", src, "--in-len", "8", "--seconds", "10"],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            pk = json.loads(p.stdout.strip().splitlines()[-1])["peak_db"]
            if pk > worst.get(src, (-240.0, ""))[0]:
                worst[src] = (pk, name)
    report("programs_set_peak_rule", max(v[0] for v in worst.values()) <= PEAK_RULE_DBFS,
           drums_worst="%.2f %s" % worst["drums"], pad_worst="%.2f %s" % worst["chord"], rule_dbfs=PEAK_RULE_DBFS)


# --------------------------------------------------------------------------- dice

# What a roll never touches, and what it rolls under Motion (the rest it rolls is Sound).
DICE_KEEP = ("Output", "Mix", "Dice Mode")
MOTION = ("Drift", "Drift Rate", "Wobble", "Wobble Rate")
# From Init the continuous ranges always move: Detune, Smear, Spread, Damping and Low Cut (Sound),
# Drift Rate and Wobble Rate (Motion), and Drift, whose rest is 0 while Init's is 20.
MIN_MOVED = {"All": 8, "Sound": 5, "Motion": 3, "Nudge": 3}


def check_dice():
    """Dice pressed on Init, at eight different sample positions per mode: the patch changes
    where the mode says and nowhere else, the button springs back, every roll is distinct, sounds,
    stays finite and within HOT_HEADROOM_DB of the input's peak, and its level stays within 10 dB
    of Init's on the same input."""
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
        ok = nonfinite == 0 and worst <= input_peak_db() + HOT_HEADROOM_DB and quiet > -50 and not kept and \
            not wrong and not spring and \
            len(patches) == 8 and min(moved) >= MIN_MOVED[mode] and max(abs(l) for l in levels) <= 10.0
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, quietest_rms_dbfs=quiet,
               init_vs_input_db=round(init_stats["rms_db"] - input_rms_db(), 1),
               level_vs_init_db=[round(min(levels), 1), round(max(levels), 1)], nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches), kept_moved=sorted(set(kept)) or 0,
               outside_mode=sorted(set(wrong))[:6] or 0,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))

    # Nudge from programs that sit outside the Dice's ranges: still a variation of that program,
    # every knob within 0.25.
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

    # 40 more All rolls at Mix 100, the wet alone: the level stays bounded.
    levels = []
    for k in range(40):
        stats, _, _, _ = host("dice_wide_%d" % k, "%g:set:Dice=@1" % (0.05 + 0.0113 * k), sets=["Mix=100"])
        levels.append((stats["rms_db"] - init_stats["rms_db"], stats["peak_db"]))
    report("dice_all_40_rolls_mix100", max(l for l, _ in levels) <= 10.0 and min(l for l, _ in levels) >= -10.0 and
           max(p for _, p in levels) < 0.0, level_vs_init_db=[round(min(l for l, _ in levels), 1),
                                                             round(max(l for l, _ in levels), 1)],
           worst_peak_dbfs=max(p for _, p in levels))


# Programs outside the Dice's ranges (Detune 100, Smear 80, Grain 100, Feedback 95).
NUDGE_FROM = ("SUPERSAW Rave Wall", "CROWD Stadium", "BROKEN Shredded", "WASH Endless Choir")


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
    "level": check_level,
    "pitch": check_pitch,
    "smooth": check_smooth,
    "grain": check_grain,
    "width": check_width,
    "lowcut": check_low_cut,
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
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="swarm_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Renders in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
