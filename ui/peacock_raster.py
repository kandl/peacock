"""Raster primitives for the Peacock skins, moved from ui/explore/render_mockups.py.

Canvases are premultiplied float32 RGBA. Shapes are signed-distance fields, so every edge is
analytically anti-aliased; glows are box-blur gaussians. Also here: the fonts used for baked
text, and the simulation of an MPC Label (JUCE height = ascent + descent).

Render scale. The art is laid out in logical pixels, the MPC's (a 1280 x 800 screen). Inside
`with scaled(s):` everything is drawn at s device pixels per logical one, for the desktop
editor on a Retina screen: Canvas(w, h) holds device_px(w) x device_px(h) pixels, grid()
gives the logical coordinates of each device pixel's centre, cov() anti-aliases over one
device pixel, blur() and splat() take sigmas in logical pixels, and text is set at s times its
size and position. device_px(n) is n * s rounded half up, the same for every size, so a 95 px
frame is 143 px at 1.5. Scale 1, the default, draws the MPC skins exactly as before.
"""
from __future__ import annotations

import math
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

FONT_DIR = Path(__file__).resolve().parent / "fonts"


def rgb(argb):
    return np.array([int(argb[i:i + 2], 16) for i in (2, 4, 6)], np.float32) / 255


WHITE, BLACK = rgb("ffffffff"), rgb("ff000000")

SCALE = 1.0                    # device pixels per logical pixel; set it with scaled()


@contextmanager
def scaled(s):
    """Draw at s device pixels per logical pixel inside the with block."""
    global SCALE
    old, SCALE = SCALE, float(s)
    try:
        yield
    finally:
        SCALE = old


def device_px(n):
    """The device size of n logical pixels: n * scale, halves rounded up."""
    return int(math.floor(n * SCALE + 0.5))


def grid(w, h, ox=0.0, oy=0.0):
    """Logical x, y of every device pixel centre of a w x h logical raster, less (ox, oy)."""
    y, x = np.mgrid[0:device_px(h), 0:device_px(w)].astype(np.float32)
    return (x + 0.5) / SCALE - ox, (y + 0.5) / SCALE - oy


def cov(d):
    """Coverage of a signed distance in logical pixels, anti-aliased over one device pixel."""
    return np.clip(0.5 - d * SCALE, 0.0, 1.0)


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
    """A gaussian of sigma logical pixels, as three box passes, over a device-sized array."""
    sigma = sigma * SCALE
    if sigma <= 0.3:
        return a
    r = max(1, int(round((math.sqrt(4 * sigma * sigma + 1) - 1) / 2)))
    for axis in (0, 1):
        for _ in range(3):
            a = _box(a, r, axis)
    return a


def ramp(t, stops):
    """stops: [(position 0..1, 'aarrggbb'), ...] -> (..., 3) float colours."""
    t = np.asarray(t, np.float32)
    pos = [p for p, _ in stops]
    cols = np.stack([rgb(c) for _, c in stops])
    return np.stack([np.interp(t, pos, cols[:, k]) for k in range(3)], -1).astype(np.float32)


class Canvas:
    def __init__(self, w, h, fill=None):
        self.w, self.h = w, h            # logical size; px is device sized
        self.px = np.zeros((device_px(h), device_px(w), 4), np.float32)
        if fill is not None:
            self.px[..., :3] = fill
            self.px[..., 3] = 1

    def grid(self, ox=0.0, oy=0.0):
        return grid(self.w, self.h, ox, oy)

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
    """Add a gaussian dot at logical (x, y), sigma in logical pixels, into a device-sized (h, w)
    or (h, w, 3) accumulator, region-limited."""
    x, y, sigma = x * SCALE, y * SCALE, sigma * SCALE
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
    "michroma": {"Regular": "michroma/Michroma-Regular.ttf"},
    "grotesk": "spacegrotesk/SpaceGrotesk-VF.ttf",
}
MPC_FAMILY = {"Titillium Web": "titillium"}
_fonts: dict = {}


def font(spec, size):
    """spec 'family:Style', e.g. 'grotesk:Medium'."""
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


def text_mask(w, h, text, spec, size, x, y, tracking=0.0, anchor="ls"):
    """Coverage of text in font spec at size, set at logical (x, y) on a w x h logical raster."""
    fnt = font(spec, size * SCALE)
    x, y, tracking = x * SCALE, y * SCALE, tracking * SCALE
    im = Image.new("L", (device_px(w), device_px(h)), 0)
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

    def font(self):
        spec = f"{MPC_FAMILY[self.family]}:{self.style}"
        asc, desc = font(spec, 100).getmetrics()
        em = 100 * self.height / (asc + desc)
        return font(spec, em), asc * em / 100

    def cased(self, text):
        return text.upper() if self.case == "Upper Case" else text.lower() if self.case == "Lower Case" else text

    def width(self, text):
        return self.font()[0].getlength(self.cased(text))


def draw_label(img, bounds, text, ts):
    """Simulate the MPC drawing a Label into bounds (image coordinates). Returns the text width."""
    x, y, w, h = bounds
    f, asc = ts.font()
    t = ts.cased(text)
    tw = f.getlength(t)
    j = ts.justification
    tx = x + (w - tw) / 2 if "horizontallyCentred" in j else x + w - tw if "right" in j else x
    top = y if "top" in j else y + h - ts.height if "bottom" in j else y + (h - ts.height) / 2
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    a, r, g, b = (int(ts.colour[i:i + 2], 16) for i in (0, 2, 4, 6))
    ImageDraw.Draw(layer).text((tx, top + asc), t, font=f, fill=(r, g, b, a), anchor="ls")
    img.alpha_composite(layer)
    return tw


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
