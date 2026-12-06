"""Patina's visualisation panel: a copper surface that oxidises while the texture plays, over
the playing texture's waveform with the grains reading it.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

The film strips, top to bottom:

  patina_surface.png  bound to Viz Patina   a copper plate. Verdigris spreads over it from a
                      handful of seed spots as the follower keeps the texture sounding (Viz
                      Patina is a slow average of the texture's gain: 1.5 s to grow, 5 s to
                      fade), with a glowing front where the crust meets bare metal. Coverage is
                      the share of the plate past a threshold of one fixed field, so every frame
                      holds the frame before it: the crust grows and recedes, it never jumps.
  patina_name.png     bound to Texture      the texture's name and family; blank for File, where
                      the File readout takes its place
  wave_bar_*.png      bound to Wave 1..32   the playing texture's waveform as the plugin
                      measured it (peacock_art.wave_bars, shared with the FILE page)
  grain_mark.png      bound to Viz Grain 1..4, four images of one strip: where the newest grain
                      of each of the four overlapping voices reads, under the waveform. Not
                      "mark_*": the desktop editor makes those draggable region marks.
  viz_level.png       bound to Viz Input and Viz Texture: the follower's input level and the
                      texture's output level

FILE uses scene "browser", as Plume's SAMPLE does (the desktop editor puts its file browser
there). peacock_art's own browser scene draws Plume's region marks, which Patina does not have,
so this module registers a "browser" scene that draws Patina's version for Patina and hands
every other plugin on to the scene registered before it, or to peacock_art's.
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import CAPTION, NAME, VALUE, Readout, Scene, Viz
from peacock_raster import WHITE, Canvas, TextStyle, cov, rgb, sd_polyline, sd_rect, smooth

PLATE = (640, 176)
PLATE_FRAMES = 16
WAVE_W, WAVE_H = 640, 112
GMARK = (640, 14)
GMARK_FRAMES = 33
NAME_STRIP = (640, 22)
LEVEL = (300, 24)

TEXTURES = ("Rain", "Drips", "Stream", "Wind", "Fire", "Paper", "Sand", "Gravel", "Glass", "Vinyl", "Tape", "Radio",
            "Crackle", "Hum", "Motor", "Clock", "Data", "Drone", "Shimmer", "Bowl")
FAMILIES = ("ORGANIC",) * 5 + ("FOLEY",) * 4 + ("NOISE",) * 4 + ("MACHINE",) * 4 + ("TONAL",) * 3

COPPER_DARK, COPPER, COPPER_LIGHT = rgb("ff3a1d12"), rgb("ff8a4a2c"), rgb("ffe0a070")


# ---------------------------------------------------------------- fields

def value_noise(x, y, cell, seed):
    """Smooth value noise in 0..1 on a lattice `cell` logical pixels apart. A function of the
    logical coordinates, so every device scale draws the same surface."""
    rng = np.random.default_rng(seed)
    nx = int(np.ceil(float(x.max()) / cell)) + 3
    ny = int(np.ceil(float(y.max()) / cell)) + 3
    lat = rng.uniform(0.0, 1.0, (ny, nx)).astype(np.float32)
    gx, gy = x / cell, y / cell
    ix = np.clip(np.floor(gx).astype(int), 0, nx - 2)
    iy = np.clip(np.floor(gy).astype(int), 0, ny - 2)
    fx, fy = gx - ix, gy - iy
    sx, sy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
    a, b, c, d = lat[iy, ix], lat[iy, ix + 1], lat[iy + 1, ix], lat[iy + 1, ix + 1]
    return a + (b - a) * sx + (c - a) * sy + (a - b - c + d) * sx * sy


_FIELDS = {}


def fields(x, y):
    """The plate's fixed fields, once per device scale:
      rank     the oxidation order in 0..1 (equalised, so a threshold t covers a share t)
      cell     a Voronoi crystal id in 0..1, and edge, the crystal boundaries
      grain    the brushed metal's streaks"""
    key = x.shape
    if key not in _FIELDS:
        w, h = PLATE
        f = (0.55 * value_noise(x, y, 46.0, 11) + 0.3 * value_noise(x, y, 17.0, 12) +
             0.15 * value_noise(x, y, 6.0, 13))
        rng = np.random.default_rng(14)
        for _ in range(9):                       # the spots the crust starts from
            cx, cy, r = rng.uniform(20, w - 20), rng.uniform(16, h - 16), rng.uniform(26, 60)
            f = f + 0.55 * np.exp(-((x - cx) ** 2 + (y - cy) ** 2) / (r * r))
        f = f + 0.25 * smooth(h * 0.55, h, y)    # and it gathers where moisture would sit
        order = np.argsort(f, axis=None)
        rank = np.empty(f.size, np.float32)
        rank[order] = np.linspace(0.0, 1.0, f.size, dtype=np.float32)
        rank = rank.reshape(f.shape)
        seeds = np.random.default_rng(15).uniform((0, 0), (w, h), (300, 2))
        d1 = np.full(x.shape, 1e9, np.float32)
        d2 = np.full(x.shape, 1e9, np.float32)
        cell = np.zeros(x.shape, np.float32)
        ids = np.random.default_rng(16).uniform(0, 1, len(seeds)).astype(np.float32)
        for k, (sx, sy) in enumerate(seeds):
            d = np.hypot(x - sx, y - sy)
            nearer = d < d1
            d2 = np.where(nearer, d1, np.minimum(d2, d))
            cell = np.where(nearer, ids[k], cell)
            d1 = np.where(nearer, d, d1)
        edge = 1.0 - smooth(0.0, 2.2, d2 - d1)
        grain = 0.5 + 0.5 * np.sin(y * 3.3 + 2.5 * value_noise(x * 0.05, y * 1.5, 3.0, 17))
        _FIELDS[key] = (rank, cell, edge, grain)
    return _FIELDS[key]


# ---------------------------------------------------------------- strips

def surface_frame(art, t):
    """The plate with a share t of it oxidised."""
    w, h = PLATE
    cv = Canvas(w, h)
    x, y = cv.grid()
    rank, cell, edge, grain = fields(x, y)
    plate = cov(sd_rect(x, y, (0, 0, w, h), 12))

    # Bare copper: brushed, with a soft sheen across the upper third.
    sheen = np.exp(-((y - h * 0.3) / (h * 0.22)) ** 2) * (0.6 + 0.4 * np.sin(x / w * np.pi))
    metal = COPPER_DARK + (COPPER - COPPER_DARK) * (0.45 + 0.1 * grain[..., None] + 0.45 * sheen[..., None])
    metal = metal + (COPPER_LIGHT - COPPER) * (0.35 * sheen[..., None] ** 3)
    cv.over(plate, metal)

    # The crust: everything ranked past the threshold. Older crust (further past it) is paler
    # and its crystals show; the front itself burns in the key colour.
    thr = 1.0 - 0.96 * t
    past = rank - thr
    crust = smooth(-0.012, 0.012, past) * plate
    age = np.clip(past / 0.35, 0, 1)
    tone = art.ramp(np.clip(0.22 + 0.38 * cell + 0.22 * age, 0, 1))
    tone = tone * (0.55 + 0.35 * age[..., None]) + 0.08
    cv.over(crust, tone, 0.96)
    cv.over(crust * edge * (0.3 + 0.7 * age), WHITE, 0.22)
    if t > 0.01:
        front = np.exp(-(past / 0.016) ** 2) * plate * smooth(0.01, 0.06, t)
        cv.glow(front, art.key, 3, 0.9)
        cv.over(front, art.key * 0.6 + 0.4, 0.55)
        # Bright grains caught in the crust.
        spark = smooth(0.99, 1.0, cell) * crust * smooth(0.1, 0.5, age)
        cv.add(spark, art.key, 0.16)

    # The instrument's own furniture: a fine grid and corner brackets.
    gridm = (cov(np.abs((x % 32) - 16) - 15.5) + cov(np.abs((y % 32) - 16) - 15.5)) * plate
    cv.add(np.clip(gridm, 0, 1), WHITE, 0.035)
    for cx, cy, sx, sy in ((8, 8, 1, 1), (w - 8, 8, -1, 1), (8, h - 8, 1, -1), (w - 8, h - 8, -1, -1)):
        pts = [(cx, cy + 14 * sy), (cx, cy), (cx + 14 * sx, cy)]
        cv.over(cov(sd_polyline(x, y, pts, 0.8)), WHITE, 0.45)
    return cv


def name_frame(art, k):
    w, h = NAME_STRIP
    cv = Canvas(w, h)
    if k < len(TEXTURES):
        art.text(cv, TEXTURES[k].upper(), "michroma", 11, 2, h - 6, rgb(VALUE), 0.9, tracking=4)
        art.text(cv, FAMILIES[k], "michroma", 8, w - 2, h - 6, art.ramp(np.float32(0.55)), 0.85, tracking=3,
                 anchor="rs")
    return cv


def grain_mark_frame(art, p):
    """A grain reading at p of the texture: a bright tick pointing up at the waveform."""
    w, h = GMARK
    cv = Canvas(w, h)
    x, y = cv.grid()
    px = 6 + p * (w - 12)
    hw, top, base = 4.5, 1.5, h - 2.0
    d = np.maximum((np.abs(x - px) * (base - top) - (y - top) * hw) / np.hypot(base - top, hw), y - base)
    cv.glow(cov(d), art.key, 3, 1.0)
    cv.over(cov(d), art.key * 0.4 + 0.6)
    return cv


def grain_marks(art, x0, y0):
    w, h = GMARK
    n = GMARK_FRAMES
    return tuple(Viz("grain_mark.png", f"Viz Grain {g}", n, (x0, y0, w, h),
                     lambda k: grain_mark_frame(art, k / (n - 1))) for g in range(1, 5))


def mode_curve(which, u):
    """CURVES["ptm"]: what the texture's level does under each Mode, for the radio buttons."""
    u = np.asarray(u, np.float32)
    if which == "Follow":     # breathes with the input: rises, holds, falls away slowly
        e = np.zeros_like(u)
        for at, peak in ((0.08, 0.9), (0.52, 0.7)):
            s = u - at
            e = np.maximum(e, np.where(s < 0, 0.0, peak * (1 - np.exp(-s / 0.03)) * np.exp(-np.maximum(s - 0.08, 0) / 0.16)))
        return 0.08 + 0.85 * e
    if which == "Hit":        # a burst per transient
        e = np.zeros_like(u)
        for at in (0.06, 0.4, 0.74):
            s = u - at
            e = np.maximum(e, np.where(s < 0, 0.0, np.exp(-s / 0.07)))
        return 0.06 + 0.9 * e
    return 0.62 + 0.06 * np.sin(2 * np.pi * 7.0 * u) * np.sin(2 * np.pi * 1.3 * u)   # Free: a steady bed


def mute_icon(cx, cy):
    """ICONS["inmute"]: the input's wave, struck through."""
    wave = [(cx - 15 + 30 * u, cy - 8 * np.sin(2 * np.pi * 1.5 * u)) for u in np.linspace(0, 1, 24)]
    return [wave, [(cx - 13, cy + 13), (cx + 13, cy - 13)]]


# ---------------------------------------------------------------- scenes

def scene(art, panel):
    px, py, pw, ph = panel
    x0 = px + (pw - PLATE[0]) // 2
    plate = (x0, py + 118, *PLATE)
    name = (x0, plate[1] + PLATE[1] + 26, *NAME_STRIP)
    wave_y = name[1] + NAME_STRIP[1] + 4
    marks_y = wave_y + WAVE_H + 2
    lv_in = (x0, marks_y + GMARK[1] + 38, *LEVEL)
    lv_tex = (x0 + PLATE[0] - LEVEL[0], lv_in[1], *LEVEL)
    file_name = Readout("File", (x0, name[1] - 4, 520, 26), TextStyle("Titillium Web", "SemiBold", 18, VALUE),
                        ("M" * 31,), ("Texture", "File"))
    viz = (
        Viz("patina_surface.png", "Viz Patina", PLATE_FRAMES, plate,
            lambda k: surface_frame(art, k / (PLATE_FRAMES - 1))),
        Viz("patina_name.png", "Texture", len(TEXTURES) + 1, name, lambda k: name_frame(art, k)),
    ) + art.wave_bars(x0, wave_y) + grain_marks(art, x0, marks_y) + (
        Viz("viz_level.png", "Viz Input", 32, lv_in, lambda k: art.level(k / 31, *LEVEL)),
        Viz("viz_level.png", "Viz Texture", 32, lv_tex, lambda k: art.level(k / 31, *LEVEL)),
    )

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, plate, r=18, pad=10)
        art.caption(cv, "SURFACE", plate[0], plate[1] - 20)
        art.caption(cv, "OXIDISES AS IT PLAYS", plate[0] + PLATE[0], plate[1] - 20, anchor="rs", a=0.6, size=9,
                    tracking=3)
        wave = (x0, wave_y, WAVE_W, WAVE_H + 2 + GMARK[1])
        art.well(cv, wave, r=12, pad=6)
        x, y = cv.grid()
        inwave = (x > x0) & (x < x0 + WAVE_W) & (y > wave_y) & (y < wave_y + WAVE_H)
        for k in range(1, 16):
            cv.over(cov(np.abs(x - x0 - k * WAVE_W / 16) - 0.5) * inwave, WHITE, 0.035)
        cv.over(cov(np.abs(y - wave_y - WAVE_H / 2) - 0.5) * inwave, WHITE, 0.07)
        cv.over(cov(np.abs(y - marks_y - GMARK[1] + 1.5) - 0.5) * (x > x0 + 6) * (x < x0 + WAVE_W - 6), WHITE, 0.14)
        art.caption(cv, "INPUT", lv_in[0], lv_in[1] - 14)
        art.pill(cv, lv_in)
        art.caption(cv, "TEXTURE", lv_tex[0], lv_tex[1] - 14)
        art.pill(cv, lv_tex)
        art.spec_line(cv, px + 30, py + ph - 30)

    return Scene(viz, deco, (plate[0] + PLATE[0] / 2, plate[1] + PLATE[1] / 2), readouts=(file_name,))


ROWS, ROW_H = peacock_art.Art.ROWS, peacock_art.Art.ROW_H


def browser_scene(art, panel):
    """Patina's FILE page: Plume's folder list (Row 1..7 round the cursor, Folder, the scroll
    thumb on Browse), the file that plays and the loader's status, then the playing texture's
    waveform with the grains reading it, where Plume draws its region."""
    px, py, pw, ph = panel
    lx = px + 30
    rows = (lx, py + 112, pw - 60, ROWS * ROW_H)
    thumb = (rows[0] + rows[2] - 14, rows[1] + 2, 12, rows[3] - 4)
    file_y = rows[1] + rows[3] + 34
    wave_y = file_y + 46
    marks_y = wave_y + WAVE_H + 2
    far = {3: "55", 2: "88", 1: "cc", 0: "ff"}
    readouts = []
    for r in range(ROWS):
        dist = abs(r - ROWS // 2)
        style = (TextStyle("Titillium Web", "SemiBold", 28, VALUE) if dist == 0 else
                 TextStyle("Titillium Web", "Regular", 24 if dist < 3 else 22, far[dist] + NAME[2:]))
        readouts.append(Readout(f"Row {r + 1}", (rows[0] + 26, rows[1] + r * ROW_H, rows[2] - 60, ROW_H), style,
                                ("M" * 31,)))
    readouts.append(Readout("Folder", (rows[0] + 2, rows[1] - 34, rows[2] - 4, 24),
                            TextStyle("Titillium Web", "SemiBold", 20, CAPTION), ("M" * 31,)))
    readouts.append(Readout("File", (lx, file_y, 470, 34), TextStyle("Titillium Web", "Regular", 26, VALUE),
                            ("M" * 31,)))
    readouts.append(Readout("Status", (lx + 480, file_y, 160, 34),
                            TextStyle("Titillium Web", "Regular", 20, CAPTION, "right verticallyCentred"),
                            ("first 2048 shown", "unsupported WAV", "first 60 s used", "loaded 59.9 s")))
    viz = art.wave_bars(lx, wave_y) + grain_marks(art, lx, marks_y) + (
        Viz("scroll_thumb.png", "Browse", 32, thumb, lambda k: art.scroll_thumb(k / 31, *thumb[2:])),
    )

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, rows, r=14, pad=6)
        x, y = cv.grid()
        cy = rows[1] + (ROWS // 2) * ROW_H
        cur = sd_rect(x, y, (rows[0] + 4, cy + 1, rows[2] - 30, ROW_H - 2), 10)
        cv.over(cov(cur), art.key, 0.10)
        cv.over(cov(np.abs(cur + 0.8) - 0.6), art.key, 0.45)
        bar = cov(sd_rect(x, y, (rows[0] + 10, cy + 7, 4, ROW_H - 14), 2))
        cv.glow(bar, art.key, 4, 1.0)
        cv.over(bar, art.key * 0.5 + 0.5)
        art.caption(cv, "PLAYING", lx, file_y - 8)
        art.well(cv, (lx, wave_y, WAVE_W, WAVE_H + 2 + GMARK[1]), r=12, pad=6)
        inwave = (x > lx) & (x < lx + WAVE_W) & (y > wave_y) & (y < wave_y + WAVE_H)
        for k in range(1, 16):
            cv.over(cov(np.abs(x - lx - k * WAVE_W / 16) - 0.5) * inwave, WHITE, 0.035)
        cv.over(cov(np.abs(y - wave_y - WAVE_H / 2) - 0.5) * inwave, WHITE, 0.07)
        cv.over(cov(np.abs(y - marks_y - GMARK[1] + 1.5) - 0.5) * (x > lx + 6) * (x < lx + WAVE_W - 6), WHITE, 0.14)
        art.caption(cv, "GRAINS READING THE TEXTURE", lx + WAVE_W, marks_y + GMARK[1] + 22, anchor="rs", a=0.6,
                    size=9, tracking=3)

    return Scene(viz, deco, (rows[0] + rows[2] * 0.75, rows[1] + rows[3] / 2), readouts=tuple(readouts))


_previous_browser = peacock_art.SCENES.get("browser")


def browser_for(art, panel):
    if art.name == "Patina":
        return browser_scene(art, panel)
    if _previous_browser is not None:
        return _previous_browser(art, panel)
    return art.scene_browser(panel)


peacock_art.SCENES["patina"] = scene
peacock_art.SCENES["browser"] = browser_for
peacock_art.CURVES["ptm"] = mode_curve
peacock_art.ICONS["inmute"] = mute_icon
peacock_art.PREVIEW_VIZ.update({"Viz Patina": 0.55, "Viz Input": 0.64, "Viz Texture": 0.5, "Viz Grain 1": 0.18,
                                "Viz Grain 2": 0.41, "Viz Grain 3": 0.63, "Viz Grain 4": 0.86})
