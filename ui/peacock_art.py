"""Drawing for the Peacock skins: direction A, Iridescent glass (ui/explore/NOTES.md), with the
Q-Link slot numerals and the fine knob tick ring borrowed from direction B.

Art holds one plugin's colours. Every method returns a Canvas (or a list of frames) whose
size and geometry are in logical pixels, the MPC's; peacock_raster.scaled() sets how many
device pixels each one gets. The scene_* methods lay out a plugin's visualisation panel: they
return the film strips to place (Viz) and a function that bakes the static parts into the page
background.
"""
from __future__ import annotations

import math
from dataclasses import dataclass
from typing import Callable

import numpy as np

from peacock_raster import (BLACK, WHITE, Canvas, TextStyle, ang, arc_span, blur, cov, font, grid, knob_angle,
                            polar, ramp, rgb, sd_arc, sd_capsule, sd_polyline, sd_rect, smooth, splat, text_mask,
                            text_width, window_shape, KNOB_SWEEP)

TAB_W, TAB_H = 1280, 628
KNOB, KNOB_FRAMES = 120, 95          # 95 x 120 = 11400 px, inside the SDK kit's proven 11430 px strips
COL_W, HEAD_H, SLOT_H = 262, 44, 141
TOGGLE = 120
HERO = 320                           # the centred lens of Halo and Cryo; 32 x 320 = 10240 px strips
HEADER = (200, 30)

NAVY_TOP, NAVY_BOT = "ff070c22", "ff03060f"
CAPTION, NAME, VALUE = "ff7f90bf", "ffa3b4dc", "fff3f7ff"

NAME_TS = TextStyle("Titillium Web", "SemiBold", 28, NAME, case="Upper Case")
VALUE_TS = TextStyle("Titillium Web", "Light", 42, VALUE)
DORMANT_NAME_TS = TextStyle("Titillium Web", "SemiBold", 28, "77a3b4dc", case="Upper Case")
DORMANT_NOTE_TS = TextStyle("Titillium Web", "Regular", 26, "aa7f90bf")

BLOBS = ((1060, 60, 430, 0, 0.40), (860, 640, 360, 1, 0.26), (120, 660, 400, 4, 0.22),
         (430, -60, 330, 2, 0.12), (1250, 600, 260, 3, 0.16), (300, 300, 260, 0, 0.10))

# Plugins after the first five draw in their own ui/art_<scene>.py, which peacock_skin.py imports
# before it plans a skin. Those modules register here instead of editing this file.
SCENES: dict[str, Callable] = {}      # scene name -> fn(art, panel) -> Scene
ICONS: dict[str, Callable] = {}       # icon kind -> fn(cx, cy) -> [polyline points, ...], about 32 px across
CURVES: dict[str, Callable] = {}      # radio family -> fn(choice label, u) -> 0..1 curve over u in 0..1
PREVIEW_VIZ: dict[str, float] = {}    # Viz parameter name -> the value ui/previews shows it at


@dataclass(frozen=True)
class Viz:
    """An Image on the page. bind None is a static picture; otherwise the frame follows that parameter."""
    file: str
    bind: str | None
    frames: int
    rect: tuple
    draw: Callable[[int], Canvas]
    when: tuple = ()                   # (parameter, choice) while which it is shown


@dataclass(frozen=True)
class Readout:
    """A Value label showing a read-only text parameter (the plugin rewrites the text)."""
    bind: str
    rect: tuple
    style: TextStyle
    worst: tuple                       # the widest texts it can show, for the lint
    when: tuple = ()


@dataclass(frozen=True)
class Scene:
    viz: tuple
    deco: Callable[[Canvas], None]
    focal: tuple                       # centre of the feather barbs in the background
    lone: tuple | None = None          # x, y of the visualisation panel's own control slot
    readouts: tuple = ()


class Art:
    def __init__(self, name, tagline, spec, ramp_cols, key):
        self.name, self.tagline, self.spec = name, tagline, spec
        self.stops = list(zip(np.linspace(0, 1, len(ramp_cols)), ramp_cols))
        self.cols = [rgb(c) for c in ramp_cols]
        self.key = rgb(key)

    def ramp(self, t):
        return ramp(t, self.stops)

    def text(self, cv, text, spec, size, x, y, col, a=1.0, tracking=0.0, anchor="ls", glow=0.0, gcol=None):
        m = text_mask(cv.w, cv.h, text, spec, size, x, y, tracking, anchor)
        if glow:
            cv.glow(m, gcol if gcol is not None else col, glow, a * 0.6)
        cv.over(m, col, a)
        return m

    # ------------------------------------------------------------------ knobs and buttons

    def knob_strip(self, bipolar):
        x, y = grid(KNOB, KNOB, KNOB / 2, KNOB / 2)
        r, a = np.hypot(x, y), ang(x, y)
        R, w = 46, 7
        tcol = self.ramp(np.clip((a + KNOB_SWEEP) / (2 * KNOB_SWEEP), 0, 1))
        seat = blur(cov(np.hypot(x, y - 4) - 43), 4.5)
        groove_dark = cov(sd_arc(x, y, R, w + 2, -KNOB_SWEEP, KNOB_SWEEP))
        groove = cov(sd_arc(x, y, R, w, -KNOB_SWEEP, KNOB_SWEEP))
        ticks = []
        for k in range(41):
            ta = -KNOB_SWEEP + k * 2 * KNOB_SWEEP / 40
            major = k % 10 == 0
            p0, p1 = polar(51.5 if major else 53.5, ta), polar(58 if major else 56.5, ta)
            ticks.append((ta, cov(sd_capsule(x, y, *p0, *p1, 0.65)), major))
        body = cov(r - 36)
        body_fill = ramp(np.clip((y + 36) / 72, 0, 1), [(0, "ff22336a"), (0.55, "ff0e1838"), (1, "ff070c1e")])
        rim = cov(np.abs(r - 35.3) - 0.7) * (0.45 - 0.38 * np.clip((y + 36) / 72, 0, 1))
        spec = blur(cov(np.hypot((x + 9) / 1.6, y + 19) - 9), 3) * body
        film = self.ramp(np.clip((a + np.pi) / (2 * np.pi), 0, 1))
        film_a = np.exp(-((r - 33.5) / 2.2) ** 2) * body
        film_b = cov(np.abs(r - 31) - 0.4) * body
        centre = cov(sd_capsule(x, y, 0, -R - 7, 0, -R + 7, 1.0))
        frames = []
        for k in range(KNOB_FRAMES):
            v = k / (KNOB_FRAMES - 1)
            cv = Canvas(KNOB, KNOB)
            cv.over(seat, BLACK, 0.5)
            a0, a1 = arc_span(v, bipolar)
            lit_any = a1 - a0 > 1e-3
            for ta, m, major in ticks:
                if lit_any and a0 - 1e-4 <= ta <= a1 + 1e-4:
                    cv.over(m, self.ramp(np.float32((ta + KNOB_SWEEP) / (2 * KNOB_SWEEP))), 0.9)
                else:
                    cv.over(m, WHITE, 0.34 if major else 0.14)
            cv.over(groove_dark, BLACK, 0.35)
            cv.over(groove, WHITE, 0.08)
            if lit_any:
                arc = cov(sd_arc(x, y, R, w, a0, a1))
                cv.glow(arc, tcol, 4.0, 0.9)
                cv.over(arc, tcol * 0.8 + 0.2)
            if bipolar:
                cv.over(centre, WHITE, 0.7)
            cv.over(body, body_fill)
            cv.over(rim, WHITE)
            cv.add(spec, WHITE, 0.20)
            cv.add(film_a, film, 0.28)
            cv.add(film_b, film, 0.10)
            ka = knob_angle(v)
            hc = self.ramp(np.float32(v))
            bx, by = polar(R, ka)
            bead = cov(np.hypot(x - bx, y - by) - 5.2)
            cv.glow(bead, hc, 5, 1.1)
            cv.over(bead, WHITE)
            px, py = polar(25, ka)
            dot = cov(np.hypot(x - px, y - py) - 3.4)
            cv.glow(dot, hc, 3, 0.9)
            cv.over(dot, hc * 0.4 + 0.6)
            frames.append(cv)
        return frames

    def dormant_seat(self):
        """The empty socket left when a control is hidden by its mode (LFO Rate while synced)."""
        cv = Canvas(KNOB, KNOB)
        x, y = grid(KNOB, KNOB, KNOB / 2, KNOB / 2)
        r = np.hypot(x, y)
        cv.over(blur(cov(np.hypot(x, y - 4) - 43), 4.5), BLACK, 0.35)
        cv.over(cov(sd_arc(x, y, 46, 7, -KNOB_SWEEP, KNOB_SWEEP)), WHITE, 0.05)
        cv.over(cov(r - 36), rgb("ff0a1230"), 0.75)
        cv.over(cov(np.abs(r - 35.3) - 0.6), WHITE, 0.10)
        for k in range(4):
            a = -KNOB_SWEEP + k * 2 * KNOB_SWEEP / 3
            p0, p1 = polar(51.5, a), polar(58, a)
            cv.over(cov(sd_capsule(x, y, *p0, *p1, 0.65)), WHITE, 0.16)
        return cv

    def icon(self, cv, kind, cx, cy, col, a, width=1.9):
        """Line icons, about 32 px across, centred on (cx, cy)."""
        x, y = cv.grid()
        lines = []
        if kind == "freeze":
            for k in range(3):
                t = k * math.pi / 3
                dx, dy = math.cos(t), math.sin(t)
                lines.append([(cx - 15 * dx, cy - 15 * dy), (cx + 15 * dx, cy + 15 * dy)])
                for s in (-1, 1):
                    bx, by = cx + s * 9 * dx, cy + s * 9 * dy
                    for b in (-1, 1):
                        t2 = t + b * math.radians(40)
                        lines.append([(bx, by), (bx + s * 5 * math.cos(t2), by + s * 5 * math.sin(t2))])
        elif kind == "keys":
            lines.append([(cx - 16, cy - 10), (cx + 16, cy - 10), (cx + 16, cy + 10), (cx - 16, cy + 10), (cx - 16, cy - 10)])
            for k in (-8, 0, 8):
                lines.append([(cx + k, cy + 1), (cx + k, cy + 10)])
            m = sum(cov(sd_rect(x, y, (cx + k - 2.5, cy - 10, 5, 11))) for k in (-8, 0, 8))
            cv.over(np.clip(m, 0, 1), col, a)
        elif kind == "sync":
            lines.append([(cx - 11, cy + 13), (cx - 4, cy - 13), (cx + 4, cy - 13), (cx + 11, cy + 13), (cx - 11, cy + 13)])
            lines.append([(cx, cy + 8), (cx + 9, cy - 9)])
            lines.append([(cx - 8, cy + 6), (cx + 8, cy + 6)])
        elif kind == "auto":
            for sx, sgn in ((-7, -1), (7, 1)):
                lines.append([(cx + sx, cy - 13), (cx + sx, cy + 13)])
                tip = cy - 13 if sgn < 0 else cy + 13
                lines.append([(cx + sx - 5, tip - 5 * sgn), (cx + sx, tip), (cx + sx + 5, tip - 5 * sgn)])
        elif kind == "reverse":
            for ox in (-7, 7):
                lines.append([(cx + ox + 7, cy - 10), (cx + ox - 6, cy), (cx + ox + 7, cy + 10), (cx + ox + 7, cy - 10)])
        elif kind == "pingpong":
            for sx in (-12, 12):
                m = cov(np.hypot(x - cx - sx, y - cy - 8) - 3.2)
                cv.over(m, col, a)
            pts = [(cx - 12 + 24 * u, cy + 8 - 26 * u * (1 - u) * 2.2) for u in np.linspace(0.1, 0.9, 24)]
            lines.append(pts)
            ex, ey = pts[-1]
            lines.append([(ex - 6, ey - 2), (ex, ey), (ex - 1, ey - 6)])
        elif kind == "open":    # a folder with a chevron: enter it, or load the file
            lines.append([(cx - 16, cy - 7), (cx - 16, cy + 13), (cx + 16, cy + 13), (cx + 16, cy - 5),
                          (cx - 1, cy - 5), (cx - 5, cy - 11), (cx - 16, cy - 11), (cx - 16, cy - 7)])
            lines.append([(cx - 4, cy - 0), (cx + 4, cy + 4.5), (cx - 4, cy + 9)])
        elif kind == "back":    # up and out: the folder above
            lines.append([(cx + 11, cy + 14), (cx + 11, cy - 5), (cx - 12, cy - 5)])
            lines.append([(cx - 5, cy - 12), (cx - 12, cy - 5), (cx - 5, cy + 2)])
        elif kind == "dice":    # a die showing five: roll a patch
            r0, h = 4.5, 13.0
            pts = []
            for k in range(4):
                c0 = ((h - r0) * (1 if k in (0, 3) else -1), (h - r0) * (1 if k in (0, 1) else -1))
                for t in np.linspace(0, math.pi / 2, 7):
                    a0 = t + k * math.pi / 2
                    pts.append((cx + c0[0] + r0 * math.cos(a0), cy + c0[1] + r0 * math.sin(a0)))
            pts.append(pts[0])
            lines.append(pts)
            pips = sum(cov(np.hypot(x - cx - px, y - cy - py) - 2.6)
                       for px, py in ((0, 0), (-6.5, -6.5), (6.5, 6.5), (-6.5, 6.5), (6.5, -6.5)))
            cv.over(np.clip(pips, 0, 1), col, a)
        elif kind in ICONS:
            lines.extend(ICONS[kind](cx, cy))
        else:
            raise KeyError(f"unknown icon {kind}")
        d = np.full(x.shape, 1e9, np.float32)
        for pts in lines:
            d = np.minimum(d, sd_polyline(x, y, pts, width / 2))
        cv.over(cov(d), col, a)

    def toggle(self, icon, on):
        cv = Canvas(TOGGLE, TOGGLE)
        x, y = grid(TOGGLE, TOGGLE, TOGGLE / 2, TOGGLE / 2)
        r, a = np.hypot(x, y), ang(x, y)
        cv.over(blur(cov(np.hypot(x, y - 4) - 43), 4.5), BLACK, 0.5)
        ring = cov(np.abs(r - 46) - 3.2)
        cv.over(cov(np.abs(r - 46) - 4.5), BLACK, 0.35)
        if on:
            col = self.ramp(np.clip((a + np.pi) / (2 * np.pi), 0, 1))
            cv.glow(ring, col, 5, 1.0)
            cv.over(ring, col * 0.8 + 0.2)
        else:
            cv.over(ring, WHITE, 0.09)
        body = cov(r - 36)
        cv.over(body, ramp(np.clip((y + 36) / 72, 0, 1), [(0, "ff22336a"), (0.55, "ff0e1838"), (1, "ff070c1e")]))
        cv.over(cov(np.abs(r - 35.3) - 0.7) * (0.45 - 0.38 * np.clip((y + 36) / 72, 0, 1)), WHITE)
        cv.add(blur(cov(np.hypot((x + 9) / 1.6, y + 19) - 9), 3) * body, WHITE, 0.2)
        if on:
            cv.add(np.exp(-(r / 30) ** 2) * body, self.key, 0.35)
        film = self.ramp(np.clip((a + np.pi) / (2 * np.pi), 0, 1))
        cv.add(np.exp(-((r - 33.5) / 2.2) ** 2) * body, film, 0.28 if on else 0.12)
        ic = Canvas(TOGGLE, TOGGLE)
        self.icon(ic, icon, TOGGLE / 2, TOGGLE / 2, WHITE, 1.0)
        m = ic.px[..., 3]
        if on:
            cv.glow(m, self.key, 3, 1.0)
            cv.over(m, WHITE)
        else:
            cv.over(m, rgb(NAME), 0.5)
        return cv

    def radio(self, kind, label, on, w, h):
        cv = Canvas(w, h)
        x, y = cv.grid()
        d = sd_rect(x, y, (2, 2, w - 4, h - 4), 14)
        m = cov(d)
        if on:
            cv.over(m, ramp(np.clip(x / w, 0, 1), [(0, "ff123a6a"), (0.5, "ff0e4a55"), (1, "ff2a2a6a")]), 0.9)
            cv.add(m * blur(cov(np.hypot(x - w / 2, y - h * 0.9) - 18), 10), self.key, 0.45)
            cv.over(cov(np.abs(d + 1) - 0.9), self.ramp(np.clip((x + y) / (w + h), 0, 1)), 0.95)
        else:
            cv.over(m, WHITE, 0.04)
            cv.over(cov(np.abs(d + 1) - 0.6), WHITE, 0.14)
        col = WHITE if on else rgb(NAME)
        ix, iy, iw, ih = (w - 34) / 2, 13, 34, 22
        u = np.linspace(0, 1, 64)
        fam, _, which = kind.partition(":")
        if fam == "win":
            curve = window_shape(which, u)
        elif fam == "flt":
            f = u * 4 - 2
            curve = {"LP": 1 / np.sqrt(1 + (2 ** (2 * (f - 0.2))) ** 2),
                     "HP": 1 / np.sqrt(1 + (2 ** (-2 * (f + 0.2))) ** 2),
                     "BP": 1 / np.sqrt(1 + (2.2 * f) ** 2)}[which]
            curve = curve + 0.25 * np.exp(-((f - {"LP": 0.25, "HP": -0.25, "BP": 0}[which]) / 0.18) ** 2)
            curve = curve / curve.max()
        elif fam == "chr":
            s = np.sin(2 * np.pi * u)
            curve = {"Clean": s, "Tape": np.tanh(2.4 * s) / np.tanh(2.4), "Lo-Fi": np.round(s * 3) / 3}[which]
            curve = 0.5 + 0.5 * curve
        elif fam in CURVES:
            curve = np.clip(np.asarray(CURVES[fam](which, u), np.float32), 0, 1)
        else:
            raise KeyError(kind)
        pts = list(zip(ix + u * iw, iy + ih - curve * ih))
        if on:
            under = np.interp(x - ix, u * iw, curve * ih, left=-1, right=-1)
            inside = cov(-(np.minimum(iy + ih - y, under - (iy + ih - y)))) * (x >= ix) * (x <= ix + iw)
            cv.over(inside * smooth(iy + ih, iy, y), self.key, 0.35)
        cv.over(cov(sd_polyline(x, y, pts, 1.0)), col, 1.0 if on else 0.55)
        self.text(cv, label.upper(), "grotesk:Medium", 11, w / 2, h - 13, col, 0.95 if on else 0.5, tracking=1.2,
                  anchor="ms")
        return cv

    def header(self, title):
        cv = Canvas(*HEADER)
        self.text(cv, title, "michroma", 13, 4, 22, rgb(VALUE), 0.92, tracking=4)
        return cv

    # ------------------------------------------------------------------ page background

    def background(self, cols, panel, scene, wells=()):
        """cols: [(rect, n_slots, letter)]; panel: the visualisation panel rect; wells: lone slot rects."""
        W, H = TAB_W, TAB_H
        x, y = grid(W, H)
        cv = Canvas(W, H, ramp(y / H, [(0, NAVY_TOP), (1, NAVY_BOT)]))
        for bx, by, r, ci, k in BLOBS:
            d = np.hypot(x - bx, y - by) / r
            cv.add(np.exp(-d * d * 2.2), self.cols[ci], k)
        ex, ey = scene.focal
        dx, dy = x - ex, y - ey
        rr = np.hypot(dx, dy) + 1e-3
        sw = np.arctan2(dy, dx) + 0.42 * np.log(rr / 90)
        rays = cov(np.abs(np.sin(sw * 40)) / 40 * rr - 0.45)
        cv.add(rays * smooth(150, 260, rr) * np.exp(-rr / 700), self.ramp(np.clip(rr / 900, 0, 1)), 0.10)
        frosted = blur(cv.px.copy(), 16)
        panels = [rect for rect, _, _ in cols] + [panel]
        for rect in panels:
            cv.over(blur(cov(sd_rect(x, y - 10, rect, 24)), 14), BLACK, 0.5)
        for rect in panels:
            d = sd_rect(x, y, rect, 24)
            m = cov(d)
            cv.over(m, frosted[..., :3] * 1.25 + rgb("ff1d2c5c") * 0.12 + 0.018)
            ry, rh = rect[1], rect[3]
            cv.add(m * smooth(ry + rh * 0.5, ry, y), WHITE, 0.035)
            t = np.clip((y - ry) / rh, 0, 1)
            cv.over(cov(np.abs(d + 1.0) - 0.7) * (0.34 - 0.26 * t), ramp(t, [(0, "ffffffff"), (1, "ff8aa2e8")]))
        cv.px[..., :3] += np.random.default_rng(3).standard_normal(cv.px.shape[:2] + (1,)).astype(np.float32) * 0.006
        for (gx, gy, gw, gh), n, letter in cols:
            self.text(cv, letter, "michroma", 12, gx + gw - 20, gy + 30, rgb(CAPTION), 0.8, anchor="rs")
            hx = np.clip((x - gx - 20) / (gw - 40), 0, 1)
            cv.over(cov(np.abs(y - gy - HEAD_H) - 0.5) * (x > gx + 20) * (x < gx + gw - 20) * (1 - hx) ** 1.2,
                    self.ramp(hx), 0.55)
            for i in range(n):
                sy = gy + HEAD_H + i * SLOT_H
                self.numeral(cv, i, gx + gw - 14, sy + 20)
                if i:
                    cv.over(cov(np.abs(y - sy) - 0.5) * (x > gx + 24) * (x < gx + gw - 24), WHITE, 0.05)
        for wx, wy, ww, wh in wells:
            d = sd_rect(x, y, (wx, wy, ww, wh), 18)
            cv.over(cov(d), BLACK, 0.28)
            cv.over(cov(np.abs(d + 0.8) - 0.6), WHITE, 0.10)
            self.numeral(cv, 0, wx + ww - 14, wy + 20)
        scene.deco(cv)
        return cv

    def numeral(self, cv, i, x, y):
        self.text(cv, f"{i + 1:02d}", "michroma", 9, x, y, rgb(CAPTION), 0.6, tracking=1, anchor="rs")

    # ------------------------------------------------------------------ panel furniture

    def brand(self, cv, panel):
        px, py, pw, _ = panel
        x, _ = cv.grid()
        self.text(cv, "PEACOCK", "michroma", 11, px + 30, py + 30, rgb(CAPTION), 0.9, tracking=6)
        wm = text_mask(cv.w, cv.h, self.name.upper(), "michroma", 40, px + 28, py + 76, tracking=9)
        iri = self.ramp(np.clip((x - px - 30) / 330, 0, 1))
        cv.glow(wm, iri, 9, 0.55)
        cv.over(wm, iri * 0.55 + 0.45)
        self.text(cv, self.tagline, "michroma", 9, px + pw - 30, py + 30, rgb(CAPTION), 0.7, tracking=3, anchor="rs")

    def page_dots(self, panel, k, n):
        """Viz: the dots of a function key that holds n sub-tabs, sub-tab k lit, right-aligned under
        the tagline on the wordmark row, which brand() leaves empty. The MPC's tab bar shows only
        the current sub-tab's name, so these tell the player the key holds more pages."""
        dot, lit, gap, pad = 6, 18, 7, 8
        w, h = 2 * pad + lit + (n - 1) * (dot + gap), 2 * pad + dot
        px, py, pw, _ = panel
        x0 = px + pw - 30 + pad - w
        if x0 + pad < px + 28 + text_width(self.name.upper(), font("michroma", 40), 9) + 16:
            raise SystemExit(f"peacock_art: {self.name}: {n} page dots do not fit beside the wordmark in {panel}")

        def draw(_):
            cv = Canvas(w, h)
            x, y = cv.grid()
            cx = pad
            for i in range(n):
                m = cov(sd_rect(x, y, (cx, pad, lit if i == k else dot, dot), dot / 2))
                if i == k:
                    cv.glow(m, self.key, 2.5, 0.9)
                    cv.over(m, self.key * 0.7 + 0.3)
                else:
                    cv.over(m, WHITE, 0.35)
                cx += (lit if i == k else dot) + gap
            return cv

        return Viz(f"dots_{k + 1}of{n}.png", None, 1, (x0, py + 61 - h // 2, w, h), draw)

    def caption(self, cv, text, x, y, anchor="ls", a=0.9, size=11, tracking=5):
        self.text(cv, text, "michroma", size, x, y, rgb(CAPTION), a, tracking=tracking, anchor=anchor)

    def well(self, cv, rect, r=16, pad=10):
        x, y = cv.grid()
        wr = (rect[0] - pad, rect[1] - pad, rect[2] + 2 * pad, rect[3] + 2 * pad)
        d = sd_rect(x, y, wr, r)
        cv.over(cov(d), rgb(NAVY_BOT), 0.55)
        cv.over(cov(d) * smooth(wr[1] + 14, wr[1], y), BLACK, 0.35)
        cv.over(cov(np.abs(d + 0.8) - 0.6), WHITE, 0.10)

    def pill(self, cv, rect):
        x, y = cv.grid()
        lx, ly, lw, lh = rect
        d = sd_rect(x, y, (lx - 3, ly - 3, lw + 6, lh + 6), (lh + 6) / 2)
        cv.over(cov(d), BLACK, 0.4)
        cv.over(cov(np.abs(d + 0.8) - 0.6), WHITE, 0.09)

    def lens_well(self, cv, rect, label, rings=(0.33, 0.66)):
        x, y = cv.grid()
        cx, cy, cr = rect[0] + rect[2] / 2, rect[1] + rect[3] / 2, rect[2] / 2 + 6
        rc = np.hypot(x - cx, y - cy)
        cv.over(cov(rc - cr), BLACK, 0.35)
        cv.over(cov(np.abs(rc - cr) - 0.6), WHITE, 0.10)
        for k in rings:
            cv.over(cov(np.abs(rc - cr * k) - 0.5), WHITE, 0.045)
        a = np.arctan2(y - cy, x - cx)
        cv.over(cov(np.abs(np.sin(a * 36)) / 36 * rc - 0.6) * (rc > cr + 5) * (rc < cr + 11), WHITE, 0.16)
        self.caption(cv, label, rect[0] + rect[2] + 10, rect[1] + rect[3] + 26, anchor="rs", a=0.7, size=9, tracking=3)

    def spec_line(self, cv, x, y):
        self.text(cv, self.spec, "grotesk:Medium", 11, x, y, rgb(CAPTION), 0.65, tracking=1.5)

    # ------------------------------------------------------------------ shared viz strips

    def level(self, t, w=300, h=24):
        cv = Canvas(w, h)
        x, y = cv.grid()
        fw = max(t * (w - 8), 0)
        if fw > 1:
            d = sd_rect(x, y, (4, 4, fw, h - 8), (h - 8) / 2)
            col = self.ramp(np.clip(x / w, 0, 1))
            cv.glow(cov(d), col, 4, 0.8)
            cv.over(cov(d), col * 0.75 + 0.25)
            cv.add(cov(d) * smooth(h / 2, 4, y), WHITE, 0.25)
        return cv

    def blank(self, w, h):
        return Canvas(w, h)

    # Plume ---------------------------------------------------------------

    def wave(self, title, sub, env, w=640, h=132, band=20):
        cv = Canvas(w, h)
        x, y = cv.grid()
        self.text(cv, title, "michroma", 10, 2, 13, rgb(VALUE), 0.85, tracking=3)
        if sub:
            self.text(cv, sub, "michroma", 8, w - 2, 13, rgb(CAPTION), 0.8, tracking=2, anchor="rs")
        wh, mid = h - band, band + (h - band) / 2
        if env is None:
            dash = (np.floor(x / 8) % 2 == 0)
            cv.over(cov(np.abs(y - mid) - 0.6) * dash, WHITE, 0.25)
            return cv
        column = np.clip(np.floor(x[0]).astype(int), 0, w - 1)     # one envelope value per MPC column
        e = np.asarray(env, np.float64)[column][None, :] * (wh / 2 - 4)
        d = np.abs(y - mid) - e
        m = cov(d) * (y > band)
        col = self.ramp(np.clip(x / w, 0, 1))
        vfade = 1 - 0.55 * np.clip(np.abs(y - mid) / (wh / 2), 0, 1)
        cv.glow(m, col, 5, 0.35)
        cv.over(m * vfade, col * 0.75 + 0.1, 0.8)
        cv.over(cov(np.abs(d + 0.5) - 0.7) * (y > band), col * 0.4 + 0.6, 0.65)
        return cv

    WAVE_BAR = (20, 112)              # one of the 32 columns a File waveform is drawn with
    WAVE_TINTS = 8                    # colour steps across the 32 columns (one strip each)

    def wave_bar(self, t, tint, w=20, h=112):
        """A mirrored column of height t, coloured like the factory waveforms at its place."""
        cv = Canvas(w, h)
        x, y = cv.grid()
        mid = h / 2
        half = max(t * (mid - 5), 1.2)
        d = sd_rect(x, y, (w / 2 - 4, mid - half, 8, 2 * half), 4)
        col = self.ramp((tint + 0.5) / self.WAVE_TINTS)
        vfade = 1 - 0.5 * np.clip(np.abs(y - mid) / mid, 0, 1)
        cv.glow(cov(d), col, 3, 0.5)
        cv.over(cov(d) * vfade, col * 0.75 + 0.2, 0.9)
        return cv

    def scroll_thumb(self, p, w=12, h=252, thumb=36):
        """Where the list's cursor sits in the folder."""
        cv = Canvas(w, h)
        x, y = cv.grid()
        cv.over(cov(sd_rect(x, y, (w / 2 - 1, 2, 2, h - 4), 1)), WHITE, 0.08)
        ty = 2 + p * (h - 4 - thumb)
        d = sd_rect(x, y, (w / 2 - 3, ty, 6, thumb), 3)
        cv.glow(cov(d), self.key, 3, 0.8)
        cv.over(cov(d), self.key * 0.6 + 0.4)
        return cv

    def scrub(self, p, w=640, h=18):
        cv = Canvas(w, h)
        x, y = cv.grid()
        px = 6 + p * (w - 12)
        dm = cov(np.abs(x - px) + np.abs(y - h / 2) - 5.5)
        tick = cov(np.abs(x - px) - 0.8) * (y < h / 2)
        cv.glow(dm, self.key, 4, 1.3)
        cv.over(np.clip(dm + tick, 0, 1), WHITE)
        return cv

    MARK, MARK_FRAMES = (640, 12), 65    # the row under the waveform where the region's ends and the loop sit

    def region_mark(self, v, loop, w=640, h=12):
        """At v of the source, on the scrub's scale: a region end (a bar; Start and End swap
        freely, so they look alike) or a loop point (a triangle pointing up at the waveform)."""
        cv = Canvas(w, h)
        x, y = cv.grid()
        px = 6 + v * (w - 12)
        if loop:
            hw, top, base = 5.0, 2.0, h - 1.0
            d = np.maximum((np.abs(x - px) * (base - top) - (y - top) * hw) / np.hypot(base - top, hw), y - base)
            col = self.cols[3]
        else:
            d = sd_rect(x, y, (px - 1.5, 0, 3, h), 1.5)
            col = self.key
        cv.glow(cov(d), col, 3, 0.9)
        cv.over(cov(d), col * 0.5 + 0.5)
        return cv

    def region_marks(self, x0, y0):
        """Loop Start and Loop End share one strip, Start and End another, drawn over the loop's
        (all four sit on the source's ends by default)."""
        w, h = self.MARK
        n = self.MARK_FRAMES
        return tuple(Viz(file, name, n, (x0, y0, w, h), lambda k, loop=loop: self.region_mark(k / (n - 1), loop, w, h))
                     for file, name, loop in (("mark_loop.png", "Loop Start", True), ("mark_loop.png", "Loop End", True),
                                              ("mark_end.png", "Start", False), ("mark_end.png", "End", False)))

    def window_view(self, shape, w=300, h=96):
        cv = Canvas(w, h)
        x, y = cv.grid()
        u = np.linspace(0, 1, 160)
        x0, x1, top, base = 6, w - 6, 8, h - 8
        curve = window_shape(shape, u)
        under = np.interp(x, x0 + u * (x1 - x0), base - curve * (base - top), left=base, right=base)
        fill = cov(under - y) * (x > x0) * (x < x1)
        col = self.ramp(np.clip((x - x0) / (x1 - x0), 0, 1))
        cv.over(fill * smooth(base, top, y), col, 0.45)
        pts = list(zip(x0 + u * (x1 - x0), base - curve * (base - top)))
        line = cov(sd_polyline(x, y, pts, 1.1))
        cv.glow(line, col, 3, 0.7)
        cv.over(line, col * 0.4 + 0.6)
        return cv

    def cloud(self, t, S):
        cv = Canvas(S, S)
        x, y = grid(S, S, S / 2, S / 2)
        r = np.hypot(x, y)
        R = S / 2 - 8
        life = 0.25 + 0.75 * t
        lens = R * 0.86
        cv.over(cov(r - lens), ramp(np.clip((y + lens) / (2 * lens), 0, 1), [(0, "ff1c2d66"), (1, "ff050a1a")]), 0.6)
        hue = self.ramp(np.clip((ang(x, y) + np.pi) / (2 * np.pi), 0, 1))
        cv.add(np.exp(-((r - lens) / (R * 0.035)) ** 2), hue, 0.35 + 0.4 * t)
        cv.add(np.exp(-(r / (R * 0.42)) ** 2), self.cols[0], 0.45 * life)
        cv.add(np.exp(-(r / (R * 0.16)) ** 2), self.key, 0.55 * life)
        acc = np.zeros_like(cv.px[..., :3])
        rng = np.random.default_rng(21)
        for k in range(240):
            s_ = rng.uniform(0.08, 1.0) ** 0.8
            a = (k % 2) * np.pi + s_ * 4.4 + rng.normal(0, 0.22)
            rad = 0.06 + 0.72 * s_ + rng.normal(0, 0.03)
            size = rng.uniform(0.5, 1.0) if rng.uniform() < 0.97 else 0.99
            thr = rng.uniform(0, 0.95)
            col = self.ramp(np.float32(min(s_ * 1.1, 1))) * 0.6 + 0.4
            on = float(smooth(thr, thr + 0.06, t))
            if on <= 0:
                continue
            gx, gy = S / 2 + rad * math.cos(a) * R, S / 2 + rad * math.sin(a) * R
            splat(acc, gx, gy, 0.6 + 0.9 * size, col * on * 1.1)
            if size > 0.95:
                for s2 in np.linspace(-6, 6, 13):
                    w_ = col * on * 0.14 * (1 - abs(s2) / 7)
                    splat(acc, gx + s2, gy, 0.5, w_)
                    splat(acc, gx, gy + s2, 0.5, w_)
        glow = blur(acc, 5)
        cv.px[..., :3] += acc * 0.95 + glow * 1.4
        cv.px[..., 3] = 1 - (1 - cv.px[..., 3]) * (1 - np.clip((acc + glow).max(-1), 0, 1))
        a = ang(x, y)
        cv.add(np.exp(-((r - lens * 0.9) / 2.5) ** 2) * np.exp(-((a + 0.9) / 0.45) ** 2), WHITE, 0.45)
        cv.over(cov(r - R * 0.07), rgb(NAVY_BOT), 0.9 * (1 - 0.6 * t))
        return cv

    # Iris ----------------------------------------------------------------

    def iris(self, t, S, blades=8):
        """A camera iris of glass blades; the aperture opens with grain activity."""
        cv = Canvas(S, S)
        x, y = grid(S, S, S / 2, S / 2)
        r, a = np.hypot(x, y), np.arctan2(y, x)
        R = S / 2 - 8
        inside = cov(r - R)
        ap = R * (0.16 + 0.58 * t)
        # what shows through the aperture: the live input as a glowing ring and a grain sparkle
        cv.over(inside, ramp(np.clip((y + R) / (2 * R), 0, 1), [(0, "ff10204a"), (1, "ff040816")]), 0.85)
        cv.add(np.exp(-((r - ap * 0.62) / 2.2) ** 2) * inside, self.key, 0.9)
        cv.add(np.exp(-(r / (ap * 0.55 + 1)) ** 2), self.cols[0], 0.35 + 0.4 * t)
        acc = np.zeros_like(cv.px[..., :3])
        rng = np.random.default_rng(5)
        for k in range(160):
            rad, th, thr = rng.uniform(0, 1) ** 0.6, rng.uniform(-np.pi, np.pi), rng.uniform(0, 0.95)
            on = float(smooth(thr, thr + 0.08, t))
            if on > 0:
                splat(acc, S / 2 + rad * ap * math.cos(th), S / 2 + rad * ap * math.sin(th), 0.8,
                      self.ramp(np.float32(rad)) * on * 1.2)
        cv.px[..., :3] += acc + blur(acc, 3) * 1.2
        cv.px[..., 3] = np.maximum(cv.px[..., 3], np.clip((acc + blur(acc, 3)).max(-1), 0, 1))
        # blades: discs pushed outwards as the aperture opens, painted in order with a thin-film rim
        br = R * 0.95
        rot = 0.9 - 0.7 * t
        for k in range(blades):
            th = 2 * np.pi * k / blades + rot
            c = ap + br
            bx, by = c * math.cos(th + 0.55), c * math.sin(th + 0.55)
            d = np.maximum(np.hypot(x - bx, y - by) - br, r - R)
            m = cov(d)
            u = np.clip((np.arctan2(y - by, x - bx) - th + np.pi) % (2 * np.pi) / (2 * np.pi), 0, 1)
            fill = ramp(np.clip(r / R, 0, 1), [(0, "ff1a2a5e"), (1, "ff0a1230")])
            cv.over(m, fill, 0.93)
            cv.add(m * smooth(0, 1, u) * 0.06, WHITE)
            edge = cov(np.abs(np.hypot(x - bx, y - by) - br) - 0.8) * (r < R - 1)
            cv.over(edge, self.ramp(np.clip(r / R, 0, 1)) * 0.7 + 0.3, 0.75)
            cv.glow(edge, self.ramp(np.clip(r / R, 0, 1)), 2.5, 0.35)
        cv.over(cov(np.abs(r - R) - 1.2), WHITE, 0.25)
        hue = self.ramp(np.clip((ang(x, y) + np.pi) / (2 * np.pi), 0, 1))
        cv.add(np.exp(-((r - R + 3) / 2.5) ** 2), hue, 0.55)
        cv.add(np.exp(-((r - R * 0.9) / 3) ** 2) * np.exp(-((ang(x, y) + 0.9) / 0.4) ** 2), WHITE, 0.35)
        return cv

    def gold_wash(self, on, S):
        cv = Canvas(S, S)
        if not on:
            return cv
        x, y = grid(S, S, S / 2, S / 2)
        r = np.hypot(x, y)
        R = S / 2 - 8
        gold = rgb("ffe8b74a")
        cv.over(cov(r - R), gold, 0.22)
        cv.add(np.exp(-((r - R + 2) / 3) ** 2), gold, 0.9)
        self.text(cv, "FROZEN", "michroma", 10, S / 2, S - 2, gold, 1.0, tracking=4, anchor="ms", glow=4)
        return cv

    # Halo ----------------------------------------------------------------

    def rings(self, t, S, n=7):
        cv = Canvas(S, S)
        x, y = grid(S, S, S / 2, S / 2)
        r = np.hypot(x, y)
        R = S / 2 - 8
        cv.over(cov(r - R), ramp(np.clip((y + R) / (2 * R), 0, 1), [(0, "ff141f4c"), (1, "ff040816")]), 0.7)
        cv.add(np.exp(-(r / (R * (0.18 + 0.2 * t))) ** 2), self.key, 0.25 + 0.6 * t)
        for j in range(n):
            rj = R * (0.2 + 0.74 * j / (n - 1))
            lit = float(smooth(j / n - 0.05, j / n + 0.12, t))
            col = self.ramp(np.float32(j / (n - 1)))
            ring = np.exp(-((r - rj) / 1.6) ** 2)
            cv.add(ring, col, 0.12 + 0.75 * lit)
            cv.glow(ring * lit, col, 5, 0.5)
        cv.over(cov(np.abs(r - R) - 0.8), WHITE, 0.18)
        cv.add(np.exp(-((r - R * 0.9) / 3) ** 2) * np.exp(-((ang(x, y) + 0.9) / 0.4) ** 2), WHITE, 0.3)
        return cv

    # Halo's Voice A and Voice B choices, in parameter order, as semitones (Detune: +-8 cents,
    # drawn wider so the pair reads as two bars).
    INTERVALS = {"Oct Up": (12,), "5th Up": (7,), "Oct+5 Up": (19,), "2 Oct Up": (24,), "Oct Dn": (-12,),
                 "Detune": (-0.6, 0.6), "4th Up": (5,), "4th Dn": (-5,), "5th Dn": (-7,), "Oct+5 Dn": (-19,),
                 "2 Oct Dn": (-24,)}

    def interval(self, choice, w=320, h=60):
        cv = Canvas(w, h)
        x, y = cv.grid()
        for st in self.INTERVALS[choice]:
            px = 10 + (st + 24) / 48 * (w - 20)
            col = self.ramp(np.float32((st + 24) / 48))
            bar = cov(sd_rect(x, y, (px - 2, 12, 4, 30), 2))
            cv.glow(bar, col, 5, 1.2)
            cv.over(bar, col * 0.4 + 0.6)
            if abs(st) >= 1:
                tip = 6 if st > 0 else 48
                chev = [(px - 5, tip + 5 * np.sign(st)), (px, tip), (px + 5, tip + 5 * np.sign(st))]
                cv.over(cov(sd_polyline(x, y, chev, 0.9)), WHITE, 0.9)
        return cv

    def interval_ruler(self, cv, rect):
        x, y = cv.grid()
        rx, ry, rw, rh = rect
        inr = (x > rx + 10) & (x < rx + rw - 10)
        cv.over(cov(np.abs(y - ry - 27) - 0.5) * inr, WHITE, 0.18)
        for st in range(-24, 25):
            px = rx + 10 + (st + 24) / 48 * (rw - 20)
            major = st % 12 == 0
            L = 9 if major else (6 if abs(st) in (5, 7, 19) else 3)
            cv.over(cov(np.abs(x - px) - 0.5) * (np.abs(y - ry - 27) < L), WHITE, 0.4 if major else 0.18)
        for st, lab in ((-24, "-24"), (-12, "-12"), (0, "0"), (12, "+12"), (24, "+24")):
            px = rx + 10 + (st + 24) / 48 * (rw - 20)
            self.text(cv, lab, "michroma", 8, px, ry + rh + 12, rgb(CAPTION), 0.75, anchor="ms")

    def halo_freeze(self, on, S):
        cv = Canvas(S, S)
        if not on:
            return cv
        x, y = grid(S, S, S / 2, S / 2)
        r, a = np.hypot(x, y), np.arctan2(y, x)
        R = S / 2 - 8
        ice = rgb("ffdff4ff")
        cv.over(cov(r - R), ice, 0.08)
        facets = cov(np.abs(np.sin(a * 12)) * r / 12 - 0.7) * (r > R - 14) * (r < R - 2)
        cv.over(facets, ice, 0.55)
        cv.add(np.exp(-((r - R + 2) / 2.5) ** 2), ice, 0.8)
        self.text(cv, "FREEZE", "michroma", 10, S / 2, S - 2, ice, 1.0, tracking=4, anchor="ms", glow=4, gcol=self.key)
        return cv

    # Ferro ---------------------------------------------------------------

    MACHINES = ("30 IPS", "15 IPS", "7.5 IPS", "Cassette", "VHS")

    def reel(self, cv, cx, cy, R, pack, x, y):
        r, a = np.hypot(x - cx, y - cy), np.arctan2(y - cy, x - cx)
        cv.over(cov(r - R), rgb("ff0c1636"), 0.55)
        cv.over(cov(np.abs(r - R) - 0.9), WHITE, 0.30)
        cv.over(cov(r - pack) * (r > R * 0.32), rgb("ff2a1d14"), 0.85)
        cv.over(cov(np.abs(r - pack) - 0.6), self.cols[0], 0.45)
        for k in range(3):
            th = k * 2 * np.pi / 3 + 0.4
            d = np.abs(((a - th + np.pi) % (2 * np.pi)) - np.pi) * r - 0.5 * r * 0.55
            spoke = cov(np.maximum(d, -(r - R * 0.38))) * (r < pack - 2) * (r > R * 0.36)
            cv.over(spoke, rgb("ff0e1838"), 0.9)
            col = self.ramp(np.float32(k / 3))
            cv.over(cov(np.abs(d) - 0.7) * (r < pack - 2) * (r > R * 0.36), col, 0.6)
        cv.over(cov(r - R * 0.3), rgb("ff1d2c5c"))
        cv.over(cov(np.abs(r - R * 0.3) - 0.7), WHITE, 0.4)
        cv.over(cov(r - R * 0.09), BLACK, 0.8)

    def hub(self, cv, cx, cy, R, x, y):
        r, a = np.hypot(x - cx, y - cy), np.arctan2(y - cy, x - cx)
        teeth = R * (0.82 + 0.18 * (np.cos(a * 6) > 0.3))
        cv.over(cov(r - R * 1.7), rgb("ff2a1d14"), 0.8)
        cv.over(cov(np.abs(r - R * 1.7) - 0.6), self.cols[0], 0.4)
        cv.over(cov(r - R), WHITE, 0.85)
        cv.over(cov(r - teeth + 0.5) * (r < R), rgb("ff0c1636"), 1.0)

    def machine(self, i, w=400, h=150):
        cv = Canvas(w, h)
        x, y = cv.grid()
        kind = self.MACHINES[i]
        if i <= 2:
            R = 64 if i < 2 else 52
            lx, rx, cy = 102, w - 102, 70
            for cx, pack in ((lx, R * 0.9), (rx, R * 0.62)):
                self.reel(cv, cx, cy, R, pack, x, y)
            path = [(lx - R * 0.35, cy + R * 0.82), (w / 2 - 28, h - 12), (w / 2 + 28, h - 12), (rx + R * 0.25, cy + R * 0.58)]
            cv.over(cov(sd_polyline(x, y, path, 1.0)), rgb("ff6a4a30"), 0.9)
            head = cov(sd_rect(x, y, (w / 2 - 14, h - 22, 28, 14), 4))
            cv.over(head, rgb("ff1d2c5c"))
            cv.over(cov(np.abs(sd_rect(x, y, (w / 2 - 14, h - 22, 28, 14), 4)) - 0.6), self.key, 0.8)
        else:
            vhs = kind == "VHS"
            shell = (14, 14, w - 28, h - 28) if vhs else (48, 8, w - 96, h - 16)
            d = sd_rect(x, y, shell, 10 if vhs else 12)
            cv.over(cov(d), rgb("ff0a0f24" if vhs else "ff121c40"), 0.92)
            cv.over(cov(np.abs(d + 0.8) - 0.7), self.ramp(np.clip(x / w, 0, 1)), 0.7)
            win = (w / 2 - 70, 46, 140, 46) if not vhs else (w / 2 - 80, 40, 160, 44)
            dw = sd_rect(x, y, win, 6)
            cv.over(cov(dw), rgb("ff03060f"), 0.9)
            cv.over(cov(np.abs(dw) - 0.5), WHITE, 0.25)
            hx = 64 if not vhs else 84
            for cx in (w / 2 - hx, w / 2 + hx):
                self.hub(cv, cx, 69 if not vhs else 62, 13, x, y)
            if not vhs:
                lab = (70, 18, w - 140, 20)
                cv.over(cov(sd_rect(x, y, lab, 4)), self.cols[0], 0.25)
                for sx, sy in ((58, 18), (w - 58, 18), (58, h - 18), (w - 58, h - 18)):
                    cv.over(cov(np.hypot(x - sx, y - sy) - 3.2), WHITE, 0.35)
                cv.over(cov(sd_rect(x, y, (w / 2 - 60, h - 34, 120, 22), 4)), BLACK, 0.4)
            else:
                cv.over(cov(sd_rect(x, y, (40, 26, w - 80, 8), 3)), self.cols[1], 0.35)
                cv.over(cov(sd_rect(x, y, (w / 2 - 110, h - 42, 220, 16), 3)), BLACK, 0.45)
        self.text(cv, kind.upper(), "michroma", 10, w / 2, 12 if i <= 2 else (h - 12 if kind == "Cassette" else h - 17),
                  rgb(VALUE), 0.9, tracking=3, anchor="ms" if i <= 2 else "ms")
        return cv

    VU_W, VU_H = 300, 160
    VU_SPAN = math.radians(48)

    def vu_angle(self, t):
        return -self.VU_SPAN + 2 * self.VU_SPAN * t

    def vu(self, t):
        w, h = self.VU_W, self.VU_H
        cv = Canvas(w, h)
        x, y = grid(w, h, w / 2, h - 10)
        a = self.vu_angle(t)
        p0, p1 = polar(18, a), polar(132, a)
        needle = cov(sd_capsule(x, y, *p0, *p1, 1.1))
        col = self.ramp(np.float32(0.15 + 0.5 * t))
        cv.glow(needle, col, 4, 1.1)
        cv.over(needle, WHITE)
        tip = np.exp(-((x - p1[0]) ** 2 + (y - p1[1]) ** 2) / (2 * 9 ** 2))
        cv.add(tip, col, 0.5 * t)
        cv.over(cov(np.hypot(x, y) - 9), rgb("ff1d2c5c"))
        cv.over(cov(np.abs(np.hypot(x, y) - 9) - 0.7), WHITE, 0.5)
        return cv

    def vu_scale(self, cv, rect):
        rx, ry, w, h = rect
        x, y = grid(cv.w, cv.h, rx + w / 2, ry + h - 10)
        r, a = np.hypot(x, y), ang(x, y)
        span = self.VU_SPAN
        cv.over(cov(np.abs(r - 122) - 0.7) * (np.abs(a) <= span) * (y < 0), WHITE, 0.25)
        red0 = self.vu_angle(20 / 23)
        hot = cov(np.abs(r - 125) - 2.2) * (a >= red0) * (a <= span) * (y < 0)
        cv.over(hot, rgb("ffd45ad0"), 0.8)
        for vu_db, lab in ((-20, "-20"), (-10, "-10"), (-7, "-7"), (-5, "-5"), (-3, "-3"), (-2, None), (-1, None),
                           (0, "0"), (1, None), (2, None), (3, "+3")):
            ta = self.vu_angle((vu_db + 20) / 23)
            p0, p1 = polar(122, ta), polar(131 if lab else 127, ta)
            cv.over(cov(sd_capsule(x, y, *p0, *p1, 0.7)), WHITE, 0.55)
            if lab:
                lx, ly = polar(143, ta)
                self.text(cv, lab, "michroma", 8, rx + w / 2 + lx, ry + h - 10 + ly + 4, rgb(CAPTION), 0.85, anchor="ms")
        self.text(cv, "VU", "michroma", 14, rx + w / 2, ry + h - 46, rgb(VALUE), 0.55, tracking=4, anchor="ms")

    def sat(self, t, w=300, h=20):
        cv = Canvas(w, h)
        x, y = cv.grid()
        segs = 24
        sw = (w - 8) / segs
        for k in range(segs):
            if (k + 0.5) / segs > t:
                break
            m = cov(sd_rect(x, y, (4 + k * sw + 1, 4, sw - 2, h - 8), 2))
            col = self.ramp(np.float32(0.1 + 0.55 * k / segs))
            cv.glow(m, col, 3, 0.5)
            cv.over(m, col * 0.75 + 0.25)
        return cv

    # Cryo ----------------------------------------------------------------

    SLICES = ("1/1", "1/2", "1/4", "1/8", "1/16")

    def slices(self, i, S):
        cv = Canvas(S, S)
        x, y = grid(S, S, S / 2, S / 2)
        r, a = np.hypot(x, y), ang(x, y)
        R = S / 2 - 8
        n = 2 ** i
        r0, r1 = R * 0.58, R * 0.92
        cv.over(cov(r - R), ramp(np.clip((y + R) / (2 * R), 0, 1), [(0, "ff102454"), (1, "ff040816")]), 0.75)
        ring = (r > r0) & (r < r1)
        seg = (a % (2 * np.pi)) / (2 * np.pi) * n
        frac = seg - np.floor(seg)
        gap = np.minimum(frac, 1 - frac) * 2 * np.pi * r / n
        body = cov(np.maximum(1.6 - gap, np.maximum(r0 - r, r - r1)))
        ice = self.ramp(np.clip((r - r0) / (r1 - r0), 0, 1)) * 0.6 + 0.35
        cv.over(body, ice, 0.38)
        cv.add(body * smooth(r1, r0, r), WHITE, 0.08)
        edge = cov(np.abs(np.maximum(1.6 - gap, np.maximum(r0 - r, r - r1))) - 0.6)
        cv.over(edge * ring, WHITE, 0.55)
        self.text(cv, self.SLICES[i], "michroma", 18, S / 2, S / 2 + 4, rgb(VALUE), 0.92, tracking=1, anchor="ms",
                  glow=4, gcol=self.key)
        self.text(cv, "SLICE", "michroma", 8, S / 2, S / 2 + 22, rgb(CAPTION), 0.8, tracking=3, anchor="ms")
        return cv

    def orbit(self, p, S):
        cv = Canvas(S, S)
        x, y = grid(S, S, S / 2, S / 2)
        r, a = np.hypot(x, y), ang(x, y)
        R = S / 2 - 8
        r0, r1 = R * 0.58, R * 0.92
        th = 2 * np.pi * p - np.pi
        behind = ((th - a) % (2 * np.pi))
        trail = np.exp(-behind / 0.5) * ((r > r0) & (r < r1))
        cv.add(trail, self.key, 0.35)
        p0, p1 = polar(r0 - 4, th), polar(r1 + 4, th)
        line = cov(sd_capsule(x, y, *p0, *p1, 1.2))
        cv.glow(line, self.key, 5, 1.2)
        cv.over(line, WHITE)
        bx, by = polar(r1 + 4, th)
        bead = cov(np.hypot(x - bx, y - by) - 4.5)
        cv.glow(bead, self.key, 4, 1.0)
        cv.over(bead, WHITE)
        return cv

    def frost(self, on, S):
        cv = Canvas(S, S)
        if not on:
            return cv
        x, y = grid(S, S, S / 2, S / 2)
        r = np.hypot(x, y)
        R = S / 2 - 8
        frost = rgb("ffe6f7ff")
        cv.over(cov(r - R), frost, 0.10)
        rng = np.random.default_rng(9)
        d = np.full(x.shape, 1e9, np.float32)
        for _ in range(26):
            th = rng.uniform(-np.pi, np.pi)
            rr = R * rng.uniform(0.55, 0.98)
            cx, cy = rr * math.cos(th), rr * math.sin(th)
            L = rng.uniform(6, 14)
            for k in range(3):
                t2 = th + k * np.pi / 3
                d = np.minimum(d, sd_capsule(x, y, cx - L * math.cos(t2), cy - L * math.sin(t2),
                                             cx + L * math.cos(t2), cy + L * math.sin(t2), 0.5))
        cv.over(cov(d) * (r < R), frost, 0.55)
        cv.add(np.exp(-((r - R + 2) / 2.5) ** 2), frost, 0.7)
        self.text(cv, "FROZEN", "michroma", 10, S / 2, S - 2, frost, 1.0, tracking=4, anchor="ms", glow=4, gcol=self.key)
        return cv

    # ------------------------------------------------------------------ scenes

    def wave_bars(self, x0, y0, when=()):
        """The 32 columns bound to Wave 1..32: the playing source's waveform as the plugin measured it."""
        bw, bh = self.WAVE_BAR
        per = 32 // self.WAVE_TINTS
        return tuple(Viz(f"wave_bar_{k // per}.png", f"Wave {k + 1}", 32, (x0 + k * bw, y0, bw, bh),
                         lambda f, t=k // per: self.wave_bar(f / 31, t), when) for k in range(32))

    def scene_plume(self, panel, sources):
        """sources: [(title, sub, envelope or None)] one per Source choice; the File choice's
        envelope is None and its waveform comes from the Wave parameters instead."""
        px, py, pw, ph = panel
        wave = (px + 30, py + 92, 640, 132)
        marks = (px + 30, wave[1] + wave[3] + 6) + self.MARK
        scrub = (px + 30, marks[1] + marks[3] + 4, 640, 18)
        level = (px + 30, py + 322, 300, 24)
        window = (px + 30, py + 412, 300, 96)
        lens = (px + pw - 30 - 256, py + 300, 256, 256)
        file_only = ("Source", "File")
        file_name = Readout("File", (wave[0] + 120, wave[1] - 2, 520, 20),
                            TextStyle("Titillium Web", "SemiBold", 18, VALUE, "right verticallyCentred"),
                            ("M" * 31,), file_only)
        viz = self.wave_bars(wave[0], wave[1] + 20, file_only) + (
            Viz("wave_src.png", "Source", len(sources), wave, lambda k: self.wave(*sources[k])),
            Viz("viz_pos.png", "Viz Pos", 32, scrub, lambda k: self.scrub(k / 31)),
            Viz("viz_level.png", "Viz Level", 32, level, lambda k: self.level(k / 31)),
            Viz("window_view.png", "Window", 4, window,
                lambda k: self.window_view(("Smooth", "Soft", "Perc", "Gate")[k])),
            # 24 frames, not Iris's 32: the DICE page's background had to fit Plume's 40 MiB.
            Viz("viz_grains.png", "Viz Grains", 24, lens, lambda k: self.cloud(k / 23, 256)),
        ) + self.region_marks(*marks[:2])

        def deco(cv):
            self.brand(cv, panel)
            self.well(cv, wave)
            x, y = cv.grid()
            inwave = (x > wave[0]) & (x < wave[0] + wave[2]) & (y > wave[1] + 20) & (y < wave[1] + wave[3])
            for k in range(1, 16):
                cv.over(cov(np.abs(x - wave[0] - k * wave[2] / 16) - 0.5) * inwave, WHITE, 0.035)
            cv.over(cov(np.abs(y - wave[1] - 20 - (wave[3] - 20) / 2) - 0.5) * inwave, WHITE, 0.07)
            cv.over(cov(np.abs(y - scrub[1] - 9) - 0.5) * (x > scrub[0] + 6) * (x < scrub[0] + scrub[2] - 6), WHITE, 0.16)
            for k in range(0, 17):
                tx = scrub[0] + 6 + k * (scrub[2] - 12) / 16
                cv.over(cov(np.abs(x - tx) - 0.5) * (np.abs(y - scrub[1] - 9) < (4 if k % 4 == 0 else 2)), WHITE, 0.25)
            self.caption(cv, "OUTPUT", level[0], level[1] - 14)
            self.pill(cv, level)
            self.caption(cv, "GRAIN WINDOW", window[0], window[1] - 14)
            self.well(cv, window, r=12, pad=6)
            self.spec_line(cv, px + 30, py + ph - 30)
            self.lens_well(cv, lens, "GRAIN CLOUD")
        return Scene(viz, deco, (lens[0] + 128, lens[1] + 128), readouts=(file_name,))

    ROWS, ROW_H = 7, 32

    def scene_browser(self, panel):
        """Plume's SAMPLE page: the folder list round the cursor (Row 1..7, Row 4 under the
        cursor), the file that plays, the loader's status, the playing source's waveform and the
        region it plays (Start, End and the loop, which REGION's knobs beside it turn)."""
        px, py, pw, ph = panel
        lx = px + 30
        rows = (lx, py + 112, pw - 60, self.ROWS * self.ROW_H)
        thumb = (rows[0] + rows[2] - 14, rows[1] + 2, 12, rows[3] - 4)
        file_y = rows[1] + rows[3] + 34
        wave = (lx, file_y + 46, 640, self.WAVE_BAR[1])
        marks = (lx, wave[1] + wave[3] + 10) + self.MARK
        scrub = (lx, marks[1] + marks[3] + 4, 640, 18)
        far = (3, "55"), (2, "88"), (1, "cc"), (0, "ff")
        readouts = []
        for r in range(self.ROWS):
            dist = abs(r - self.ROWS // 2)
            alpha = dict(far)[dist]
            style = (TextStyle("Titillium Web", "SemiBold", 28, VALUE) if dist == 0 else
                     TextStyle("Titillium Web", "Regular", 24 if dist < 3 else 22, alpha + NAME[2:]))
            readouts.append(Readout(f"Row {r + 1}", (rows[0] + 26, rows[1] + r * self.ROW_H, rows[2] - 60, self.ROW_H),
                                    style, ("M" * 31,)))
        readouts.append(Readout("Folder", (rows[0] + 2, rows[1] - 34, rows[2] - 4, 24),
                                TextStyle("Titillium Web", "SemiBold", 20, CAPTION), ("M" * 31,)))
        readouts.append(Readout("File", (lx, file_y, 470, 34), TextStyle("Titillium Web", "Regular", 26, VALUE),
                                ("M" * 31,)))
        readouts.append(Readout("Status", (lx + 480, file_y, 160, 34),
                                TextStyle("Titillium Web", "Regular", 20, CAPTION, "right verticallyCentred"),
                                ("first 2048 shown", "unsupported WAV", "first 60 s used", "loaded 59.9 s")))
        viz = self.wave_bars(wave[0], wave[1]) + self.region_marks(*marks[:2]) + (
            Viz("scroll_thumb.png", "Browse", 32, thumb, lambda k: self.scroll_thumb(k / 31, *thumb[2:])),
            Viz("viz_pos.png", "Viz Pos", 32, scrub, lambda k: self.scrub(k / 31)),
        )

        def deco(cv):
            self.brand(cv, panel)
            self.well(cv, rows, r=14, pad=6)
            x, y = cv.grid()
            cy = rows[1] + (self.ROWS // 2) * self.ROW_H
            cur = sd_rect(x, y, (rows[0] + 4, cy + 1, rows[2] - 30, self.ROW_H - 2), 10)
            cv.over(cov(cur), self.key, 0.10)
            cv.over(cov(np.abs(cur + 0.8) - 0.6), self.key, 0.45)
            cv.glow(cov(sd_rect(x, y, (rows[0] + 10, cy + 7, 4, self.ROW_H - 14), 2)), self.key, 4, 1.0)
            cv.over(cov(sd_rect(x, y, (rows[0] + 10, cy + 7, 4, self.ROW_H - 14), 2)), self.key * 0.5 + 0.5)
            self.caption(cv, "PLAYING", lx, file_y - 8)
            self.well(cv, wave, r=12, pad=6)
            inwave = (x > wave[0]) & (x < wave[0] + wave[2]) & (y > wave[1]) & (y < wave[1] + wave[3])
            for k in range(1, 16):
                cv.over(cov(np.abs(x - wave[0] - k * wave[2] / 16) - 0.5) * inwave, WHITE, 0.035)
            cv.over(cov(np.abs(y - wave[1] - wave[3] / 2) - 0.5) * inwave, WHITE, 0.07)
            cv.over(cov(np.abs(y - scrub[1] - 9) - 0.5) * (x > scrub[0] + 6) * (x < scrub[0] + scrub[2] - 6), WHITE, 0.16)
        return Scene(viz, deco, (rows[0] + rows[2] * 0.75, rows[1] + rows[3] / 2), readouts=tuple(readouts))

    def lens_scene(self, panel, lens_viz, strips, lone, lens_label, S):
        """Iris, Halo and Cryo. With no lone slot the lens is the hero: centred low in the panel
        under a row of up to two captioned strips. With a lone slot the strips stack top-left,
        the slot sits bottom-left and the lens is centred on the right."""
        px, py, pw, ph = panel
        placed = []
        if lone:
            lens = (px + pw - 34 - S, py + (ph + 100 - S) // 2, S, S)
            y0 = py + 132
            for strip in strips:
                w, h = strip[4]
                placed.append((strip, (px + 30, y0, w, h)))
                y0 += h + 58
            spec_y = y0 - 22
        else:
            lens = (px + (pw - S) // 2, py + 250, S, S)
            for k, strip in enumerate(strips):
                w, h = strip[4]
                placed.append((strip, (px + 30 if k == 0 else px + pw - 30 - w, py + 132, w, h)))
            spec_y = py + 132 + placed[0][1][3] + 36
        viz = [Viz(f, b, n, lens, d) for f, b, n, d in lens_viz]
        viz += [Viz(f, b, n, rect, d) for (_, f, b, n, _, d), rect in placed]
        lone_xy = (px + 22, py + ph - 22 - SLOT_H) if lone else None

        def deco(cv):
            self.brand(cv, panel)
            self.lens_well(cv, lens, lens_label)
            for (cap, *_), rect in placed:
                self.caption(cv, cap, rect[0], rect[1] - 14)
                if rect[3] <= 30:
                    self.pill(cv, rect)
                else:
                    self.well(cv, rect, r=12, pad=6)
                if cap in ("VOICE A", "VOICE B"):
                    self.interval_ruler(cv, rect)
            self.spec_line(cv, px + 30, spec_y)
        return Scene(tuple(viz), deco, (lens[0] + S / 2, lens[1] + S / 2), lone_xy)

    def scene_iris(self, panel):
        S = 272
        return self.lens_scene(
            panel,
            (("viz_grains.png", "Viz Grains", 32, lambda k: self.iris(k / 31, S)),
             ("freeze_wash.png", "Freeze", 2, lambda k: self.gold_wash(k == 1, S))),
            (("WET", "viz_level.png", "Viz Level", 32, (300, 24), lambda k: self.level(k / 31)),
             ("GRAIN WINDOW", "window_view.png", "Window", 4, (300, 96),
              lambda k: self.window_view(("Smooth", "Soft", "Perc", "Gate")[k]))),
            True, "GRAIN IRIS", S)

    def scene_halo(self, panel):
        S = HERO
        return self.lens_scene(
            panel,
            (("viz_energy.png", "Viz Energy", 32, lambda k: self.rings(k / 31, S)),
             ("freeze_ring.png", "Freeze", 2, lambda k: self.halo_freeze(k == 1, S))),
            (("VOICE A", "voice_a.png", "Voice A", len(self.INTERVALS), (290, 60),
              lambda k: self.interval(tuple(self.INTERVALS)[k], 290)),
             ("VOICE B", "voice_b.png", "Voice B", len(self.INTERVALS), (290, 60),
              lambda k: self.interval(tuple(self.INTERVALS)[k], 290))),
            False, "SHIMMER TAIL", S)

    def scene_cryo(self, panel):
        S = HERO
        return self.lens_scene(
            panel,
            (("slices.png", "Slice", 5, lambda k: self.slices(k, S)),
             ("viz_pos.png", "Viz Pos", 32, lambda k: self.orbit(k / 31, S)),
             ("frost.png", "Freeze", 2, lambda k: self.frost(k == 1, S))),
            (("WET", "viz_level.png", "Viz Level", 32, (300, 24), lambda k: self.level(k / 31)),),
            False, "LOOP", S)

    def scene_ferro(self, panel):
        px, py, pw, ph = panel
        wide = pw > 800
        mw, mh = 400, 150
        if wide:   # transport and meter side by side, centred in the body under the brand
            machine = (px + 60, py + 230, mw, mh)
            vu = (px + pw - 60 - self.VU_W, py + 215, self.VU_W, self.VU_H)
            sat = (vu[0], vu[1] + vu[3] + 60, 300, 20)
        else:      # one centred stack: transport, meter, saturation
            machine = (px + (pw - mw) / 2, py + 128, mw, mh)
            vu = (px + (pw - self.VU_W) / 2, py + 322, self.VU_W, self.VU_H)
            sat = (px + (pw - 300) / 2, py + 530, 300, 20)
        machine, vu, sat = (tuple(int(round(v)) for v in r) for r in (machine, vu, sat))
        viz = (
            Viz("machine.png", "Machine", 5, machine, lambda k: self.machine(k)),
            Viz("viz_vu.png", "Viz VU", 32, vu, lambda k: self.vu(k / 31)),
            Viz("viz_sat.png", "Viz Sat", 32, sat, lambda k: self.sat(k / 31)),
        )

        def deco(cv):
            self.brand(cv, panel)
            self.well(cv, machine, r=18, pad=12)
            self.well(cv, vu, r=18, pad=10)
            self.vu_scale(cv, vu)
            self.caption(cv, "SATURATION", sat[0], sat[1] - 14)
            self.pill(cv, sat)
            self.caption(cv, "TRANSPORT", machine[0] - 2, machine[1] - 22)
            self.spec_line(cv, px + 30, py + ph - 30)
        return Scene(viz, deco, (vu[0] + vu[2] / 2, vu[1] + vu[3]))
