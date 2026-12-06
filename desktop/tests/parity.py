#!/usr/bin/env python3
"""The VST3 build against the MPC build, and the VST3 build in a DAW's conditions.

    .venv/bin/python -I desktop/tests/parity.py               # every plugin in desktop/plugins.txt
    .venv/bin/python -I desktop/tests/parity.py Halo Plume    # some

1. Parity. tools/render plays the native VST2 build (the MPC's code) and build-vst3/bin/Release/render3
   plays the .vst3, both at 44.1 kHz in 128-frame blocks, with the same input or notes, the same
   program and the same transport. The outputs must match sample for sample: the adapter may add
   nothing. Programs 0 and four more spread over the bank. Settings in ALSO repeat this with that
   value typed into both builds.
2. A DAW's conditions. render3 at 48 and 96 kHz with block sizes from 1 to 4096 frames that change
   every call, and one parameter automated with points inside the blocks. The output must be
   finite, must not clip, and must stay within 1.5 dB RMS of the same render in fixed blocks.
3. Typed values. render3 --round-trip reads every parameter's text at 11 values and types it back
   through the host's calls: each must land on the value it was read from.
4. More outputs (Flint's eight). Each pair past 1-2 is an auxiliary bus, off until the host turns it
   on, and the adapter adds a pair whose bus is off into 1-2. So in 1, with only the main bus on,
   1-2 must be the sum of the VST2 build's pairs (in float, in the adapter's order), and with every
   bus on, each pair must match the VST2 build's same pair (tools/render --pair) sample for sample.
   For a setting in ALSO the difference from the default with the buses off is printed: Flint's
   Split folded back sounds like All Main except where a pair's own Drive or safety clip bends it.
5. Latency. At 44.1 kHz the VST3 must report what the plugin states (the MPC's value). An effect with
   latency is also measured at 44.1, 48 and 96 kHz: an impulse through it (in the settings in
   LATENCY_PROBE) must come out exactly as late as the VST3 reports at that rate, and a latency that
   changes when the plugin is activated at a new rate must reach the host (kLatencyChanged).

Exit code 0 when every check passes.
"""
from __future__ import annotations

import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from scipy.io import wavfile

ROOT = Path(__file__).resolve().parents[2]
EXE = ".exe" if os.name == "nt" else ""
RENDER2 = ROOT / "tools" / "render" / f"render{EXE}"
# bin/Release with Makefiles or Xcode, bin with Ninja (the Windows build)
RENDER3 = next((p for p in (ROOT / "build-vst3" / "bin" / "Release" / f"render3{EXE}",
                            ROOT / "build-vst3" / "bin" / f"render3{EXE}") if p.exists()),
               ROOT / "build-vst3" / "bin" / "Release" / f"render3{EXE}")
VST3_DIR = ROOT / "build-vst3" / "VST3" / "Release"
SR = 44100
SECONDS = 6.0
# Settings a plugin is also checked in (1), typed into both builds (tools/render and render3 --set):
# Flint's Split routing takes voices off 1-2 onto the other pairs.
ALSO = {"Flint": ["Routing=Split"]}
# Notes for an instrument whose default chord (48, 55, 60, 64) would leave voices out: Flint's eight
# voices sit on 36..43, so every pair plays.
NOTES = {"Flint": "36,37,38,39,40,41,42,43"}
# Settings in which an effect's impulse response peaks at its latency (5): Comet's wet straight
# ahead, held still, with no room; Tide's dry path, as its wet is a filter whose impulse peaks
# at its group delay; Flare's dry path, as its wet ends in a one-pole voicing whose impulse peaks
# a sample before its delay at 96 kHz. Prism needs none.
LATENCY_PROBE = {"Comet": ["Path=Manual", "Azimuth=0 deg", "Elevation=0 deg", "Room=0%", "Mix=100%"],
                 "Tide": ["Mix=0%"], "Flare": ["Mix=0%"]}


def plugins() -> list[str]:
    out = []
    for line in (ROOT / "desktop" / "plugins.txt").read_text().splitlines():
        if line and line[0].isalpha():
            out.append(line.split()[0])
    return out


def bundle(name: str) -> Path:
    """build-vst3's bundle of plugins/<name>: named by its plugin.json, which may differ from the folder."""
    return VST3_DIR / (json.loads((ROOT / "plugins" / name / "plugin.json").read_text())["name"] + ".vst3")


def native_lib(name: str) -> Path:
    native = ROOT / "plugins" / name / "build" / "native"
    libs = sorted(native.glob("*.dylib")) + sorted(native.glob("*.dll")) + sorted(native.glob("*.so"))
    if not libs:
        sys.exit(f"parity: no native build of {name}: run tools/verify_all.py {name} first")
    return libs[0]


def test_input(path: Path, sr: int) -> None:
    """Drums, a chord and a gap of silence: transients, tones and a tail, all deterministic."""
    rng = np.random.default_rng(7)
    n = int(SECONDS * sr)
    t = np.arange(n) / sr
    x = np.zeros((n, 2), np.float32)
    beat = 0.5
    for k in range(int(4.0 / beat)):
        s = int(k * beat * sr)
        m = min(n - s, int(0.25 * sr))
        env = np.exp(-np.arange(m) / (0.05 * sr))
        kick = np.sin(2 * np.pi * (50 + 80 * env) * np.arange(m) / sr) * env * 0.7
        x[s:s + m, 0] += kick
        x[s:s + m, 1] += kick
        if k % 2:
            hat = rng.standard_normal(m) * np.exp(-np.arange(m) / (0.01 * sr)) * 0.2
            x[s:s + m, 0] += hat
            x[s:s + m, 1] += hat * 0.8
    chord = sum(np.sin(2 * np.pi * f * t) for f in (220.0, 277.18, 329.63)) * 0.08
    fade = np.clip((4.0 - t) * 4, 0, 1)
    x[:, 0] += (chord * fade).astype(np.float32)
    x[:, 1] += (chord * fade * 0.9).astype(np.float32)
    x *= 0.5 / np.max(np.abs(x))   # -6 dBFS peak, the level a mixed track feeds an insert
    wavfile.write(path, sr, x)


def read(path: Path) -> np.ndarray:
    _, d = wavfile.read(path)
    return d.astype(np.float64)


def run(argv: list) -> None:
    p = subprocess.run([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if p.returncode != 0:
        raise RuntimeError(" ".join(map(str, argv[:2])) + ": " + p.stdout.strip()[-400:])


def own_maths(name: str) -> str:
    """The maths functions the native build carries itself rather than taking the system's (macOS).
    The SDK's zig links its compiler-rt whole once one routine of it is needed (complex arithmetic
    calls __muldc3), and its sinf, expf, ... differ from the system's, which the VST3 uses, in the
    last bit: the usual cause of a difference near 1e-7."""
    if sys.platform != "darwin":
        return ""
    out = subprocess.run(["nm", "-m", str(native_lib(name))], capture_output=True, text=True).stdout
    names = {line.split()[-1] for line in out.splitlines() if "was a private external" in line}
    return ", ".join(sorted(s[1:] for s in names if re.fullmatch(r"_(sin|cos|tan|exp|exp2|log|log2|log10|pow)f?", s)))


def stated_latency(name: str) -> int:
    """The latency the plugin states (info.latencySamples): initialDelay of its native build's AEffect."""
    import ctypes
    Host = ctypes.CFUNCTYPE(ctypes.c_ssize_t, ctypes.c_void_p, ctypes.c_int32, ctypes.c_int32, ctypes.c_ssize_t,
                            ctypes.c_void_p, ctypes.c_float)
    Dispatch = ctypes.CFUNCTYPE(ctypes.c_ssize_t, ctypes.c_void_p, ctypes.c_int32, ctypes.c_int32, ctypes.c_ssize_t,
                                ctypes.c_void_p, ctypes.c_float)

    class AEffect(ctypes.Structure):   # mpc_vst2_abi.h, up to initialDelay
        _fields_ = [("magic", ctypes.c_int32), ("dispatcher", Dispatch), ("process", ctypes.c_void_p),
                    ("setParameter", ctypes.c_void_p), ("getParameter", ctypes.c_void_p),
                    ("numPrograms", ctypes.c_int32), ("numParams", ctypes.c_int32), ("numInputs", ctypes.c_int32),
                    ("numOutputs", ctypes.c_int32), ("flags", ctypes.c_int32), ("resvd1", ctypes.c_ssize_t),
                    ("resvd2", ctypes.c_ssize_t), ("initialDelay", ctypes.c_int32)]

    host = Host(lambda effect, opcode, index, value, ptr, opt: 2400 if opcode == 1 else 0)   # audioMasterVersion
    entry = ctypes.CDLL(str(native_lib(name))).VSTPluginMain
    entry.argtypes, entry.restype = [Host], ctypes.POINTER(AEffect)
    e = entry(host)
    delay = e.contents.initialDelay
    e.contents.dispatcher(e, 1, 0, 0, None, 0.0)   # effClose
    return delay


def program_count(name: str) -> int:
    meta = json.loads((ROOT / "plugins" / name / "build" / "params.json").read_text())
    return int(meta.get("numPrograms", 0)) or 1


def rms_db(x: np.ndarray) -> float:
    return 20 * np.log10(np.sqrt(np.mean(x ** 2)) + 1e-12)


def check(name: str, work: Path) -> list[str]:
    fails = []
    vst3 = bundle(name)
    if not vst3.exists():
        return [f"no {vst3.relative_to(ROOT)}: run tools/build_vst3.py"]
    instrument = (ROOT / "plugins" / name / "plugin.json").read_text().find('"kind": "instrument"') >= 0
    src = []
    if not instrument:
        inp = work / "in44.wav"
        if not inp.exists():
            test_input(inp, SR)
        src = ["--in", inp]

    n = program_count(name)
    picks = sorted({0, 1, n // 4, n // 2, n - 1} & set(range(n)))
    pairs = int(json.loads((ROOT / "plugins" / name / "plugin.json").read_text()).get("numOutputs", 2)) // 2
    notes = ["--notes", NOTES[name]] if name in NOTES else []
    levels = []
    folded = {}   # (setting, program) -> the VST3's 1-2 with only the main bus on
    for setting in [None] + ALSO.get(name, []):
        sets = ["--set", setting] if setting else []
        for prog in picks:
            a, b = work / f"{name}-{prog}-vst2.wav", work / f"{name}-{prog}-vst3.wav"
            common = src + notes + ["--seconds", SECONDS, "--block", 128, "--program", prog] + sets
            what = f"program {prog}" + (f" with {setting}" if setting else "")
            vst2 = []
            for k in range(pairs):
                run([RENDER2, native_lib(name)] + common + ["--pair", k, "--out", a])
                vst2.append(wavfile.read(a)[1])
            x = vst2[0]
            for v in vst2[1:]:
                x = x + v   # float32, as the adapter adds a pair whose bus is off into 1-2
            x = x.astype(np.float64)
            run([RENDER3, vst3] + common + ["--out", b])
            y = folded[setting, prog] = read(b)
            if rms_db(x) < -70:
                fails.append(f"{what}: the VST2 render is silent ({rms_db(x):.1f} dB RMS), nothing to compare")
            levels.append(rms_db(x))
            diff = float(np.max(np.abs(x - y))) if x.shape == y.shape else float("inf")
            if diff != 0.0:
                fails.append(f"{what}: VST3 differs from VST2 by up to {diff:.3g}"
                             + (" (1-2 against the sum of the VST2 pairs)" if pairs > 1 else ""))
            for k in range(pairs if pairs > 1 else 0):
                run([RENDER3, vst3] + common + ["--pair", k, "--out", b])
                y = read(b)
                diff = float(np.max(np.abs(vst2[k] - y))) if y.shape == vst2[k].shape else float("inf")
                if diff != 0.0:
                    fails.append(f"{what}: pair {2 * k + 1}-{2 * k + 2} with every bus on differs from VST2 by up to {diff:.3g}")

    if any("differs from VST2" in f for f in fails) and own_maths(name):
        fails.append(f"the native build carries its own {own_maths(name)} (see own_maths in this file)")

    if pairs > 1:
        print(f"      outputs: {pairs} stereo pairs, 1-2 main, the rest auxiliary buses: each pair identical "
              f"with every bus on; with them off, 1-2 is the sum of all pairs")
        for setting in ALSO.get(name, []):
            worst = max(picks, key=lambda p: float(np.max(np.abs(folded[setting, p] - folded[None, p]))))
            d = folded[setting, worst] - folded[None, worst]
            print(f"      buses off, {setting} against the default: up to {float(np.max(np.abs(d))):.3g} "
                  f"({rms_db(d) - rms_db(folded[None, worst]):.1f} dB re signal) at program {worst}")

    stated = stated_latency(name)
    reported = {}
    for sr in (44100, 48000, 96000):
        p = subprocess.run([str(RENDER3), str(vst3), "--sr", str(sr), "--latency"], stdout=subprocess.PIPE, text=True)
        reported[sr] = int(p.stdout.split()[1]) if p.returncode == 0 and p.stdout.startswith("latency:") else -1
        if "the host was not told" in p.stdout:
            fails.append(f"latency at {sr} Hz: {p.stdout.strip()}")
    if reported[44100] != stated:
        fails.append(f"latency at 44100 Hz: the VST3 reports {reported[44100]}, the plugin states {stated}")
    measured = {}
    if not instrument and any(reported.values()):
        for sr in reported:
            imp = work / f"impulse{sr}.wav"
            x = np.zeros((sr // 2, 2), np.float32)
            x[1000] = 0.5
            wavfile.write(imp, sr, x)
            sets = [a for setting in LATENCY_PROBE.get(name, []) for a in ("--set", setting)]
            run([RENDER3, vst3, "--in", imp, "--seconds", 0.5, "--sr", sr, "--out", work / "impulse-out.wav"] + sets)
            y = read(work / "impulse-out.wav")
            measured[sr] = int(np.argmax(np.abs(y[:, 0]) + np.abs(y[:, 1]))) - 1000
            if measured[sr] != reported[sr]:
                fails.append(f"latency at {sr} Hz: the VST3 reports {reported[sr]}, an impulse comes out "
                             f"{measured[sr]} samples late")

    for sr in (48000, 96000):
        if not instrument:
            inp = work / f"in{sr}.wav"
            if not inp.exists():
                test_input(inp, sr)
            src = ["--in", inp]
        fixed, rnd = work / f"{name}-{sr}-fixed.wav", work / f"{name}-{sr}-random.wav"
        common = src + ["--seconds", SECONDS, "--sr", sr, "--program", 0]
        run([RENDER3, vst3] + common + ["--block", 512, "--out", fixed])
        run([RENDER3, vst3] + common + ["--blocks", "random", "--automate", 1, "--out", rnd])
        f, r = read(fixed), read(rnd)
        if not np.all(np.isfinite(r)):
            fails.append(f"{sr} Hz random blocks: non-finite output")
            continue
        peak = float(np.max(np.abs(r)))
        if peak > 1.0:
            fails.append(f"{sr} Hz random blocks: peak {20 * np.log10(peak):+.2f} dBFS")
        # the automated sweep changes the level on purpose; compare the unautomated render too
        run([RENDER3, vst3] + common + ["--blocks", "random", "--out", work / "r2.wav"])
        r2 = read(work / "r2.wav")
        d = abs(rms_db(r2) - rms_db(f))
        if d > 1.5:
            fails.append(f"{sr} Hz random blocks: {d:.2f} dB RMS away from fixed 512-frame blocks")
    latency = "/".join(str(reported[sr]) for sr in reported)
    print(f"      programs {picks}{' and ' + ', '.join(ALSO[name]) if name in ALSO else ''}: identical, "
          f"{min(levels):.1f} to {max(levels):.1f} dB RMS; latency {latency} samples at 44.1/48/96 kHz"
          + (f", an impulse {'/'.join(str(measured[sr]) for sr in measured)} late" if measured else ""))

    p = subprocess.run([str(RENDER3), str(vst3), "--round-trip"], stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True)
    if p.returncode != 0:
        fails += [f"typed values: {line}" for line in p.stdout.strip().splitlines()[-5:]]
    else:
        print(f"      typed values: {p.stdout.strip().splitlines()[-1].removeprefix('round trip: ')}")
    return fails


def main() -> int:
    names = sys.argv[1:] or plugins()
    for tool in (RENDER2, RENDER3):
        if not tool.exists():
            sys.exit(f"parity: missing {tool.relative_to(ROOT)}")
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        for name in names:
            try:
                fails = check(name, work)
            except RuntimeError as e:
                fails = [str(e)]
            print(f"{'PASS' if not fails else 'FAIL'}  {name}")
            for f in fails:
                print(f"      {f}")
            bad += bool(fails)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
