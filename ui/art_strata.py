"""Strata's visualisation panel: the current table as strata, its frames stacked in depth from
position 0 at the front to 100 % at the back, and beside the stack one rail per oscillator with
a bead at the position that oscillator is playing.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

The frames are the plugin's own: the first time the scene is drawn, plugins/Strata/tests/
tables_probe.cpp is compiled and dumps the 16 tables' fullest level, so the picture can never
drift from the sound.

Film strips (an Image follows one parameter each):

  strata_stack.png     bound to Table n   the 64 frames of one table as 32 lit layers, front to
                                          back, with its number and name; 16 frames. OSC 2 and
                                          OSC 3 bind it to their own table (scenes strata2 and
                                          strata3), every other page to Table 1
  strata_pos_1..3.png  bound to Viz Pos n one oscillator's bead on its rail, 32 steps
  strata_env.png       bound to Viz Env   the newest voice's amp envelope
  viz_level.png        bound to Viz Level the output meter

A stack per table and position would be 16 x 64 pictures, far past the 40 MiB skin budget, so
the stack is per table and the position is the beads' job (2.4 MiB for all three). The two
extra scenes cost a background each (3.1 MiB).
"""
from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
from pathlib import Path

import numpy as np

import peacock_art
from peacock_art import CAPTION, VALUE, Scene, Viz
from peacock_raster import WHITE, Canvas, blur, cov, rgb

ROOT = Path(__file__).resolve().parent.parent
STRATA = ROOT / "plugins" / "Strata"
SDK_FRAMEWORK = ROOT / "vendor" / "mpc-plugin-builder-sdk" / "framework"

TABLES = ("Basic", "Pulse", "Reso", "Vowel", "Choir", "Additive", "Organ", "HardSync", "Fold", "PhaseDst", "FM", "Bell",
          "Glass", "Comb", "Digital", "Grit")
FRAMES = 64

HERO = (300, 300)
LAYERS = 32                    # every second frame
LAYER_DY = 6.6                 # rise per layer
LAYER_DX = 1.6                 # drift right per layer: the stack leans back
LAYER_W = 228
AMP = 34.0                     # a full-scale frame's half height
FRONT_Y = 264.0                # the front layer's baseline in the hero
LEFT = 10.0
POS_STEPS = 32
RAIL = (20, 268)               # one rail's strip: 20 px wide, the stack's depth plus the bead
METER = (172, 24)
OSC_HUE = (0.12, 0.5, 0.88)    # each oscillator's place on the ramp

_frames_cache: dict | None = None


def probe_compiler() -> list[str]:
    """The C++ compiler for the table probe: $CXX, else clang++ on PATH, else on Windows the one
    Visual Studio's "C++ Clang tools" install, else the MPC SDK's Zig."""
    if os.environ.get("CXX"):
        return [os.environ["CXX"]]
    if shutil.which("clang++"):
        return ["clang++"]
    if os.name == "nt":
        vswhere = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / \
            "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
        if vswhere.exists():
            vs = subprocess.run([str(vswhere), "-latest", "-products", "*", "-property", "installationPath"],
                                capture_output=True, text=True).stdout.strip().splitlines()
            for v in vs:
                clang = Path(v) / "VC" / "Tools" / "Llvm" / "x64" / "bin" / "clang++.exe"
                if clang.exists():
                    return [str(clang)]
    zig = ROOT / "vendor" / "mpc-plugin-builder-sdk" / ".sdk-tools" / "zigenv" / \
        ("Scripts/python.exe" if os.name == "nt" else "bin/python")
    if zig.exists():
        return [str(zig), "-m", "ziglang", "c++"]
    raise SystemExit("art_strata: no C++ compiler for the table probe: set CXX or put clang++ on PATH")


def table_frames():
    """{table index: (64, 256) array} of every frame at its fullest level, resampled to 256
    points a cycle, from the plugin's own table builder."""
    global _frames_cache
    if _frames_cache is not None:
        return _frames_cache
    with tempfile.TemporaryDirectory() as tmp:
        exe = os.path.join(tmp, "tables_probe.exe" if os.name == "nt" else "tables_probe")
        dump = os.path.join(tmp, "tables.f32")
        subprocess.run(probe_compiler() + ["-std=c++17", "-O2", f"-I{SDK_FRAMEWORK}", "-D_USE_MATH_DEFINES", "-DNOMINMAX", "-D_CRT_SECURE_NO_WARNINGS",
                                           str(STRATA / "tests" / "tables_probe.cpp"), "-o", exe], check=True)
        subprocess.run([exe, "dump", dump], check=True)
        raw = np.fromfile(dump, dtype=np.uint8)
    out, at = {}, 0
    for t in range(len(TABLES)):
        n = int(raw[at:at + 4].view(np.int32)[0])
        at += 4
        frames = raw[at:at + 4 * FRAMES * n].view(np.float32).reshape(FRAMES, n)
        at += 4 * FRAMES * n
        u = np.arange(256) * (n / 256.0)
        i = u.astype(int)
        f = (u - i)[None, :]
        out[t] = frames[:, i] * (1 - f) + frames[:, (i + 1) % n] * f
    if at != len(raw):
        raise SystemExit(f"art_strata: the table dump is {len(raw)} bytes, expected {at}")
    _frames_cache = out
    return out


def layer_base(k):
    """Baseline y and left x of layer k (0 = the front, position 0)."""
    return FRONT_Y - k * LAYER_DY, LEFT + k * LAYER_DX


def stack_frame(art, t):
    """Table t as 32 layers, drawn back to front, each hiding what is behind it."""
    frames = table_frames()[t]
    peak = max(float(np.abs(frames).max()), 1e-6)
    w, h = HERO
    cv = Canvas(w, h)
    x, y = cv.grid()
    lines = np.zeros(x.shape, np.float32)
    for k in reversed(range(LAYERS)):
        wave = frames[min(2 * k + 1, FRAMES - 1)] / peak
        base, x0 = layer_base(k)
        depth = k / (LAYERS - 1)
        u = (x - x0) / LAYER_W
        inside = (u >= 0) & (u <= 1)
        ph = np.clip(u, 0, 1) * 256
        i = np.minimum(ph.astype(int), 255)
        f = ph - i
        val = wave[i] * (1 - f) + wave[(i + 1) % 256] * f
        yc = base - AMP * (1 - 0.25 * depth) * val
        slope = np.gradient(yc, axis=1) / np.gradient(x, axis=1)     # dy/dx in logical pixels
        d = np.abs(y - yc) / np.sqrt(1 + slope * slope)
        edge = cov(x0 - x) * cov(x - (x0 + LAYER_W))
        # Hide the layers behind: everything under this curve down to its lowest reach.
        below = cov(yc - y) * cov(y - (base + AMP + 0.5)) * edge
        cv.over(below, rgb("ff050a1c"), 0.97)
        line = cov(d - (0.75 if k % 4 else 1.05)) * edge * inside
        col = art.ramp(np.float32(0.08 + 0.84 * depth))
        bright = 1.0 - 0.55 * depth
        cv.over(line, col * 0.6 + 0.4 * (1 - depth), bright)
        lines = np.maximum(lines * (1 - line), line * bright)
    cv.add(blur(lines, 3.0), art.key, 0.35)
    art.text(cv, f"{t + 1:02d}", "michroma", 10, 12, 18, rgb(CAPTION), 0.8, tracking=2)
    art.text(cv, TABLES[t].upper(), "michroma", 13, 44, 18, rgb(VALUE), 0.95, tracking=3)
    return cv


def rail_y(p):
    """The bead's y in a rail strip for position p (0..1): level with that layer's baseline."""
    k = p * (LAYERS - 1)
    return 10 + (FRONT_Y - k * LAYER_DY) - (FRONT_Y - (LAYERS - 1) * LAYER_DY)


def pos_frame(art, osc, s):
    """Oscillator osc's bead at step s of 32, a short leader towards the stack."""
    w, h = RAIL
    cv = Canvas(w, h)
    x, y = cv.grid()
    by = rail_y(s / (POS_STEPS - 1))
    col = art.ramp(np.float32(OSC_HUE[osc]))
    bead = cov(np.hypot(x - w / 2, y - by) - 4.5)
    leader = cov(np.abs(y - by) - 0.7) * (x < w / 2)
    cv.glow(bead, col, 4, 1.0)
    cv.over(leader, col, 0.8)
    cv.over(bead, col * 0.45 + 0.55)
    return cv


def env_frame(art, t):
    """The amp envelope as a bar that fills and brightens."""
    return art.level(t, *METER)


def warp_curve(which, u):
    """CURVES["sw"]: Warp Mode, one cycle of a sine at Warp 60 %."""
    w = 0.6
    if which == "Bend":
        c0 = 0.5 * (1 - 0.9 * w)
        ph = np.where(u < c0, 0.5 * u / c0, 0.5 + 0.5 * (u - c0) / (1 - c0))
    elif which == "Sync":
        ph = (u * (1 + 2.5 * w)) % 1.0
    elif which == "Mirror":
        c0 = 1 - 0.5 * w
        ph = np.where(u < 0.5, u * 2 * c0, (1 - u) * 2 * c0)
    else:
        ph = np.floor(u * 6) / 6
    return 0.5 + 0.45 * np.sin(2 * np.pi * ph)


def _bump(u, t0, a=0.05, d=0.45):
    s = np.clip((u - t0) / a, 0, 1)
    return np.where(u < t0, 0.0, np.where(u < t0 + a, s, np.exp(-(u - t0 - a) / d)))


def voice_curve(which, u):
    """CURVES["sv"]: the voice Mode. Poly: notes overlap and add. Mono: each note restarts the
    envelope. Legato: one envelope carries on. Poly2: notes overlap, and the first key pressed
    again restarts its own voice instead of adding one."""
    if which == "Poly":
        c = 0.42 * (_bump(u, 0.05) + _bump(u, 0.36) + _bump(u, 0.64))
    elif which == "Poly2":
        c = 0.42 * (np.where(u < 0.64, _bump(u, 0.05), _bump(u, 0.64)) + _bump(u, 0.36))
    elif which == "Mono":
        c = 0.9 * np.where(u < 0.36, _bump(u, 0.05), np.where(u < 0.64, _bump(u, 0.36), _bump(u, 0.64)))
    else:
        c = 0.9 * _bump(u, 0.05, d=1.8) + 0.07 * (_bump(u, 0.36, 0.08, 0.1) + _bump(u, 0.64, 0.08, 0.1))
    return np.clip(c, 0, 1)


def sub_curve(which, u):
    """CURVES["sb"]: Sub Wave, one cycle."""
    if which == "Sine":
        return 0.5 + 0.42 * np.sin(2 * np.pi * u)
    return 0.5 + 0.42 * np.tanh(12 * np.sin(2 * np.pi * u)) / np.tanh(12)


def scene(art, panel, table=1):
    px, py, pw, ph = panel
    group_w = HERO[0] + 8 + 3 * RAIL[0]
    hx = px + (pw - group_w) // 2
    hero = (hx, py + 112, *HERO)
    top = hero[1] + int(round(FRONT_Y - (LAYERS - 1) * LAYER_DY)) - 10
    rails = [(hx + HERO[0] + 8 + i * RAIL[0], top, *RAIL) for i in range(3)]
    meters_y = hero[1] + HERO[1] + 56
    env = (hx, meters_y, *METER)
    level = (hx + group_w - METER[0], meters_y, *METER)
    viz = [Viz("strata_stack.png", f"Table {table}", len(TABLES), hero, lambda k: stack_frame(art, k))]
    viz += [Viz(f"strata_pos_{i + 1}.png", f"Viz Pos {i + 1}", POS_STEPS, rails[i],
                lambda k, i=i: pos_frame(art, i, k)) for i in range(3)]
    viz += [Viz("strata_env.png", "Viz Env", 32, env, lambda k: env_frame(art, k / 31)),
            Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31, *METER))]

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, (hero[0], hero[1], group_w, HERO[1]), r=22, pad=8)
        x, y = cv.grid()
        for i, (rx, ry, rw, rh) in enumerate(rails):
            col = art.ramp(np.float32(OSC_HUE[i]))
            cx = rx + rw / 2
            y0, y1 = ry + rail_y(1.0), ry + rail_y(0.0)
            cv.over(cov(np.abs(x - cx) - 0.6) * (y >= y0) * (y <= y1), WHITE, 0.16)
            for q in (0.0, 0.25, 0.5, 0.75, 1.0):
                ty = ry + rail_y(q)
                cv.over(cov(np.abs(y - ty) - 0.5) * (np.abs(x - cx) < 3.5), WHITE, 0.22)
            art.text(cv, str(i + 1), "michroma", 10, cx, y0 - 12, col * 0.5 + 0.5, 0.9, anchor="ms")
        art.caption(cv, "POS", rails[0][0] + 1, hero[1] + HERO[1] - 4, size=8, tracking=3, a=0.6)
        art.caption(cv, "AMP ENV", env[0], env[1] - 14)
        art.caption(cv, "OUTPUT", level[0], level[1] - 14)
        art.pill(cv, env)
        art.pill(cv, level)
        art.spec_line(cv, hx, py + ph - 30)

    return Scene(tuple(viz), deco, (hero[0] + HERO[0] / 2, hero[1] + HERO[1] / 2))


peacock_art.SCENES["strata"] = scene
peacock_art.SCENES["strata2"] = lambda art, panel: scene(art, panel, 2)
peacock_art.SCENES["strata3"] = lambda art, panel: scene(art, panel, 3)
peacock_art.CURVES["sw"] = warp_curve
peacock_art.CURVES["sv"] = voice_curve
peacock_art.CURVES["sb"] = sub_curve
peacock_art.PREVIEW_VIZ.update({"Viz Pos 1": 0.3, "Viz Pos 2": 0.4, "Viz Pos 3": 0.75, "Viz Env": 0.85})
