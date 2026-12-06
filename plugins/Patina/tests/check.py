#!/usr/bin/env python3
"""Patina checks: Init, the follower's modes, Match, clicks, the file loader, the bank and the
Dice, on fixed inputs through tests/fx_host.cpp.

Run from anywhere with the workspace venv (build Patina first):
    .venv/bin/python -I plugins/Patina/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.
"The texture" below is the output minus the dry path (out / Output - input x (1 - Input Mute)):
Patina's output is exactly that sum x Output; only the texture passes a clip (ceiling -1.0 dBFS).

  init      program 0 is Init and equals the defaults; Init's texture sits clearly under the
            input and follows its envelope; a program change keeps the Dice Mode
  modes     Follow closes under Threshold and lets go after the input stops; Hit makes one burst
            per transient that decays by Fall; Free plays a steady bed with no input; Duck pulls
            the texture under a loud input; Input Mute removes exactly the dry signal; nothing
            exceeds -1 dBFS at full Amount on a hot input in the texture alone (Patina has no
            feedback path); at Amount 0 the output is the input x Output, sample for sample
  match     Match 100 % moves the texture's spectrum onto the input's and keeps its level
  clicks    every audible control moved, and the bank's programs changed, while a smooth
            texture plays over a smooth input: no step the 9 kHz click detector can find
  file      a WAV in PATINA_BROWSE_ROOT opened with Browse and Open plays as File, shows its
            name and waveform, and comes back from the saved state
  recall    every program loads all its values whatever was loaded before, the same values set
            by name land the same, and both render the same samples
  programs  every program on the fixed input: finite, under 0 dBFS, no DC, the texture not
            silent, output and texture levels within windows of the bank median, at 32/128/512
  distinct  every pair of programs differs in at least two parameters
  cpu       Init and the costliest programs measured again with tools/render (best of 3)
  dice      each Dice Mode rolls only its group, never the kept parameters, springs back, keeps
            a loaded File and an open tone band, and every roll's texture sounds within
            DICE_RMS_DB of Init's on the same input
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
from scipy.signal import butter, sosfilt

HERE = os.path.dirname(os.path.abspath(__file__))
PLUGIN = os.path.dirname(HERE)
ROOT = os.path.abspath(os.path.join(PLUGIN, "..", ".."))
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(PLUGIN, "build", "native", "patina.dylib" if sys.platform == "darwin" else "patina.so")
SR = 44100
SECONDS = 6.0

# Output level of every program within OUT_DB of the bank median (the dry signal dominates
# unless Input Mute is on); the texture's level against the input within TEX_DB of the median
# (a subtle bed and a full wash both belong in a bank, a texture lost or blaring does not).
OUT_DB = 4.0
TEX_DB = 9.0
# A roll's texture level within this many dB of Init's on the same input.
DICE_RMS_DB = 10.0
# A click: a 1 ms frame of the 9 kHz high-passed output this many times its local median.
CLICK_RATIO = 4.0

SOUND = {"Texture", "Pitch", "Fine", "Low Cut", "High Cut", "Match", "Width"}

# The set's peak rule: no program passes this on the shared drum loop or pad. The programs' levels
# hold it (the texture's set trim and the hottest programs' Output), not a clip over the dry; the
# texture's own clip cannot pass it either (ceiling 0.891).
PEAK_CEILING_DBFS = -1.0
MOTION = {"Drift", "Scatter", "Grain", "Rise", "Fall"}
KEEP = {"Output", "Amount", "Input Mute", "Mode", "Sensitivity", "Threshold", "Duck", "Dice Mode", "Browse",
        "Open", "Back"}

OUT_DIR = None
HOST = None
INPUT = None
INPUT_X = None
KEEP_RENDERS = False
results = []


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


def db(x):
    return 20.0 * np.log10(max(float(x), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


def seg(x, t0, t1):
    return x[int(t0 * SR):int(t1 * SR)]


def frames_db(x, ms):
    m = x.mean(axis=1) if x.ndim == 2 else x
    n = int(ms * 1e-3 * SR)
    k = len(m) // n
    return 10.0 * np.log10(np.mean(m[:k * n].reshape(k, n) ** 2, axis=1) + 1e-24)


# ------------------------------------------------------------------------------------ host

def build():
    global HOST
    HOST = os.path.join(OUT_DIR, "fx_host")
    subprocess.run(["clang++", "-std=c++17", "-O2", "-I" + os.path.join(SDK, "framework"),
                    os.path.join(HERE, "fx_host.cpp"), "-o", HOST], check=True)


def write_input(name, x):
    path = os.path.join(OUT_DIR, name + ".f32")
    np.asarray(x, dtype=np.float32).tofile(path)
    return path


def make_input():
    """The fixed input, 6 s at 120 bpm: a drum loop (kick, snare, eighth hats) over a held
    Cmaj7 pad of band-limited saws, slightly detuned between the channels. Deterministic.
    (Iris's input, so the two plugins' checks hear the same track.)"""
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
    return x


def smooth_pad(seconds, level_db=-18.0):
    """Four sines (G3 B3 D4 G4) slowly swelling: nothing above 400 Hz, so whatever the 9 kHz
    click detector finds is made by the plugin (Veil's test pad)."""
    t = np.arange(int(seconds * SR)) / SR
    swell = 0.85 + 0.15 * np.sin(2 * np.pi * 0.3 * t)
    y = sum(np.sin(2 * np.pi * f * t + k) for k, f in enumerate((196.0, 246.94, 293.66, 392.0))) * swell
    y *= 10 ** (level_db / 20) / rms(y)
    fade = np.minimum(1.0, t / 0.05)
    return np.stack([y * fade, y * fade], axis=1)


def run(name, sets=(), events=(), program=None, seconds=SECONDS, block=128, dump_end=False, inp=True, env=None,
        state_in=None, state_out=None):
    """Renders an input (True: the fixed one, a path, or None/False: silence); returns
    (stats, stereo float64 [n, 2]). With dump_end, stats["params"] holds every parameter."""
    path = os.path.join(OUT_DIR, name + ".out.f32")
    cmd = [HOST, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path]
    if inp is True:
        cmd += ["--in", INPUT]
    elif inp:
        cmd += ["--in", inp]
    if dump_end:
        cmd.append("--dump-end")
    if program is not None:
        cmd += ["--program", str(program)]
    if state_in:
        cmd += ["--state-in", state_in]
    if state_out:
        cmd += ["--state-out", state_out]
    for s in sets:
        cmd += ["--set", s]
    cmd += list(events)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                       env=dict(os.environ, **(env or {})))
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
    with open(os.path.join(PLUGIN, "build", "params.json")) as f:
        return json.load(f)


def in_program(p):
    """Parameters a program sets: every automatable one before the browser."""
    return p["automatable"] and p["index"] < BROWSE_INDEX


BROWSE_INDEX = 26


def as_sets(values):
    """A dump as --set arguments: every parameter a program sets, by its exact normalized value."""
    return ["%s=@%.9g" % (d["name"], d["value"]) for d in values if d["index"] < BROWSE_INDEX and not d["name"].startswith("Viz")]


def by_name(values):
    return {d["name"]: d for d in values}


def plain(d):
    """A dumped parameter's plain value, read from its display text ("1.20 s", "90 ms", "+12 st")."""
    text = d["display"]
    m = re.match(r"^([+-]?[0-9.]+)\s*(s|ms|Hz|kHz|%|ct|dB|st)?$", text.strip())
    if not m:
        return text
    v = float(m.group(1))
    return v * 1000.0 if m.group(2) in ("s", "kHz") else v


def texture_of(x, inp, p):
    """The texture: the output with Output undone and the dry path taken off."""
    out = 10 ** (plain(p["Output"]) / 20.0)
    dry = 0.0 if p["Input Mute"]["display"] == "On" else 1.0
    return x / out - dry * inp[:len(x)]


def band_db(x, edges):
    m = x.mean(axis=1) if x.ndim == 2 else x
    spec = np.abs(np.fft.rfft(m * np.hanning(len(m)))) ** 2
    f = np.fft.rfftfreq(len(m), 1.0 / SR)
    return np.array([10 * np.log10(spec[(f >= a) & (f < b)].sum() + 1e-20) for a, b in zip(edges[:-1], edges[1:])])


def click_metric(x, t_from, max_hz):
    """Veil's click detector: the output high passed at 9 kHz, cut into 1 ms frames, each
    frame's peak against the median of the frames within +-40 ms (frames 70 dB under the
    signal ignored). Returns (worst ratio, its time, its level re signal RMS, jump ratio)."""
    sos = butter(4, 9000, "hp", fs=SR, output="sos")
    a = int(t_from * SR)
    s = x[a:]
    hp = np.abs(sosfilt(sos, x, axis=0)[a:]).max(axis=1)
    frame = SR // 1000
    n = len(hp) // frame
    f = hp[: n * frame].reshape(n, frame).max(axis=1)
    med = median_filter(f, size=81, mode="nearest")
    sig = rms(s)
    floor = sig * 10 ** (-70 / 20)
    ratio = np.where(f > floor, f / np.maximum(med, floor), 0.0)
    i = int(np.argmax(ratio))
    peak = np.abs(s).max()
    jump = np.abs(np.diff(s, axis=0)).max() / (2 * np.pi * max_hz / SR * peak)
    return float(ratio[i]), t_from + i / 1000.0, db(f[i] / sig), float(jump)


# ------------------------------------------------------------------------------------ checks

def check_init():
    m = meta()
    names = m["programs"]
    report("program_0_named_init", names[0] == "Init", program_0=names[0])
    defaults, p0 = dump(), dump(program=0)
    off = [d["name"] for d, e in zip(defaults, p0) if d["index"] < BROWSE_INDEX and abs(d["value"] - e["value"]) > 1e-7]
    report("program_0_equals_defaults", not off, differing=off or 0)

    inp = INPUT_X
    stats, x = run("init")
    tex = texture_of(x, inp, by_name(p0))
    rel = db(rms(seg(tex, 1, SECONDS))) - db(rms(seg(inp, 1, SECONDS)))
    # Follow: the texture's 50 ms level follows the input's (both in dB, over the drum loop).
    a, b = frames_db(seg(inp, 1, SECONDS), 50), frames_db(seg(tex, 1, SECONDS), 50)
    corr = float(np.corrcoef(a, b)[0, 1])
    report("init_texture_under_and_following", -16.0 < rel < -4.0 and corr > 0.5 and stats["peak_db"] < 0,
           texture_vs_input_db=rel, level_correlation=corr, peak_dbfs=stats["peak_db"])

    st, _ = run("dmode_kept", events=["0:set:Dice Mode=Motion", "0.01:prog:5", "0.02:prog:%d" % (len(names) - 1)],
                seconds=0.05, dump_end=True, inp=False)
    kept = by_name(st["params"])["Dice Mode"]["display"]
    report("program_change_keeps_dice_mode", kept == "Motion", dice_mode_after=kept)


def check_modes():
    p = by_name(dump())
    # Follow: a pad at -24 dBFS RMS for 2 s, then at -64 (under Threshold -50) for 2 s.
    pad = smooth_pad(4.0, -24.0)
    pad[int(2 * SR):] *= 10 ** (-40 / 20)
    path = write_input("gate", pad)
    _, x = run("follow_gate", inp=path, seconds=4.0)
    tex = texture_of(x, pad, p)
    loud, quiet = db(rms(seg(tex, 1.0, 2.0))), db(rms(seg(tex, 3.0, 4.0)))
    report("follow_closes_under_threshold", loud - quiet > 40.0, open_db=loud, closed_db=quiet)

    # Follow lets go: the fixed input stops at 3 s; 1.5 s later (Fall 350 ms) the texture is gone.
    cut = INPUT_X.copy()
    cut[int(3 * SR):] = 0.0
    path = write_input("cut", cut)
    _, x = run("follow_release", inp=path, seconds=5.0)
    tex = texture_of(x, cut, p)
    before, after = db(rms(seg(tex, 2.0, 3.0))), db(rms(seg(tex, 4.5, 5.0)))
    report("follow_releases_after_input", before - after > 40.0, playing_db=before, after_1_5s_db=after)

    # Hit: a 4 ms noise tick every 0.5 s; each makes one burst that has decayed by 30 dB 0.4 s later.
    n = int(4.0 * SR)
    ticks = np.zeros((n, 2))
    rng = np.random.default_rng(3)
    onsets = np.arange(0.25, 3.9, 0.5)
    for t0 in onsets:
        a = int(t0 * SR)
        ticks[a:a + 176] = (0.4 * rng.standard_normal(176) * np.exp(-np.arange(176) / 40.0))[:, None]
    path = write_input("ticks", ticks)
    _, x = run("hit", ["Mode=Hit", "Fall=60"], inp=path, seconds=4.0)
    tex = texture_of(x, ticks, p)
    ratios = [db(rms(seg(tex, t0, t0 + 0.08))) - db(rms(seg(tex, t0 + 0.4, t0 + 0.48))) for t0 in onsets[1:]]
    report("hit_one_burst_per_transient", min(ratios) > 30.0, bursts=len(ratios),
           burst_vs_400ms_later_db=[min(ratios), max(ratios)])

    # Free: no input at all, a steady bed at about the texture's own level (Amount 50 % = 0 dB).
    _, x = run("free", ["Mode=Free"], inp=False, seconds=4.0)
    fr = frames_db(seg(x, 1.0, 4.0), 200)
    lvl = db(rms(seg(x, 1.0, 4.0)))
    report("free_steady_bed", -30.0 < lvl < -14.0 and fr.max() - fr.min() < 4.0, level_dbfs=lvl,
           spread_200ms_db=float(fr.max() - fr.min()))

    # Duck: in Free on a loud steady pad, Duck 100 % takes the texture down by more than 20 dB.
    pad = smooth_pad(3.0, -12.0)
    path = write_input("loud_pad", pad)
    _, a = run("duck_0", ["Mode=Free"], inp=path, seconds=3.0)
    _, b = run("duck_100", ["Mode=Free", "Duck=100"], inp=path, seconds=3.0)
    da, dbb = db(rms(seg(texture_of(a, pad, p), 1, 3))), db(rms(seg(texture_of(b, pad, p), 1, 3)))
    report("duck_moves_out_of_the_way", da - dbb > 20.0, texture_db=da, ducked_db=dbb)

    # Input Mute removes exactly the dry signal, at any input level: nothing over the sum bends it.
    hot = INPUT_X * 2.0
    path = write_input("hot", hot)
    _, on = run("mute_on", ["Input Mute=@1"], inp=path, seconds=3.0)
    _, off = run("mute_off", inp=path, seconds=3.0)
    diff = float(np.abs(seg(on, 0.1, 3.0) - (seg(off, 0.1, 3.0) - seg(hot, 0.1, 3.0))).max())
    report("input_mute_removes_dry_only", diff < 1e-5, max_diff=diff)

    # No feedback path; the texture's own clip holds a full-Amount texture on a hot input (Input
    # Mute on, so the output is the texture alone).
    worst = -240.0
    for tex_name in ("Rain", "Fire", "Clock", "Drone"):
        st, _ = run("hot_" + tex_name, ["Amount=100", "Mode=Hit", "Texture=" + tex_name, "Rise=1", "Input Mute=@1"],
                    inp=path, seconds=3.0)
        worst = max(worst, st["peak_db"])
    report("texture_bounded_at_full_amount_hot_input", worst <= PEAK_CEILING_DBFS, worst_peak_dbfs=worst,
           ceiling_dbfs=PEAK_CEILING_DBFS)


def check_match():
    """Rain (bright) under the Cmaj7 pad (dark): Match moves the texture's half-octave band
    levels toward the pad's, and leaves its level within 3 dB."""
    pad = INPUT_X.copy()
    rng = np.random.default_rng(11)
    t = np.arange(len(pad)) / SR
    pad = np.zeros_like(pad)
    for hz in (130.81, 164.81, 196.0, 246.94):
        for h in range(1, int(4000 / hz)):
            pad += (0.05 * np.sin(2 * np.pi * hz * h * t + rng.uniform(0, 6.3)) / h)[:, None]
    pad *= 10 ** (-20 / 20) / rms(pad)
    path = write_input("match_pad", pad)
    p = by_name(dump())
    edges = 100.0 * 2.0 ** (np.arange(0, 11) / 2.0)   # 100 Hz .. 3.2 kHz, half octaves (the pad's range)
    ref = band_db(seg(pad, 1, SECONDS), edges)
    dist, lvl = {}, {}
    for match in (0, 100):
        _, x = run("match_%d" % match, ["Mode=Free", "Match=%d" % match], inp=path)
        tex = seg(texture_of(x, pad, p), 1, SECONDS)
        b = band_db(tex, edges)
        d = (b - b.mean()) - (ref - ref.mean())
        dist[match] = float(np.sqrt(np.mean(d * d)))
        lvl[match] = db(rms(tex))
    report("match_takes_input_shape", dist[100] < 0.6 * dist[0] and abs(lvl[100] - lvl[0]) < 3.0,
           shape_distance_db=[dist[0], dist[100]], level_db=[lvl[0], lvl[100]])


CONTROL_MOVES = [
    ("Amount", "85", "15"), ("Rise", "1", "500"), ("Fall", "30", "3000"), ("Sensitivity", "36", "-12"),
    ("Threshold", "-20", "-80"), ("Pitch", "12", "-7"), ("Fine", "100", "-100"), ("Scatter", "0", "100"),
    ("Grain", "20", "1000"), ("Width", "0", "100"), ("Low Cut", "2000", "20"), ("High Cut", "400", "20000"),
    ("Match", "100", "0"), ("Drift", "100", "0"), ("Duck", "100", "0"), ("Input Mute", "@1", "@0"),
    ("Output", "4", "-24"), ("Mode", "Free", "Hit"), ("Mode", "Follow", "Free"), ("Texture", "Drone", "Bowl"),
]


def check_clicks():
    """Bowl (a smooth tonal texture) over the smooth pad; every control jumps to an extreme and
    back while it plays, then programs change with the texture held on Bowl."""
    secs = 3.0 + 0.5 * 2 * len(CONTROL_MOVES)
    pad = smooth_pad(secs, -24.0)   # with the texture, low enough that no move drives the safety clip
    path = write_input("click_pad", pad)
    events, t = [], 2.0
    for name, a, b in CONTROL_MOVES:
        events += ["%.3f:set:%s=%s" % (t, name, a), "%.3f:set:%s=%s" % (t + 0.5, name, b)]
        t += 1.0
    for block in (32, 512):
        _, x = run("clicks_controls_b%d" % block, ["Texture=Bowl", "Mode=Free"], events, inp=path, seconds=secs,
                   block=block)
        r, at, lvl, jump = click_metric(x, 1.9, 2500.0)
        report("clicks_controls_b%d" % block, r < CLICK_RATIO, worst_ratio=r, at_s=at, level_db_re_rms=lvl,
               moves=len(events))

    names = meta()["programs"]
    order = list(range(1, len(names))) + [0]
    secs = 2.0 + 0.4 * len(order) + 1.0
    pad = smooth_pad(secs, -20.0)
    path = write_input("click_pad_progs", pad)
    events, t = [], 2.0
    for i in order:
        events += ["%.3f:prog:%d" % (t, i), "%.3f:set:Texture=Bowl" % t]
        t += 0.4
    _, x = run("clicks_programs", ["Texture=Bowl"], events, inp=path, seconds=secs)
    r, at, lvl, jump = click_metric(x, 1.9, 2500.0)
    prog = names[order[min(len(order) - 1, max(0, int((at - 2.0) / 0.4)))]] if at >= 2.0 else "-"
    report("clicks_program_changes", r < CLICK_RATIO, worst_ratio=r, at_s=at, near=prog, programs=len(order))


def write_wav16(path, y):
    wavfile.write(path, SR, np.round(np.clip(y, -1, 1) * 32767).astype(np.int16))


def check_file():
    """A folder holding one WAV (a 440 Hz tone, loud then quiet) as PATINA_BROWSE_ROOT: Browse
    on it, Open, and Texture turns to File, File shows the name, the Wave parameters show the
    loud and quiet halves, and the texture is the tone. Then the state, saved and loaded into a
    fresh instance, brings the file back."""
    folder = os.path.join(OUT_DIR, "browse_root")
    os.makedirs(os.path.join(folder, "Drive"), exist_ok=True)   # the root's folders are the drives
    t = np.arange(int(3.0 * SR)) / SR
    write_wav16(os.path.join(folder, "Drive", "tone.wav"), np.where(t < 1.5, 0.8, 0.1) * np.sin(2 * np.pi * 440.0 * t))
    env = {"PATINA_BROWSE_ROOT": folder}
    state = os.path.join(OUT_DIR, "file_state.bin")
    # Open the drive, then its second entry (the first is ".."), waiting for the loader each time.
    events = ["0.05:wait:400", "0.1:set:Browse=@0", "0.12:set:Open=@1", "0.15:wait:400", "0.2:set:Browse=@1",
              "0.25:set:Open=@1", "0.3:wait:800"]
    st, x = run("file_open", ["Mode=Free", "Scatter=0", "Drift=0"], events, inp=False, seconds=3.0, env=env,
                dump_end=True, state_out=state)
    after = by_name(st["params"])
    texture, name, status = after["Texture"]["display"], after["File"]["display"], after["Status"]["display"]
    waves = [after["Wave %d" % k]["value"] for k in range(1, 33)]
    loud, soft = float(np.mean(waves[2:14])), float(np.mean(waves[18:30]))
    spec = np.abs(np.fft.rfft(seg(x, 1.5, 3.0).mean(axis=1))) ** 2
    f = np.fft.rfftfreq(len(seg(x, 1.5, 3.0)), 1 / SR)
    tone = float(spec[(f > 420) & (f < 460)].sum() / spec.sum())
    ok = texture == "File" and "tone" in name and loud > 3 * soft and tone > 0.8
    report("file_opens_and_plays", ok, texture=texture, file=name, status=status or "-",
           wave_loud_vs_quiet=[loud, soft], energy_at_440=tone)

    st2, x2 = run("file_restored", [], ["0.05:wait:800"], inp=False, seconds=2.0, env=env, dump_end=True,
                  state_in=state)
    a2 = by_name(st2["params"])
    spec = np.abs(np.fft.rfft(seg(x2, 1.0, 2.0).mean(axis=1))) ** 2
    f = np.fft.rfftfreq(len(seg(x2, 1.0, 2.0)), 1 / SR)
    tone2 = float(spec[(f > 420) & (f < 460)].sum() / spec.sum())
    report("file_comes_back_with_the_state", a2["Texture"]["display"] == "File" and "tone" in a2["File"]["display"]
           and tone2 > 0.8, texture=a2["Texture"]["display"], file=a2["File"]["display"], energy_at_440=tone2)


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
            wrong = [g["name"] for g, w in zip(got, want) if g["index"] < BROWSE_INDEX and
                     not g["name"].startswith("Viz") and g["value"] != w["value"]]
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
    inp = INPUT_X
    in_db = db(rms(seg(inp, 1, SECONDS)))
    outs, texs, failures = [], [], []
    for i, name in enumerate(names):
        stats, x = run("prog_%d" % i, program=i)
        p = by_name(dump(program=i))
        tex = texture_of(x, inp, p)
        out_db = db(rms(seg(x, 1, SECONDS))) - in_db
        tex_db = db(rms(seg(tex, 1, SECONDS))) - in_db
        dc = db(np.abs(x.mean(axis=0)).max())
        ok = stats["nonfinite"] == 0 and stats["peak_db"] <= PEAK_CEILING_DBFS and dc < -40.0 and tex_db > -30.0
        if not ok:
            failures.append((i, name, stats["peak_db"], round(tex_db, 1), round(dc, 1)))
        outs.append(out_db)
        texs.append(tex_db)
        PROGRAM_STATS[i] = {"cpu": stats["cpu_pct"], "peak": stats["peak_db"], "out_db": out_db, "tex_db": tex_db}
    mo, mt = float(np.median(outs)), float(np.median(texs))
    out_outside = [(names[i], round(v - mo, 1)) for i, v in enumerate(outs) if abs(v - mo) > OUT_DB]
    tex_outside = [(names[i], round(v - mt, 1)) for i, v in enumerate(texs) if abs(v - mt) > TEX_DB]
    report("programs_sound", not failures, programs=len(names), failures=failures[:4] or 0,
           worst_peak_dbfs=max(s["peak"] for s in PROGRAM_STATS.values()), quietest_texture_vs_input_db=min(texs))
    report("programs_output_level_window", not out_outside, output_vs_input_db_median=mo,
           spread=[min(outs) - mo, max(outs) - mo], window_db=OUT_DB, outside=out_outside[:6] or 0)
    report("programs_texture_level_window", not tex_outside, texture_vs_input_db_median=mt,
           spread=[min(texs) - mt, max(texs) - mt], window_db=TEX_DB, outside=tex_outside[:6] or 0)

    worst, bad = -240.0, []
    for i in range(0, len(names), max(1, len(names) // 12)):
        for block in (32, 512):
            stats, x = run("blocks_%d_%d" % (i, block), program=i, block=block)
            worst = max(worst, stats["peak_db"])
            if stats["nonfinite"] or stats["peak_db"] >= 0.0 or db(np.abs(x.mean(axis=0)).max()) >= -40.0:
                bad.append((names[i], block))
    report("programs_block_sizes_32_512", not bad, worst_peak_dbfs=worst, failures=bad or 0)


def check_distinct():
    names = meta()["programs"]
    vals = [[d["value"] for d in dump(program=i) if d["index"] < BROWSE_INDEX and not d["name"].startswith("Viz")]
            for i in range(len(names))]
    close = []
    fewest = (99, None)
    for a, b in itertools.combinations(range(len(names)), 2):
        k = sum(1 for u, v in zip(vals[a], vals[b]) if abs(u - v) > 1e-6)
        if k < fewest[0]:
            fewest = (k, (names[a], names[b]))
        if k < 2:
            close.append((names[a], names[b], k))
    report("programs_distinct", not close, pairs=len(names) * (len(names) - 1) // 2, fewest_differences=fewest[0],
           closest=fewest[1], failures=close[:3] or 0)


def cpu_of(program, runs=3, sets=()):
    best = None
    for k in range(runs):
        cmd = [RENDER, LIB, "--program", str(program), "--in", "drums", "--seconds", "8",
               "--out", os.path.join(OUT_DIR, "cpu_%d_%d.wav" % (program, k))]
        for s in sets:
            cmd += ["--set", s]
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
    heavy = cpu_of(0, sets=("Match=100", "Grain=20", "Pitch=24", "Drift=100", "Mode=Free"))
    report("cpu_budget", measured[0] <= 0.30 and measured[worst] <= 0.60 and heavy <= 0.60, init_pct=measured[0],
           costliest=names[worst], costliest_pct=measured[worst], heaviest_settings_pct=heavy,
           measured=["%s %.3f" % (names[i], measured[i]) for i in top])


def check_dice():
    m = meta()
    # What a roll may touch and must not: everything a program sets, and Dice Mode. The browser's
    # Browse is left out: the loader moves it by 1e-5 when the first folder arrives (Plume's
    # nudge, so the MPC re-reads the rows), in every render, rolled or not.
    params = [p for p in m["params"] if p["automatable"] and (p["index"] < BROWSE_INDEX or p["name"] == "Dice Mode")]
    inp = INPUT_X
    p0 = by_name(dump())
    _, xi = run("dice_init_ref")
    init_db = db(rms(seg(texture_of(xi, inp, p0), 1.5, SECONDS)))
    for mode in ("All", "Sound", "Motion", "Nudge"):
        start = by_name(dump(["Dice Mode=" + mode]))
        worst, nonfinite, kept, wrong, spring, moved, step = -240.0, 0, [], [], [], [], (0.0, "")
        rel, closed = [], []
        patches = set()
        for k in range(8):
            t = 0.5 + 0.0113 * k
            stats, x = run("dice_%s_%d" % (mode.lower(), k), ["Dice Mode=" + mode], ["%.4f:set:Dice=@1" % t],
                           dump_end=True)
            after = by_name(stats["params"])
            worst = max(worst, stats["peak_db"])
            nonfinite += stats["nonfinite"]
            rel.append(db(rms(seg(texture_of(x, inp, after), 1.5, SECONDS))) - init_db)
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
            if plain(after["High Cut"]) < 3.9 * plain(after["Low Cut"]):
                closed.append((plain(after["Low Cut"]), plain(after["High Cut"])))
            moved.append(len(changed))
            if mode == "Nudge":
                step = max([step] + [(abs(after[n]["value"] - start[n]["value"]), n)
                                     for n in changed if m["params"][after[n]["index"]]["kind"] == "float"])
            patches.add(tuple(round(after[p["name"]]["value"], 6) for p in params))
        ok = nonfinite == 0 and worst < 0.0 and not kept and not wrong and not spring and not closed and \
            len(patches) == 8 and min(moved) >= {"All": 4, "Sound": 3}.get(mode, 2) and \
            max(abs(r) for r in rel) <= DICE_RMS_DB
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches),
               texture_vs_init_db=[min(rel), max(rel)], kept_moved=sorted(set(kept)) or 0,
               outside_mode=sorted(set(wrong))[:6] or 0, band_closed=closed[:3] or 0,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))

    # Texture = File stays File through Sound and All rolls.
    stay = []
    for k, mode in enumerate(("Sound", "All", "Sound", "All")):
        st, _ = run("dice_file_%d" % k, ["Texture=File", "Dice Mode=" + mode], ["%.4f:set:Dice=@1" % (0.3 + 0.0171 * k)],
                    seconds=0.6, dump_end=True, inp=False)
        stay.append(by_name(st["params"])["Texture"]["display"])
    report("dice_keeps_file", all(s == "File" for s in stay), texture_after=stay)

    st, _ = run("dice_recalled", ["Dice=@1"], seconds=0.5, dump_end=True)
    after = by_name(st["params"])
    moved = [p["name"] for p in params if p["index"] < BROWSE_INDEX and abs(after[p["name"]]["value"] - p["default"]) > 1e-5]
    report("dice_recalled_on_is_not_a_press", after["Dice"]["value"] == 0.0 and not moved, moved=moved or 0)


CHECKS = {
    "init": check_init,
    "modes": check_modes,
    "match": check_match,
    "clicks": check_clicks,
    "file": check_file,
    "recall": check_recall,
    "programs": check_programs,
    "distinct": check_distinct,
    "cpu": check_cpu,
    "dice": check_dice,
}


def main():
    global OUT_DIR, KEEP_RENDERS, INPUT_X, INPUT
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--keep", default="")
    a = ap.parse_args()
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="patina_check_")
    KEEP_RENDERS = bool(a.keep)
    os.makedirs(OUT_DIR, exist_ok=True)
    build()
    INPUT_X = make_input()
    INPUT = write_input("input", INPUT_X)
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Work files in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
