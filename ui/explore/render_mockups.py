#!/usr/bin/env python3
"""Render three competing visual directions for the Peacock MPC skins.

Each direction renders the real assets an MPC skin would ship (tab background,
127-frame knob strips, window radio buttons, viz film strips), then composes a
1280 x 800 mockup of Plume's GRAIN page from those PNG files alone, the way the
MPC paints them: images at native size, film-strip frame = round(value * (n - 1)),
labels drawn by the host in Titillium Web or Roboto.

    .venv/bin/python -I ui/explore/render_mockups.py            # all three
    .venv/bin/python -I ui/explore/render_mockups.py --only B   # one direction

Output: ui/explore/<A|B|C>/ (assets, mockup.png, manifest.json) and
ui/explore/compare.png.
"""
from __future__ import annotations

import argparse
import json
import math
from dataclasses import dataclass
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
FONT_DIR = HERE.parent / "fonts"

# --------------------------------------------------------------------------- page model

TAB_W, TAB_H, TAB_Y = 1280, 628, 110
SCREEN_W, SCREEN_H = 1280, 800
KNOB = 120                      # knob film-strip frame, px (drawn at native size)
KNOB_FRAMES = 127


@dataclass(frozen=True)
class Control:
    name: str        # parameter name as Plume reports it (docs/DESIGN.md)
    display: str     # what the MPC Value label shows
    v: float         # normalised 0..1, selects the film-strip frame
    bipolar: bool = False


GROUPS = (
    ("GRAIN", (Control("Position", "42.0 %", 0.42), Control("Scan", "-50.0 %", 0.375, True),
               Control("Size", "180 ms", 0.628), Control("Density", "36.0 Hz", 0.749))),
    ("SCATTER", (Control("Spray", "240 ms", 0.428), Control("Pitch Rnd", "25 ct", 0.258),
                 Control("Reverse", "30.0 %", 0.30), Control("Spread", "75.0 %", 0.75))),
)
ACTIVE_GROUP, FOCUS_SLOT = 0, 0          # Q-Link bank shown active; control with HW focus
WINDOWS = ("Smooth", "Soft", "Perc", "Gate")
WINDOW_ON = 1                            # Soft
SOURCES = ("Aurora", "Glass", "Strings", "Mallets", "Breath", "Drone", "Pulse", "Metal", "File")
VIZ_VALUES = {"pos": 0.47, "grains": 0.72, "level": 0.64}

# Layout, tab coordinates (y = 0 is 110 px down the screen). Controls stay left of x 1025.
COLS = ((16, 10, 262, 608), (290, 10, 262, 608))
HEAD_H = 44
SLOT_H = (608 - HEAD_H) / 4
VIZ = (566, 10, 698, 608)
WAVE = (596, 104, 640, 140)
CLOUD = (906, 262, 340, 340)
BTN_W, BTN_H, BTN_GAP = 70, 66, 8
BTN_Y = 306
LEVEL = (596, 426, 304, 28)
SOURCE_LABEL = (596, 508, 260, 52)
PLAYHEAD_FRAMES, GRAIN_FRAMES, LEVEL_FRAMES = 64, 32, 32


def slot_rect(g, i):
    x, y, w, _ = COLS[g]
    return x, y + HEAD_H + i * SLOT_H, w, SLOT_H


def knob_xy(g, i):
    x, y, _, h = slot_rect(g, i)
    return x + 8, round(y + (h - KNOB) / 2)


def name_bounds(g, i):
    x, y, w, h = slot_rect(g, i)
    return (x + KNOB + 14, round(y + h / 2 - 31), w - KNOB - 20, 26)


def value_bounds(g, i):
    x, y, w, h = slot_rect(g, i)
    return (x + KNOB + 14, round(y + h / 2 - 5), w - KNOB - 20, 42)


def btn_xy(k):
    return WAVE[0] + k * (BTN_W + BTN_GAP), BTN_Y


def qlink_rects():
    return [(x - 4, y - 4, w + 8, h + 8) for x, y, w, h in COLS]


# --------------------------------------------------------------------------- raster primitives
# Canvases are premultiplied float32 RGBA. Shapes are signed-distance fields, so every edge
# is analytically anti-aliased; glows are box-blur gaussians.

def rgb(argb):
    return np.array([int(argb[i:i + 2], 16) for i in (2, 4, 6)], np.float32) / 255


WHITE, BLACK = rgb("ffffffff"), rgb("ff000000")


def grid(w, h, ox=0.0, oy=0.0):
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    return x + 0.5 - ox, y + 0.5 - oy


def cov(d, soft=1.0):
    return np.clip(0.5 - d / soft, 0.0, 1.0)


def smooth(e0, e1, x):
    t = np.clip((np.asarray(x, np.float32) - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def sd_box(x, y, hw, hh, r=0.0):
    qx, qy = np.abs(x) - hw + r, np.abs(y) - hh + r
    return np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - r


def sd_rect(x, y, rect, r=0.0):
    rx, ry, rw, rh = rect
    return sd_box(x - rx - rw / 2, y - ry - rh / 2, rw / 2, rh / 2, r)


def sd_capsule(x, y, ax, ay, bx, by, r):
    px, py, dx, dy = x - ax, y - ay, bx - ax, by - ay
    h = np.clip((px * dx + py * dy) / max(dx * dx + dy * dy, 1e-9), 0, 1)
    return np.hypot(px - dx * h, py - dy * h) - r


def ang(x, y):
    """Angle clockwise from 12 o'clock, radians."""
    return np.arctan2(x, -y)


def polar(r, a):
    return r * math.sin(a), -r * math.cos(a)


def sd_arc(x, y, R, w, a0, a1):
    a, r = ang(x, y), np.hypot(x, y)
    p0, p1 = polar(R, a0), polar(R, a1)
    caps = np.minimum(np.hypot(x - p0[0], y - p0[1]), np.hypot(x - p1[0], y - p1[1]))
    return np.where((a >= a0) & (a <= a1), np.abs(r - R), caps) - w / 2


def sd_polyline(x, y, pts, r):
    d = np.full(x.shape, 1e9, np.float32)
    for (ax, ay), (bx, by) in zip(pts, pts[1:]):
        d = np.minimum(d, sd_capsule(x, y, ax, ay, bx, by, r))
    return d


def _box(a, r, axis):
    pad = [(0, 0)] * a.ndim
    pad[axis] = (r + 1, r)
    c = np.cumsum(np.pad(a, pad), axis=axis, dtype=np.float64)
    n = a.shape[axis]
    hi = np.take(c, np.arange(2 * r + 1, 2 * r + 1 + n), axis=axis)
    lo = np.take(c, np.arange(0, n), axis=axis)
    return ((hi - lo) / (2 * r + 1)).astype(np.float32)


def blur(a, sigma):
    if sigma <= 0.3:
        return a
    r = max(1, int(round((math.sqrt(4 * sigma * sigma + 1) - 1) / 2)))
    for axis in (0, 1):
        for _ in range(3):
            a = _box(a, r, axis)
    return a


def ramp(t, stops):
    t = np.asarray(t, np.float32)
    pos = [p for p, _ in stops]
    cols = np.stack([rgb(c) for _, c in stops])
    return np.stack([np.interp(t, pos, cols[:, k]) for k in range(3)], -1).astype(np.float32)


def fbm(w, h, seed, octaves=((6, 4, 1.0), (12, 8, 0.5), (24, 15, 0.25), (48, 30, 0.12))):
    rng = np.random.default_rng(seed)
    acc = np.zeros((h, w), np.float32)
    for gx, gy, amp in octaves:
        small = Image.fromarray(rng.random((gy, gx)).astype(np.float32), "F")
        acc += amp * np.asarray(small.resize((w, h), Image.BICUBIC))
    acc -= acc.min()
    return acc / max(acc.max(), 1e-6)


class Canvas:
    def __init__(self, w, h, fill=None):
        self.w, self.h = w, h
        self.px = np.zeros((h, w, 4), np.float32)
        if fill is not None:
            self.px[..., :3] = fill
            self.px[..., 3] = 1

    def grid(self):
        return grid(self.w, self.h)

    def over(self, c, col, a=1.0):
        c = np.clip(np.asarray(c, np.float32) * a, 0, 1)
        if c.ndim == 2:
            c = c[..., None]
        self.px[..., :3] = np.asarray(col, np.float32) * c + self.px[..., :3] * (1 - c)
        self.px[..., 3:] = c + self.px[..., 3:] * (1 - c)

    def add(self, c, col, a=1.0):
        """Additive light. On transparent assets alpha rises like a screen blend."""
        c = np.clip(np.asarray(c, np.float32) * a, 0, None)
        if c.ndim == 2:
            c = c[..., None]
        self.px[..., :3] += np.asarray(col, np.float32) * c
        self.px[..., 3:] = 1 - (1 - self.px[..., 3:]) * (1 - np.clip(c, 0, 1))

    def glow(self, c, col, sigma, a=1.0):
        self.add(blur(np.asarray(c, np.float32), sigma), col, a)

    def image(self, dither=True):
        p = self.px
        a = np.clip(p[..., 3:], 0, 1)
        straight = np.where(a > 1e-5, p[..., :3] / np.maximum(a, 1e-5), 0)
        out = np.concatenate([np.clip(straight, 0, 1), a], -1) * 255
        if dither:
            noise = np.random.default_rng(11).uniform(-0.5, 0.5, out.shape[:2])[..., None]
            out = out + noise * (out > 0.5)
        return Image.fromarray(np.clip(np.rint(out), 0, 255).astype(np.uint8), "RGBA")


def splat(acc, x, y, sigma, amp):
    """Add a gaussian dot into a (h, w) or (h, w, 3) accumulator, region-limited."""
    h, w = acc.shape[:2]
    r = int(math.ceil(sigma * 3 + 1))
    x0, x1, y0, y1 = max(int(x) - r, 0), min(int(x) + r + 1, w), max(int(y) - r, 0), min(int(y) + r + 1, h)
    if x0 >= x1 or y0 >= y1:
        return
    gy, gx = np.mgrid[y0:y1, x0:x1].astype(np.float32)
    g = np.exp(-((gx + 0.5 - x) ** 2 + (gy + 0.5 - y) ** 2) / (2 * sigma * sigma))
    amp = np.asarray(amp, np.float32)
    acc[y0:y1, x0:x1] += g[..., None] * amp if acc.ndim == 3 else g * amp


# --------------------------------------------------------------------------- fonts

FONT_FILES = {
    "titillium": {s: f"titilliumweb/TitilliumWeb-{s}.ttf" for s in ("Light", "Regular", "SemiBold", "Bold")},
    "roboto": "roboto/Roboto-VF.ttf",
    "michroma": {"Regular": "michroma/Michroma-Regular.ttf"},
    "orbitron": "orbitron/Orbitron-VF.ttf",
    "rajdhani": {s: f"rajdhani/Rajdhani-{s}.ttf" for s in ("Light", "Regular", "Medium", "SemiBold", "Bold")},
    "exo2": "exo2/Exo2-VF.ttf",
    "grotesk": "spacegrotesk/SpaceGrotesk-VF.ttf",
    "mono": {"Regular": "sharetechmono/ShareTechMono-Regular.ttf"},
}
MPC_FAMILY = {"Titillium Web": "titillium", "Roboto": "roboto"}
_fonts: dict = {}


def font(spec, size):
    """spec 'family:Style', e.g. 'exo2:ExtraLight'."""
    key = (spec, round(size, 2))
    if key not in _fonts:
        fam, _, style = spec.partition(":")
        style = style or "Regular"
        files = FONT_FILES[fam]
        if isinstance(files, str):
            f = ImageFont.truetype(str(FONT_DIR / files), size)
            f.set_variation_by_name(style)
        else:
            f = ImageFont.truetype(str(FONT_DIR / files[style]), size)
        _fonts[key] = f
    return _fonts[key]


def text_mask(w, h, text, fnt, x, y, tracking=0.0, anchor="ls"):
    im = Image.new("L", (w, h), 0)
    d = ImageDraw.Draw(im)
    if not tracking:
        d.text((x, y), text, font=fnt, fill=255, anchor=anchor)
    else:
        widths = [fnt.getlength(ch) for ch in text]
        total = sum(widths) + tracking * (len(text) - 1)
        cx = x - {"l": 0, "m": total / 2, "r": total}[anchor[0]]
        for ch, wd in zip(text, widths):
            d.text((cx, y), ch, font=fnt, fill=255, anchor="l" + anchor[1])
            cx += wd + tracking
    return np.asarray(im, np.float32) / 255


def text_width(text, fnt, tracking=0.0):
    return sum(fnt.getlength(ch) for ch in text) + tracking * (len(text) - 1) if tracking else fnt.getlength(text)


@dataclass(frozen=True)
class TextStyle:
    """An MPC Label TextStyleData. height follows JUCE: ascent + descent, not em size."""
    family: str
    style: str
    height: float
    colour: str
    justification: str = "left verticallyCentred"
    case: str = "Original"

    def json(self):
        return {"version": 1, "font": {"version": 1, "name": self.family, "style": self.style, "height": self.height},
                "colour": self.colour, "justification": self.justification, "case": self.case}

    def font(self):
        spec = f"{MPC_FAMILY[self.family]}:{self.style}"
        asc, desc = font(spec, 100).getmetrics()
        em = 100 * self.height / (asc + desc)
        return font(spec, em), asc * em / 100


def draw_label(img, bounds, text, ts, warnings):
    """Simulate the MPC drawing a Label into bounds (screen coordinates)."""
    x, y, w, h = bounds
    f, asc = ts.font()
    t = text.upper() if ts.case == "Upper Case" else text.lower() if ts.case == "Lower Case" else text
    tw = f.getlength(t)
    if tw > w:
        warnings.append(f"label '{t}' is {tw:.0f}px wide in a {w}px box")
    j = ts.justification
    tx = x + (w - tw) / 2 if "horizontallyCentred" in j else x + w - tw if "right" in j else x
    top = y if "top" in j else y + h - ts.height if "bottom" in j else y + (h - ts.height) / 2
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    a, r, g, b = (int(ts.colour[i:i + 2], 16) for i in (0, 2, 4, 6))
    ImageDraw.Draw(layer).text((tx, top + asc), t, font=f, fill=(r, g, b, a), anchor="ls")
    img.alpha_composite(layer)


# --------------------------------------------------------------------------- shared signal shapes

KNOB_SWEEP = math.radians(135)


def knob_angle(v):
    return -KNOB_SWEEP + 2 * KNOB_SWEEP * v


def arc_span(v, bipolar):
    a = knob_angle(v)
    return (min(0.0, a), max(0.0, a)) if bipolar else (-KNOB_SWEEP, a)


def window_shape(name, u):
    u = np.asarray(u, np.float32)
    if name == "Smooth":
        return 0.5 - 0.5 * np.cos(2 * np.pi * u)
    if name == "Soft":
        e = np.minimum(u, 1 - u)
        return np.where(e < 0.25, 0.5 - 0.5 * np.cos(np.pi * e / 0.25), 1.0)
    if name == "Perc":
        return np.where(u < 0.06, u / 0.06, np.exp(-(u - 0.06) * 5.5))
    return np.clip(np.minimum(u, 1 - u) / 0.05, 0, 1)


def source_env(i, n):
    """Plausible per-column peak envelope for each factory source (0..1)."""
    if i >= 8:
        return np.zeros(n, np.float32)
    rng = np.random.default_rng(100 + i)
    u = np.linspace(0, 1, n, dtype=np.float32)
    if i == 0:      # Aurora: slow swells
        e = 0.55 + 0.25 * np.sin(2 * np.pi * (u * 1.6 + 0.1)) + 0.12 * np.sin(2 * np.pi * u * 5.3)
    elif i == 1:    # Glass: plucks
        e = sum(np.where(u > t, np.exp(-(u - t) * rng.uniform(6, 14)), 0) * rng.uniform(0.5, 1)
                for t in sorted(rng.uniform(0, 0.95, 9)))
    elif i == 2:    # Strings: bowed sustain
        e = 0.7 + 0.18 * np.sin(2 * np.pi * u * 2.2) * np.sin(2 * np.pi * u * 0.7)
    elif i == 3:    # Mallets
        e = sum(np.where(u > t, np.exp(-(u - t) * 28), 0) for t in np.arange(0.02, 1, 0.083))
    elif i == 4:    # Breath
        e = sum(np.exp(-((u - c) / 0.07) ** 2) * rng.uniform(0.4, 1) for c in rng.uniform(0, 1, 7))
    elif i == 5:    # Drone
        e = 0.62 + 0.05 * np.sin(2 * np.pi * u * 3)
    elif i == 6:    # Pulse
        e = 0.25 + 0.65 * (np.sin(2 * np.pi * u * 16) > 0.2)
    else:           # Metal
        e = sum(np.where(u > t, np.exp(-(u - t) * 4), 0) * 0.6 for t in (0.0, 0.3, 0.55, 0.8))
    tex = 0.72 + 0.28 * np.abs(rng.standard_normal(n)).clip(0, 2.5) / 2.5
    e = np.asarray(e, np.float32) * tex
    return (0.94 * e / e.max()).astype(np.float32)


# --------------------------------------------------------------------------- styles

class Style:
    key = "?"
    title = "?"
    palette: dict = {}
    name_ts: TextStyle
    value_ts: TextStyle
    source_ts: TextStyle
    focus = ("19ffffff", "ffffffff")      # our Focus widget: fill, outline
    baked_fonts: dict = {}

    def c(self, name):
        return rgb(self.palette[name])

    # helpers shared by the styles -------------------------------------------------
    def text(self, cv, text, spec, size, x, y, col, a=1.0, tracking=0.0, anchor="ls", glow=0.0, gcol=None):
        m = text_mask(cv.w, cv.h, text, font(spec, size), x, y, tracking, anchor)
        if glow:
            cv.glow(m, gcol if gcol is not None else col, glow, a * 0.6)
        cv.over(m, col, a)
        return m

    def window_icon(self, cv, shape, rect, col, a, width, fill_col=None, fill_a=0.0):
        x0, y0, w, h = rect
        u = np.linspace(0, 1, 48)
        pts = list(zip(x0 + u * w, y0 + h - window_shape(shape, u) * h))
        x, y = cv.grid()
        if fill_col is not None:
            under = np.interp(x - x0, u * w, window_shape(shape, u) * h, left=-1, right=-1)
            inside = cov(-(np.minimum(y0 + h - y, under - (y0 + h - y)))) * (x >= x0) * (x <= x0 + w)
            cv.over(inside * smooth(y0 + h, y0, y), fill_col, fill_a)
        cv.over(cov(sd_polyline(x, y, pts, width / 2)), col, a)

    # interface ---------------------------------------------------------------------
    def background(self) -> Canvas: ...
    def knob(self, v, bipolar) -> Canvas: ...
    def button(self, shape, on) -> Canvas: ...
    def wave(self, env) -> Canvas: ...
    def playhead(self, p) -> Canvas: ...
    def grains(self, t) -> Canvas: ...
    def level(self, t) -> Canvas: ...


def cloud_particles(n, seed, rings):
    """Deterministic particle set: (r_frac, angle, size, threshold, ring index)."""
    rng = np.random.default_rng(seed)
    out = []
    for k in range(n):
        ring = rng.choice(len(rings), p=[w for _, _, w in rings])
        r0, spread, _ = rings[ring]
        out.append((max(0.0, rng.normal(r0, spread)), rng.uniform(-np.pi, np.pi), rng.uniform(0.6, 1.0),
                    rng.uniform(0, 0.95), ring))
    return out


# ------------------------------------------------------------------ A. Iridescent glass

IRI = [(0.0, "ff2f6bff"), (0.3, "ff19d3c5"), (0.55, "ff1fd08a"), (0.78, "ffe8b74a"), (1.0, "ff9a6bff")]


class Glass(Style):
    key, title = "A", "Iridescent glass"
    palette = {
        "navy_top": "ff070c22", "navy_bottom": "ff03060f", "ink": "ff0c1636", "ink_hi": "ff1d2c5c",
        "cobalt": "ff2f6bff", "teal": "ff19d3c5", "emerald": "ff1fd08a", "gold": "ffe8b74a", "violet": "ff9a6bff",
        "caption": "ff7f90bf", "name": "ffa3b4dc", "value": "fff3f7ff", "track": "1effffff",
    }
    name_ts = TextStyle("Titillium Web", "SemiBold", 24, "ffa3b4dc", case="Upper Case")
    value_ts = TextStyle("Titillium Web", "Light", 42, "fff3f7ff")
    source_ts = TextStyle("Titillium Web", "Light", 46, "fff3f7ff")
    focus = ("0f19d3c5", "9919d3c5")
    baked_fonts = {"wordmark": "Michroma 40, tracking 9", "brand/captions": "Michroma 11-12, tracking 5",
                   "button captions": "Space Grotesk Medium 11"}

    def background(self):
        W, H = TAB_W, TAB_H
        x, y = grid(W, H)
        cv = Canvas(W, H, ramp(y / H, [(0, self.palette["navy_top"]), (1, self.palette["navy_bottom"])]))
        for bx, by, r, col, k in [(1060, 60, 430, "cobalt", 0.40), (860, 640, 360, "teal", 0.26),
                                  (120, 660, 400, "violet", 0.22), (430, -60, 330, "emerald", 0.12),
                                  (1250, 600, 260, "gold", 0.16), (300, 300, 260, "cobalt", 0.10)]:
            d = np.hypot(x - bx, y - by) / r
            cv.add(np.exp(-d * d * 2.2), self.c(col), k)
        # peacock-eye barbs: 1 px rays swirling round an off-panel eye
        ex, ey = CLOUD[0] + CLOUD[2] / 2, CLOUD[1] + CLOUD[3] / 2
        dx, dy = x - ex, y - ey
        r = np.hypot(dx, dy) + 1e-3
        sw = np.arctan2(dy, dx) + 0.42 * np.log(r / 90)
        rays = cov(np.abs(np.sin(sw * 40)) / 40 * r - 0.45)
        cv.add(rays * smooth(150, 260, r) * np.exp(-r / 700), ramp(np.clip(r / 900, 0, 1), IRI), 0.10)
        # frosted glass panels
        base = cv.px.copy()
        frosted = blur(base, 16)
        panels = list(COLS) + [VIZ]
        for rect in panels:
            sh = blur(cov(sd_rect(x, y - 10, rect, 24)), 14)
            cv.over(sh, BLACK, 0.5)
        for rect in panels:
            d = sd_rect(x, y, rect, 24)
            m = cov(d)
            tint = frosted[..., :3] * 1.25 + self.c("ink_hi") * 0.12 + 0.018
            cv.over(m, tint)
            ry, rh = rect[1], rect[3]
            cv.add(m * smooth(ry + rh * 0.5, ry, y), WHITE, 0.035)
            rim = cov(np.abs(d + 1.0) - 0.7)
            t = np.clip((y - ry) / rh, 0, 1)
            cv.over(rim * (0.34 - 0.26 * t), ramp(t, [(0, "ffffffff"), (1, "ff8aa2e8")]))
        # grain for the frosted feel (and dither for the blobs)
        cv.px[..., :3] += (np.random.default_rng(3).standard_normal((H, W, 1)).astype(np.float32) * 0.006)
        # column headers
        for g, (title, _) in enumerate(GROUPS):
            gx, gy, gw, _ = COLS[g]
            self.text(cv, title, "michroma", 13, gx + 20, gy + 30, self.c("value"), 0.92, tracking=4)
            self.text(cv, "AB"[g], "michroma", 12, gx + gw - 20, gy + 30, self.c("caption"), 0.8, anchor="rs")
            hx = np.clip((x - gx - 20) / (gw - 40), 0, 1)
            cv.over(cov(np.abs(y - gy - HEAD_H) - 0.5) * (x > gx + 20) * (x < gx + gw - 20) * (1 - hx) ** 1.2,
                    ramp(hx, IRI), 0.55)
            for i in range(4):
                kx, ky = knob_xy(g, i)
                cx, cy = kx + KNOB / 2, ky + KNOB / 2
                cv.over(blur(cov(np.hypot(x - cx, y - cy - 5) - 44), 7), BLACK, 0.55)
                cv.over(cov(np.abs(np.hypot(x - cx, y - cy) - 56) - 0.5), WHITE, 0.05)
        # viz panel: brand, wordmark, wells, captions
        vx = WAVE[0]
        self.text(cv, "PEACOCK", "michroma", 11, vx, 40, self.c("caption"), 0.9, tracking=6)
        wm = text_mask(W, H, "PLUME", font("michroma", 40), vx - 2, 86, tracking=9)
        iri = ramp(np.clip((x - vx) / 330, 0, 1), IRI)
        cv.glow(wm, iri, 9, 0.55)
        cv.over(wm, iri * 0.55 + 0.45)
        self.text(cv, "GRANULAR SYNTHESIZER", "michroma", 9, WAVE[0] + WAVE[2], 40, self.c("caption"), 0.7,
                  tracking=3, anchor="rs")
        wr = (WAVE[0] - 10, WAVE[1] - 10, WAVE[2] + 20, WAVE[3] + 20)
        dw = sd_rect(x, y, wr, 16)
        cv.over(cov(dw), self.c("navy_bottom"), 0.55)
        cv.over(cov(dw) * smooth(wr[1] + 14, wr[1], y), BLACK, 0.35)
        cv.over(cov(np.abs(dw + 0.8) - 0.6), WHITE, 0.10)
        inwave = (x > WAVE[0]) & (x < WAVE[0] + WAVE[2]) & (y > WAVE[1]) & (y < WAVE[1] + WAVE[3])
        for k in range(1, 16):
            cv.over(cov(np.abs(x - WAVE[0] - k * WAVE[2] / 16) - 0.5) * inwave, WHITE, 0.035)
        cv.over(cov(np.abs(y - WAVE[1] - WAVE[3] / 2) - 0.5) * inwave, WHITE, 0.07)
        for cap, cy in (("WINDOW", BTN_Y - 14), ("OUTPUT", LEVEL[1] - 14), ("SOURCE", SOURCE_LABEL[1] - 6)):
            self.text(cv, cap, "michroma", 11, vx, cy, self.c("caption"), 0.9, tracking=5)
        lx, ly, lw, lh = LEVEL
        dl = sd_rect(x, y, (lx - 3, ly - 3, lw + 6, lh + 6), (lh + 6) / 2)
        cv.over(cov(dl), BLACK, 0.4)
        cv.over(cov(np.abs(dl + 0.8) - 0.6), WHITE, 0.09)
        sx, sy, sw, sh = SOURCE_LABEL
        cv.over(cov(np.abs(y - sy - sh - 6) - 0.5) * (x > sx) * (x < sx + sw + 34) * (1 - np.clip((x - sx) / (sw + 34), 0, 1)),
                WHITE, 0.25)
        chev = [(sx + sw + 12, sy + sh / 2 - 4), (sx + sw + 20, sy + sh / 2 + 4), (sx + sw + 28, sy + sh / 2 - 4)]
        cv.over(cov(sd_polyline(x, y, chev, 1.2)), self.c("teal"), 0.9)
        self.text(cv, "8 VOICES  ·  64 GRAINS  ·  4 WINDOWS", "grotesk:Medium", 11, sx, sy + sh + 30,
                  self.c("caption"), 0.65, tracking=1.5)
        ccx, ccy, cr = CLOUD[0] + CLOUD[2] / 2, CLOUD[1] + CLOUD[3] / 2, CLOUD[2] / 2 - 4
        rc = np.hypot(x - ccx, y - ccy)
        cv.over(cov(rc - cr), BLACK, 0.35)
        cv.over(cov(np.abs(rc - cr) - 0.6), WHITE, 0.10)
        for rr in (cr * 0.33, cr * 0.66):
            cv.over(cov(np.abs(rc - rr) - 0.5), WHITE, 0.045)
        a = np.arctan2(y - ccy, x - ccx)
        ticks = cov(np.abs(np.sin(a * 36)) / 36 * rc - 0.6) * (rc > cr + 5) * (rc < cr + 11)
        cv.over(ticks, WHITE, 0.16)
        self.text(cv, "GRAIN CLOUD", "michroma", 9, CLOUD[0] + CLOUD[2] - 4, CLOUD[1] + CLOUD[3] + 2,
                  self.c("caption"), 0.7, tracking=3, anchor="rs")
        return cv

    def knob(self, v, bipolar):
        cv = Canvas(KNOB, KNOB)
        x, y = grid(KNOB, KNOB, KNOB / 2, KNOB / 2)
        r = np.hypot(x, y)
        R, w = 46, 7
        cv.over(cov(sd_arc(x, y, R, w + 2, -KNOB_SWEEP, KNOB_SWEEP)), BLACK, 0.35)
        cv.over(cov(sd_arc(x, y, R, w, -KNOB_SWEEP, KNOB_SWEEP)), WHITE, 0.08)
        a0, a1 = arc_span(v, bipolar)
        tcol = ramp(np.clip((ang(x, y) + KNOB_SWEEP) / (2 * KNOB_SWEEP), 0, 1), IRI)
        if a1 - a0 > 1e-3:
            arc = cov(sd_arc(x, y, R, w, a0, a1))
            cv.glow(arc, tcol, 4.0, 0.9)
            cv.over(arc, tcol * 0.8 + 0.2)
        if bipolar:
            cv.over(cov(sd_capsule(x, y, 0, -R - 7, 0, -R + 7, 1.0)), WHITE, 0.7)
        # glass body
        body = cov(r - 36)
        cv.over(body, ramp(np.clip((y + 36) / 72, 0, 1), [(0, "ff22336a"), (0.55, "ff0e1838"), (1, "ff070c1e")]))
        rimt = np.clip((y + 36) / 72, 0, 1)
        cv.over(cov(np.abs(r - 35.3) - 0.7), WHITE, 1.0 * (0.45 - 0.38 * rimt))
        spec = blur(cov(np.hypot((x + 9) / 1.6, y + 19) - 9), 3)
        cv.add(spec * body, WHITE, 0.20)
        film = ramp(np.clip((ang(x, y) + np.pi) / (2 * np.pi), 0, 1), IRI)
        cv.add(np.exp(-((r - 33.5) / 2.2) ** 2) * body, film, 0.28)
        cv.add(cov(np.abs(r - 31) - 0.4) * body, film, 0.10)
        # value bead on the arc and pointer dot in the body
        a = knob_angle(v)
        hc = ramp(np.float32(v), IRI)
        bx, by = polar(R, a)
        bead = cov(np.hypot(x - bx, y - by) - 5.2)
        cv.glow(bead, hc, 5, 1.1)
        cv.over(bead, WHITE)
        px, py = polar(25, a)
        dot = cov(np.hypot(x - px, y - py) - 3.4)
        cv.glow(dot, hc, 3, 0.9)
        cv.over(dot, hc * 0.4 + 0.6)
        return cv

    def button(self, shape, on):
        cv = Canvas(BTN_W, BTN_H)
        x, y = cv.grid()
        rect = (2, 2, BTN_W - 4, BTN_H - 4)
        d = sd_rect(x, y, rect, 14)
        m = cov(d)
        if on:
            cv.over(m, ramp(np.clip(x / BTN_W, 0, 1), [(0, "ff123a6a"), (0.5, "ff0e4a55"), (1, "ff2a2a6a")]), 0.9)
            cv.add(m * blur(cov(np.hypot(x - BTN_W / 2, y - BTN_H * 0.9) - 18), 10), self.c("teal"), 0.45)
            cv.over(cov(np.abs(d + 1) - 0.9), ramp(np.clip((x + y) / (BTN_W + BTN_H), 0, 1), IRI), 0.95)
        else:
            cv.over(m, WHITE, 0.04)
            cv.over(cov(np.abs(d + 1) - 0.6), WHITE, 0.14)
        icon = (14, 12, BTN_W - 28, 22)
        col = WHITE if on else self.c("name")
        self.window_icon(cv, shape, icon, col, 1.0 if on else 0.55, 2.0, self.c("teal"), 0.35 if on else 0.0)
        self.text(cv, shape.upper(), "grotesk:Medium", 11, BTN_W / 2, BTN_H - 12, col, 0.95 if on else 0.5,
                  tracking=1.2, anchor="ms")
        return cv

    def wave(self, env):
        W, H = WAVE[2], WAVE[3]
        cv = Canvas(W, H)
        x, y = cv.grid()
        if env.max() <= 0:
            cv.over(cov(np.abs(y - H / 2) - 0.6), WHITE, 0.25)
            return cv
        e = np.interp(x[0], np.arange(W) + 0.5, env)[None, :] * (H / 2 - 6)
        d = np.abs(y - H / 2) - e
        m = cov(d)
        col = ramp(np.clip(x / W, 0, 1), IRI)
        vfade = 1 - 0.55 * np.clip(np.abs(y - H / 2) / (H / 2), 0, 1)
        cv.glow(m, col, 5, 0.35)
        cv.over(m * vfade, col * 0.75 + 0.1, 0.8)
        cv.over(cov(np.abs(d + 0.5) - 0.7), col * 0.4 + 0.6, 0.65)
        return cv

    def playhead(self, p):
        W, H = WAVE[2], WAVE[3]
        cv = Canvas(W, H)
        x, y = cv.grid()
        px = 3 + p * (W - 6)
        line = cov(np.abs(x - px) - 0.9) * (0.35 + 0.65 * (1 - np.abs(y - H / 2) / (H / 2)) ** 0.5)
        cv.glow(line, self.c("teal"), 6, 1.4)
        cv.over(line, WHITE)
        for yy in (2.5, H - 2.5):
            dm = cov(np.abs(x - px) + np.abs(y - yy) - 4)
            cv.over(dm, WHITE)
        return cv

    def grains(self, t):
        S = CLOUD[2]
        cv = Canvas(S, S)
        x, y = grid(S, S, S / 2, S / 2)
        r = np.hypot(x, y)
        R = S / 2 - 8
        life = 0.25 + 0.75 * t
        lens = R * 0.86
        cv.over(cov(r - lens), ramp(np.clip((y + lens) / (2 * lens), 0, 1), [(0, "ff1c2d66"), (1, "ff050a1a")]), 0.6)
        hue = ramp(np.clip((ang(x, y) + np.pi) / (2 * np.pi), 0, 1), IRI)
        cv.add(np.exp(-((r - lens) / (R * 0.035)) ** 2), hue, 0.35 + 0.4 * t)
        cv.add(np.exp(-(r / (R * 0.42)) ** 2), self.c("cobalt"), 0.45 * life)
        cv.add(np.exp(-(r / (R * 0.16)) ** 2), self.c("teal"), 0.55 * life)
        acc = np.zeros((S, S, 3), np.float32)
        for px, py, size, thr, col in self._particles:
            on = float(smooth(thr, thr + 0.06, t))
            if on <= 0:
                continue
            splat(acc, S / 2 + px * R, S / 2 + py * R, 0.6 + 0.9 * size, col * on * 1.1)
            if size > 0.95:
                for s_ in np.linspace(-7, 7, 15):
                    w_ = col * on * 0.14 * (1 - abs(s_) / 8)
                    splat(acc, S / 2 + px * R + s_, S / 2 + py * R, 0.5, w_)
                    splat(acc, S / 2 + px * R, S / 2 + py * R + s_, 0.5, w_)
        glow = blur(acc, 5)
        cv.px[..., :3] += acc * 0.95 + glow * 1.4
        cv.px[..., 3] = 1 - (1 - cv.px[..., 3]) * (1 - np.clip((acc + glow).max(-1), 0, 1))
        a = ang(x, y)
        spec = np.exp(-((r - lens * 0.9) / 2.5) ** 2) * np.exp(-((a + 0.9) / 0.45) ** 2)
        cv.add(spec, WHITE, 0.45)
        cv.over(cov(r - R * 0.07), self.c("navy_bottom"), 0.9 * (1 - 0.6 * t))
        return cv

    @property
    def _particles(self):
        if not hasattr(self, "_p"):
            rng = np.random.default_rng(21)
            pts = []
            for k in range(260):
                arm = k % 2
                s_ = rng.uniform(0.08, 1.0) ** 0.8
                a = arm * np.pi + s_ * 4.4 + rng.normal(0, 0.22)
                rad = 0.06 + 0.72 * s_ + rng.normal(0, 0.03)
                pts.append((rad * math.cos(a), rad * math.sin(a), rng.uniform(0.5, 1.0) if rng.uniform() < 0.97 else 0.99,
                            rng.uniform(0, 0.95), ramp(np.float32(min(s_ * 1.1, 1)), IRI) * 0.6 + 0.4))
            self._p = pts
        return self._p

    def level(self, t):
        lx, ly, lw, lh = LEVEL
        cv = Canvas(lw, lh)
        x, y = cv.grid()
        fw = max(t * (lw - 8), 0)
        if fw > 1:
            d = sd_rect(x, y, (4, 4, fw, lh - 8), (lh - 8) / 2)
            col = ramp(np.clip(x / lw, 0, 1), IRI)
            cv.glow(cov(d), col, 4, 0.8)
            cv.over(cov(d), col * 0.75 + 0.25)
            cv.add(cov(d) * smooth(lh / 2, 4, y), WHITE, 0.25)
        return cv


# ------------------------------------------------------------------ B. Neon vector HUD

class Hud(Style):
    key, title = "B", "Neon vector HUD"
    palette = {"void": "ff040507", "lift": "ff0b0e13", "line": "ffffffff", "accent": "ffff5a1f",
               "accent_hot": "ffffb08a", "dim": "ff6c7684", "name": "ff8f99a8", "value": "ffffffff"}
    name_ts = TextStyle("Roboto", "Bold", 19, "ff8f99a8", case="Upper Case")
    value_ts = TextStyle("Roboto", "Light", 40, "ffffffff")
    source_ts = TextStyle("Roboto", "Light", 44, "ffffffff")
    focus = ("14ff5a1f", "ccff5a1f")
    baked_fonts = {"wordmark": "Orbitron Bold 34, tracking 8", "HUD micro text": "Share Tech Mono 11-13",
                   "captions": "Rajdhani SemiBold 14, tracking 3"}
    SEGS = 36

    def frame(self, cv, rect, x, y, a=1.0, corner=16, cut=0):
        rx, ry, rw, rh = rect
        edge = cov(np.abs(sd_rect(x, y, rect)) - 0.5)
        cv.over(edge, WHITE, 0.14 * a)
        inx = (x < rx + corner) | (x > rx + rw - corner)
        iny = (y < ry + corner) | (y > ry + rh - corner)
        cv.over(edge * (inx & iny), WHITE, 0.75 * a)

    def background(self):
        W, H = TAB_W, TAB_H
        x, y = grid(W, H)
        cv = Canvas(W, H, rgb(self.palette["void"]))
        cv.add(np.exp(-((x - 900) ** 2 + (y - 300) ** 2) / (2 * 420 ** 2)), self.c("lift"), 0.9)
        dots = cov(np.hypot((x % 16) - 8, (y % 16) - 8) - 0.7)
        cv.add(dots, WHITE, 0.07)
        cv.px[..., :3] *= (1 - 0.18 * ((np.floor(y) % 3) == 0))[..., None]
        accent = self.c("accent")
        for g, (title, ctrls) in enumerate(GROUPS):
            rect = COLS[g]
            gx, gy, gw, gh = rect
            cv.over(cov(sd_rect(x, y, rect)), self.c("void"), 0.72)
            self.frame(cv, rect, x, y)
            cv.over(cov(sd_rect(x, y, (gx + 14, gy + 16, 8, 8))), accent)
            self.text(cv, title, "rajdhani:SemiBold", 17, gx + 30, gy + 27, WHITE, 0.95, tracking=3)
            self.text(cv, f"GRP-{'AB'[g]} // QL 1-4", "mono", 12, gx + gw - 14, gy + 27, self.c("dim"), 0.9, anchor="rs")
            cv.over(cov(np.abs(y - gy - HEAD_H) - 0.5) * (x > gx) * (x < gx + gw), WHITE, 0.14)
            for i in range(4):
                sx, sy, sw, sh = slot_rect(g, i)
                if i:
                    cv.over(cov(np.abs(y - sy) - 0.5) * (x > sx + 14) * (x < sx + sw - 14) * ((x // 4) % 2 == 0), WHITE, 0.10)
                self.text(cv, f"{i + 1:02d}", "mono", 11, sx + sw - 12, sy + 18, self.c("dim"), 0.8, anchor="rs")
        vx, vy, vw, vh = VIZ
        cv.over(cov(sd_rect(x, y, VIZ)), self.c("void"), 0.55)
        self.frame(cv, VIZ, x, y)
        wx = WAVE[0]
        wm = text_mask(W, H, "PLUME", font("orbitron:Bold", 34), wx, 82, tracking=8)
        cv.over(wm, WHITE)
        wmw = text_width("PLUME", font("orbitron:Bold", 34), 8)
        cv.over(cov(sd_rect(x, y, (wx + wmw + 12, 56, 4, 26))), accent)
        cv.over(cov(sd_rect(x, y, (wx + wmw + 20, 56, 4, 26))), accent, 0.45)
        self.text(cv, "PEACOCK", "mono", 13, wx, 38, accent, 1.0, tracking=4)
        self.text(cv, "GRANULAR ENGINE  /  POLY 8  /  44.1 KHZ", "mono", 12, WAVE[0] + WAVE[2], 38, self.c("dim"),
                  0.9, anchor="rs")
        # waveform box with rulers
        wr = (WAVE[0] - 6, WAVE[1] - 6, WAVE[2] + 12, WAVE[3] + 12)
        self.frame(cv, wr, x, y, 0.9, corner=10)
        for k in range(0, 41):
            tx = WAVE[0] + k * WAVE[2] / 40
            L = 7 if k % 5 == 0 else 3
            for yy, sgn in ((wr[1], 1), (wr[1] + wr[3], -1)):
                seg = cov(np.abs(x - tx) - 0.5) * (sgn * (y - yy) > 0) * (sgn * (y - yy) < L)
                cv.over(seg, WHITE, 0.45 if k % 5 == 0 else 0.22)
        for k in range(0, 9):
            self.text(cv, f"{k * 12.5:.0f}", "mono", 10, WAVE[0] + k * WAVE[2] / 8, wr[1] + wr[3] + 16,
                      self.c("dim"), 0.75, anchor="ms")
        cv.over(cov(np.abs(y - WAVE[1] - WAVE[3] / 2) - 0.5) * (x > WAVE[0]) * (x < WAVE[0] + WAVE[2]) * ((x // 3) % 2 == 0),
                WHITE, 0.2)
        for cap, cy in (("WINDOW", BTN_Y - 14), ("OUTPUT", LEVEL[1] - 14), ("SOURCE", SOURCE_LABEL[1] - 6)):
            cv.over(cov(sd_rect(x, y, (wx, cy - 9, 3, 10))), accent)
            self.text(cv, cap, "rajdhani:SemiBold", 15, wx + 10, cy, WHITE, 0.85, tracking=3)
        lx, ly, lw, lh = LEVEL
        self.frame(cv, (lx - 4, ly - 4, lw + 8, lh + 8), x, y, 0.8, corner=6)
        for k, lab in ((0, "-inf"), (0.5, "-12"), (0.83, "-3"), (1, "0")):
            self.text(cv, lab, "mono", 10, lx + k * lw, ly + lh + 18, self.c("dim"), 0.8, anchor="ms")
        sx, sy, sw, sh = SOURCE_LABEL
        self.frame(cv, (sx - 6, sy - 2, sw + 52, sh + 4), x, y, 0.8, corner=8)
        cv.over(cov(sd_polyline(x, y, [(sx + sw + 22, sy + sh / 2 - 5), (sx + sw + 30, sy + sh / 2 + 4),
                                         (sx + sw + 38, sy + sh / 2 - 5)], 1.0)), accent)
        self.text(cv, "SRC 01/12  ·  MONO  ·  WRAP", "mono", 11, sx, sy + sh + 24, self.c("dim"), 0.8)
        # radar scope
        ccx, ccy = CLOUD[0] + CLOUD[2] / 2, CLOUD[1] + CLOUD[3] / 2
        R = CLOUD[2] / 2 - 26
        rc = np.hypot(x - ccx, y - ccy)
        cv.over(cov(rc - R - 1), self.c("void"), 0.8)
        for rr, a in ((R, 0.5), (R * 0.75, 0.16), (R * 0.5, 0.16), (R * 0.25, 0.16)):
            cv.over(cov(np.abs(rc - rr) - 0.5), WHITE, a)
        cross = cov(np.abs(x - ccx) - 0.5) + cov(np.abs(y - ccy) - 0.5)
        cv.over(np.clip(cross, 0, 1) * (rc < R) * ((rc // 4) % 2 == 0), WHITE, 0.16)
        a = np.arctan2(y - ccy, x - ccx)
        for div, r0, r1, al in ((72, R + 3, R + 7, 0.3), (8, R + 3, R + 12, 0.7)):
            t = cov(np.abs(np.sin(a * div / 2)) / (div / 2) * rc - 0.6) * (rc > r0) * (rc < r1)
            cv.over(t, WHITE, al)
        self.text(cv, "GRN/SCOPE", "mono", 11, CLOUD[0] + 2, CLOUD[1] + CLOUD[3] - 2, self.c("dim"), 0.9)
        self.text(cv, "FS 32 GRN", "mono", 11, CLOUD[0] + CLOUD[2] - 2, CLOUD[1] + CLOUD[3] - 2, self.c("dim"), 0.9,
                  anchor="rs")
        # knob reticle seats
        for g in range(2):
            for i in range(4):
                kx, ky = knob_xy(g, i)
                cx, cy = kx + KNOB / 2, ky + KNOB / 2
                for sxn in (-1, 1):
                    for syn in (-1, 1):
                        bx, by = cx + sxn * 58, cy + syn * 58
                        seg = cov(sd_capsule(x, y, bx, by, bx - sxn * 7, by, 0.5)) + cov(sd_capsule(x, y, bx, by, bx, by - syn * 7, 0.5))
                        cv.over(np.clip(seg, 0, 1), WHITE, 0.3)
        return cv

    def _segments(self):
        if not hasattr(self, "_seg"):
            x, y = grid(KNOB, KNOB, KNOB / 2, KNOB / 2)
            R, w = 44, 9
            span = 2 * KNOB_SWEEP / self.SEGS
            ring = cov(np.abs(np.hypot(x, y) - R) - w / 2)
            a = ang(x, y)
            segs = []
            for k in range(self.SEGS):
                c = -KNOB_SWEEP + (k + 0.5) * span
                gap = (span / 2 - np.abs(a - c)) * np.hypot(x, y) - 1.1
                segs.append(ring * np.clip(gap + 0.5, 0, 1))
            ticks = np.zeros_like(ring)
            for k in range(28):
                ta = -KNOB_SWEEP + k * 2 * KNOB_SWEEP / 27
                major = k % 9 == 0
                p0, p1 = polar(52, ta), polar(58 if major else 55, ta)
                ticks = np.maximum(ticks, cov(sd_capsule(x, y, *p0, *p1, 0.6)) * (0.6 if major else 0.25))
            self._seg = (segs, ticks, span)
        return self._seg

    def knob(self, v, bipolar):
        cv = Canvas(KNOB, KNOB)
        x, y = grid(KNOB, KNOB, KNOB / 2, KNOB / 2)
        segs, ticks, span = self._segments()
        cv.over(ticks, WHITE)
        a0, a1 = arc_span(v, bipolar)
        lit = np.zeros_like(ticks)
        head = np.zeros_like(ticks)
        head_k = None
        for k, m in enumerate(segs):
            s0 = -KNOB_SWEEP + k * span
            amt = np.clip((min(a1, s0 + span) - max(a0, s0)) / span, 0, 1)
            if amt > 0.02:
                lit += m * amt
                if bipolar and a1 <= 0:
                    head_k = k if head_k is None else head_k
                else:
                    head_k = k
            cv.over(m, WHITE, 0.09)
        if head_k is not None and (a1 - a0) > 0.01:
            head = segs[head_k] * np.clip(lit, 0, 1)
        cv.glow(lit, self.c("accent"), 3.5, 1.0)
        cv.over(lit, self.c("accent"))
        cv.over(head, self.c("accent_hot"))
        if bipolar:
            p0, p1 = polar(36, 0), polar(58, 0)
            cv.over(cov(sd_capsule(x, y, *p0, *p1, 0.8)), WHITE, 0.9)
        r = np.hypot(x, y)
        cv.over(cov(np.abs(r - 31) - 0.6), WHITE, 0.3)
        a = knob_angle(v)
        p0, p1 = polar(9, a), polar(30, a)
        cv.over(cov(sd_capsule(x, y, *p0, *p1, 1.3)), WHITE)
        cv.over(cov(np.abs(r - 4) - 0.6), WHITE, 0.5)
        return cv

    def button(self, shape, on):
        cv = Canvas(BTN_W, BTN_H)
        x, y = cv.grid()
        rect = (1, 1, BTN_W - 2, BTN_H - 2)
        if on:
            cv.over(cov(sd_rect(x, y, rect)), self.c("accent"), 0.16)
            cv.over(cov(np.abs(sd_rect(x, y, rect)) - 0.75), self.c("accent"))
            cv.over(cov(sd_rect(x, y, (BTN_W - 10, 5, 5, 5))), self.c("accent"))
        else:
            self.frame(cv, rect, x, y, 0.8, corner=8)
        col = self.c("accent") if on else WHITE
        self.window_icon(cv, shape, (13, 12, BTN_W - 26, 22), col, 1.0 if on else 0.5, 1.6)
        self.text(cv, shape.upper(), "rajdhani:SemiBold", 14, BTN_W / 2, BTN_H - 11, WHITE if on else self.c("dim"),
                  1.0, tracking=1.5, anchor="ms")
        return cv

    def wave(self, env):
        W, H = WAVE[2], WAVE[3]
        cv = Canvas(W, H)
        x, y = cv.grid()
        if env.max() <= 0:
            cv.over(cov(np.abs(y - H / 2) - 0.5) * ((x // 6) % 2 == 0), WHITE, 0.4)
            return cv
        col_x = np.floor(x / 4) * 4 + 1.5
        e = np.interp(col_x[0], np.arange(W) + 0.5, env)[None, :] * (H / 2 - 4)
        bar = cov(np.abs(y - H / 2) - e) * cov(np.abs(x - col_x) - 1.0)
        cv.over(bar, WHITE, 0.62)
        peak = cov(np.abs(np.abs(y - H / 2) - e) - 0.8) * cov(np.abs(x - col_x) - 1.0)
        cv.over(peak, WHITE, 0.9)
        return cv

    def playhead(self, p):
        W, H = WAVE[2], WAVE[3]
        cv = Canvas(W, H)
        x, y = cv.grid()
        px = 6 + p * (W - 12)
        acc = self.c("accent")
        cv.over(cov(np.abs(x - px) - 3) * 1.0, acc, 0.12)
        line = cov(np.abs(x - px) - 0.6)
        cv.glow(line, acc, 3, 0.8)
        cv.over(line, acc)
        for yy, s in ((0, 1), (H, -1)):
            tri = cov(np.maximum(np.abs(x - px) * 0.9 + s * (y - yy) - 7, -s * (y - yy)))
            cv.over(tri, acc)
        return cv

    def grains(self, t):
        S = CLOUD[2]
        cv = Canvas(S, S)
        x, y = grid(S, S, S / 2, S / 2)
        R = S / 2 - 26
        r = np.hypot(x, y)
        acc = self.c("accent")
        # density gauge: segmented ring outside the scope
        a = ang(x, y)
        n = 48
        span = 2 * np.pi / n
        k = np.floor((a + np.pi) / span)
        frac = (a + np.pi) / span - k
        seg = cov(np.abs(r - (R + 18)) - 3) * np.clip((np.minimum(frac, 1 - frac) * span * r - 1.0) + 0.5, 0, 1)
        lit = ((k + 0.5) / n) <= t
        cv.over(seg * ~lit, WHITE, 0.10)
        cv.glow(seg * lit, acc, 3, 0.8)
        cv.over(seg * lit, acc)
        # blips
        for rf, an, size, thr, ring in self._blips:
            on = float(smooth(thr, thr + 0.05, t))
            if on <= 0:
                continue
            bx, by = rf * R * math.cos(an), rf * R * math.sin(an)
            s = 2.0 + 1.6 * size
            if ring == 0:
                m = cov(sd_box(x - bx, y - by, s, s))
                cv.glow(m, acc, 2.5, 0.8 * on)
                cv.over(m, acc, on)
            else:
                m = np.maximum(cov(sd_box(x - bx, y - by, s + 2, 0.6)), cov(sd_box(x - bx, y - by, 0.6, s + 2)))
                cv.over(m, WHITE, 0.8 * on)
        # sweep wedge gives the scope a live read-out of activity
        sweep = np.clip(1 - ((a - 0.9) % (2 * np.pi)) / 1.2, 0, 1) * (r < R)
        cv.add(sweep ** 2, acc, 0.10 * (0.3 + t))
        return cv

    @property
    def _blips(self):
        if not hasattr(self, "_b"):
            self._b = cloud_particles(70, 5, [(0.35, 0.2, 0.6), (0.6, 0.22, 0.4)])
        return self._b

    def level(self, t):
        lx, ly, lw, lh = LEVEL
        cv = Canvas(lw, lh)
        x, y = cv.grid()
        n = 38
        sw = lw / n
        k = np.floor(x / sw)
        m = cov(np.abs(x - (k + 0.5) * sw) - (sw / 2 - 1.5)) * cov(np.abs(y - lh / 2) - (lh / 2 - 3))
        lit = (k + 0.5) / n <= t
        hot = (k + 0.5) / n > 0.83
        cv.over(m * ~lit, WHITE, 0.08)
        cv.glow(m * lit, self.c("accent"), 2.5, 0.6)
        cv.over(m * lit * ~hot, WHITE, 0.92)
        cv.over(m * lit * hot, self.c("accent"))
        return cv


# ------------------------------------------------------------------ C. Bioluminescent organic

BIO = [(0.0, "ff1fe6d6"), (0.5, "ff3aa8ff"), (1.0, "ffa06bff")]


class Bio(Style):
    key, title = "C", "Bioluminescent organic"
    palette = {"abyss": "ff01040a", "deep": "ff04111c", "cyan": "ff2ef2e0", "aqua": "ff3aa8ff",
               "violet": "ffa06bff", "gold": "ffe2b866", "pupil": "ff050a1e", "name": "ff72c3bb", "value": "ffe8fffb"}
    name_ts = TextStyle("Titillium Web", "Regular", 24, "ff72c3bb")
    value_ts = TextStyle("Titillium Web", "Light", 42, "ffe8fffb")
    source_ts = TextStyle("Titillium Web", "Light", 46, "ffe8fffb")
    focus = ("0c2ef2e0", "802ef2e0")
    baked_fonts = {"wordmark": "Exo 2 ExtraLight 54, tracking 6 (lower case)",
                   "captions": "Exo 2 Regular 12, tracking 5", "button captions": "Exo 2 Medium 11"}

    def background(self):
        W, H = TAB_W, TAB_H
        x, y = grid(W, H)
        cv = Canvas(W, H, ramp(y / H, [(0, self.palette["deep"]), (1, self.palette["abyss"])]))
        n1, n2 = fbm(W, H, 4), fbm(W, H, 9)
        ccx, ccy = CLOUD[0] + CLOUD[2] / 2, CLOUD[1] + CLOUD[3] / 2
        eye = np.exp(-((x - ccx) ** 2 + (y - ccy) ** 2) / (2 * 300 ** 2))
        cv.add((n1 ** 2) * (0.35 + 0.65 * eye), self.c("cyan"), 0.10)
        cv.add((n2 ** 3) * np.exp(-((x - 150) ** 2 + (y - 600) ** 2) / (2 * 380 ** 2)), self.c("violet"), 0.22)
        cv.add(eye, self.c("aqua"), 0.07)
        # feather barbs radiating round the grain-cloud eye, and the rachis
        dx, dy = x - ccx, y - ccy
        r = np.hypot(dx, dy) + 1e-3
        sw = np.arctan2(dy, dx) + 0.55 * np.log(r / 120) + 0.05 * np.sin(r / 30)
        k = 56
        barbs = cov(np.abs(np.sin(sw * k / 2)) / (k / 2) * r - 0.4)
        reach = smooth(180, 210, r) * (1 - smooth(260, 520 + 140 * n1, r))
        bcol = ramp(np.clip((r - 180) / 340, 0, 1), BIO)
        cv.add(barbs * reach, bcol, 0.16)
        cv.glow(barbs * reach, bcol, 3, 0.18)
        # plankton
        rng = np.random.default_rng(12)
        acc = np.zeros((H, W, 3), np.float32)
        for _ in range(520):
            px, py = rng.uniform(0, W), rng.uniform(0, H)
            depth = rng.uniform()
            col = ramp(np.float32(rng.uniform()), BIO) * (0.5 + 0.5 * rng.uniform())
            damp = 0.35 if px < COLS[1][0] + COLS[1][2] + 6 else 1.0
            splat(acc, px, py, 0.6 + 2.6 * depth ** 3, col * damp * (0.9 - 0.6 * depth))
        cv.px[..., :3] += acc
        # soft pools behind the groups, outlined by a faint luminous edge
        for g, (title, _) in enumerate(GROUPS):
            rect = COLS[g]
            gx, gy, gw, gh = rect
            d = sd_rect(x, y, rect, 30)
            cv.over(blur(cov(d), 10), self.c("abyss"), 0.72)
            edge = cov(np.abs(d) - 0.5) * (0.5 + 0.5 * smooth(gy + gh, gy, y))
            cv.add(edge, self.c("cyan"), 0.10)
            self.text(cv, title.lower(), "exo2:Regular", 15, gx + 24, gy + 31, self.c("cyan"), 0.85, tracking=5,
                      glow=4)
            self.text(cv, ("one", "two")[g], "exo2:Light", 12, gx + gw - 22, gy + 31, self.c("name"), 0.6,
                      tracking=2, anchor="rs")
            for i in range(4):
                kx, ky = knob_xy(g, i)
                cx, cy = kx + KNOB / 2, ky + KNOB / 2
                cv.over(blur(cov(np.hypot(x - cx, y - cy) - 50), 8), self.c("abyss"), 0.7)
        # wordmark
        wx = WAVE[0]
        wm = text_mask(W, H, "plume", font("exo2:ExtraLight", 54), wx - 3, 84, tracking=6)
        wcol = ramp(np.clip((x - wx) / 240, 0, 1), BIO)
        cv.glow(wm, wcol, 10, 0.9)
        cv.glow(wm, wcol, 3, 0.6)
        cv.over(wm, wcol * 0.35 + 0.65)
        self.text(cv, "peacock", "exo2:Regular", 13, wx, 30, self.c("name"), 0.9, tracking=8)
        self.text(cv, "granular synthesizer", "exo2:Light", 13, WAVE[0] + WAVE[2], 30, self.c("name"), 0.7,
                  tracking=3, anchor="rs")
        ybase = WAVE[1] + WAVE[3] / 2
        line = cov(np.abs(y - ybase) - 0.5) * smooth(WAVE[0] - 20, WAVE[0] + 60, x) * smooth(WAVE[0] + WAVE[2] + 20, WAVE[0] + WAVE[2] - 60, x)
        cv.add(line, self.c("cyan"), 0.18)
        for cap, cy in (("window", BTN_Y - 14), ("output", LEVEL[1] - 14), ("source", SOURCE_LABEL[1] - 6)):
            self.text(cv, cap, "exo2:Regular", 14, wx, cy, self.c("cyan"), 0.75, tracking=5, glow=3)
        lx, ly, lw, lh = LEVEL
        cv.add(cov(np.abs(y - ly - lh / 2) - 0.5) * (x > lx) * (x < lx + lw), self.c("cyan"), 0.12)
        sx, sy, sw, sh = SOURCE_LABEL
        dots = [(sx + sw + 18 + 7 * k, sy + sh / 2 + 2) for k in range(3)]
        for px, py in dots:
            dm = cov(np.hypot(x - px, y - py) - 1.8)
            cv.glow(dm, self.c("cyan"), 3, 0.8)
            cv.add(dm, self.c("cyan"), 0.8)
        under = cov(np.abs(y - sy - sh - 6) - 0.5) * (x > sx) * (x < sx + sw + 40)
        cv.add(under * (1 - np.clip((x - sx) / (sw + 40), 0, 1)), self.c("cyan"), 0.35)
        self.text(cv, "eight voices · sixty-four grains", "exo2:Light", 13, sx, sy + sh + 30, self.c("name"), 0.7,
                  tracking=1.5)
        return cv

    def _barbs(self):
        if not hasattr(self, "_bb"):
            x, y = grid(KNOB, KNOB, KNOB / 2, KNOB / 2)
            n = 40
            masks = []
            for k in range(n):
                a = -KNOB_SWEEP + k * 2 * KNOB_SWEEP / (n - 1)
                ls = 1 + 0.16 * math.sin(k * 1.7) + 0.08 * math.sin(k * 0.6)
                p0, p1 = polar(38, a + 0.02), polar(38 + 11 * ls, a - 0.06)
                pm = polar(38 + 5, a)
                m = np.maximum(cov(sd_capsule(x, y, *p0, *p1, 0.7)), cov(sd_capsule(x, y, *p0, *pm, 1.25)))
                masks.append((a, m))
            r = np.hypot(x, y)
            core = Canvas(KNOB, KNOB)
            core.add(np.exp(-((r - 22) / 6) ** 2), self.c("cyan"), 0.55)
            core.add(np.exp(-((r - 29) / 3) ** 2), self.c("gold"), 0.22)
            core.over(cov(np.hypot(x * 1.0, (y - 1.5) * 1.12) - 14), self.c("pupil"))
            core.add(cov(np.hypot(x * 1.0, (y - 1.5) * 1.12) - 14) * np.exp(-((r - 12) / 3) ** 2), self.c("aqua"), 0.35)
            self._bb = (masks, core.px)
        return self._bb

    def knob(self, v, bipolar):
        cv = Canvas(KNOB, KNOB)
        x, y = grid(KNOB, KNOB, KNOB / 2, KNOB / 2)
        masks, core = self._barbs()
        a0, a1 = arc_span(v, bipolar)
        lit = np.zeros((KNOB, KNOB, 3), np.float32)
        lum = np.zeros((KNOB, KNOB), np.float32)
        for a, m in masks:
            on = float(smooth(a0 - 0.03, a0 + 0.02, a) * smooth(a1 + 0.03, a1 - 0.02, a)) if a1 - a0 > 0.01 else 0.0
            col = ramp(np.float32((a + KNOB_SWEEP) / (2 * KNOB_SWEEP)), BIO)
            cv.add(m, col, 0.10)
            if on > 0:
                lit += m[..., None] * col * on
                lum += m * on
        cv.px[..., :3] += blur(lit, 3.5) * 1.1
        cv.px[..., 3] = 1 - (1 - cv.px[..., 3]) * (1 - np.clip(blur(lum, 3.5) * 1.1, 0, 1))
        cv.add(lum, WHITE, 0.12)
        cv.px[..., :3] += lit * 0.75
        cv.px[..., 3] = np.maximum(cv.px[..., 3], np.clip(lum, 0, 1))
        # the eye wakes with the value
        life = 0.45 + 0.55 * (abs(v - 0.5) * 2 if bipolar else v)
        cv.px[..., :3] = core[..., :3] * life + cv.px[..., :3] * (1 - core[..., 3:])
        cv.px[..., 3] = core[..., 3] + cv.px[..., 3] * (1 - core[..., 3])
        if bipolar:
            p0, p1 = polar(36, 0), polar(56, 0)
            cv.add(cov(sd_capsule(x, y, *p0, *p1, 0.8)), WHITE, 0.55)
        a = knob_angle(v)
        px, py = polar(30, a)
        drop = cov(np.hypot(x - px, y - py) - 3.6)
        cv.glow(drop, self.c("cyan"), 4, 1.4)
        cv.over(drop, rgb("ffeafffb"))
        return cv

    def button(self, shape, on):
        cv = Canvas(BTN_W, BTN_H)
        x, y = cv.grid()
        d = sd_rect(x, y, (3, 3, BTN_W - 6, BTN_H - 6), 20)
        if on:
            pool = blur(cov(d + 4), 6)
            cv.add(pool, self.c("cyan"), 0.20)
            cv.add(cov(np.abs(d) - 0.6), self.c("cyan"), 0.55)
            cv.glow(cov(np.abs(d) - 0.6), self.c("cyan"), 3, 0.35)
        else:
            cv.add(cov(np.abs(d) - 0.5), self.c("cyan"), 0.14)
        icon = (14, 12, BTN_W - 28, 22)
        if on:
            m = Canvas(BTN_W, BTN_H)
            self.window_icon(m, shape, icon, WHITE, 1.0, 2.0)
            cv.glow(m.px[..., 3], self.c("cyan"), 3, 1.2)
        self.window_icon(cv, shape, icon, rgb("ffeafffb") if on else self.c("name"), 1.0 if on else 0.5, 2.0,
                         self.c("cyan"), 0.25 if on else 0.0)
        self.text(cv, shape.lower(), "exo2:Medium", 12, BTN_W / 2, BTN_H - 12,
                  rgb("ffeafffb") if on else self.c("name"), 1.0 if on else 0.55, tracking=1.2, anchor="ms")
        return cv

    def wave(self, env):
        W, H = WAVE[2], WAVE[3]
        cv = Canvas(W, H)
        x, y = cv.grid()
        if env.max() <= 0:
            cv.add(cov(np.abs(y - H / 2) - 0.6), self.c("cyan"), 0.3)
            return cv
        e = np.interp(x[0], np.arange(W) + 0.5, env)[None, :] * (H / 2 - 8)
        dist = np.abs(y - H / 2)
        m = cov(dist - e)
        col = ramp(np.clip(x / W, 0, 1), BIO)
        body = m * (0.25 + 0.75 * (dist / np.maximum(e, 1)) ** 2)
        cv.glow(m, col, 7, 0.30)
        cv.add(body, col, 0.55)
        cv.add(cov(np.abs(dist - e) - 0.6), col * 0.5 + 0.5, 0.75)
        cv.add(cov(dist - 0.7), WHITE, 0.25)
        return cv

    def playhead(self, p):
        W, H = WAVE[2], WAVE[3]
        cv = Canvas(W, H)
        x, y = cv.grid()
        px = 8 + p * (W - 16)
        beam = np.exp(-((x - px) / 9) ** 2) * (1 - (np.abs(y - H / 2) / (H / 2)) ** 2)
        cv.add(beam, self.c("cyan"), 0.35)
        core = cov(np.abs(x - px) - 0.6) * (1 - np.abs(y - H / 2) / (H / 2)) ** 0.7
        cv.add(core, WHITE, 0.9)
        bead = cov(np.hypot(x - px, y - H / 2) - 4.2)
        cv.glow(bead, self.c("cyan"), 6, 1.6)
        cv.over(bead, rgb("ffeafffb"))
        return cv

    def grains(self, t):
        S = CLOUD[2]
        cv = Canvas(S, S)
        x, y = grid(S, S, S / 2, S / 2)
        R = S / 2 - 10
        # ocellus: heart-shaped pupil, cyan iris, aqua ring, gold ring, violet halo
        yy = y + 0.12 * np.abs(x) - 2
        rr = np.hypot(x, yy)
        life = 0.3 + 0.7 * t
        cv.add(np.exp(-(rr / (R * 0.75)) ** 2), self.c("aqua"), 0.12 * life)
        for rad, wid, col, a in ((0.24, 0.07, "cyan", 0.9), (0.38, 0.06, "aqua", 0.6), (0.52, 0.022, "gold", 0.35),
                                 (0.72, 0.12, "violet", 0.30)):
            cv.add(np.exp(-((rr - R * rad) / (R * wid)) ** 2), self.c(col), a * life)
        pupil = cov(rr - R * 0.17)
        cv.over(pupil, self.c("pupil"), 0.95)
        cv.add(pupil * np.exp(-((rr - R * 0.13) / 4) ** 2), self.c("aqua"), 0.5 * life)
        acc = np.zeros((S, S, 3), np.float32)
        palette = [self.c("cyan"), self.c("aqua"), self.c("gold"), self.c("violet")]
        for rf, an, size, thr, ring in self._spores:
            on = float(smooth(thr, thr + 0.12, t))
            if on <= 0:
                continue
            ca, sa = math.cos(an), math.sin(an)
            px, py = rf * R * ca, rf * R * sa - 0.12 * abs(rf * R * ca) + 2
            amp = palette[ring] * on * (0.45 + 0.35 * size)
            if ring == 3:
                for k in range(5):
                    splat(acc, S / 2 + px + ca * k * 2.2, S / 2 + py + sa * k * 2.2, 0.6, amp * (1 - k / 5) * 0.8)
            else:
                splat(acc, S / 2 + px, S / 2 + py, 0.5 + 0.7 * size, amp)
        glow = blur(acc, 4) * 1.6
        cv.px[..., :3] += glow + acc * 0.8
        cv.px[..., 3] = 1 - (1 - cv.px[..., 3]) * (1 - np.clip((glow + acc).max(-1), 0, 1))
        return cv

    @property
    def _spores(self):
        if not hasattr(self, "_s"):
            self._s = cloud_particles(820, 33, [(0.24, 0.035, 0.3), (0.38, 0.03, 0.25), (0.52, 0.02, 0.15),
                                                (0.78, 0.12, 0.3)])
        return self._s

    def level(self, t):
        lx, ly, lw, lh = LEVEL
        cv = Canvas(lw, lh)
        x, y = cv.grid()
        fw = t * lw
        if fw < 1:
            return cv
        fade = smooth(0, 30, x) * (x < fw)
        line = cov(np.abs(y - lh / 2) - 1.4) * fade
        col = ramp(np.clip(x / lw, 0, 1), BIO)
        cv.glow(line, col, 4, 1.0)
        cv.add(line, col * 0.5 + 0.5, 1.0)
        head = cov(np.hypot(x - fw, y - lh / 2) - 3.5)
        cv.glow(head, self.c("cyan"), 4, 1.2)
        cv.over(head, rgb("ffeafffb"))
        return cv


STYLES = {"A": Glass, "B": Hud, "C": Bio}


# --------------------------------------------------------------------------- assets + mockup

def save_strip(path, canvases):
    arr = np.concatenate([np.asarray(cv.image()) for cv in canvases], 0)
    Image.fromarray(arr, "RGBA").save(path, optimize=True)
    return arr.shape[1], arr.shape[0]


def frame_of(path, n, v):
    im = Image.open(path).convert("RGBA")
    fh = im.height // n
    k = int(round(min(max(v, 0), 1) * (n - 1)))
    return im.crop((0, k * fh, im.width, (k + 1) * fh))


def render_assets(style, out):
    out.mkdir(parents=True, exist_ok=True)
    assets = {}

    def note(name, size, frames, widget, bound, bounds):
        w, h = size
        assets[name] = {"size": [w, h], "frames": frames, "frameSize": [w, h // frames], "widget": widget,
                        "binds": bound, "bounds": bounds, "decodedMB": round(w * h * 4 / 2 ** 20, 1),
                        "fileKB": round((out / name).stat().st_size / 1024, 1)}

    style.background().image().save(out / "bg.png", optimize=True)
    note("bg.png", (TAB_W, TAB_H), 1, "Image Regular", None, [0, 0, TAB_W, TAB_H])
    for pol, bip in (("uni", False), ("bi", True)):
        size = save_strip(out / f"knob_{pol}.png", [style.knob(k / (KNOB_FRAMES - 1), bip) for k in range(KNOB_FRAMES)])
        note(f"knob_{pol}.png", size, KNOB_FRAMES, "Knob FilmStrip", "control parameter", [KNOB, KNOB])
    for k, shape in enumerate(WINDOWS):
        for state in ("on", "off"):
            name = f"btn_win_{shape.lower()}_{state}.png"
            style.button(shape, state == "on").image().save(out / name, optimize=True)
            note(name, (BTN_W, BTN_H), 1, f"Button radio {k}/4", "Window", [*btn_xy(k), BTN_W, BTN_H])
    size = save_strip(out / "wave_src.png", [style.wave(source_env(i, WAVE[2])) for i in range(len(SOURCES))])
    note("wave_src.png", size, len(SOURCES), "Image FilmStrip", "Source", list(WAVE))
    size = save_strip(out / "viz_pos.png", [style.playhead(k / (PLAYHEAD_FRAMES - 1)) for k in range(PLAYHEAD_FRAMES)])
    note("viz_pos.png", size, PLAYHEAD_FRAMES, "Image FilmStrip", "Viz Pos", list(WAVE))
    size = save_strip(out / "viz_grains.png", [style.grains(k / (GRAIN_FRAMES - 1)) for k in range(GRAIN_FRAMES)])
    note("viz_grains.png", size, GRAIN_FRAMES, "Image FilmStrip", "Viz Grains", list(CLOUD))
    size = save_strip(out / "viz_level.png", [style.level(k / (LEVEL_FRAMES - 1)) for k in range(LEVEL_FRAMES)])
    note("viz_level.png", size, LEVEL_FRAMES, "Image FilmStrip", "Viz Level", list(LEVEL))
    return assets


def chrome(img):
    """Neutral stand-in for the MPC's own header and function-key bar."""
    d = ImageDraw.Draw(img)
    d.rectangle((0, 0, SCREEN_W, 56), fill=(40, 40, 42, 255))
    d.rectangle((0, 56, SCREEN_W, TAB_Y), fill=(28, 28, 30, 255))
    f = font("titillium:SemiBold", 22)
    f2 = font("titillium:Regular", 19)
    d.text((24, 36), "PROGRAM EDIT", font=f, fill=(200, 200, 204, 255), anchor="ls")
    for k in range(5):
        d.rounded_rectangle((980 + k * 56, 12, 1022 + k * 56, 44), 5, fill=(58, 58, 62, 255))
    d.text((24, 92), "Program 1  ·  Plume  ·  Aurora Pad", font=f2, fill=(150, 150, 156, 255), anchor="ls")
    d.rectangle((0, TAB_Y + TAB_H, SCREEN_W, SCREEN_H), fill=(24, 24, 26, 255))
    for k, name in enumerate(("GRAIN", "PITCH", "FILTER", "AMP", "LFO", "")):
        x0 = 8 + k * 212
        on = k == 0
        d.rounded_rectangle((x0, TAB_Y + TAB_H + 8, x0 + 200, SCREEN_H - 8), 6,
                            fill=(70, 70, 74, 255) if on else (40, 40, 43, 255))
        d.text((x0 + 100, SCREEN_H - 23), name, font=f, fill=(235, 235, 238, 255) if on else (140, 140, 146, 255),
               anchor="ms")


def compose_mockup(style, out, warnings):
    img = Image.new("RGBA", (SCREEN_W, SCREEN_H), (0, 0, 0, 255))
    chrome(img)
    img.alpha_composite(Image.open(out / "bg.png").convert("RGBA"), (0, TAB_Y))

    def put(im, x, y):
        img.alpha_composite(im, (int(x), int(y) + TAB_Y))

    put(frame_of(out / "wave_src.png", len(SOURCES), 0), WAVE[0], WAVE[1])
    put(frame_of(out / "viz_pos.png", PLAYHEAD_FRAMES, VIZ_VALUES["pos"]), WAVE[0], WAVE[1])
    put(frame_of(out / "viz_grains.png", GRAIN_FRAMES, VIZ_VALUES["grains"]), CLOUD[0], CLOUD[1])
    put(frame_of(out / "viz_level.png", LEVEL_FRAMES, VIZ_VALUES["level"]), LEVEL[0], LEVEL[1])
    for k, shape in enumerate(WINDOWS):
        state = "on" if k == WINDOW_ON else "off"
        put(Image.open(out / f"btn_win_{shape.lower()}_{state}.png").convert("RGBA"), *btn_xy(k))
    for g, (_, ctrls) in enumerate(GROUPS):
        for i, ctl in enumerate(ctrls):
            strip_name = "knob_bi.png" if ctl.bipolar else "knob_uni.png"
            put(frame_of(out / strip_name, KNOB_FRAMES, ctl.v), *knob_xy(g, i))
            nb, vb = name_bounds(g, i), value_bounds(g, i)
            draw_label(img, (nb[0], nb[1] + TAB_Y, nb[2], nb[3]), ctl.name, style.name_ts, warnings)
            draw_label(img, (vb[0], vb[1] + TAB_Y, vb[2], vb[3]), ctl.display, style.value_ts, warnings)
    sx, sy, sw, sh = SOURCE_LABEL
    draw_label(img, (sx, sy + TAB_Y, sw, sh), SOURCES[0], style.source_ts, warnings)
    # our Focus widget on the control with hardware focus
    fx, fy, fw, fh = slot_rect(ACTIVE_GROUP, FOCUS_SLOT)
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    fill, outline = style.focus

    def argb(c):
        return tuple(int(c[i:i + 2], 16) for i in (2, 4, 6, 0))

    d.rectangle((fx + 6, fy + 2 + TAB_Y, fx + fw - 6, fy + fh - 2 + TAB_Y), fill=argb(fill), outline=argb(outline),
                width=2)
    # the MPC's own Q-Link group rectangle (its colour is the host's, simulated here as light grey)
    qx, qy, qw, qh = qlink_rects()[ACTIVE_GROUP]
    d.rectangle((qx, qy + TAB_Y, qx + qw, qy + qh + TAB_Y), outline=(225, 225, 230, 210), width=2)
    img.alpha_composite(layer)
    img.convert("RGB").save(out / "mockup.png", optimize=True)
    return img


def preview_sheet(style, out):
    """Knob frames at 1:1 and 2x on the real background tone, for close inspection."""
    vals = (0.0, 0.25, 0.5, 0.75, 1.0)
    bg = Image.open(out / "bg.png").convert("RGBA").crop((COLS[0][0] + 4, 120, COLS[0][0] + 4 + 10, 130)).resize((1, 1))
    sheet = Image.new("RGBA", (KNOB * 5 * 2 + 40, KNOB * 2 * 2 + 30), bg.getpixel((0, 0)))
    for row, pol in enumerate(("uni", "bi")):
        for k, v in enumerate(vals):
            fr = frame_of(out / f"knob_{pol}.png", KNOB_FRAMES, v).resize((KNOB * 2, KNOB * 2), Image.LANCZOS)
            sheet.alpha_composite(fr, (10 + k * KNOB * 2, 10 + row * (KNOB * 2 + 10)))
    sheet.convert("RGB").save(out / "knob_preview.png")


def manifest(style, out, assets, warnings):
    data = {
        "direction": f"{style.key}. {style.title}",
        "palette": style.palette,
        "labels": {"name": style.name_ts.json(), "value": style.value_ts.json(), "source": style.source_ts.json()},
        "bakedFonts": style.baked_fonts,
        "focusWidget": {"backgroundColour": style.focus[0], "outlineColour": style.focus[1]},
        "qlinkBoundsData": [" ".join(str(int(v)) for v in r) for r in qlink_rects()],
        "assets": assets,
        "decodedMBTotal": round(sum(a["decodedMB"] for a in assets.values()), 1),
        "labelWarnings": warnings,
    }
    (out / "manifest.json").write_text(json.dumps(data, indent=2) + "\n")
    return data


def check(out, assets):
    """The checks a skin build would rely on: strip heights divide, frames are the declared size."""
    for name, a in assets.items():
        im = Image.open(out / name)
        assert im.size == tuple(a["size"]), (name, im.size, a["size"])
        assert im.height % a["frames"] == 0, (name, im.height, a["frames"])
        assert im.mode == "RGBA", (name, im.mode)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--only", default="A,B,C", help="comma-separated directions to render")
    args = ap.parse_args()
    mockups = {}
    for key in args.only.split(","):
        style = STYLES[key.strip()]()
        out = HERE / style.key
        assets = render_assets(style, out)
        check(out, assets)
        warnings: list = []
        mockups[style.key] = compose_mockup(style, out, warnings)
        preview_sheet(style, out)
        data = manifest(style, out, assets, warnings)
        print(f"{style.key} {style.title}: {len(assets)} assets, {data['decodedMBTotal']} MB decoded"
              + (f", label warnings: {warnings}" if warnings else ""))
    keys = sorted(p.name for p in HERE.iterdir() if p.is_dir() and (p / "mockup.png").exists())
    if keys:
        sheet = Image.new("RGB", (SCREEN_W, (SCREEN_H // 2 + 36) * len(keys)), (16, 16, 18))
        d = ImageDraw.Draw(sheet)
        for k, key in enumerate(keys):
            y0 = k * (SCREEN_H // 2 + 36)
            d.text((12, y0 + 26), f"{key}. {STYLES[key].title}", font=font("titillium:SemiBold", 22),
                   fill=(220, 220, 224), anchor="ls")
            sheet.paste(Image.open(HERE / key / "mockup.png").resize((SCREEN_W // 2, SCREEN_H // 2), Image.LANCZOS),
                        (0, y0 + 36))
            crop = Image.open(HERE / key / "mockup.png").crop((0, TAB_Y, SCREEN_W // 2, TAB_Y + SCREEN_H // 2))
            sheet.paste(crop, (SCREEN_W // 2, y0 + 36))
        sheet.save(HERE / "compare.png")


if __name__ == "__main__":
    main()
