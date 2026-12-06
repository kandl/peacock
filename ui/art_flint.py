"""Flint's visualisation panel: a flint, struck, throwing one spark per voice.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

The hero is a knapped flint at the foot of a fan of eight spark paths, Kick on the left to Perc
on the right, each labelled where it lands. The stone, the paths at rest, their embers and the
labels are painted into the page background. Each spark is its own film strip over its path,
because an Image follows one parameter:

  flint_spark_<n>.png   bound to Viz <voice>   the lit trail and the ember. At a hit the trail
                        runs from the stone to the ember; as the voice's envelope falls the
                        trail's oldest part, by the stone, burns away first and the ember cools
  flint_routing.png     bound to Routing       which output pair each voice leaves by

The strips are transparent away from what they draw, so their overlapping rectangles show the
background and each other.
"""
from __future__ import annotations

import math

import numpy as np

import peacock_art
from peacock_art import CAPTION, VALUE, Scene, Viz
from peacock_raster import BLACK, WHITE, Canvas, cov, device_px, rgb, sd_capsule, sd_polyline, smooth

HERO = (640, 300)
ROUTE = (640, 64)
VOICES = ("KICK", "SNARE", "CLAP", "C.HAT", "O.HAT", "LO TOM", "HI TOM", "PERC")
VIZ = ("Viz Kick", "Viz Snare", "Viz Clap", "Viz C.Hat", "Viz O.Hat", "Viz L.Tom", "Viz H.Tom", "Viz Perc")
SPLIT = (0, 0, 0, 1, 1, 2, 2, 3)       # Flint.cpp kSplitBus: the output pair of each voice under Split
SPARK_FRAMES = 16
STRIKE = (322.0, 236.0)                # where the steel meets the stone, hero-local
REACH = (262.0, 200.0)                 # the ellipse the embers land on: semi-axes from STRIKE
DROP = 38.0                            # how far gravity pulls a spark down over its flight
T_MIN = 0.14                           # paths start this far out, clear of the stone
PAD = 32                               # room around a path for the ember's flare and the glow
STONE = [(240, 292), (252, 266), (279, 249), (322, 236), (352, 241), (381, 254), (402, 271), (410, 292)]
STONE_CORE = (318.0, 272.0)            # where the facets meet
LIGHT = (-0.45, -0.89)                 # light from the upper left


def angle(i):
    """Spark i's throw, in radians: a fan from 165 degrees (Kick, left) to 15 (Perc, right)."""
    return math.radians(165.0 - i * 150.0 / 7)


def path(i, t):
    """Hero-local x, y of spark i at flight times t in 0..1: thrown from STRIKE along its
    angle out to the REACH ellipse, and falling DROP under gravity on the way."""
    a = angle(i)
    c, s = math.cos(a), math.sin(a)
    reach = 1.0 / math.hypot(c / REACH[0], s / REACH[1])
    t = np.asarray(t, np.float32)
    return STRIKE[0] + reach * c * t, STRIKE[1] - reach * s * t + DROP * t * t


def heading(i, t):
    """The unit direction spark i flies in at time t."""
    a = angle(i)
    c, s = math.cos(a), math.sin(a)
    reach = 1.0 / math.hypot(c / REACH[0], s / REACH[1])
    dx, dy = reach * c, -reach * s + 2 * DROP * t
    n = math.hypot(dx, dy)
    return dx / n, dy / n


def spark_rect(i):
    """Hero-local rectangle of spark i's strip: its path from T_MIN out, padded, inside the hero."""
    xs, ys = path(i, np.linspace(T_MIN, 1.0, 64))
    x0, x1 = max(int(xs.min()) - PAD, 0), min(int(math.ceil(xs.max())) + PAD, HERO[0])
    y0, y1 = max(int(ys.min()) - PAD, 0), min(int(math.ceil(ys.max())) + PAD, HERO[1])
    return x0, y0, x1 - x0, y1 - y0


RECTS = tuple(spark_rect(i) for i in range(8))


def voice_colour(art, i):
    return art.ramp(np.float32(0.04 + 0.92 * i / 7))


def sd_polygon(x, y, pts):
    """Signed distance to a closed polygon: negative inside (even-odd)."""
    d = sd_polyline(x, y, pts + pts[:1], 0.0)
    inside = np.zeros(x.shape, bool)
    for (x1, y1), (x2, y2) in zip(pts, pts[1:] + pts[:1]):
        if y1 == y2:
            continue
        inside ^= ((y1 > y) != (y2 > y)) & (x < (x2 - x1) * (y - y1) / (y2 - y1) + x1)
    return np.where(inside, -d, d)


def paste(cv, sub, x0, y0):
    """Composite a (premultiplied) sub-canvas onto cv with its top-left corner at logical x0, y0."""
    ox, oy = device_px(x0), device_px(y0)
    h, w = sub.px.shape[:2]
    dst = cv.px[oy:oy + h, ox:ox + w]
    src = sub.px[:dst.shape[0], :dst.shape[1]]
    a = np.clip(src[..., 3:], 0, 1)
    dst[..., :3] = src[..., :3] + dst[..., :3] * (1 - a)
    dst[..., 3:] = a + dst[..., 3:] * (1 - a)


# --------------------------------------------------------------------------- the stone and the fan


def stone(art, cv, x, y):
    """The flint: a knapped nodule, its facets lit from the upper left, an iridescent film on
    them and the struck ridge glowing at STRIKE."""
    cx, cy = STONE_CORE
    rr = np.hypot((x - 325) / 104.0, (y - 296) / 7.0)
    cv.over(np.exp(-rr * rr * 2.0), BLACK, 0.55)                          # the shadow it sits in
    body = cov(sd_polygon(x, y, STONE))
    n = len(STONE)
    for k in range(n):
        a, b = STONE[k], STONE[(k + 1) % n]
        mx, my = (a[0] + b[0]) / 2 - cx, (a[1] + b[1]) / 2 - cy
        lit = max(0.0, (mx * LIGHT[0] + my * LIGHT[1]) / max(math.hypot(mx, my), 1e-6))
        shade = 0.22 + 0.62 * lit ** 1.4 + 0.08 * ((k * 5) % 3)
        facet = cov(sd_polygon(x, y, [(cx, cy), a, b])) * body
        cv.over(facet, rgb("ff0d1430") * (1 - shade) + rgb("ff3a4c86") * shade)
    film = art.ramp(np.clip((x - 240) / 170.0, 0, 1))
    cv.add(body * smooth(296, 236, y), film, 0.10)
    rs = np.hypot(x - STRIKE[0], y - STRIKE[1])                           # flint's conchoidal ripples
    cv.over(cov(np.abs((rs % 9.0) - 4.5) - 0.5) * body * np.exp(-rs / 34.0) * (rs > 6), WHITE, 0.10)
    for vx, vy in STONE[1:-1]:                                            # the knapping ridges
        ridge = cov(sd_capsule(x, y, cx, cy, vx, vy, 0.45)) * body
        cv.over(ridge, WHITE, 0.16 * float(smooth(300, 236, vy)))
    rim = cov(np.abs(sd_polygon(x, y, STONE)) - 0.7) * smooth(300, 246, y)
    cv.over(rim, art.ramp(np.clip((x - 240) / 170.0, 0, 1)) * 0.6 + 0.4, 0.7)
    sx, sy = STRIKE                                                        # the struck edge
    r = np.hypot(x - sx, y - sy)
    cv.add(np.exp(-(r / 16.0) ** 2), art.key, 0.55)
    for ax, ay, arm in ((1, 0, 16.0), (0, 1, 11.0), (0.7, -0.7, 7.0), (-0.7, -0.7, 7.0)):
        ray = cov(sd_capsule(x, y, sx - arm * ax, sy - arm * ay, sx + arm * ax, sy + arm * ay, 0.45))
        cv.add(ray * np.exp(-2 * (r / arm) ** 2), art.key * 0.4 + 0.6, 0.6)
    cv.over(cov(r - 2.2), WHITE, 0.95)


def hero_base(art):
    """What the strips draw over: the instrument of the fan (arcs and ticks), the eight paths at
    rest with their cooled embers and labels, and the stone."""
    w, h = HERO
    cv = Canvas(w, h)
    x, y = cv.grid()
    sx, sy = STRIKE
    r = np.hypot(x - sx, y - sy)
    up = np.degrees(np.arctan2(sy - y, x - sx))
    fan = (up > 6) & (up < 174)
    for k, rad in enumerate((64, 128, 192, 256)):
        cv.over(cov(np.abs(r - rad) - 0.5) * fan, WHITE, 0.07 - 0.012 * k)
    tick = (np.abs(((up + 5) % 10) - 5) < 0.35) & fan & (r > 64) & (r < 69)
    cv.over(tick.astype(np.float32), WHITE, 0.14)
    cv.over(cov(np.abs(y - 292) - 0.5) * smooth(40, 200, x) * smooth(600, 440, x), WHITE, 0.07)
    for i in range(8):
        col = voice_colour(art, i)
        a = angle(i)
        p0 = (sx + 58 * math.cos(a), sy - 58 * math.sin(a))
        p1 = (sx + 72 * math.cos(a), sy - 72 * math.sin(a))
        cv.over(cov(sd_capsule(x, y, *p0, *p1, 0.8)), col, 0.7)
        ts = np.linspace(T_MIN, 0.96, 26)
        dots = np.zeros(x.shape, np.float32)
        for t, (dx, dy) in zip(ts, zip(*path(i, ts))):
            dots = np.maximum(dots, cov(np.hypot(x - dx, y - dy) - 0.95) * (0.35 + 0.65 * t))
        cv.over(dots, col, 0.32)
        ex, ey = (float(v) for v in path(i, 1.0))
        ember = cov(np.hypot(x - ex, y - ey) - 2.3)
        cv.glow(ember, col, 3, 0.6)
        cv.over(ember, col * 0.6 + 0.15, 0.85)
        ux, uy = heading(i, 1.0)
        lx, ly = ex + 15 * ux, ey + 15 * uy
        anchor = "rm" if ux < -0.5 else "lm" if ux > 0.5 else "ms"
        if anchor == "ms":
            ly -= 2
        art.text(cv, VOICES[i], "michroma", 9, lx, ly, rgb(CAPTION) * 0.55 + col * 0.45, 0.9, tracking=2,
                 anchor=anchor)
    stone(art, cv, x, y)
    return cv


# --------------------------------------------------------------------------- the strips


def spark_frame(art, i, v, rect):
    """Spark i at envelope v (1 at the hit, falling to 0) in its hero-local rectangle."""
    bx, by, w, h = rect
    cv = Canvas(w, h)
    if v <= 0.0:
        return cv
    x, y = cv.grid(-bx, -by)                     # hero-local coordinates
    col = voice_colour(art, i)
    hot = col * 0.3 + 0.7
    b = 0.4 + 0.6 * v

    # The trail. Its oldest part, by the stone, burns away first: the tail retreats outwards
    # as the envelope falls, and the trail tapers and dims towards it.
    t0 = 1.0 - (1.0 - T_MIN) * v ** 0.6
    n = max(4, int(30 * (1.0 - t0)) + 2)
    ts = np.linspace(t0, 1.0, n + 1)
    pxs, pys = path(i, ts)
    trail = np.zeros(x.shape, np.float32)
    for k in range(n):
        f = float(smooth(t0, 1.0, 0.5 * (ts[k] + ts[k + 1])))
        seg = cov(sd_capsule(x, y, pxs[k], pys[k], pxs[k + 1], pys[k + 1], 0.35 + 1.25 * f * b))
        trail = np.maximum(trail, seg * f)
    cv.glow(trail, col, 6, 0.9 * b)
    cv.over(trail, col * 0.45 + 0.55, 0.9)

    # Sparklets thrown off near the ember while the hit is fresh: the same ones in every frame,
    # fading as the envelope falls.
    if v > 0.3:
        fresh = (v - 0.3) / 0.7
        rng = np.random.default_rng(31 + i)
        for _ in range(4):
            t = rng.uniform(0.72, 0.95)
            ox, oy = (float(q) for q in path(i, t))
            hx, hy = heading(i, t)
            turn = math.radians(rng.uniform(18, 38)) * rng.choice((-1, 1))
            dx = hx * math.cos(turn) - hy * math.sin(turn)
            dy = hx * math.sin(turn) + hy * math.cos(turn)
            ln = (5 + 12 * v) * rng.uniform(0.6, 1.0)
            frag = cov(sd_capsule(x, y, ox, oy, ox + ln * dx, oy + ln * dy, 0.55))
            cv.glow(frag, col, 2, 0.5 * fresh)
            cv.over(frag, hot, 0.8 * fresh)

    # The ember: a halo, a hot core and a lens flare whose arms shrink as it cools.
    ex, ey = (float(q) for q in path(i, 1.0))
    rr = np.hypot(x - ex, y - ey)
    cv.add(np.exp(-(rr / (8 + 14 * v)) ** 2), col, 0.45 * v)
    core = cov(rr - (1.6 + 2.2 * v))
    cv.glow(core, col, 3 + 4 * v, 1.2)
    arm = 6 + 22 * v
    for ax, ay, k in ((1, 0, 1.0), (0, 1, 1.0), (0.71, 0.71, 0.45), (0.71, -0.71, 0.45)):
        a = arm * k
        ray = cov(sd_capsule(x, y, ex - a * ax, ey - a * ay, ex + a * ax, ey + a * ay, 0.5))
        cv.add(ray * np.exp(-2 * (rr / a) ** 2), hot, 0.9 * v)
    cv.over(core, hot, 0.95)
    return cv


def routing_frame(art, split):
    """The voices and the output pairs they leave by: one pair for All Main, four for Split."""
    w, h = ROUTE
    cv = Canvas(w, h)
    x, y = cv.grid()
    groups = [tuple(i for i in range(8) if SPLIT[i] == g) for g in range(4)] if split else [tuple(range(8))]
    for i, name in enumerate(VOICES):
        cx, col = 40 + 80 * i, voice_colour(art, i)
        art.text(cv, name, "michroma", 8, cx, 13, rgb(CAPTION) * 0.5 + col * 0.5, 0.9, tracking=1.5, anchor="ms")
        cv.over(cov(sd_capsule(x, y, cx, 20, cx, 29, 0.6)), col, 0.7)
    for members in groups:
        xs = [40 + 80 * i for i in members]
        mid = (xs[0] + xs[-1]) / 2
        col = np.mean([voice_colour(art, i) for i in members], axis=0)
        line = cov(np.minimum(sd_capsule(x, y, xs[0], 29, xs[-1], 29, 1.0), sd_capsule(x, y, mid, 29, mid, 40, 0.8)))
        cv.glow(line, col, 3, 0.5)
        cv.over(line, col * 0.7 + 0.3, 0.9)
        pair = 2 * SPLIT[members[0]] + 1
        art.text(cv, f"OUT {pair}-{pair + 1}", "michroma", 8, mid, 56, rgb(VALUE), 0.85, tracking=1.5, anchor="ms")
    return cv


# --------------------------------------------------------------------------- registrations


def routing_curve(which, u):
    """CURVES["flr"]: All Main is one bell, every voice in one pair; Split is four, a pair each."""
    if which == "All Main":
        return 0.08 + 0.84 * np.exp(-((u - 0.5) / 0.2) ** 2)
    return 0.08 + 0.84 * sum(np.exp(-((u - c) / 0.065) ** 2) for c in (0.125, 0.375, 0.625, 0.875))


def choke_icon(cx, cy):
    """ICONS["hatchoke"]: a hi-hat closed on its rod."""
    return [[(cx - 15, cy - 1), (cx - 5, cy - 4.5), (cx, cy - 7.5), (cx + 5, cy - 4.5), (cx + 15, cy - 1)],
            [(cx - 15, cy + 1), (cx - 5, cy + 4.5), (cx + 5, cy + 4.5), (cx + 15, cy + 1)],
            [(cx, cy - 15), (cx, cy - 7.5)], [(cx, cy + 4.5), (cx, cy + 15)]]


def scene(art, panel):
    px, py, pw, ph = panel
    hx, hy = px + 30, py + 128
    hero = (hx, hy, *HERO)
    route = (hx, py + 478, *ROUTE)
    viz = tuple(Viz(f"flint_spark_{i + 1}.png", VIZ[i], SPARK_FRAMES, (hx + r[0], hy + r[1], r[2], r[3]),
                    lambda k, i=i, r=r: spark_frame(art, i, k / (SPARK_FRAMES - 1), r))
                for i, r in enumerate(RECTS))
    viz += (Viz("flint_routing.png", "Routing", 2, route, lambda k: routing_frame(art, k)),)

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, hero, r=18, pad=10)
        art.caption(cv, "SPARKS", hx, hy - 20)
        paste(cv, hero_base(art), hx, hy)
        art.caption(cv, "OUTPUTS", route[0], route[1] - 14)
        art.well(cv, route, r=12, pad=6)
        art.spec_line(cv, px + 30, py + ph - 30)

    return Scene(viz, deco, (hx + STRIKE[0], hy + STRIKE[1]))


peacock_art.SCENES["flint"] = scene
peacock_art.CURVES["flr"] = routing_curve
peacock_art.ICONS["hatchoke"] = choke_icon
peacock_art.PREVIEW_VIZ.update({"Viz Kick": 0.86, "Viz Snare": 0.0, "Viz Clap": 0.0, "Viz C.Hat": 0.62,
                                "Viz O.Hat": 0.0, "Viz L.Tom": 0.34, "Viz H.Tom": 0.0, "Viz Perc": 0.72})
