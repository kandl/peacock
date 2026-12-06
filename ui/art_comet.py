"""Comet's visualisation panel: the listener seen from above on a dark field, the comet flying
round them, and under it what the comet does to the sound: the pitch its movement bends and how
high it flies.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

Film strips (an Image follows one parameter each):

  comet_q1..q4.png  bound to Viz A FR, Viz A BR, Viz A BL, Viz A FL   source A on the radar,
                    and again to Viz B FR .. Viz B FL                 and source B (Spread)
                    One strip per quadrant, clockwise from front right. A frame is one place
                    and one colour: 6 directions of 15 degrees x 4 distance rings x 3 tail
                    colours, plus an empty frame 0 for "elsewhere" (Comet.cpp publishViz):
                    frame = 1 + angle + 6 x (ring + 4 x colour)
  comet_pitch.png   bound to Viz Doppler    the pitch the movement bends, centre zero: blue to
                                            the right as it approaches, red to the left as it
                                            goes
  comet_height.png  bound to Viz Elev       how high it flies, -90 to +90 degrees

Why these pictures. Seen from above, the listener's head is the sun and the sound the comet.
A real comet's tail points away from the sun, so this one's does too, wherever it is; it
stretches and colours when the comet's movement bends the pitch: blue when it rushes in (pitch
up), red as it pulls away (pitch down), short and white when it only circles. Distance is the
radar's rings on a log scale (0.25-1, 1-4, 4-16, 16-64 m), as distance is heard.

Why quadrants. An image shows one parameter, and one strip with every place of the whole
radar in it would be four times as tall as a strip may be. A quarter of the radar per strip
keeps each at 73 frames of 132 x 132 (9636 px tall). Each strip reaches 12 px past its
quadrant's edges into its neighbours, so a comet near an axis keeps its glow. The two sources
use the same four files, so Spread costs eight Images but no memory: 4 x 5.1 MiB in all.
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import CAPTION, Scene, Viz
from peacock_raster import WHITE, Canvas, cov, rgb, sd_capsule, smooth

B = 120                       # a quadrant's radius in px
M = 12                        # how far a strip reaches past its quadrant into the next
T = B + M                     # a strip's frame, square
ANGLES, RINGS, COLOURS = 6, 4, 3
FRAMES = 1 + ANGLES * RINGS * COLOURS
RING_R = (26.0, 51.0, 76.0, 101.0)      # where a comet sits in each ring
RING_EDGE = (13.5, 38.5, 63.5, 88.5, 113.5)
RING_LABEL = ("1 M", "4 M", "16 M", "64 M")   # the outer edge of each ring
QUADS = ("FR", "BR", "BL", "FL")
SLOT = (262, 141)             # the lone Mix slot (peacock_art's COL_W x SLOT_H)
METER = (250, 24)
METER_FRAMES = 33             # odd: a frame for exactly centre

TAIL = (rgb("ffe9edff"), rgb("ff5ab8ff"), rgb("ffff6a5a"))   # white, blue (approach), red (recede)
TAIL_LEN = (10.0, 24.0, 24.0)
HEAD = rgb("fffff4dc")


def quad_origin(q):
    """Where strip q's (0, 0) sits relative to the radar centre (screen axes, y down)."""
    return ((-M, -B), (-M, -M), (-B, -M), (-B, -B))[q]


def decode(k):
    """Frame k of a quadrant strip -> (angle step, ring, colour), or None for the empty frame."""
    if k == 0:
        return None
    k -= 1
    return k % ANGLES, (k // ANGLES) % RINGS, k // (ANGLES * RINGS)


def comet_frame(art, q, k):
    cv = Canvas(T, T)
    code = decode(k)
    if code is None:
        return cv
    a, r, c = code
    az = np.radians(90.0 * q + 15.0 * (a + 0.5))            # clockwise from the front (up)
    ox, oy = quad_origin(q)
    hx, hy = RING_R[r] * np.sin(az) - ox, -RING_R[r] * np.cos(az) - oy
    ux, uy = np.sin(az), -np.cos(az)                         # outwards, away from the listener
    x, y = cv.grid()

    # The tail: a tapering streak outwards from the head, fading along its length.
    L = TAIL_LEN[c]
    tx, ty = x - hx, y - hy
    along = tx * ux + ty * uy
    across = np.abs(-tx * uy + ty * ux)
    t = np.clip(along / L, 0.0, 1.0)
    width = 3.6 * (1.0 - t) + 0.3
    tail = cov(across - width) * (along > -1.0) * (along < L) * (1.0 - t) ** 1.3
    col = TAIL[c]
    cv.glow(tail, col, 3.0, 0.9)
    cv.over(tail, col * 0.6 + 0.4, 0.75)
    # A few sparks thrown off a coloured tail: it is moving fast.
    if c:
        rng = np.random.default_rng(7 + k)
        for _ in range(5):
            s = rng.uniform(0.3, 1.0) * L
            o = rng.uniform(-4.0, 4.0)
            sx, sy = hx + ux * s - uy * o, hy + uy * s + ux * o
            spark = cov(np.hypot(x - sx, y - sy) - 0.7)
            cv.glow(spark, col, 1.5, 0.6)
            cv.over(spark, WHITE, 0.4)

    # The head: a hot core in a halo of the tail's colour.
    rr = np.hypot(x - hx, y - hy)
    cv.glow(cov(rr - 4.5), col, 5.0, 1.0)
    cv.over(cov(rr - 4.2), col * 0.5 + 0.5, 0.9)
    cv.over(cov(rr - 2.6), HEAD, 1.0)
    return cv


def meter_frame(art, v, kind):
    """A centre-zero bar. Pitch: blue to the right (up), red to the left. Height: the ramp's
    ends either side of the middle, up to the right."""
    w, h = METER
    cv = Canvas(w, h)
    x, y = cv.grid()
    mid = w / 2
    end = 4 + v * (w - 8)
    lo, hi = min(mid, end), max(mid, end)
    if hi - lo > 1.0:
        d = sd_capsule(x, y, lo, h / 2, hi, h / 2, (h - 10) / 2)
        if kind == "pitch":
            col = TAIL[1] if end > mid else TAIL[2]
        else:
            col = art.ramp(np.float32(0.85 if end > mid else 0.15))
        cv.glow(cov(d), col, 4, 0.8)
        cv.over(cov(d), col * 0.75 + 0.25)
        cv.add(cov(d) * smooth(h / 2, 5, y), WHITE, 0.25)
    # The needle at the value.
    cv.over(cov(np.abs(x - end) - 1.0) * cov(np.abs(y - h / 2) - (h / 2 - 2)), WHITE, 0.9)
    return cv


def mode_curve(which, u):
    """CURVES["cm"]: the Mode radio. Headphones: the headband's arc between two cups. Speakers:
    two cones, a pair apart."""
    u = np.asarray(u, np.float32)
    if which == "Headphones":
        arc = np.sqrt(np.clip(1.0 - ((u - 0.5) / 0.4) ** 2, 0.0, 1.0))
        cups = np.exp(-((u - 0.1) / 0.06) ** 2) + np.exp(-((u - 0.9) / 0.06) ** 2)
        return 0.12 + 0.7 * np.maximum(arc * 0.95, 0.45 * cups)
    return 0.12 + 0.72 * (np.exp(-((u - 0.22) / 0.08) ** 2) + np.exp(-((u - 0.78) / 0.08) ** 2))


def scene(art, panel):
    px, py, pw, ph = panel
    lone = (px + 22, py + ph - 22 - SLOT[1])
    cx = px + pw // 2
    cy = py + 252
    tiles = [(cx + quad_origin(q)[0], cy + quad_origin(q)[1], T, T) for q in range(4)]
    right = lone[0] + SLOT[0]
    mx = right + (px + pw - right - METER[0]) // 2
    pitch = (mx, lone[1] + 30, *METER)
    height = (mx, lone[1] + 96, *METER)
    viz = []
    for s in ("A", "B"):
        for q in range(4):
            viz.append(Viz(f"comet_q{q + 1}.png", f"Viz {s} {QUADS[q]}", FRAMES, tiles[q],
                           lambda k, q=q: comet_frame(art, q, k)))
    viz.append(Viz("comet_pitch.png", "Viz Doppler", METER_FRAMES, pitch,
                   lambda k: meter_frame(art, k / (METER_FRAMES - 1), "pitch")))
    viz.append(Viz("comet_height.png", "Viz Elev", METER_FRAMES, height,
                   lambda k: meter_frame(art, k / (METER_FRAMES - 1), "height")))

    def deco(cv):
        art.brand(cv, panel)
        x, y = cv.grid()
        dx, dy = x - cx, y - cy
        rr = np.hypot(dx, dy)
        R = RING_EDGE[-1]
        # The field: a dark disc, faint stars, the rings at the distances' edges, the axes.
        cv.over(cov(rr - (R + 14)), rgb("ff02040c"), 0.55)
        cv.over(cov(np.abs(rr - (R + 14)) - 0.6), WHITE, 0.10)
        rng = np.random.default_rng(19)
        for _ in range(40):
            a, d = rng.uniform(0, 2 * np.pi), rng.uniform(16, R + 8)
            sx, sy = cx + d * np.sin(a), cy - d * np.cos(a)
            cv.over(cov(np.hypot(x - sx, y - sy) - rng.uniform(0.35, 0.8)), WHITE, rng.uniform(0.06, 0.2))
        for k, e in enumerate(RING_EDGE[1:]):
            ring = cov(np.abs(rr - e) - 0.5)
            dash = (np.mod(np.degrees(np.arctan2(dx, -dy)), 6.0) < 3.0) if k < 3 else 1.0
            cv.over(ring * dash, art.key, 0.16 if k < 3 else 0.22)
            art.text(cv, RING_LABEL[k], "grotesk:Medium", 9, cx + e * 0.707 + 3, cy + e * 0.707 + 10, rgb(CAPTION),
                     0.6, tracking=1)
        for ax_ in (0.0, 0.5 * np.pi):
            line = cov(np.abs(dx * np.cos(ax_) + dy * np.sin(ax_)) - 0.5) * (rr > 16) * (rr < R)
            cv.over(line, WHITE, 0.06)
        art.text(cv, "FRONT", "michroma", 9, cx, cy - R - 22, rgb(CAPTION), 0.8, tracking=3, anchor="ms")
        art.text(cv, "BACK", "michroma", 9, cx, cy + R + 30, rgb(CAPTION), 0.6, tracking=3, anchor="ms")
        art.text(cv, "L", "michroma", 10, cx - R - 24, cy + 4, rgb(CAPTION), 0.7, anchor="ms")
        art.text(cv, "R", "michroma", 10, cx + R + 24, cy + 4, rgb(CAPTION), 0.7, anchor="ms")

        # The listener, from above: a head with its nose to the front and two ears.
        head = cov(np.hypot(dx / 9.0, dy / 10.5) * 9.0 - 9.0)
        cv.glow(head, art.key, 6, 0.35)
        cv.over(head, rgb("ff1a2140"), 0.95)
        cv.over(cov(np.abs(np.hypot(dx / 9.0, dy / 10.5) * 9.0 - 9.0) - 0.7), art.key, 0.8)
        cv.over(cov(sd_capsule(x, y, cx, cy - 10.5, cx, cy - 14.0, 1.2)), art.key, 0.8)
        for s in (-1, 1):
            cv.over(cov(sd_capsule(x, y, cx + s * 9.5, cy - 2.0, cx + s * 9.5, cy + 3.0, 1.8)), art.key, 0.8)

        art.caption(cv, "PITCH", pitch[0], pitch[1] - 10)
        art.text(cv, "AWAY  ·  NEAR", "grotesk:Medium", 9, pitch[0] + METER[0], pitch[1] - 10, rgb(CAPTION), 0.55,
                 tracking=2, anchor="rs")
        art.pill(cv, pitch)
        art.caption(cv, "HEIGHT", height[0], height[1] - 10)
        art.text(cv, "BELOW  ·  ABOVE", "grotesk:Medium", 9, height[0] + METER[0], height[1] - 10, rgb(CAPTION),
                 0.55, tracking=2, anchor="rs")
        art.pill(cv, height)
        for m in (pitch, height):
            cv.over(cov(np.abs(x - (m[0] + METER[0] / 2)) - 0.6) * (y > m[1] - 2) * (y < m[1] + METER[1] + 2),
                    WHITE, 0.25)

    return Scene(tuple(viz), deco, (cx, cy), lone=lone)


def preview_value(q, a, r, c):
    return (1 + a + ANGLES * (r + RINGS * c)) / (FRAMES - 1)


peacock_art.SCENES["comet"] = scene
peacock_art.CURVES["cm"] = mode_curve
peacock_art.PREVIEW_VIZ.update({
    "Viz A FR": preview_value(0, 2, 1, 1), "Viz A BR": 0.0, "Viz A BL": 0.0, "Viz A FL": 0.0,
    "Viz B FR": 0.0, "Viz B BR": 0.0, "Viz B BL": 0.0, "Viz B FL": preview_value(3, 3, 1, 1),
    "Viz Doppler": 0.62, "Viz Elev": 0.58,
})
