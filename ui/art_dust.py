"""Dust's visualisation panel: a turntable, the converter's own picture of itself, and meters.

Registers into peacock_art's tables (peacock_skin imports every ui/art_*.py before it plans a
skin), so nothing in peacock_art.py has to change:

    SCENES["dust"]        the panel: record, resolution, sample and hold, crush, output
    CURVES["q"]           the Curve radio: Linear and Mu-Law drawn as quantiser staircases
    PREVIEW_VIZ           where ui/previews sets Viz Crush and Viz Spin

Two of the five strips are bound to ordinary parameters rather than to Viz ones: the staircase
follows Bits and the hold picture follows Rate, so the panel shows what the converter is doing
to the sound even while nothing is playing. An Image film strip may bind any parameter; only
touch controls are forbidden from binding the Viz ones.
"""
from __future__ import annotations

import math

import numpy as np

from peacock_art import CURVES, PREVIEW_VIZ, SCENES, Scene, Viz
from peacock_raster import BLACK, WHITE, Canvas, ang, blur, cov, grid, ramp, rgb, sd_capsule, sd_polyline, \
    smooth, splat

RECORD = 272                       # 272 x 272 x 32 frames = 9.5 MiB decoded, the panel's hero
STRIP = (300, 96)                  # the resolution and sample-and-hold pictures
MU = 255.0


# --------------------------------------------------------------------------- the quantiser


def quantise(x, bits, mu=False):
    """What Dust's converter does to a sample: round to a step of 2 / 2^bits, optionally in the
    mu-law companded domain. The same arithmetic as dust::Quantiser, in numpy."""
    step = 2.0 * 2.0 ** -bits
    if mu:
        c = np.sign(x) * np.log1p(MU * np.abs(x)) / np.log1p(MU)
        q = np.clip(np.round(c / step) * step, -1, 1)
        return np.clip(np.sign(q) * ((1.0 + MU) ** np.abs(q) - 1.0) / MU, -1, 1)
    return np.clip(np.round(x / step) * step, -1, 1)


def band(y, ys, mid):
    """A distance that is negative between the curve `ys` and the base line `mid`: the area a
    waveform strip fills in, whichever side of the line the curve is on."""
    return np.maximum(np.minimum(ys, mid) - y, y - np.maximum(ys, mid))


def curve_q(which, u):
    """The Curve radio's 34 x 22 icon: one cycle of a staircase, 3 steps per side.

    Linear spaces its codes evenly, so the staircase climbs in equal treads. Mu-Law spends
    them near silence, so its treads crowd around the middle of the picture and stretch at the
    top and bottom: that is the whole difference between the two curves, drawn.
    """
    x = 2.0 * np.asarray(u, np.float64) - 1.0
    bits = math.log2(6.0)          # step 1/3: three codes each side of zero
    return 0.5 + 0.5 * quantise(x, bits, mu=which == "Mu-Law")


CURVES["q"] = curve_q


# --------------------------------------------------------------------------- the panel


class DustArt:
    """The drawing that belongs to Dust. `art` is the shared Art (palette, text, furniture)."""

    def __init__(self, art):
        self.art = art

    # ---- the record ------------------------------------------------------------------

    def record(self, turn, S=RECORD):
        """A 12" record at `turn` turns, seen from above under a fixed light.

        What moves between frames: the label's registration mark, the dust specks, the two
        scratch arcs. What does not: the specular sheen and the rim, which belong to the lamp
        above the deck, and the arm.
        """
        a = self.art
        cv = Canvas(S, S)
        x, y = grid(S, S, S / 2, S / 2)
        r, th = np.hypot(x, y), np.arctan2(y, x)
        R = S / 2 - 8
        rot = 2.0 * np.pi * turn
        disc = cov(r - R)
        label_r, groove0 = R * 0.34, R * 0.38

        cv.over(disc, ramp(np.clip((y + R) / (2 * R), 0, 1), [(0, "ff141a30"), (1, "ff04060d")]), 0.97)
        # Grooves: a fine ring pattern that fades out over the label and the rim land.
        ring = smooth(groove0 - 3, groove0 + 4, r) * smooth(R, R - 5, r)
        grooves = 0.5 + 0.5 * np.cos(r * (2 * np.pi / 3.4))
        cv.add(disc * ring * grooves, rgb("ff8fa6e0"), 0.055)
        for k in (0.52, 0.72, 0.88):     # the gaps between the tracks on the side
            cv.add(disc * np.exp(-((r - R * k) / 1.6) ** 2), rgb("ffb9cbff"), 0.16)

        # The specular sheen of the lamp: two soft wedges, fixed in the room.
        sheen = np.clip(np.cos(th + 0.7), 0, 1) ** 7 + np.clip(np.cos(th + 0.7 + np.pi), 0, 1) ** 7
        cv.add(disc * ring * sheen, a.ramp(np.clip(r / R, 0, 1)), 0.20)

        # Dust, and two scratches, both lying on the record and turning with it.
        acc = np.zeros_like(cv.px[..., :3])
        rng = np.random.default_rng(31)
        for _ in range(90):
            rad = R * math.sqrt(rng.uniform(0.16, 1.0)) * 0.96
            an = rng.uniform(-np.pi, np.pi) + rot
            size = 0.55 if rng.uniform() < 0.82 else 1.15
            col = a.ramp(np.float32(rng.uniform(0.15, 0.95))) * 0.45 + 0.55
            splat(acc, S / 2 + rad * math.cos(an), S / 2 + rad * math.sin(an), size,
                  col * rng.uniform(0.35, 1.0))
        cv.px[..., :3] += acc * 0.9 + blur(acc, 3) * 1.1
        cv.px[..., 3] = np.maximum(cv.px[..., 3], np.clip((acc + blur(acc, 3)).max(-1), 0, 1) * disc)
        for k, (rad, span, off) in enumerate(((0.62, 0.9, 0.0), (0.83, 0.5, 2.3))):
            start = rot + off
            pts = [(S / 2 + R * rad * math.cos(start + s), S / 2 + R * rad * math.sin(start + s))
                   for s in np.linspace(0, span, 20)]
            cv.add(cov(sd_polyline(x + S / 2, y + S / 2, pts, 0.7)) * disc, WHITE, 0.22 - 0.06 * k)

        # The label: a disc of plugin colour with a registration mark that reads as rotation.
        lab = cov(r - label_r)
        cv.over(lab, ramp(np.clip((y + label_r) / (2 * label_r), 0, 1),
                          [(0, "ff2a3568"), (0.5, "ff17224a"), (1, "ff0c1330")]))
        cv.over(cov(np.abs(r - label_r) - 0.8), a.key, 0.55)
        cv.add(lab * np.exp(-((r - label_r * 0.78) / 2.2) ** 2), a.ramp(np.clip((th + np.pi) / (2 * np.pi), 0, 1)), 0.5)
        mx, my = math.cos(rot), math.sin(rot)
        mark = cov(sd_capsule(x, y, label_r * 0.30 * mx, label_r * 0.30 * my,
                              label_r * 0.80 * mx, label_r * 0.80 * my, 2.2))
        cv.glow(mark, a.key, 4, 1.0)
        cv.over(mark, WHITE, 0.95)
        for s in (1, -1):                # two small sector ticks, a quarter turn away
            tx, ty = math.cos(rot + s * np.pi / 2), math.sin(rot + s * np.pi / 2)
            cv.over(cov(np.hypot(x - label_r * 0.62 * tx, y - label_r * 0.62 * ty) - 2.0),
                    a.ramp(np.float32(0.3 + 0.4 * (s > 0))), 0.85)
        cv.over(cov(r - R * 0.045), BLACK, 0.92)
        cv.over(cov(np.abs(r - R * 0.045) - 0.7), WHITE, 0.30)

        # The rim: a thin-film edge, the way every other Peacock lens is finished.
        hue = a.ramp(np.clip((ang(x, y) + np.pi) / (2 * np.pi), 0, 1))
        cv.add(np.exp(-((r - R + 2) / 2.4) ** 2), hue, 0.55)
        cv.over(cov(np.abs(r - R) - 0.9), WHITE, 0.18)
        cv.add(np.exp(-((r - R * 0.92) / 3.0) ** 2) * np.exp(-((ang(x, y) + 0.9) / 0.42) ** 2), WHITE, 0.30)

        # The arm: pivot boss at the lower right, stylus down at a little past half radius.
        gx, gy = cv.grid()
        pivot = (S * 0.955, S * 0.925)
        arm = [pivot, (S * 0.868, S * 0.746), (S * 0.757, S * 0.596)]
        d = sd_polyline(gx, gy, arm, 2.3)
        cv.over(blur(cov(d), 4), BLACK, 0.45)
        cv.over(cov(d), rgb("ffb9c7ea"), 0.85)
        head = sd_capsule(gx, gy, S * 0.787, S * 0.633, S * 0.746, S * 0.585, 5.0)
        cv.over(blur(cov(head), 4), BLACK, 0.5)
        cv.over(cov(head), rgb("ff8f9fc6"))
        cv.over(cov(np.abs(head + 1.0) - 0.7), a.key, 0.75)
        boss = np.hypot(gx - pivot[0], gy - pivot[1])
        cv.over(blur(cov(boss - 10), 5), BLACK, 0.5)
        cv.over(cov(boss - 10), rgb("ff28304f"))
        cv.over(cov(np.abs(boss - 10) - 0.8), WHITE, 0.22)
        cv.over(cov(boss - 3.5), a.key, 0.7)
        return cv

    # ---- the converter's two pictures of itself --------------------------------------

    def staircase(self, bits, w=STRIP[0], h=STRIP[1]):
        """One cycle of a sine run through the quantiser at `bits`, with the code ladder behind.

        At 16 bits the ladder is a wash and the curve is a curve; at 1 bit there are three rungs
        and a square wave. Nothing else on the page says what a fractional bit setting means.
        """
        a = self.art
        cv = Canvas(w, h)
        x, y = cv.grid()
        x0, x1, mid, amp = 10.0, w - 10.0, h / 2.0, h / 2.0 - 9.0
        u = np.linspace(0, 1, 1024)
        s = np.sin(2 * np.pi * u)
        q = quantise(s, bits)

        # The code ladder: one rung per quantisation level, drawn only while they can be told
        # apart (above about 110 rungs they are closer together than a pixel anyway).
        step = 2.0 * 2.0 ** -bits
        levels = np.arange(-1.0, 1.0 + 0.5 * step, step)
        if len(levels) <= 110:
            for v in levels:
                cv.over(cov(np.abs(y - (mid - v * amp)) - 0.5) * (x > x0) * (x < x1), WHITE, 0.10)
        else:
            cv.over((x > x0) * (x < x1) * (np.abs(y - mid) < amp), WHITE, 0.05)
        cv.over(cov(np.abs(y - mid) - 0.5) * (x > x0) * (x < x1), WHITE, 0.16)

        col = a.ramp(np.clip((x - x0) / (x1 - x0), 0, 1))
        ys = np.interp(x, x0 + u * (x1 - x0), mid - q * amp, left=mid, right=mid)
        cv.over(cov(band(y, ys, mid)) * (x > x0) * (x < x1), col, 0.30)
        pts = list(zip(x0 + u * (x1 - x0), mid - q * amp))
        line = cov(sd_polyline(x, y, pts, 1.15))
        cv.glow(line, col, 4, 0.55)
        cv.over(line, col * 0.35 + 0.65)
        faint = list(zip(x0 + u * (x1 - x0), mid - s * amp))
        cv.over(cov(sd_polyline(x, y, faint, 0.7)), WHITE, 0.14)
        return cv

    def hold(self, rate, w=STRIP[0], h=STRIP[1]):
        """4 ms of a 500 Hz tone sampled and held at `rate`, over the tone itself.

        The window is fixed, so the step width alone carries the Rate knob: two treads at the
        bottom of the range, a line you cannot fault at the top. Below 1 kHz the held wave no
        longer resembles the tone, which is the truth about sampling at 500 Hz.
        """
        a = self.art
        cv = Canvas(w, h)
        x, y = cv.grid()
        x0, x1, mid, amp = 10.0, w - 10.0, h / 2.0, h / 2.0 - 9.0
        window = 0.004
        t = np.linspace(0, window, 2048)
        s = np.sin(2 * np.pi * 500.0 * t)
        edge = np.floor(t * rate)                       # which hold each moment belongs to
        held = np.sin(2 * np.pi * 500.0 * edge / rate)

        cv.over(cov(np.abs(y - mid) - 0.5) * (x > x0) * (x < x1), WHITE, 0.16)
        px = x0 + t / window * (x1 - x0)
        cv.over(cov(sd_polyline(x, y, list(zip(px, mid - s * amp)), 0.7)), WHITE, 0.16)
        # The hold instants, as ticks on the base line, while they are still separable.
        if rate * window <= 60:
            for k in range(int(rate * window) + 1):
                tx = x0 + (k / rate) / window * (x1 - x0)
                cv.over(cov(np.abs(x - tx) - 0.5) * (np.abs(y - h + 7) < 5), WHITE, 0.3)
        col = a.ramp(np.clip((x - x0) / (x1 - x0), 0, 1))
        ys = np.interp(x, px, mid - held * amp, left=mid, right=mid)
        cv.over(cov(band(y, ys, mid)) * (x > x0) * (x < x1), col, 0.28)
        line = cov(sd_polyline(x, y, list(zip(px, mid - held * amp)), 1.15))
        cv.glow(line, col, 4, 0.55)
        cv.over(line, col * 0.35 + 0.65)
        return cv


def scene_dust(art, panel):
    """Dust's panel: the deck on the right, the converter and its meters down the left."""
    d = DustArt(art)
    px, py, pw, ph = panel
    sw, sh = STRIP
    res = (px + 30, py + 128, sw, sh)
    hold = (px + 30, py + 278, sw, sh)
    crush = (px + 30, py + 424, 300, 20)
    level = (px + 30, py + 494, 300, 24)
    disc = (px + pw - 30 - RECORD, py + 196, RECORD, RECORD)

    viz = (
        Viz("viz_spin.png", "Viz Spin", 32, disc, lambda k: d.record(k / 32.0)),
        Viz("bits_steps.png", "Bits", 32, res, lambda k: d.staircase(1.0 + 15.0 * k / 31.0)),
        Viz("rate_hold.png", "Rate", 32, hold, lambda k: d.hold(500.0 * 88.2 ** (k / 31.0))),
        Viz("viz_crush.png", "Viz Crush", 32, crush, lambda k: art.sat(k / 31.0, *crush[2:])),
        Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31.0, *level[2:])),
    )

    def deco(cv):
        art.brand(cv, panel)
        art.caption(cv, "RESOLUTION", res[0], res[1] - 14)
        art.well(cv, res, r=12, pad=6)
        art.caption(cv, "SAMPLE & HOLD", hold[0], hold[1] - 14)
        art.well(cv, hold, r=12, pad=6)
        art.caption(cv, "CRUSH", crush[0], crush[1] - 14)
        art.pill(cv, crush)
        art.caption(cv, "OUTPUT", level[0], level[1] - 14)
        art.pill(cv, level)
        art.lens_well(cv, disc, "33 1/3 RPM", rings=(0.42, 0.74))
        art.spec_line(cv, px + 30, py + ph - 30)

    return Scene(viz, deco, (disc[0] + RECORD / 2, disc[1] + RECORD / 2))


SCENES["dust"] = scene_dust
PREVIEW_VIZ["Viz Crush"] = 0.55
PREVIEW_VIZ["Viz Spin"] = 0.28
