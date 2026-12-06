"""Loom's visualisation panel: a loom. The playing source's waveform stands as the warp, 32
upright columns, and every sounding voice is a weft thread woven across it, over one column and
under the next, its shuttle at the place the voice is playing. Under the loom, the engine's lens:
the Tape loops as rings that slide against each other, the Smear as a still mist, the Mosaic as
tiles, one lit where the guide is and one where the choice fell.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

The film strips:

  wave_bar_*.png       bound to Wave 1..32    the source's waveform as the plugin measured it
                                              (peacock_art.wave_bars, shared with SAMPLE)
  loom_thread_1..2.png bound to Viz Voice n   voice n's weft: frame 0 is an idle voice (nothing
                                              drawn), frames 1..32 the shuttle on column 1..32
                                              (Viz Voice = (1 + 31 x place) / 32). The odd
                                              voices share one strip, the even ones the other
  mark_loop.png,       bound to Start, End,   the region, as Plume's (the desktop editor drags
  mark_end.png         Loop Start, Loop End   them)
  viz_pos.png          bound to Viz Pos       the newest voice's place, on the scrub
  loom_rings.png       bound to Viz Pos       Engine Tape: three loops of different lengths
                                              whose heads drift apart as the place moves
  loom_mist.png        bound to Viz Level     Engine Smear: the mist thickens with the level
  loom_tiles.png       bound to Viz Pos       Engine Mosaic: the guide's tile and the chosen one
  loom_engine.png      bound to Viz Engine    the engine's name and what it does
  viz_level.png        bound to Viz Level     the output meter

A page with three columns (SHAPE) leaves a narrow panel: there the lens, the engine's name and
the meter stand alone, from the same strips, so the narrow page costs only its background.

Memory (the 40 MiB skin budget): the knobs and four backgrounds take 23 MiB, Plume's region
marks and scrub 5.2, so the lens is 176 px with 12 frames and the threads come in two tints.
"""
from __future__ import annotations

import math

import numpy as np

import peacock_art
from peacock_art import CAPTION, VALUE, Scene, Viz
from peacock_raster import WHITE, Canvas, blur, cov, rgb, sd_polyline, sd_rect

WAVE_W, WAVE_H = 640, 112          # 32 columns of peacock_art's WAVE_BAR (20 x 112)
COLUMNS = 32
LANES, LANE_TOP, LANE_STEP = 8, 4, 13
LANE = (640, 12)
LANE_FRAMES = COLUMNS + 1          # idle, then the 32 columns
TINTS = 2                          # odd and even voices: two strips for eight lanes
LENS = 176
LENS_FRAMES = 12
MIST_FRAMES = 6
NAME_STRIP = (360, 60)
METER = (300, 24)
ENGINES = (("TAPE", "LOOPS THAT DRIFT AND WEAR"), ("SMEAR", "THE SOURCE STRETCHED INTO A STILL PAD"),
           ("MOSAIC", "REBUILT FROM ITS OWN FRAGMENTS"))


# ---------------------------------------------------------------- the loom


def tint_col(art, t):
    return art.ramp(np.float32(0.1 + 0.8 * t / (TINTS - 1)))


def thread_frame(art, tint, f):
    """Voice weft for tint `tint` at frame f: blank when idle, else a thread across the lane, lit
    up to the shuttle on column f - 1. It passes under every second warp column (the columns'
    parity alternates with the tint, so neighbouring lanes weave)."""
    w, h = LANE
    cv = Canvas(w, h)
    if f == 0:
        return cv
    x, y = cv.grid()
    col = tint_col(art, tint)
    sx = 10 + (f - 1) * (WAVE_W / COLUMNS)
    cy = h / 2
    k = np.floor(x / (WAVE_W / COLUMNS)).astype(int)
    centre = (k + 0.5) * (WAVE_W / COLUMNS)
    under = ((k + tint) % 2 == 0) & (np.abs(x - centre) < 5.5)
    line = cov(np.abs(y - cy) - 0.8) * np.where(under, 0.0, 1.0)
    woven = np.clip(1 - (sx - x) / 420, 0.18, 1) * (x <= sx) + 0.12 * (x > sx)
    cv.over(line * woven, col * 0.7 + 0.3, 0.85)
    cv.glow(line * (x <= sx) * np.clip(1 - (sx - x) / 160, 0, 1), col, 2.5, 0.6)
    q = np.sqrt(((x - sx) / 9.0) ** 2 + ((y - cy) / 3.6) ** 2)
    spindle = cov((q - 1) * 3.4)
    cv.glow(spindle, col, 3.5, 1.1)
    cv.over(spindle, col * 0.35 + 0.65)
    return cv


def lanes(art, x0, y0):
    return tuple(Viz(f"loom_thread_{n % TINTS + 1}.png", f"Viz Voice {n + 1}", LANE_FRAMES,
                     (x0, y0 + LANE_TOP + n * LANE_STEP, *LANE), lambda f, t=n % TINTS: thread_frame(art, t, f))
                 for n in range(LANES))


# ---------------------------------------------------------------- the engine lens


def lens_mask(x, y):
    return cov(np.hypot(x - LENS / 2, y - LENS / 2) - (LENS / 2 - 6))


def ellipse_d(x, y, cx, cy, rx, ry):
    dx, dy = x - cx, y - cy
    q = np.sqrt((dx / rx) ** 2 + (dy / ry) ** 2) + 1e-6
    g = np.sqrt((dx / rx ** 2) ** 2 + (dy / ry ** 2) ** 2) / q + 1e-6
    return (q - 1) / g


RINGS = ((0.15, 62, 1.00, 0.0), (0.5, 54, 1.23, 1.7), (0.85, 46, 1.52, 3.9))   # hue, radius, loops per pass, phase


def rings_frame(art, p):
    """Tape: three loops one above the other, each a little shorter, sliding sideways against each
    other as the place p moves, a head on each going round at its own rate."""
    cv = Canvas(LENS, LENS)
    x, y = cv.grid()
    m = lens_mask(x, y)
    for i, (hue, r, rate, ph) in enumerate(RINGS):
        col = art.ramp(np.float32(hue))
        cx = LENS / 2 + 16 * math.sin(2 * math.pi * p * rate + ph)
        cy = LENS / 2 - 34 + i * 34
        ry = r * 0.36
        d = ellipse_d(x, y, cx, cy, r, ry)
        band = cov(np.abs(d) - 2.2) * m
        cv.glow(band, col, 3.0, 0.45)
        cv.over(band, col * 0.6 + 0.25, 0.85)
        cv.over(cov(np.abs(d + 1.4) - 0.5) * m, WHITE, 0.35)
        th = 2 * math.pi * (p * rate * 3 + ph / 6)
        bx, by = cx + r * math.cos(th), cy + ry * math.sin(th)
        bead = cov(np.hypot(x - bx, y - by) - 4.2) * m
        cv.glow(bead, col, 4, 1.0)
        cv.over(bead, col * 0.3 + 0.7)
    return cv


_MIST = {}


def mist_field():
    if "f" not in _MIST:
        rng = np.random.default_rng(23)
        x, y = Canvas(LENS, LENS).grid()
        acc = np.zeros(x.shape, np.float32)
        for _ in range(40):
            cx, cy = rng.uniform(20, LENS - 20, 2)
            s = rng.uniform(14, 34)
            acc += rng.uniform(0.3, 1.0) * np.exp(-((x - cx) ** 2 + ((y - cy) * 1.8) ** 2) / (2 * s * s))
        acc /= acc.max()
        streak = np.zeros(x.shape, np.float32)
        for _ in range(22):
            ly = rng.uniform(24, LENS - 24)
            streak += rng.uniform(0.2, 1.0) * np.exp(-((y - ly) / 0.9) ** 2)
        _MIST["f"] = (acc, np.clip(streak, 0, 1))
    return _MIST["f"]


def mist_frame(art, t):
    """Smear: a still haze, its spectrum's lines drawn level (nothing moves in time); it thickens
    with the level t."""
    cv = Canvas(LENS, LENS)
    x, y = cv.grid()
    m = lens_mask(x, y)
    haze, streak = mist_field()
    a = 0.25 + 0.75 * t
    col = art.ramp(np.clip(1 - y / LENS, 0, 1))
    cv.add(blur(haze, 3) * m, col, 0.55 * a)
    cv.over(streak * haze * m, col * 0.5 + 0.5, 0.35 * a)
    cv.add(np.exp(-((np.hypot(x - LENS / 2, y - LENS / 2)) / 60) ** 2) * m, art.key, 0.12 * a)
    return cv


TILE_N, TILE, TILE_GAP = 7, 19, 4


def tiles_frame(art, f):
    """Mosaic: the region in tiles; the guide steps through them in order (f), the choice falls on
    a tile elsewhere, and a thread joins them."""
    cv = Canvas(LENS, LENS)
    x, y = cv.grid()
    m = lens_mask(x, y)
    rng = np.random.default_rng(41)
    feat = rng.uniform(0, 1, TILE_N * TILE_N)
    lit = rng.uniform(0.25, 0.7, TILE_N * TILE_N)
    pick = rng.permutation(TILE_N * TILE_N)
    span = TILE_N * TILE + (TILE_N - 1) * TILE_GAP
    o = (LENS - span) / 2
    order = [i for i in range(TILE_N * TILE_N)
             if math.hypot(o + (i % TILE_N + 0.5) * (TILE + TILE_GAP) - LENS / 2,
                           o + (i // TILE_N + 0.5) * (TILE + TILE_GAP) - LENS / 2) < LENS / 2 - 16]
    guide = order[(f * 2) % len(order)]
    chosen = order[pick[guide] % len(order)]

    def rect(i):
        return (o + (i % TILE_N) * (TILE + TILE_GAP), o + (i // TILE_N) * (TILE + TILE_GAP), TILE, TILE)

    for i in order:
        d = sd_rect(x, y, rect(i), 4)
        col = art.ramp(np.float32(feat[i]))
        cv.over(cov(d) * m, col * 0.55 + 0.1, lit[i] * 0.6)
        cv.over(cov(np.abs(d + 0.6) - 0.5) * m, WHITE, 0.12)
    gx, gy = rect(guide)[0] + TILE / 2, rect(guide)[1] + TILE / 2
    hx, hy = rect(chosen)[0] + TILE / 2, rect(chosen)[1] + TILE / 2
    link = cov(sd_polyline(x, y, [(gx, gy), (hx, hy)], 1.0)) * m
    cv.glow(link, art.key, 3, 0.6)
    cv.over(link, art.key * 0.5 + 0.5, 0.8)
    for i, a in ((guide, 0.55), (chosen, 1.0)):
        d = sd_rect(x, y, rect(i), 4)
        cv.glow(cov(d), art.key, 4, a)
        cv.over(cov(np.abs(d + 0.8) - 1.0), WHITE, a)
    return cv


def name_frame(art, k):
    w, h = NAME_STRIP
    cv = Canvas(w, h)
    title, line = ENGINES[k]
    art.text(cv, title, "michroma", 22, 0, 28, rgb(VALUE), 0.95, tracking=6, glow=5, gcol=art.key)
    art.text(cv, line, "grotesk:Medium", 12, 0, 52, rgb(CAPTION), 0.85, tracking=1.5)
    return cv


def lens_viz(art, lens):
    return (Viz("loom_rings.png", "Viz Pos", LENS_FRAMES, lens, lambda k: rings_frame(art, k / (LENS_FRAMES - 1)),
                ("Engine", "Tape")),
            Viz("loom_mist.png", "Viz Level", MIST_FRAMES, lens, lambda k: mist_frame(art, k / (MIST_FRAMES - 1)),
                ("Engine", "Smear")),
            Viz("loom_tiles.png", "Viz Pos", LENS_FRAMES, lens, lambda k: tiles_frame(art, k), ("Engine", "Mosaic")))


# ---------------------------------------------------------------- scenes


def scene(art, panel):
    px, py, pw, ph = panel
    if pw < WAVE_W + 60:
        return narrow_scene(art, panel)
    x0 = px + (pw - WAVE_W) // 2
    wave_y = py + 116
    marks = (x0, wave_y + WAVE_H + 6) + art.MARK
    scrub = (x0, marks[1] + marks[3] + 4, WAVE_W, 18)
    lens = (x0 + 10, py + ph - 52 - LENS, LENS, LENS)
    right = lens[0] + LENS + 44
    name = (right, lens[1] + 4, *NAME_STRIP)
    level = (right, lens[1] + 118, *METER)
    viz = art.wave_bars(x0, wave_y) + lanes(art, x0, wave_y) + art.region_marks(*marks[:2]) + (
        Viz("viz_pos.png", "Viz Pos", 32, scrub, lambda k: art.scrub(k / 31)),
    ) + lens_viz(art, lens) + (
        Viz("loom_engine.png", "Viz Engine", 3, name, lambda k: name_frame(art, k)),
        Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31, *METER)),
    )

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, (x0, wave_y, WAVE_W, WAVE_H), r=12, pad=6)
        x, y = cv.grid()
        inwave = (x > x0) & (x < x0 + WAVE_W) & (y > wave_y) & (y < wave_y + WAVE_H)
        for k in range(LANES):          # the empty lanes, faint, so the warp reads as a loom at rest
            ly = wave_y + LANE_TOP + k * LANE_STEP + LANE[1] / 2
            cv.over(cov(np.abs(y - ly) - 0.4) * inwave, WHITE, 0.05)
        art.caption(cv, "WARP  THE SOURCE", x0, wave_y - 12, a=0.7, size=9, tracking=3)
        art.caption(cv, "WEFT  THE VOICES", x0 + WAVE_W, wave_y - 12, anchor="rs", a=0.7, size=9, tracking=3)
        cv.over(cov(np.abs(y - scrub[1] - 9) - 0.5) * (x > scrub[0] + 6) * (x < scrub[0] + scrub[2] - 6), WHITE, 0.16)
        for k in range(0, 17):
            tx = scrub[0] + 6 + k * (scrub[2] - 12) / 16
            cv.over(cov(np.abs(x - tx) - 0.5) * (np.abs(y - scrub[1] - 9) < (4 if k % 4 == 0 else 2)), WHITE, 0.25)
        art.lens_well(cv, lens, "ENGINE")
        art.caption(cv, "OUTPUT", level[0], level[1] - 14)
        art.pill(cv, level)
        art.spec_line(cv, right, py + ph - 30)

    return Scene(viz, deco, (lens[0] + LENS / 2, lens[1] + LENS / 2))


def narrow_scene(art, panel):
    px, py, pw, ph = panel
    lens = (px + (pw - LENS) // 2, py + 128, LENS, LENS)
    x0 = px + 30
    name = (x0, lens[1] + LENS + 40, *NAME_STRIP)
    level = (x0, name[1] + NAME_STRIP[1] + 40, *METER)
    viz = lens_viz(art, lens) + (
        Viz("loom_engine.png", "Viz Engine", 3, name, lambda k: name_frame(art, k)),
        Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31, *METER)),
    )

    def deco(cv):
        art.brand(cv, panel)
        art.lens_well(cv, lens, "ENGINE")
        art.caption(cv, "OUTPUT", level[0], level[1] - 14)
        art.pill(cv, level)
        art.spec_line(cv, x0, py + ph - 30)

    return Scene(viz, deco, (lens[0] + LENS / 2, lens[1] + LENS / 2))


# ---------------------------------------------------------------- radio curves


def engine_curve(which, u):
    """CURVES["lme"]: the Engine radio. Tape: the same loop again and again. Smear: one long still
    swell. Mosaic: the sound in tiles of different heights."""
    if which == "Tape":
        return 0.5 + 0.38 * np.sin(2 * np.pi * 2 * u)
    if which == "Smear":
        return 0.08 + 0.84 * np.exp(-((u - 0.5) / 0.28) ** 2)
    steps = np.array([0.35, 0.8, 0.5, 0.95, 0.2, 0.65])
    return steps[np.minimum((u * len(steps)).astype(int), len(steps) - 1)]


ONSETS = (0.0, 0.17, 0.46, 0.6, 0.86)


def slice_curve(which, u):
    """CURVES["lsl"]: the Slice radio. Grid cuts at even steps whatever plays; Onset cuts where a
    sound begins."""
    starts = (0.0, 0.25, 0.5, 0.75) if which == "Grid" else ONSETS
    c = np.zeros_like(u)
    for s in starts:
        c = np.maximum(c, np.where(u >= s, np.exp(-(u - s) / (0.05 if which == "Grid" else 0.09)), 0.0))
    return 0.08 + 0.84 * c


peacock_art.SCENES["loom"] = scene
peacock_art.CURVES["lme"] = engine_curve
peacock_art.CURVES["lsl"] = slice_curve
peacock_art.PREVIEW_VIZ.update({"Viz Voice 1": (1 + 31 * 0.19) / 32, "Viz Voice 2": (1 + 31 * 0.45) / 32,
                                "Viz Voice 3": (1 + 31 * 0.7) / 32, "Viz Voice 4": (1 + 31 * 0.32) / 32,
                                "Viz Engine": 0.0})
