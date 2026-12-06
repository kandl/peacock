"""Prism's visualisation panel: a beam of white light enters a glass prism and leaves it split
into a fan of colours, and each colour lands on a bar of the spectrum that lights as far as that
band of the sound is loud.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

Film strips (an Image follows one parameter each):

  prism_frost.png       bound to Viz Freeze    frost growing over the glass as the spectrum
                                               freezes, 16 steps
  prism_band_0..11.png  bound to Viz Band 1-24 one band's bar, 20 steps; two neighbouring
                                               bands share a strip and its colour
  viz_level.png         bound to Viz Level     the wet meter

The prism, the beam and the fan are the background: they do not move, so they cost no memory.
The fan is drawn as a physical prism bends light, apex up: the rays bend towards the base and
violet bends most, so red (the lowest band, 43 Hz) lands at the top and violet (20 kHz) at the
bottom. The bands are the plugin's own: 24 of them, log spaced from bin 2 to bin 930 of its
2048-point frames, each the loudest bin within it on -72..0 dBFS.
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import CAPTION, Scene, Viz
from peacock_raster import WHITE, Canvas, cov, rgb, sd_capsule, sd_rect, smooth

HERO = (640, 272)             # the prism, the fan and the spectrum
LEVEL = (300, 24)
SLOT = (262, 141)             # the lone Mix slot (peacock_art's COL_W x SLOT_H)
BANDS = 24
TINTS = 12                    # colour steps over the 24 bars: one strip per pair
BAR = (250, 7)                # one band's bar
BAR_FRAMES = 20
FROST_FRAMES = 16

# Hero coordinates. The prism stands apex up; the beam enters its left face rising and leaves
# the right face falling, symmetric about the apex (the minimum-deviation path).
APEX, LEFT, RIGHT = (160.0, 34.0), (72.0, 188.0), (248.0, 188.0)
ENTRY_T = 0.55                # where on the faces the beam enters and leaves, from the apex
SOURCE = (0.0, 150.0)         # where the white beam comes in from
SCREEN_X = 340.0              # the bars start here
BAR_Y0, BAR_Y1 = 50.0, 256.0  # band 1's centre (red, top) and band 24's (violet, bottom)
FROST = (56, 22, 200, 180)    # the frost strip's rectangle in the hero


def face_point(a, b, t):
    return (a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t)


ENTRY = face_point(APEX, LEFT, ENTRY_T)
EXIT = face_point(APEX, RIGHT, ENTRY_T)


def band_y(k):
    """Band k's centre line (k from 0, band 1 at the top)."""
    return BAR_Y0 + (BAR_Y1 - BAR_Y0) * k / (BANDS - 1)


def tri_sd(x, y, verts):
    """Signed distance (close enough for coverage) to a convex polygon given clockwise on screen:
    the largest of the distances to its edges' lines, negative inside."""
    d = np.full(x.shape, -1e9, np.float32)
    n = len(verts)
    for i in range(n):
        (ax, ay), (bx, by) = verts[i], verts[(i + 1) % n]
        ex, ey = bx - ax, by - ay
        ln = float(np.hypot(ex, ey))
        nx, ny = ey / ln, -ex / ln          # outward for a clockwise (screen) winding
        d = np.maximum(d, (x - ax) * nx + (y - ay) * ny)
    return d


def prism_sd(x, y, ox=0.0, oy=0.0):
    return tri_sd(x, y, [(APEX[0] - ox, APEX[1] - oy), (RIGHT[0] - ox, RIGHT[1] - oy), (LEFT[0] - ox, LEFT[1] - oy)])


def bar_frame(art, t, tint):
    """One band's bar, lit to t of its length, in its pair's colour."""
    w, h = BAR
    cv = Canvas(w, h)
    x, y = cv.grid()
    length = max(t * (w - 6), 0.0)
    if length < 1.0:
        return cv
    col = art.ramp(np.float32((tint + 0.5) / TINTS))
    d = sd_rect(x, y, (3, 1.5, length, h - 3), (h - 3) / 2)
    # Brighter towards the lit end, as a ray is brightest where it lands.
    lift = 0.55 + 0.45 * np.clip(x / max(length, 1.0), 0, 1)
    cv.glow(cov(d), col, 2.5, 0.8)
    cv.over(cov(d) * lift, col * 0.7 + 0.3, 0.95)
    tip = cov(np.hypot(x - 3 - length + 2.5, y - h / 2) - 2.2)
    cv.over(tip, WHITE, 0.85 * min(t * 3.0, 1.0))
    return cv


def frost_frame(art, t):
    """Frost over the glass, t from 0 (live) to 1 (frozen): six-armed crystals seeded from the
    edges inwards, a white rim and a cold light inside."""
    fx, fy, fw, fh = FROST
    cv = Canvas(fw, fh)
    if t <= 0.0:
        return cv
    x, y = cv.grid()
    inside = cov(prism_sd(x, y, fx, fy) + 1.5)
    ice = rgb("ffe6f4ff")
    cv.over(inside, ice, 0.10 * t)
    rng = np.random.default_rng(11)
    d = np.full(x.shape, 1e9, np.float32)
    edge = -prism_sd(x, y, fx, fy)                  # depth inside the glass
    for i in range(40):
        # Crystals appear from the faces inwards as t grows: each has its own threshold.
        cx = rng.uniform(LEFT[0], RIGHT[0]) - fx
        cy = rng.uniform(APEX[1] + 30, LEFT[1] - 4) - fy
        k = (i + 0.5) / 40
        if k > t:
            continue
        L = rng.uniform(4.0, 11.0) * min(1.0, (t - k) * 4 + 0.35)
        th = rng.uniform(0, np.pi / 3)
        for a in range(3):
            ang = th + a * np.pi / 3
            ca, sa = float(np.cos(ang)), float(np.sin(ang))
            d = np.minimum(d, sd_capsule(x, y, cx - L * ca, cy - L * sa, cx + L * ca, cy + L * sa, 0.45))
    cv.over(cov(d) * inside, ice, 0.6)
    cv.add(np.exp(-(edge / 3.0) ** 2) * (edge > -1), ice, 0.55 * t)
    cv.glow(cov(np.abs(prism_sd(x, y, fx, fy)) - 1.0), art.key, 4, 0.6 * t)
    return cv


def scene(art, panel):
    px, py, pw, ph = panel
    hx, hy = px + (pw - HERO[0]) // 2, py + 126
    hero = (hx, hy, *HERO)
    # The lone Mix slot takes the panel's bottom-left corner, as Iris, Tide, Relic and Comet do.
    # The hero is as wide as the panel, so the wet meter moves beside the slot and the spec line
    # into the band between the hero's well and the slot's Q-Link rectangle (16 px round it).
    lone = (px + 22, py + ph - 22 - SLOT[1])
    right = lone[0] + SLOT[0]
    rw = px + pw - 22 - right
    level = (right + (rw - LEVEL[0]) // 2, lone[1] + 62, *LEVEL)
    bars = tuple(Viz(f"prism_band_{k // 2}.png", f"Viz Band {k + 1}", BAR_FRAMES,
                     (hx + int(SCREEN_X) + 4, hy + int(round(band_y(k))) - BAR[1] // 2, *BAR),
                     lambda f, tint=k // 2: bar_frame(art, f / (BAR_FRAMES - 1), tint))
                 for k in range(BANDS))
    viz = bars + (
        Viz("prism_frost.png", "Viz Freeze", FROST_FRAMES, (hx + FROST[0], hy + FROST[1], FROST[2], FROST[3]),
            lambda k: frost_frame(art, k / (FROST_FRAMES - 1))),
        Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31, *LEVEL)),
    )

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, hero, r=18, pad=10)
        art.caption(cv, "SPECTRUM", hx, hy - 20)
        art.caption(cv, "WET", level[0], level[1] - 14)
        art.pill(cv, level)
        x, y = cv.grid()
        X, Y = x - hx, y - hy

        # The white beam, coming in from the dark at the left.
        beam = cov(sd_capsule(X, Y, SOURCE[0] + 8, SOURCE[1] - (SOURCE[1] - ENTRY[1]) * 8 / ENTRY[0],
                              ENTRY[0], ENTRY[1], 1.3)) * smooth(4, 40, X)
        cv.glow(beam, WHITE, 6, 0.5)
        cv.over(beam, WHITE, 0.9)

        # The fan: one ray per band from the exit point to its bar, in the band's colour.
        for k in range(BANDS):
            col = art.ramp(np.float32((k // 2 + 0.5) / TINTS))
            ray = cov(sd_capsule(X, Y, EXIT[0], EXIT[1], SCREEN_X, band_y(k), 0.55))
            cv.glow(ray, col, 3, 0.22)
            cv.over(ray, col * 0.6 + 0.4, 0.30)
            # Each bar's track, so a quiet band still shows where it would light.
            track = cov(sd_rect(X, Y, (SCREEN_X + 7, band_y(k) - 1.0, BAR[0] - 6, 2.0), 1.0))
            cv.over(track, col, 0.10)
        screen = cov(sd_capsule(X, Y, SCREEN_X + 1, BAR_Y0 - 10, SCREEN_X + 1, BAR_Y1 + 10, 0.6))
        cv.over(screen, WHITE, 0.18)

        # The glass: a dark body, a sheen down the left face, bright edges, and the beam's path
        # inside it turning from white to the first hint of colour.
        body = prism_sd(X, Y)
        cv.over(cov(body), rgb("ff0b1433"), 0.85)
        cv.add(cov(body) * smooth(LEFT[0] + 40, LEFT[0], X + (Y - LEFT[1]) * 0.57) * 0.5, WHITE, 0.10)
        inner = cov(sd_capsule(X, Y, ENTRY[0], ENTRY[1], EXIT[0], EXIT[1], 1.6)) * cov(body)
        cv.glow(inner, WHITE, 5, 0.35)
        cv.over(inner, WHITE, 0.55)
        rim = cov(np.abs(body) - 0.9)
        cv.glow(rim, art.key, 5, 0.45)
        cv.over(rim, WHITE, 0.55)
        apex_spark = cov(np.hypot(X - APEX[0], Y - APEX[1]) - 2.0)
        cv.glow(apex_spark, WHITE, 6, 0.7)

        # Where the bands sit, in Hz: the plugin's band edges.
        for k, label in ((0, "50"), (12, "1k"), (23, "20k")):
            art.text(cv, label, "grotesk:Medium", 10, hx + SCREEN_X + BAR[0] + 18, hy + band_y(k) + 4,
                     rgb(CAPTION), 0.75, tracking=1)
        art.text(cv, "HZ", "grotesk:Medium", 9, hx + SCREEN_X + BAR[0] + 18, hy + BAR_Y0 - 14, rgb(CAPTION), 0.6,
                 tracking=3)
        art.spec_line(cv, hx, hy + HERO[1] + 24)

    return Scene(viz, deco, (hx + APEX[0], hy + (APEX[1] + LEFT[1]) / 2), lone=lone)


peacock_art.SCENES["prism"] = scene
peacock_art.PREVIEW_VIZ.update({"Viz Freeze": 0.0, **{
    f"Viz Band {k + 1}": float(np.clip(0.78 * np.exp(-((k - 7) / 6.5) ** 2) + 0.42 * np.exp(-((k - 15) / 3.5) ** 2)
                                       + 0.12 + 0.06 * np.sin(k * 1.7), 0, 1)) for k in range(BANDS)}})
