#!/usr/bin/env python3
"""Build, test and measure every Peacock plugin; assemble the install folders.

    python3 tools/verify_all.py [Plume Iris ...] [--no-build] [--seconds 8]

For each plugin:
  1. SDK build (native, arm32, arm64, skins, validator) unless --no-build.
  2. host_sim `test` at block sizes 32, 128 and 512 (any FAIL fails the plugin), and every
     parameter id unique (the state chunk restores by id, so a shared id loses a value).
  3. The render harness on every built-in program (instrument: a held chord; effect:
     drums), checking for non-finite output, peaks at or above 0 dBFS, DC, and silence,
     and recording CPU load on this computer (a program over budget is rendered twice more and
     keeps its lowest figure).
  4. The set's loudness: every program again on the one signal the whole set is measured with
     (an instrument plays tools/render/phrase.txt, a drum instrument tools/render/kit.txt, an
     effect takes the drum loop), through the render harness's BS.1770-4 meter, which is checked
     against a reference sine once a run. Reports Init's loudness and the bank's median against
     the set's target; out of the window it WARNs and never fails, because a released plugin's
     level is reported and not changed, and a plugin that does not build or render is skipped.
     About 40 ms a program: 4.6 s for the largest bank, a minute for the whole set.
     A drum instrument has no set target yet (Flint is the only one, and the melodic
     instruments' target does not fit a kit phrase): its figures are reported, never flagged.
  5. Dry transparency, for every effect (plugin.json kind): at Mix 0, or the control that takes
     the wet out where there is no Mix, a 220 Hz sine at -0.2 dBFS must come out as it went in
     -- its peak within 0.01 dB, every sample within 1e-6 once the plugin's latency is found.
     An effect never colours the owner's dry signal. A FAIL, except for the released plugins,
     whose sound waits for the owner: a WARN.
  6. Copies the finished plugin folder to dist/ and a fallback copy with the SDK's
     generated UI-kit skin (from ui.json) to dist-safe/.

Writes renders/verify/report.md and exits non-zero when anything failed.
Standard library only.
"""

import array
import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
HOST_SIM = os.path.join(SDK, ".sdk-tools", "host_sim")
RENDER = os.path.join(ROOT, "tools", "render", "render")
OUT = os.path.join(ROOT, "renders", "verify")
PLUGINS = ["Plume", "Iris", "Halo", "Ferro", "Cryo", "Pulse", "Dust", "Helix", "Veil", "Orbit", "Strata",
           "Mirage", "Loom", "Flint", "Ember", "Patina", "Shard", "Prism", "Flare", "Tide",
           "Glass", "Swarm", "Relic", "Comet", "Aura", "Felt", "Moire", "Ripple"]

# Budget on this computer for the A17 targets in docs/DESIGN.md (about 25x slower).
CPU_TYPICAL_PCT = 0.30
CPU_WORST_PCT = 0.60

# Where the set sits, as the coherence audit measured it: (Init, bank median), in LUFS for an
# instrument on the shared phrase and in LU added to the input for an effect on the drum loop
# (an effect is levelled by what it does to the material, not by an absolute figure). The
# measurement is fixed at the audit's render -- 10 seconds, the input or the phrase for 8 -- so
# the numbers stay comparable from run to run whatever --seconds the rest of the run uses.
# A drum instrument plays the kit phrase, which no melodic instrument's figure is comparable
# with, and Flint is the set's only one, so drums have no target: give them one, the median of
# their Inits and banks, once a second drum plugin exists.
SET_TARGET_LUFS = {"instrument": (-18.1, -20.9), "effect": (-1.3, -1.5), "drums": None}
LOUDNESS_WARN_LU = 3.0
LOUDNESS_SECONDS, LOUDNESS_IN_LEN = 10.0, 8.0
PEAK_CEILING_DBFS = -1.0
PHRASE = os.path.join(ROOT, "tools", "render", "phrase.txt")
KIT_PHRASE = os.path.join(ROOT, "tools", "render", "kit.txt")   # a drum instrument plays its own

# Dry transparency (step 5). The sine is as hot as a normal full-scale drum hit on the MPC, so a
# ceiling or a clipper over the dry path shows as a lower peak, and a gain or a filter as a
# difference. The released plugins are the eleven of 1.0.0.
SR = 44100
DRY_DBFS, DRY_HZ, DRY_SECONDS = -0.2, 220.0, 4.0
DRY_PEAK_DB, DRY_MAX_DIFF = 0.01, 1.0e-6
DRY_MAX_LAG = 8192                           # latency searched for, in samples
DRY_SETTLE = 0.25                            # seconds at the start that are not compared
DRY_ONSET = 0.5                              # the sine starts here, after silence
DRY_CONTROL = {"Patina": ("Amount", "0")}    # an effect with no Mix: the control that takes its wet out
RELEASED = ("Plume", "Iris", "Halo", "Ferro", "Cryo", "Pulse", "Dust", "Helix", "Veil", "Orbit", "Strata")


def run(argv, cwd=None):
    p = subprocess.run(argv, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return p.returncode, p.stdout


def manifest(name):
    with open(os.path.join(ROOT, "plugins", name, "plugin.json")) as f:
        return json.load(f)


def folder_name(m):
    bad = '"#@,;:<>*^|?\\/'
    clean = lambda s: "".join(c for c in s if c not in bad)
    return "%s - VST - %s" % (clean(m["manufacturer"]), clean(m["name"]))


def native_lib(name, m):
    slug = re.sub(r"[^a-z0-9]", "-", m["name"].lower())
    ext = ".dylib" if sys.platform == "darwin" else ".so"
    return os.path.join(ROOT, "plugins", name, "build", "native", slug + ext)


def median(xs):
    s = sorted(xs)
    n = len(s)
    return s[n // 2] if n % 2 else 0.5 * (s[n // 2 - 1] + s[n // 2])


def meter_reference():
    """The meter, before it is believed: a full-scale 997 Hz sine must read 0.00 LUFS stereo and
    -3.01 mono, and the drum loop every effect is measured against is read once for the run."""
    ref = {"ok": False, "drums_lufs": 0.0, "note": ""}
    code, out = run([RENDER, "--lufs-selftest"])
    if code != 0:
        ref["note"] = "meter self-test failed: " + out.strip()[-200:]
        return ref
    code, out = run([RENDER, "--in-lufs", "drums", "--seconds", str(LOUDNESS_SECONDS),
                     "--in-len", str(LOUDNESS_IN_LEN)])
    try:
        ref["drums_lufs"] = json.loads(out.strip().splitlines()[-1])["lufs"]
    except (ValueError, KeyError, IndexError):
        ref["note"] = "could not measure the drum loop: " + out.strip()[-200:]
        return ref
    ref["ok"] = True
    ref["note"] = "997 Hz reference 0.00/-3.01 LUFS, drum loop %.2f LUFS" % ref["drums_lufs"]
    return ref


def loudness(lib, instrument, programs, meter, kit=False):
    """Every program on the signal the whole set is measured with, through the harness's
    BS.1770-4 meter: an instrument plays the shared phrase, a drum instrument the kit phrase
    (a melodic line on a kit plays whichever pads its notes happen to land on, which measures
    the phrase and not the plugin), an effect takes the drum loop.

    Returns (figures, notes), figures None when the plugin cannot be measured -- a skip, not a
    failure, since a half-built plugin folder is a normal state while one is being written.
    An instrument's figures are LUFS; an effect's are LU added to the input, because an effect
    is levelled by what it does to the material. About 60 ms a program on this computer.
    """
    if not meter["ok"]:
        return None, ["loudness: skipped, " + meter["note"]]
    ref = 0.0 if instrument else meter["drums_lufs"]
    got, peaks = {}, {}
    for i, prog in enumerate(programs):
        argv = [RENDER, lib, "--program", str(i), "--seconds", str(LOUDNESS_SECONDS), "--block", "128"]
        argv += (["--phrase", KIT_PHRASE if kit else PHRASE] if instrument
                 else ["--in", "drums", "--in-len", str(LOUDNESS_IN_LEN)])
        code, out = run(argv)
        try:
            st = json.loads(out.strip().splitlines()[-1])
            if st["nonfinite"] == 0:
                got[i], peaks[i] = st["lufs"] - ref, st["peak_db"]
        except (ValueError, KeyError, IndexError):
            continue
    if 0 not in got or len(got) * 2 < len(programs):
        return None, ["loudness: skipped, %d of %d programs did not render" %
                      (len(programs) - len(got), len(programs))]

    kind = ("drums" if kit else "instrument") if instrument else "effect"
    want = SET_TARGET_LUFS[kind]
    vals = list(got.values())
    fig = {"kind": kind, "signal": ("the kit phrase" if kit else "the shared phrase") if instrument
           else "the drum loop", "init": got[0], "bank": median(vals), "quietest": min(vals),
           "loudest": max(vals), "programs": len(got), "want": want,
           "unit": "LUFS" if instrument else "LU vs input"}
    notes = []
    if want and abs(fig["bank"] - want[1]) > LOUDNESS_WARN_LU:
        notes.append("WARN loudness: bank median %+.1f %s, %+.1f from the set's %+.1f" %
                     (fig["bank"], fig["unit"], fig["bank"] - want[1], want[1]))
    if want and abs(fig["init"] - want[0]) > LOUDNESS_WARN_LU:
        notes.append("WARN loudness: Init %+.1f %s, %+.1f from the set's %+.1f" %
                     (fig["init"], fig["unit"], fig["init"] - want[0], want[0]))
    over = [i for i, p in peaks.items() if p > PEAK_CEILING_DBFS]
    if over:
        worst = max(over, key=lambda i: peaks[i])
        fig["over_ceiling"] = len(over)
        notes.append("WARN peaks: %d of %d programs over %.0f dBFS, worst %s at %+.2f" %
                     (len(over), len(got), PEAK_CEILING_DBFS, programs[worst], peaks[worst]))
    return fig, notes


def write_wav(path, left, right):
    """A 32-bit float stereo WAV, the format the render harness reads and writes."""
    data = array.array("f", [v for pair in zip(left, right) for v in pair])
    if sys.byteorder != "little":
        data.byteswap()
    raw = data.tobytes()
    with open(path, "wb") as f:
        f.write(struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + len(raw), b"WAVE", b"fmt ", 16, 3, 2,
                            SR, SR * 8, 8, 32, b"data", len(raw)) + raw)


def read_wav(path):
    """(left, right) of a 32-bit float stereo WAV."""
    with open(path, "rb") as f:
        d = f.read()
    p = 12
    while p + 8 <= len(d):
        cid, size = d[p:p + 4], struct.unpack("<I", d[p + 4:p + 8])[0]
        if cid == b"data":
            data = array.array("f")
            data.frombytes(d[p + 8:p + 8 + size - size % 8])
            if sys.byteorder != "little":
                data.byteswap()
            return data[0::2], data[1::2]
        p += 8 + size + (size & 1)
    raise ValueError("no data chunk in " + path)


def dry_signal():
    """The dry-transparency input, written once a run: (path, samples as the WAV holds them)."""
    amp, on = 10.0 ** (DRY_DBFS / 20.0), int(DRY_ONSET * SR)
    x = array.array("f", [0.0 if i < on else amp * math.sin(2.0 * math.pi * DRY_HZ * (i - on) / SR)
                          for i in range(int(DRY_SECONDS * SR))])
    path = os.path.join(OUT, "dry-in.wav")
    write_wav(path + ".%d" % os.getpid(), x, x)
    os.replace(path + ".%d" % os.getpid(), path)   # another run may be reading it
    return path, x


def dry_transparency(name, lib, params, signal):
    """An effect at Mix 0 (DRY_CONTROL where it has no Mix) and Output 0 dB on the -0.2 dBFS sine:
    its peak within DRY_PEAK_DB of the input's and every sample within DRY_MAX_DIFF of the input,
    late by the plugin's latency. Returns (figures, notes); a finding is a FAIL, a WARN for a
    released plugin."""
    names = {p["name"] for p in params["params"]}
    control = DRY_CONTROL.get(name, ("Mix", "0"))
    if control[0] not in names:
        return None, ["dry: no %s control, not checked" % control[0]]
    path, x = signal
    wav = os.path.join(OUT, name + "-dry.wav")
    if os.path.exists(wav):
        os.remove(wav)                       # a failed render must not leave the last run's to read
    argv = [RENDER, lib, "--in", path, "--seconds", str(DRY_SECONDS), "--set", "%s=%s" % control, "--out", wav]
    if "Output" in names:
        argv += ["--set", "Output=0"]
    _, out = run(argv)
    try:
        left, right = read_wav(wav)
    except (OSError, ValueError):
        return None, ["dry: skipped, the render failed: " + out.strip()[-200:]]
    # The latency: the lag where the output round the sine's onset is most nearly a copy of the
    # input, its gain fitted (and at least 0.1), so a dry that is only quieter is still found at
    # its true lag; the silence before the onset rules out the sine's own repeats. Of equal
    # matches, the shortest.
    on = int(DRY_ONSET * SR)
    xs = [x[on + i] for i in range(-128, 128, 2)]
    xx = sum(v * v for v in xs)

    def mismatch(k):
        ys = [left[on + k + i] for i in range(-128, 128, 2)]
        g = sum(a * b for a, b in zip(ys, xs)) / xx
        return max(abs(a - g * b) for a, b in zip(ys, xs)) / g if g > 0.1 else float("inf")

    errs = [mismatch(k) for k in range(DRY_MAX_LAG + 1)]
    lag = next(k for k, e in enumerate(errs) if e <= min(errs) + 1e-6)
    # Compared from DRY_SETTLE on: a plugin may start silent while it fills its buffers.
    diff = max(max(abs(left[i + lag] - x[i]), abs(right[i + lag] - x[i]))
               for i in range(int(DRY_SETTLE * SR), len(x) - lag))
    peak_in = max(abs(v) for v in x)
    peak_out = max(max(abs(v) for v in left), max(abs(v) for v in right), 1e-12)
    fig = {"control": "%s %s" % control, "in_db": 20.0 * math.log10(peak_in),
           "out_db": 20.0 * math.log10(peak_out), "max_diff": diff, "latency": lag}
    if abs(fig["out_db"] - fig["in_db"]) <= DRY_PEAK_DB and diff <= DRY_MAX_DIFF:
        return fig, []
    return fig, ["%s dry: at %s a %.2f dBFS sine comes out at %.2f dBFS, samples up to %.1e off "
                 "(latency %d): the effect colours the dry signal" % (
                     "WARN" if name in RELEASED else "FAIL", fig["control"], fig["in_db"],
                     fig["out_db"], diff, lag)]


def verify(name, args, report):
    res = {"plugin": name, "ok": True, "notes": []}
    m = manifest(name)
    project = os.path.join(ROOT, "plugins", name)
    build_dir = os.path.join(project, "build")
    out_folder = os.path.join(build_dir, folder_name(m))

    def fail(msg):
        res["ok"] = False
        res["notes"].append("FAIL " + msg)

    if not args["no_build"]:
        code, out = run([sys.executable, os.path.join(SDK, "tools", "build.py"), project])
        summary = re.findall(r"^(\d+) errors?, (\d+) warnings?", out, re.M)
        res["validator"] = "%s errors, %s warnings" % summary[-1] if summary else "no summary"
        if code != 0 or not summary or summary[-1][0] != "0":
            fail("build/validate (exit %d): see renders/verify/%s-build.log" % (code, name))
        with open(os.path.join(OUT, name + "-build.log"), "w") as f:
            f.write(out)
        warns = [l.strip() for l in out.splitlines() if l.startswith("WARN")]
        res["notes"] += ["build " + w for w in warns]

    lib = native_lib(name, m)
    if not os.path.isfile(lib):
        fail("no native library at " + lib)
        return res

    res["host_sim"] = {}
    for block in (32, 128, 512):
        code, out = run([HOST_SIM, lib, "test", "--block", str(block), "--seconds", "3"])
        fails = [l.strip() for l in out.splitlines() if l.lstrip().startswith("FAIL")]
        warns = [l.strip() for l in out.splitlines() if l.lstrip().startswith("WARN")]
        res["host_sim"][block] = "%d FAIL, %d WARN" % (len(fails), len(warns))
        for l in fails:
            fail("host_sim block %d: %s" % (block, l))
        for l in warns:
            res["notes"].append("host_sim block %d: %s" % (block, l))
        with open(os.path.join(OUT, "%s-host_sim-%d.log" % (name, block)), "w") as f:
            f.write(out)

    code, out = run([RENDER, lib, "--ids"])
    try:
        ids = json.loads(out.strip().splitlines()[-1])["ids"]
        twice = sorted({i for i in ids if ids.count(i) > 1})
        if twice:
            fail("parameter ids used twice: %s" % ", ".join(twice))
    except (ValueError, KeyError, IndexError):
        fail("render --ids: %s" % out.strip()[-300:])

    params_path = os.path.join(build_dir, "params.json")
    if not os.path.isfile(params_path):          # a folder part-way through being written
        fail("no params.json at " + params_path)
        return res
    with open(params_path) as f:
        params = json.load(f)
    programs = params.get("programs") or ["Default"]
    instrument = params.get("isInstrument", False)
    res["programs"] = []
    cpu = []

    def render_program(i, prog):
        wav = os.path.join(OUT, "%s-%02d-%s.wav" % (name, i, re.sub(r"[^A-Za-z0-9]+", "-", prog).strip("-")))
        argv = [RENDER, lib, "--program", str(i), "--seconds", str(args["seconds"]), "--out", wav]
        if instrument:
            argv += ["--notes", "48,55,60,64", "--note-len", str(max(1.0, args["seconds"] - 3))]
        else:
            argv += ["--in", "drums", "--in-len", str(max(1.0, args["seconds"] - 3))]
        code, out = run(argv)
        line = out.strip().splitlines()[-1] if out.strip() else "{}"
        try:
            return json.loads(line)
        except ValueError:
            fail("render program %d (%s): %s" % (i, prog, out.strip()[-300:]))
            return None

    for i, prog in enumerate(programs):
        st = render_program(i, prog)
        if st is None:
            continue
        # One render's CPU figure is noisy on a busy computer (a program has read twice its cost).
        # Over budget, it gets two more renders and keeps the lowest, as the plugins' own suites do.
        budget = CPU_TYPICAL_PCT if i == 0 else CPU_WORST_PCT
        for _ in range(2):
            if st["cpu_pct"] <= budget:
                break
            again = render_program(i, prog)
            if again is not None and again["cpu_pct"] < st["cpu_pct"]:
                st = again
        st["program"] = prog
        res["programs"].append(st)
        cpu.append(st["cpu_pct"])
        if st["nonfinite"]:
            fail("program %d (%s): %d non-finite samples" % (i, prog, st["nonfinite"]))
        if st["peak_db"] >= 0.0:
            fail("program %d (%s): peak %.2f dBFS" % (i, prog, st["peak_db"]))
        if abs(st["dc"]) > 0.01:
            fail("program %d (%s): DC offset %.4f" % (i, prog, st["dc"]))
        if st["rms_db"] < -60.0:
            fail("program %d (%s): nearly silent (%.1f dB RMS)" % (i, prog, st["rms_db"]))
    if cpu:
        res["cpu_first"] = cpu[0]
        res["cpu_max"] = max(cpu)
        if cpu[0] > CPU_TYPICAL_PCT:
            fail("default program CPU %.3f%% > %.2f%% budget" % (cpu[0], CPU_TYPICAL_PCT))
        if max(cpu) > CPU_WORST_PCT:
            fail("worst program CPU %.3f%% > %.2f%% budget" % (max(cpu), CPU_WORST_PCT))

    fig, notes = loudness(lib, instrument, programs, args["meter"], m.get("category") == "Drums")
    res["loudness"] = fig
    res["notes"] += notes

    if m.get("kind") == "effect":
        res["dry"], notes = dry_transparency(name, lib, params, args["dry"])
        for note in notes:
            if note.startswith("FAIL "):
                fail(note[len("FAIL "):])
            else:
                res["notes"].append(note)

    if os.path.isdir(out_folder) and res["ok"]:
        for dist, safe in (("dist", False), ("dist-safe", True)):
            dst = os.path.join(ROOT, dist, folder_name(m))
            if os.path.isdir(dst):
                shutil.rmtree(dst)
            shutil.copytree(out_folder, dst)
            if safe:
                skins = os.path.join(dst, "Plugin Skins")
                if os.path.isdir(skins):
                    shutil.rmtree(skins)
                code, out = run([sys.executable, os.path.join(SDK, "tools", "gen_ui.py"),
                                 "--params", os.path.join(build_dir, "params.json"),
                                 "--ui", os.path.join(project, "ui.json"),
                                 "--out", skins, "--kit-cache", build_dir])
                if code != 0:
                    res["notes"].append("dist-safe skin generation failed: " + out.strip()[-200:])
    return res


def target(f):
    """The set's loudness target a figure is held to, as words."""
    return "against the set's %+.1f / %+.1f" % f["want"] if f["want"] else "no set target for drums yet"


def dry_line(d):
    return "at %s a %.2f dBFS sine comes out at %.2f dBFS, samples within %.1e, latency %d" % (
        d["control"], d["in_db"], d["out_db"], d["max_diff"], d["latency"])


def main():
    argv = sys.argv[1:]
    args = {"no_build": "--no-build" in argv, "seconds": 8.0}
    if "--seconds" in argv:
        args["seconds"] = float(argv[argv.index("--seconds") + 1])
    names = [a for a in argv if a in PLUGINS] or [n for n in PLUGINS if os.path.isdir(os.path.join(ROOT, "plugins", n))]
    os.makedirs(OUT, exist_ok=True)
    if not os.path.isfile(RENDER):
        code, out = run(["sh", os.path.join(ROOT, "tools", "render", "build.sh")])
        if code != 0:
            print(out)
            return 2
    args["meter"] = meter_reference()
    print("meter: " + args["meter"]["note"], flush=True)
    args["dry"] = dry_signal()

    results = []
    for n in names:
        print("== %s" % n, flush=True)
        r = verify(n, args, None)
        results.append(r)
        print("   %s  validator: %s  host_sim: %s  cpu default %.3f%% worst %.3f%%" % (
            "OK  " if r["ok"] else "FAIL", r.get("validator", "-"), r.get("host_sim", "-"),
            r.get("cpu_first", float("nan")), r.get("cpu_max", float("nan"))), flush=True)
        f = r.get("loudness")
        print("   loudness: " + ("skipped" if not f else
              "Init %+.1f, bank median %+.1f %s (%s), %d programs" % (
                  f["init"], f["bank"], f["unit"], target(f), f["programs"])), flush=True)
        if r.get("dry"):
            print("   dry: " + dry_line(r["dry"]), flush=True)
        for note in r["notes"]:
            if note.startswith("FAIL") or note.startswith("WARN"):
                print("   " + note)

    lines = ["# Verification report", "",
             "CPU is process time over audio time on this computer. Budget: default program under "
             "%.2f %%, worst under %.2f %% (about 25x that on the MPC Live II)." % (CPU_TYPICAL_PCT, CPU_WORST_PCT),
             "",
             "Loudness is ITU-R BS.1770-4 integrated, measured over a %.0f s render with the signal "
             "the whole set is measured with: an instrument plays tools/render/phrase.txt (a drum "
             "instrument tools/render/kit.txt), an effect takes the drum loop for %.0f s and its "
             "figure is the gain it adds. More than %.0f LU "
             "from the set's target is a WARN, never a failure: a released plugin's level is "
             "reported, not changed. Drums have no target yet." % (
                 LOUDNESS_SECONDS, LOUDNESS_IN_LEN, LOUDNESS_WARN_LU), "",
             "Dry: every effect at Mix 0 (Patina: Amount 0) and Output 0 dB on a %.0f Hz sine at "
             "%.1f dBFS must come out as it went in, its peak within %.2f dB and every sample within "
             "%.0e once its latency is found. A FAIL, a WARN for a released plugin." % (
                 DRY_HZ, DRY_DBFS, DRY_PEAK_DB, DRY_MAX_DIFF), ""]
    for r in results:
        f = r.get("loudness")
        lines += ["## %s: %s" % (r["plugin"], "pass" if r["ok"] else "FAIL"), "",
                  "- Validator: %s" % r.get("validator", "-"),
                  "- host_sim: %s" % r.get("host_sim", "-"),
                  "- Loudness (%s): %s" % (
                      f["signal"] if f else "-",
                      "skipped" if not f else
                      "Init %+.1f, bank median %+.1f %s (%+.1f at the quietest program, %+.1f at the "
                      "loudest), %s" % (
                          f["init"], f["bank"], f["unit"], f["quietest"], f["loudest"], target(f))),
                  "- Dry: %s" % (dry_line(r["dry"]) if r.get("dry") else "-"), "",
                  "| Program | Peak dBFS | RMS dB | Tail RMS dB | DC | CPU % | Worst block % |",
                  "|---|---|---|---|---|---|---|"]
        for p in r.get("programs", []):
            lines.append("| %s | %.1f | %.1f | %.1f | %.4f | %.3f | %.2f |" % (
                p["program"], p["peak_db"], p["rms_db"], p["tail_rms_db"], p["dc"], p["cpu_pct"], p["max_block_pct"]))
        if r["notes"]:
            lines += ["", "Notes:", ""] + ["- " + n for n in r["notes"]]
        lines.append("")
    with open(os.path.join(OUT, "report.md"), "w") as f:
        f.write("\n".join(lines))
    print("report: " + os.path.join(OUT, "report.md"))
    return 0 if all(r["ok"] for r in results) else 1


if __name__ == "__main__":
    sys.exit(main())
