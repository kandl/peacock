#!/usr/bin/env python3
"""Count what each plugin does on the audio thread that it must not: allocate, free, lock, wait,
open or read a file, log, start a thread. macOS only.

    python3 tools/rtcheck/rtcheck.py [Plume Loom ...] [--blocks 32,128,512] [--out DIR] [--jobs 4]
    python3 tools/rtcheck/rtcheck.py --control-only

How it works:
  - interpose.c hooks those calls in libSystem with dyld interposing (DYLD_INTERPOSE) and counts a
    call only when it comes from the thread the host marked as the audio thread, inside a marked
    scope: "process" (processReplacing) or "outside" (setParameter and effProcessEvents between
    blocks, where the MPC delivers screen and knob moves). The plugins link libc++ statically, so
    every such call leaves the plugin through a libSystem import that dyld rebinds.
  - rtcheck.cpp drives a plugin like the MPC: every program while notes sound, Dice in every
    Dice Mode, every parameter swept fast, a MIDI storm, transport start/stop, state reload,
    blocks of 32, 128 and 512 and varying sizes below them, suspend/resume, and for a plugin with
    a file browser (a <NAME>_BROWSE_ROOT in its source) a WAV load, a source change and a
    replacement load in the middle of playback, written through its Browse/Open parameters.
  - Each plugin is compiled here from its src/ with the SDK's native build (zig, the same flags)
    plus -g, so every call site resolves to file:line (atos -i, inlined frames included).
  - The positive control runs first (control/Control.cpp, an SDK plugin that makes each forbidden
    call on purpose at a marked line): every kind must be caught, in the right scope, at the right
    line, and the plugin with nothing planted must count zero. If the control fails, nothing else
    is measured.

Writes DIR/report.md and DIR/results.json (default renders/rtcheck/). Exit 0 when the control
passes and every plugin counts zero; 1 when a plugin counts anything or does not build or run;
2 when the control fails. Standard library only.
"""

import argparse
import ast
import concurrent.futures
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
FRAMEWORK = os.path.join(SDK, "framework")
SHARED = os.path.join(ROOT, "shared", "peacock")
CONTROL_SRC = os.path.join(HERE, "control")
# The SDK's native build flags (tools/build.py COMMON_FLAGS, -O2), plus -g for file:line.
FLAGS = ["-std=c++17", "-fPIC", "-shared", "-fvisibility=hidden", "-fvisibility-inlines-hidden",
         "-ffunction-sections", "-fdata-sections", "-O2", "-g"]
# Work a plugin's own thread renders and hands to the audio thread, played in real time: each step's
# values are written from the screen, then blocks play until the Status shows the work taken.
REALTIME = {"Loom": ["Engine=Smear", "Blur=60", "Start=30,End=70", "Engine=Mosaic", "Engine=Smear,Blur=5"]}
KINDS = ["alloc", "free", "lock", "wait", "notify", "file", "log", "thread"]
SCOPES = ["process", "outside"]

# What each plant in Control.cpp must be caught as: (Plant value, scope, kind, marker).
CONTROL_CASES = [
    ("malloc", "process", "alloc", "malloc"), ("new", "process", "alloc", "new"),
    ("vector", "process", "alloc", "vector"), ("string", "process", "alloc", "string"),
    ("mutex", "process", "lock", "mutex"), ("fopen", "process", "file", "fopen"),
    ("fprintf", "process", "log", "fprintf"), ("strdup", "process", "alloc", "strdup"),
    ("shared", "process", "alloc", "shared"), ("notify", "process", "notify", "notify"),
    ("sleep", "process", "wait", "sleep"), ("dice", "process", "alloc", "dice"),
]


def run(argv, env=None, timeout=None):
    p = subprocess.run(argv, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env, timeout=timeout)
    return p.returncode, p.stdout, p.stderr


def zig():
    py = os.path.join(SDK, ".sdk-tools", "zigenv", "bin", "python")
    if os.path.isfile(py):
        return [py, "-m", "ziglang"]
    if shutil.which("zig"):
        return ["zig"]
    sys.exit("rtcheck: no zig (run the SDK build once: it installs one in vendor/.../.sdk-tools)")


def plugin_names():
    """The plugins tools/verify_all.py lists, read without importing it."""
    tree = ast.parse(open(os.path.join(ROOT, "tools", "verify_all.py")).read())
    for node in tree.body:
        if isinstance(node, ast.Assign) and any(getattr(t, "id", "") == "PLUGINS" for t in node.targets):
            return ast.literal_eval(node.value)
    sys.exit("rtcheck: no PLUGINS list in tools/verify_all.py")


# ---- building ------------------------------------------------------------------------------------

def build_tool(out):
    lib, host = os.path.join(out, "librtcheck.dylib"), os.path.join(out, "rtcheck")
    steps = [
        ["clang", "-O2", "-g", "-Wall", "-Wextra", "-dynamiclib", "-install_name", "@rpath/librtcheck.dylib",
         "-o", lib, os.path.join(HERE, "interpose.c")],
        ["clang++", "-std=c++17", "-O2", "-g", "-Wall", "-Wextra", "-I" + FRAMEWORK, "-I" + HERE,
         os.path.join(HERE, "rtcheck.cpp"), "-L" + out, "-lrtcheck", "-Wl,-rpath," + out, "-o", host],
    ]
    for argv in steps:
        code, o, e = run(argv)
        if code != 0:
            sys.exit("rtcheck: building the tool failed:\n%s%s" % (o, e))
    return host


def build_plugin(src_dir, out_lib):
    """The plugin's src/*.cpp the way the SDK's native build compiles them, with -g. Returns an
    error line, or None."""
    sources = sorted(os.path.join(src_dir, f) for f in os.listdir(src_dir) if f.endswith(".cpp"))
    if not sources:
        return "no .cpp in %s" % src_dir
    argv = zig() + ["c++"] + FLAGS + ["-I" + FRAMEWORK, "-I" + src_dir, "-o", out_lib] + sources
    code, o, e = run(argv, timeout=900)
    if code != 0:
        errors = [l for l in (o + e).splitlines() if "error" in l]
        return (errors[0] if errors else (o + e).strip().splitlines()[-1:] or ["compiler failed"])[0][:300]
    run(["dsymutil", out_lib])   # debug info that outlives zig's cache
    return None


# ---- browse test folder --------------------------------------------------------------------------

def write_wav(path, seconds, channels, hz):
    import math
    rate, frames = 44100, int(44100 * seconds)
    data = bytearray()
    for i in range(frames):
        v = int(0.5 * 32767 * math.sin(2 * math.pi * hz * i / rate) * (1.0 - i / frames))
        data += struct.pack("<h", v) * channels
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt " +
                struct.pack("<IHHIIHH", 16, 1, channels, rate, rate * channels * 2, channels * 2, 16) +
                b"data" + struct.pack("<I", len(data)) + data)


def browse_folder(out):
    """The browse root: one drive folder (the top level lists folders only) holding two WAVs."""
    root = os.path.join(out, "browse")
    drive = os.path.join(root, "Drive")
    os.makedirs(drive, exist_ok=True)
    write_wav(os.path.join(drive, "a_tone.wav"), 2.0, 2, 220.0)
    write_wav(os.path.join(drive, "b_tone.wav"), 3.0, 1, 330.0)
    return root, 2


def browse_env(src_dir):
    for f in os.listdir(src_dir):
        if f.endswith((".h", ".cpp")):
            m = re.search(r'getenv\("([A-Z0-9_]+_BROWSE_ROOT)"\)', open(os.path.join(src_dir, f), errors="replace").read())
            if m:
                return m.group(1)
    return None


# ---- symbols -------------------------------------------------------------------------------------

LINE = re.compile(r"^(.*) \(in [^)]*\) \(([^():]+):(\d+)\)$")


def atos(lib, base, addrs):
    """file:line frames (inlined ones included, innermost first) for each return address."""
    if not addrs:
        return {}
    pcs = ["0x%x" % (int(a, 16) - 1) for a in addrs]   # a return address points past its call
    code, o, _ = run(["atos", "-i", "-o", lib, "-l", base] + pcs)
    groups = [g for g in o.strip("\n").split("\n\n")]
    if code != 0 or len(groups) != len(addrs):   # fall back to one address at a time
        groups = [run(["atos", "-i", "-o", lib, "-l", base, pc])[1].strip("\n") for pc in pcs]
    result = {}
    for a, g in zip(addrs, groups):
        frames = []
        for line in g.splitlines():
            m = LINE.match(line.strip())
            frames.append((m.group(1), m.group(2), int(m.group(3))) if m else (line.strip(), None, 0))
        result[a] = frames
    return result


def file_index(src_dir):
    """basename -> repo-relative path: the plugin's own sources first, then shared/, then the SDK."""
    index = {}
    for d in (src_dir, SHARED, FRAMEWORK, os.path.join(FRAMEWORK, "dsp")):
        if os.path.isdir(d):
            for f in sorted(os.listdir(d)):
                index.setdefault(f, os.path.relpath(os.path.join(d, f), ROOT))
    return index


def short(fn, n=70):
    fn = re.sub(r"\(anonymous namespace\)::", "", fn)
    fn = re.sub(r"\[abi:[^\]]*\]", "", fn)
    return fn if len(fn) <= n else fn[:n - 3] + "..."


def resolve(result, lib, src_dir):
    """Adds to every site: stack (repo frames, innermost first), where (the innermost), owner and
    via (the plugin entry the call came through)."""
    real = os.path.realpath(lib)
    index = file_index(src_dir)
    ours = [f for s in result["sites"] for f in s["frames"] if os.path.realpath(f["image"]) == real]
    lines = atos(lib, ours[0]["base"], sorted({f["addr"] for f in ours})) if ours else {}
    for s in result["sites"]:
        stack, system = [], []
        for f in s["frames"]:
            if os.path.realpath(f["image"]) != real:
                if not stack:
                    system.append(f["sym"])
                continue
            for fn, base_name, line in lines.get(f["addr"], [(f["sym"], None, 0)]):
                if base_name and base_name in index:
                    stack.append({"at": "%s:%d" % (index[base_name], line), "fn": short(fn)})
                elif not stack:
                    system.append(short(fn))
        s["stack"] = stack
        s["system"] = system
        # a function-local static built on its first call: the C++ runtime's init guard locks
        s["guard"] = any("__cxa_guard" in x for x in system)
        own = [x for x in stack if not x["at"].startswith("vendor/")]
        s["where"] = (own[0] if own else stack[0])["at"] if stack else "?"
        s["fn_at"] = (own[0] if own else stack[0])["fn"] if stack else (system[0] if system else "?")
        s["owner"] = ("shared/peacock" if s["where"].startswith("shared/") else
                      "SDK framework" if s["where"].startswith("vendor/") else
                      "/".join(s["where"].split("/")[:2]))
        fns = " ".join(x["fn"] for x in stack)
        s["via"] = ("parameterChanged" if "parameterChanged" in fns else
                    "reset()" if re.search(r"::reset\(\)", fns) else
                    "process()" if s["scope"] == "process" else "setParameter")


# ---- when it happens -----------------------------------------------------------------------------

WHEN = {"realtime": "background hand-over", "prepare": "prepare (parameter-0 nudge)", "warmup": "the first blocks",
        "programs": "program change", "dice": "Dice", "sweep": "knob move", "storm": "MIDI notes", "transport": "transport change",
        "state": "state load", "varying": "short blocks", "suspend": "resume", "browse": "file load"}
# How likely the owner hears it on the MPC: lower is worse.
RANK = {"every block": 0, "storm": 1, "transport": 1, "varying": 1, "sweep": 2, "dice": 2, "programs": 2,
        "browse": 3, "realtime": 3, "state": 3, "warmup": 4, "suspend": 5, "prepare": 5}
KIND_RANK = {"lock": 0, "wait": 0, "file": 0, "log": 0, "thread": 0, "alloc": 1, "free": 1, "notify": 2}


def when(site, scenarios):
    blocks = {r["name"]: r["blocks"] for r in scenarios}
    for name, n in site["per_scenario"].items():
        # steady playing: a site the warmup hits in at least half its blocks
        if name.startswith("warmup@") and blocks.get(name) and n >= 0.5 * blocks[name]:
            return "every block", 0
    hit = sorted({k.split("@")[0] for k in site["per_scenario"]}, key=lambda k: RANK.get(k, 9))
    text = ", ".join(WHEN.get(k, k) for k in hit)
    first = site["first"].split("@")[0]
    if ":" in first:
        text += " (first: %s)" % first.split(":", 1)[1]
    return text, min(RANK.get(k, 9) for k in hit) if hit else 9


# ---- running -------------------------------------------------------------------------------------

def run_host(host, lib, args, env=None, timeout=900):
    t0 = time.time()
    try:
        code, o, e = run([host, lib] + args, env=env, timeout=timeout)
    except subprocess.TimeoutExpired:
        return None, "timed out after %d s" % timeout
    if code != 0:
        return None, ("exit %d: %s" % (code, (e.strip().splitlines() or ["(no output)"])[-1]))[:300]
    try:
        r = json.loads(o)
    except ValueError:
        return None, "unreadable output: " + o[-200:]
    r["wall_s"] = round(time.time() - t0, 1)
    return r, None


def totals(r, scope):
    t = {}
    for row in r["scenarios"]:
        for k, v in row[scope].items():
            t[k] = t.get(k, 0) + v
    return t


def control(host, out, blocks):
    """The positive control. Returns (ok, lines for the report)."""
    lib = os.path.join(out, "control.dylib")
    err = build_plugin(CONTROL_SRC, lib)
    if err:
        return False, ["control does not build: " + err]
    src = open(os.path.join(CONTROL_SRC, "Control.cpp")).read().splitlines()
    marker = {m.group(1): i + 1 for i, l in enumerate(src) for m in [re.search(r"PLANT:(\w+)", l)] if m}
    fixed = ["--blocks", blocks, "--skip", "Twist", "--skip", "Reset Alloc"]
    cases = [("None", "--set Plant=None", None)]
    cases += [(p, "--set Plant=" + p, (scope, kind, marker[mk])) for p, scope, kind, mk in CONTROL_CASES]
    cases += [("param", None, ("outside", "alloc", marker["param"])),
              ("reset", None, ("process", "alloc", marker["reset"]))]
    lines, ok = [], True
    for name, setarg, expect in cases:
        if name == "param":
            args = ["--blocks", blocks, "--set", "Plant=None", "--skip", "Reset Alloc"]
        elif name == "reset":
            args = ["--blocks", blocks, "--set", "Plant=None", "--set", "Reset Alloc=1", "--skip", "Twist"]
        else:
            args = fixed + setarg.split(" ", 1)
        r, err = run_host(host, lib, args)
        if err:
            ok = False
            lines.append("| %s | - | FAIL: %s |" % (name, err))
            continue
        resolve(r, lib, CONTROL_SRC)
        count = sum(sum(totals(r, s).values()) for s in SCOPES)
        if expect is None:
            good = count == 0
            lines.append("| None (negative) | %d calls in %d scenarios, %.0f s of audio | %s |" % (
                count, len(r["scenarios"]), sum(x["seconds"] for x in r["scenarios"]), "PASS" if good else "FAIL"))
        else:
            scope, kind, line = expect
            want = "tools/rtcheck/control/Control.cpp:%d" % line
            hits = [s for s in r["sites"] if s["scope"] == scope and s["kind"] == kind]
            at = [s["where"] for s in hits]
            good = bool(hits) and want in at
            if name == "dice":   # only on a press in the last mode
                good = good and all(s["first"].startswith("dice:Nudge") for s in hits if s["where"] == want)
            if name == "reset":
                good = good and any(s["via"] == "reset()" for s in hits if s["where"] == want)
            lines.append("| %s | %s %s %d, at %s via %s | %s |" % (
                name, scope, kind, sum(s["count"] for s in hits),
                ", ".join(sorted(set(at))) or "-", ", ".join(sorted({s["via"] for s in hits})) or "-",
                "PASS" if good else "FAIL (want %s %s at %s)" % (scope, kind, want)))
        ok = ok and good
    return ok, lines


def check_plugin(name, host, out, blocks, folder, nfiles):
    src = os.path.join(ROOT, "plugins", name, "src")
    entry = {"name": name}
    if not os.path.isdir(src):
        entry["error"] = "no plugins/%s/src" % name
        return entry
    lib = os.path.join(out, name + ".dylib")
    err = build_plugin(src, lib)
    if err:
        entry["error"] = "does not build: " + err
        return entry
    args = ["--blocks", blocks]
    # Content/ is found from the plugin folder, as on the MPC (mpc_resources.h's test override).
    env = dict(os.environ, MPC_PLUGIN_FOLDER=os.path.join(ROOT, "plugins", name))
    var = browse_env(src)
    if var:
        env[var] = folder
        args += ["--browse", str(nfiles)]
    for step in REALTIME.get(name, []):
        args += ["--realtime", step]
    r, err = run_host(host, lib, args, env=env)
    if err:
        entry["error"] = "run failed: " + err
        return entry
    resolve(r, lib, src)
    for s in r["sites"]:
        s["when"], s["rank"] = when(s, r["scenarios"])
    entry.update(r)
    return entry


# ---- report --------------------------------------------------------------------------------------

def fmt_counts(t):
    return ", ".join("%s %d" % (k, t[k]) for k in KINDS if t.get(k)) or "0"


def report(out, results, control_lines, control_ok, blocks):
    md = ["# Real-time safety: calls on the audio thread", "",
          "Generated by `python3 tools/rtcheck/rtcheck.py` on %s, blocks %s. Each plugin compiled from its "
          "current src/ (SDK native flags plus -g)." % (time.strftime("%Y-%m-%d %H:%M"), blocks), "",
          "## Positive control (%s)" % ("PASS" if control_ok else "FAIL"), "",
          "| plant | caught | result |", "|---|---|---|"] + control_lines + [""]
    md += ["## Plugins", "",
           "process(): inside processReplacing (the plugin's process() and the reset() the SDK runs there after a "
           "program or state load). Outside: setParameter and effProcessEvents between blocks, where the MPC delivers "
           "screen and knob moves. Non-finite: NaN or infinite output samples (not a real-time call, measured on the "
           "way). Browse: what the Status showed after each load, per block size.", "",
           "| plugin | audio s | process() | outside process() | non-finite | browse |", "|---|---|---|---|---|---|"]
    for e in results:
        if "error" in e:
            md.append("| %s | | %s | | | |" % (e["name"], e["error"]))
            continue
        nf = "%d (from %s)" % (e["nonfinite"], e["first_nonfinite"]) if e["nonfinite"] else "0"
        md.append("| %s | %.0f | %s | %s | %s | %s |" % (e["name"], sum(r["seconds"] for r in e["scenarios"]),
                                                        fmt_counts(totals(e, "process")), fmt_counts(totals(e, "outside")),
                                                        nf, "; ".join(x for x in (e.get("browse", ""), e.get("realtime", "")) if x)))
    md += ["", "## Findings, most audible first", "",
           "Ranked by when they happen (every block, then while playing, then on a user action, then once) and what "
           "they do (a lock, wait, file or log call before an allocation).", ""]
    # One finding per plugin, line, scope and kind (a guard's acquire and release are one).
    groups = {}
    for e in results:
        for s in e.get("sites", []):
            g = groups.setdefault((e["name"], s["where"], s["scope"], s["kind"]), dict(s, count=0, per_scenario={}, fns=set()))
            g["count"] += s["count"]
            g["fns"].add(s["fn"])
            g["rank"] = min(g["rank"], s["rank"])
            for k, v in s["per_scenario"].items():
                g["per_scenario"][k] = g["per_scenario"].get(k, 0) + v
    found = sorted(groups.items(), key=lambda kv: (kv[1]["rank"], KIND_RANK.get(kv[1]["kind"], 3), kv[0][0], -kv[1]["count"]))
    if not found:
        md.append("None.")
    for (name, _, _, _), s in found:
        md.append("### %s: %s %s (%s) in %s, %d calls" % (name, s["scope"], s["kind"], ", ".join(sorted(s["fns"])), s["via"], s["count"]))
        md.append("")
        md.append("- when: %s" % s["when"])
        md.append("- at: `%s` in `%s` (owner: %s)" % (s["where"], s["fn_at"], s["owner"]))
        if s["guard"]:
            md.append("- why: a function-local static built on its first call; the C++ runtime's init guard "
                      "(`__cxa_guard_acquire`) locks, once per process, and the constructor runs in that block")
        elif s["system"]:
            md.append("- through: %s" % " <- ".join("`%s`" % x for x in s["system"][:4]))
        md.append("- per scenario: %s" % ", ".join("%s %d" % kv for kv in s["per_scenario"].items()))
        md.append("- stack (innermost first):")
        for f in s["stack"][:14]:
            md.append("  - `%s` %s" % (f["at"], f["fn"]))
        md.append("")
    md += ["## What this cannot see", "",
           "- The MPC's own host: threads follow docs/host-contract.md. Which thread nudges parameter 0 on prepare is "
           "undocumented (counted as the audio thread). The browser walks a test folder, not /media.",
           "- The MPC's C++ runtime: there the plugins link libstdc++ statically (arm32/arm64 Linux). A std::string of "
           "16 to 22 characters allocates there and not here (libc++ keeps 22 in place); std::function and exception "
           "paths differ too.",
           "- Calls no hook sees: spin-waits on atomics, raw syscalls, page faults on first touch of memory allocated in "
           "prepare(), and time itself (verify_all's max_block_pct measures block time).",
           "- Paths the drive does not reach: parameters swept one at a time from Init, about 2 to 4 minutes of audio a "
           "plugin, 44.1 kHz only.",
           "- One-time work counts once per process: a function-local static built on first use shows only in the first "
           "instance that reaches it, in whichever scenario that is.", ""]
    with open(os.path.join(out, "report.md"), "w") as f:
        f.write("\n".join(md) + "\n")
    with open(os.path.join(out, "results.json"), "w") as f:
        json.dump({"control_ok": control_ok, "control": control_lines, "plugins": results}, f, indent=1)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("plugins", nargs="*", help="default: every plugin tools/verify_all.py lists")
    ap.add_argument("--blocks", default="32,128,512")
    ap.add_argument("--out", default=os.path.join(ROOT, "renders", "rtcheck"))
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--control-only", action="store_true")
    a = ap.parse_args()
    if sys.platform != "darwin":
        sys.exit("rtcheck: macOS only (dyld interposing)")
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    host = build_tool(out)

    control_ok, control_lines = control(host, out, a.blocks)
    print("positive control: %s" % ("PASS" if control_ok else "FAIL"))
    for l in control_lines:
        print("  " + l)
    if not control_ok or a.control_only:
        report(out, [], control_lines, control_ok, a.blocks)
        return 0 if control_ok else 2

    names = a.plugins or plugin_names()
    folder, nfiles = browse_folder(out)
    with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as pool:
        futures = {n: pool.submit(check_plugin, n, host, out, a.blocks, folder, nfiles) for n in names}
        results = []
        for n in names:
            e = futures[n].result()
            results.append(e)
            if "error" in e:
                print("%-13s %s" % (n, e["error"]))
            else:
                print("%-13s process: %-40s outside: %-24s sites %d  (%.0f s)" % (
                    n, fmt_counts(totals(e, "process")), fmt_counts(totals(e, "outside")), len(e["sites"]), e["wall_s"]))
    report(out, results, control_lines, control_ok, a.blocks)
    print("wrote %s" % os.path.join(out, "report.md"))
    dirty = any("error" in e or e["sites"] or e["nonfinite"] for e in results)
    return 1 if dirty else 0


if __name__ == "__main__":
    sys.exit(main())
