#!/usr/bin/env python3
"""Veil sound checks: renders scenarios through tools/render/render and measures them.

Run from anywhere with the workspace venv:
    .venv/bin/python -I plugins/Veil/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

The checks before `cpu` were written against the defaults before Init (Ensemble, 3 Voices,
Drift 25, Warm), so render() sets those by name. The bank and Dice checks use
tests/fx_host.cpp (compiled on demand), which plays a fixed input, a drum loop over a sustained
Cmaj7 pad, and reads every parameter back, which the render harness cannot:

  recall    Every program, dumped out of the plugin, equals the same values set by name, value
            for value and sample for sample; program 0 is Init; the eight programs of earlier
            versions kept their values.
  names     Init, then category blocks of tagged names, 24 characters at most.
  distinct  Every pair of programs differs in at least two parameters.
  programs  Every program on the fixed input: finite, under 0 dBFS, not silent, no DC, inside
            the bank's loudness window; Init and one per category at blocks 32/128/512.
  cpu       Init, the costliest program and the worst settings within the budget.
  dice      Each Dice Mode moves only its group, never Output, Mix or Dice Mode, springs back,
            every roll sounds within 10 dB of Init, Nudge stays a small step (from programs too),
            and no roll bends the pitch past a chorus.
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
from scipy.signal import butter, hilbert, lfilter, sosfilt

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
RENDER = os.path.join(ROOT, "tools", "render", "render")
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
LIB = os.path.join(ROOT, "plugins", "Veil", "build", "native",
                   "veil.dylib" if sys.platform == "darwin" else "veil.so")
SR = 44100
BPM = 120.0

OUT_DIR = None

# The defaults before Init (the Silk Ensemble program, which still holds them). The sound checks
# below were written against them, so render() sets them by name unless told otherwise.
OLD_DEFAULTS = ("Mode=Ensemble", "Voices=3 Voices", "Drift=25", "Character=Warm")

# Everything that colours or spreads the wet turned off, so a measurement sees the voices only.
CLEAN = ["--set", "Character=Clean", "--set", "Tone=0", "--set", "Feedback=0", "--set", "Mix=100"]

results = []


def render(name, *args, seconds=8.0, block=128, base=OLD_DEFAULTS):
    """Render with the harness; returns (stats dict, stereo float array [n, 2]). `base` is set by
    name first, so anything in args overrides it."""
    path = os.path.join(OUT_DIR, name + ".wav")
    sets = [a for v in base for a in ("--set", v)]
    cmd = [RENDER, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path] + sets + list(args)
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
    print("%-30s %s  %s" % (name, "PASS" if ok else "FAIL", fmt), flush=True)


_PAD = None


def pad_input():
    """A smooth chord: four sines (G3 B3 D4 G4), slowly swelling, 14 s.

    The harness's own chord is built from saw-like partials whose edges are themselves
    broadband steps every cycle, which the click detector cannot tell from a click. This pad
    has nothing above 400 Hz, so anything the 9 kHz high pass finds is made by the plugin.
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


def tone_input(name, hz, amp=0.5, seconds=14.0, stereo_same=True):
    path = os.path.join(OUT_DIR, name + ".wav")
    t = np.arange(int(seconds * SR)) / SR
    y = (amp * np.sin(2 * np.pi * hz * t)).astype(np.float32)
    other = y if stereo_same else np.roll(y, 211)
    wavfile.write(path, SR, np.stack([y, other], axis=1))
    return path


def click_metric(x, t_from, max_hz):
    """Click detector for smooth test signals, scanning everything from t_from on.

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


VOICES = ("2 Voices", "3 Voices", "4 Voices", "6 Voices")


def check_wet_level():
    """The wet sum is scaled by 1 / sqrt(voices), which with equal-power panning makes the
    voices' squared gains add to the same number for every count. Measured on drums."""
    for width in (100, 0):
        for mode in ("Chorus", "Ensemble", "Dimension"):
            levels = []
            for v in VOICES:
                _, x = render("level_%s_%d_%s" % (mode, width, v[0]), "--in", "drums",
                              "--set", "Voices=" + v, "--set", "Mode=" + mode,
                              "--set", "Width=%d" % width, "--set", "Drift=0", *CLEAN, seconds=10.0)
                levels.append(db(rms(x[SR:])))
            spread = max(levels) - min(levels)
            report("wet_level_%s_width%d" % (mode, width), spread <= 1.5, spread_db=spread,
                   levels_db=[round(v, 2) for v in levels])


def stereo(seg):
    """(correlation, side level re mid in dB) of a stereo segment."""
    c = float(np.corrcoef(seg[:, 0], seg[:, 1])[0, 1])
    mid, side = 0.5 * (seg[:, 0] + seg[:, 1]), 0.5 * (seg[:, 0] - seg[:, 1])
    return c, db(rms(side)) - db(rms(mid))


def check_width():
    """Mono in: Width 100 must decorrelate the two sides, Width 0 must leave them identical.

    Measured above 300 Hz. Below that the voices read the ring only milliseconds apart, so
    they carry the same bass whatever their pans are, and the broadband correlation says more
    about the input's low end than about the plugin (it is reported too). Above it, what is
    left is the pan geometry alone: an even spread of six voices puts two of them near the
    middle and cannot go below 0.51 by construction, which is what it measures.
    """
    sos = butter(4, 300, "hp", fs=SR, output="sos")
    for mode in ("Ensemble", "Dimension"):
        for v in VOICES:
            for width in (100, 0):
                _, x = render("width_%s_%s_%d" % (mode, v[0], width), "--in", "drums",
                              "--set", "Voices=" + v, "--set", "Mode=" + mode,
                              "--set", "Width=%d" % width, *CLEAN, seconds=10.0)
                seg = x[SR:]
                broad, _ = stereo(seg)
                c, sidemid = stereo(sosfilt(sos, seg, axis=0))
                ok = abs(c) < 0.6 and sidemid > -8.0 if width else (broad > 0.9999 and c > 0.9999)
                report("width%d_%s_%s" % (width, mode, v[0]), ok, corr_300Hz_up=c,
                       side_vs_mid_db=sidemid, corr_broadband=broad)


def check_low_cut():
    """A sine below Low Cut must not reach the wet. The reference is the same render with Low
    Cut at its minimum, so only the filter is being measured."""
    for cut, hz, limit in ((400, 50, 30.0), (150, 40, 20.0), (800, 100, 30.0)):
        src = tone_input("lowtone_%d" % hz, hz, seconds=6.0)
        out = []
        for setting in (20, cut):
            _, x = render("lowcut_%d_%d" % (hz, setting), "--in", src, "--set", "Low Cut=%d" % setting,
                          *CLEAN, seconds=5.0)
            out.append(db(rms(x[2 * SR:, 0])))
        drop = out[0] - out[1]
        report("lowcut_%dHz_at_%dHz" % (cut, hz), drop >= limit, attenuation_db=drop,
               open_db=out[0], cut_db=out[1])


def check_feedback():
    """Feedback 100 % for 30 s. The feedback gain is divided by the voices' coherent sum, so
    the loop gain stays at 0.75 whatever the voice count and Width: it cannot run away."""
    for v, width, char in (("6 Voices", 0, "Clean"), ("6 Voices", 100, "BBD"),
                           ("2 Voices", 100, "Warm"), ("4 Voices", 0, "BBD")):
        stats, x = render("fb100_%s_%d_%s" % (v[0], width, char), "--in", "drums",
                          "--set", "Voices=" + v, "--set", "Width=%d" % width,
                          "--set", "Character=" + char, "--set", "Feedback=100", "--set", "Mix=100",
                          "--set", "Delay=4", seconds=30.0)
        early = db(rms(x[5 * SR:10 * SR]))
        late = db(rms(x[25 * SR:30 * SR]))
        ok = stats["nonfinite"] == 0 and np.abs(x).max() < 1.0 and late - early < 3.0
        report("fb100_30s_%s_w%d_%s" % (v[0], width, char), ok, peak_db=stats["peak_db"],
               rms_5_10s_db=early, rms_25_30s_db=late)
    # Input stops after 2 s: the loop must decay, not sustain itself.
    stats, x = render("fb100_decay", "--in", "drums", "--in-len", "2.0", "--set", "Feedback=100",
                      "--set", "Mix=100", "--set", "Voices=6 Voices", "--set", "Width=0", seconds=20.0)
    tail = db(rms(x[18 * SR:]))
    report("fb100_decays_after_input", tail < -60.0, tail_rms_db=tail, peak_db=stats["peak_db"])


# Peak pitch deviation at Depth 100 % and Rate 0.5 Hz, in cents (docs/DESIGN.md "Veil"):
# the read sweeps over `span` ms, so its speed peaks at pi x Rate x span and the pitch follows.
PITCH_CENTS = {"Chorus": 16.3, "Ensemble": 24.5, "Dimension": 3.5}


def check_pitch_deviation():
    """With 2 voices at Width 100 each side carries exactly one voice, so the left channel is
    one modulated read and its instantaneous frequency is that voice's pitch."""
    src = tone_input("pitch_tone", 1000.0, seconds=14.0)
    for mode, want in PITCH_CENTS.items():
        _, x = render("pitch_" + mode, "--in", src, "--set", "Mode=" + mode, "--set", "Voices=2 Voices",
                      "--set", "Width=100", "--set", "Depth=100", "--set", "Rate=0.5", "--set", "Drift=0",
                      "--set", "Low Cut=20", *CLEAN, seconds=12.0)
        y = x[2 * SR:, 0]
        inst = np.diff(np.unwrap(np.angle(hilbert(y)))) * SR / (2 * np.pi)
        k = int(0.02 * SR)                                   # 20 ms average: the LFOs are slower
        inst = np.convolve(inst, np.ones(k) / k, mode="valid")[int(0.3 * SR):-int(0.3 * SR)]
        cents = 1200 * np.log2(inst / 1000.0)
        dev = float(np.max(np.abs(cents)))
        report("pitch_%s_depth100_0.5Hz" % mode, abs(dev - want) <= 0.2 * want,
               peak_dev_cents=dev, expected_cents=want, rms_dev_cents=float(np.std(cents)))


def check_hiss():
    """BBD's bucket hiss, with no input at all: it is the only thing in the output."""
    for char, want, tol in (("BBD", -78.0, 3.0), ("Warm", -200.0, 0.0), ("Clean", -200.0, 0.0)):
        _, x = render("hiss_" + char, "--in", "silence", "--set", "Character=" + char,
                      "--set", "Mix=100", seconds=10.0)
        level = db(rms(x[2 * SR:]))
        ok = abs(level - want) <= tol if tol else level < -140.0
        report("hiss_%s_no_input" % char, ok, rms_dbfs=level, expected_dbfs=want)


def check_clicks():
    """Voices, Mode and Character moved while the plugin is making sound."""
    ats = ["--at", "2.0:Voices=6 Voices", "--at", "2.8:Voices=2 Voices", "--at", "3.6:Voices=4 Voices",
           "--at", "4.4:Mode=Chorus", "--at", "5.2:Mode=Dimension", "--at", "6.0:Mode=Ensemble",
           "--at", "6.8:Character=BBD", "--at", "7.6:Character=Clean", "--at", "8.4:Character=Warm",
           "--at", "9.2:Voices=3 Voices", "--at", "10.0:Width=0", "--at", "10.8:Width=100"]
    for label, src, hz in (("sine", tone_input("click_tone", 220.0), 440.0), ("pad", pad_input(), 800.0)):
        for block in (32, 512):
            _, x = render("clicks_%s_b%d" % (label, block), "--in", src, "--set", "Mix=100",
                          *ats, seconds=12.0, block=block)
            r, t, lvl, jump = click_metric(x, 1.9, hz)
            report("clicks_%s_b%d" % (label, block), r < 4.0, worst_ratio=r, at_s=t,
                   level_db_re_rms=lvl, jump_vs_slope=jump)
    # The same moves with the feedback loop running, which carries any step back round.
    _, x = render("clicks_feedback", "--in", pad_input(), "--set", "Mix=100", "--set", "Feedback=70",
                  *ats, seconds=12.0)
    r, t, lvl, jump = click_metric(x, 1.9, 800.0)
    report("clicks_pad_feedback70", r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl,
           jump_vs_slope=jump)


def check_cpu():
    """The budget in docs/DESIGN.md: under 0.3 % on this harness typical, under 0.6 % worst.
    Init and the costliest program as a median of three runs (a single run can read high), every
    program once to find the costliest, and the heaviest settings from before the bank."""
    names = params_meta()["programs"]
    once = [(render("cpu_prog_%d" % i, "--program", str(i), "--in", "drums", seconds=8.0, base=())[0]["cpu_pct"], i)
            for i in range(len(names))]
    heaviest = max(once)[1]
    cases = [("init", ["--program", "0"], (), 0.30),
             ("heaviest_program", ["--program", str(heaviest)], (), 0.60),
             ("6_voices_BBD", ["--set", "Voices=6 Voices", "--set", "Character=BBD"], OLD_DEFAULTS, 0.60),
             ("worst", ["--set", "Voices=6 Voices", "--set", "Character=BBD", "--set", "Feedback=100",
                        "--set", "Drift=100", "--set", "Tone=-60", "--set", "Rate=10"], OLD_DEFAULTS, 0.60)]
    for label, args, base, budget in cases:
        runs = [render("cpu_%s_%d" % (label, k), "--in", "drums", *args, seconds=8.0, base=base)[0]["cpu_pct"]
                for k in range(3)]
        med = float(np.median(runs))
        extra = {"program": names[heaviest]} if label == "heaviest_program" else {}
        report("cpu_" + label, med <= budget, median_pct=med, runs=[round(v, 4) for v in runs],
               budget_pct=budget, **extra)


# --------------------------------------------------------------------------- the bank


FX_HOST_SRC = os.path.join(HERE, "fx_host.cpp")
PARAMS_JSON = os.path.join(ROOT, "plugins", "Veil", "build", "params.json")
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


# The eight programs of earlier versions with their old values (Output 0 dB in all of them),
# restated here independently of Veil.cpp so that the two have to agree. Before the bank moved
# to keyed rows this table guarded against a row one value short; it now guards the values.
LEGACY = (
    #                          Mix Mode         Voices     Rate  Depth Delay Drift Width Character Tone LowCut Fb
    ("ENSEMBLE Silk Ensemble",  (50, "Ensemble",  "3 Voices", 0.50,  50,  9.0, 25, 100, "Warm",    0, 150,  0)),
    ("CHORUS Wide Chorus",      (45, "Chorus",    "4 Voices", 0.35,  60, 12.0, 20, 100, "Clean",  10, 120,  0)),
    ("DIM Dimension Air",       (40, "Dimension", "4 Voices", 0.60,  70, 14.0, 15, 100, "Clean",  15, 180,  0)),
    ("ENSEMBLE String Machine", (60, "Ensemble",  "6 Voices", 0.80,  70,  8.0, 45, 100, "BBD",   -10, 200,  0)),
    ("FX Deep Swirl",           (55, "Chorus",    "6 Voices", 0.18,  85, 20.0, 60,  90, "Warm",  -15, 100, 15)),
    ("FLANGE Flange Veil",      (50, "Chorus",    "2 Voices", 0.25, 100,  2.5,  0,  70, "Clean",   0,  60, 60)),
    ("DIM Subtle Width",        (35, "Dimension", "3 Voices", 0.40,  40, 11.0, 20, 100, "Warm",    0, 150,  0)),
    ("VINTAGE Vintage BBD",     (50, "Chorus",    "3 Voices", 0.60,  65,  6.0, 35,  85, "BBD",   -20, 220, 10)),
)
LEGACY_NAMES = ("Mix", "Mode", "Voices", "Rate", "Depth", "Delay", "Drift", "Width", "Character", "Tone",
                "Low Cut", "Feedback")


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


# A program sits within this many dB of the bank's median level on the fixed input. A chorus
# barely moves the level; what does is Mix 100 with Low Cut or Tone thinning the wet. 9 dB is
# the brief's window, and the bank uses far less of it (README, Tests).
LOUDNESS_WINDOW_DB = 9.0


def check_programs():
    """Every program on the fixed input at a 128 block: finite, under 0 dBFS, not silent, no DC,
    and inside the bank's loudness window. Init and one program per category also at blocks 32
    and 512."""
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


# --------------------------------------------------------------------------- dice

# What a roll never touches, and what it rolls under Motion (the rest it rolls is Sound).
DICE_KEEP = ("Output", "Mix", "Dice Mode")
MOTION = ("Rate", "Depth", "Drift")
# From Init, the picks can land on Init's own choice and Tone, Feedback and Drift rest at Init's
# 0, so the guaranteed movers are Delay, Width and Low Cut (Sound) and Rate and Depth (Motion).
MIN_MOVED = {"All": 5, "Sound": 3, "Motion": 2, "Nudge": 3}
# The pitch rule takeDice keeps after an All or Motion roll (src/Veil.cpp kDiceMaxRateDepth).
MAX_RATE_DEPTH = 0.6


def plain(d):
    """The plain value of a dumped parameter, read from its display text ("0.50 Hz", "45%")."""
    return float(re.match(r"-?\d+(?:\.\d+)?", d["display"]).group(0))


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

    # Nudge from programs that sit outside the Dice's ranges (Depth 100, a 2 ms flanger at
    # Feedback 85, Low Cut 600 with Tone +60, a 30 ms slap at Depth 10): still a variation of that
    # program, every knob within 0.25.
    step, levels = (0.0, ""), []
    for name in ("VIBRATO Seasick", "FLANGE Metal Comb", "FX Telephone Swirl", "DOUBLE Slapback Pair"):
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

    # Many more rolls, 40 All at Mix 100 (the wet alone, where a roll's colour shows most) and 16
    # Motion: the level stays bounded, and no roll bends the pitch past a chorus.
    levels, products = [], []
    for mode, count, sets in (("All", 40, ["Mix=100"]), ("Motion", 16, [])):
        for k in range(count):
            stats, _, after, _ = host("dice_wide_%s_%d" % (mode, k), "%g:set:Dice=@1" % (0.05 + 0.0113 * k),
                                      sets=sets + ["Dice Mode=" + mode], dump_end=True)
            after = {d["name"]: d for d in after}
            rate, depth = plain(after["Rate"]), plain(after["Depth"])
            # The display rounds Rate to 0.01 Hz and Depth to 1 %; allow exactly that much.
            rounding = (rate * 0.5 + depth * 0.005) / 100.0
            products.append((rate * depth / 100.0, rounding))
            if mode == "All":
                levels.append((stats["rms_db"] - init_stats["rms_db"], stats["peak_db"]))
    report("dice_all_40_rolls_mix100", max(l for l, _ in levels) <= 10.0 and min(l for l, _ in levels) >= -10.0 and
           max(p for _, p in levels) < 0.0, level_vs_init_db=[round(min(l for l, _ in levels), 1),
                                                             round(max(l for l, _ in levels), 1)],
           worst_peak_dbfs=max(p for _, p in levels))
    report("dice_pitch_stays_chorus", all(p <= MAX_RATE_DEPTH + r for p, r in products), rolls=len(products),
           max_rate_x_depth=round(max(p for p, _ in products), 3), limit=MAX_RATE_DEPTH,
           at_limit=sum(1 for p, r in products if p > MAX_RATE_DEPTH - r))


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


# Quick turns of the knobs that colour and move the wet. In 1.0.0 they clicked on this pad (worst
# 1 ms frame of the 9 kHz band against its +-40 ms median, Mix 100): Tone leaving 0 for darker 190
# (the tilt restarted its memory from 0), Low Cut 800 to 20 Hz 121 and Tone across 0 150 at block
# 512 (both filters stepped their coefficients once a block), Delay 30 to 2 ms 18 and Depth 100
# to 0 8 (one one-pole started each glide at full speed: a step in pitch).
KNOB_MOVES = [("Tone", 0, -50, 0), ("Tone", -50, 0, 0), ("Tone", 0, 50, 0), ("Tone", 50, 0, 0),
              ("Tone", -100, 100, 0), ("Tone", 100, -100, 0), ("Tone", 30, -30, 0.25),
              ("Low Cut", 800, 20, 0), ("Low Cut", 20, 800, 0), ("Low Cut", 800, 20, 0.25),
              ("Delay", 30, 2, 0), ("Delay", 2, 30, 0), ("Depth", 100, 0, 0), ("Depth", 0, 100, 0)]


def check_knob_clicks():
    """KNOB_MOVES from Init at Mix 100 on the pad, at blocks 32, 128 and 512. Then the detector's
    positive control: a step of -40 dB re the pad's RMS put into the clean output reads over the
    same limit, where it was put."""
    ats, secs = knob_moves(KNOB_MOVES, gap=0.35)
    for block in (32, 128, 512):
        _, x = render("knob_clicks_b%d" % block, "--in", pad_input(), "--set", "Mix=100", *ats,
                      seconds=secs, block=block, base=())
        r, t, lvl, _ = click_metric(x, 1.4, 800.0)
        report("knob_clicks_b%d" % block, r < 4.0, worst_ratio=r, at_s=t, level_db_re_rms=lvl)
    planted = x.copy()
    planted[int(1.45 * SR):] += rms(x[int(1.4 * SR):]) * 10 ** (-40 / 20)
    r, t, _, _ = click_metric(planted, 1.4, 800.0)
    report("knob_clicks_detect_step_-40dB", r > 4.0 and abs(t - 1.45) < 0.005, worst_ratio=r, at_s=t)


CHECKS = {
    "level": check_wet_level,
    "width": check_width,
    "lowcut": check_low_cut,
    "feedback": check_feedback,
    "pitch": check_pitch_deviation,
    "hiss": check_hiss,
    "clicks": check_clicks,
    "knobclicks": check_knob_clicks,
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
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="veil_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Renders in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
