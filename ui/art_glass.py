"""Glass's visualisation panel: a quartz crystal standing on end whose facets light with the
partials as they ring and fade, the low ones at its base and the highest at its tip, a spark at
its face where the exciter plays it, and the output meter under it.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

Film strips (an Image follows one parameter each):

  glass_band_1..6.png  bound to Viz P1..P6  one horizontal slab of the crystal each, its facets
                                            lit in the band's colour; 32 steps. The slabs are
                                            the crystal cut at its growth lines, bottom to top:
                                            partial 1, 2, 3-4, 5-7, 8-11 and 12-16
  glass_spark.png      bound to Viz Exc     the exciter's flare against the crystal's left face
  viz_level.png        bound to Viz Level   the output meter

The crystal itself, dark, with its edges and growth lines, is in the page background; the slabs
only add light, so at rest the background shows through them. The slabs do not overlap (an
Image is a rectangle), which is why the growth lines are level: a slab is its own rectangle.
Six slabs of 32 frames cost 6.6 MiB of the plugin's 40.
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import CAPTION, Scene, Viz
from peacock_raster import WHITE, Canvas, blur, cov, rgb, sd_capsule, smooth

HERO = (240, 330)                   # the crystal's box
LEVEL = (300, 24)
SPARK = (76, 76)
BAND_FRAMES = 32

# The crystal, in hero coordinates: a six-sided column seen a little from above (three faces),
# under a three-faced point.
XL, XCL, XCR, XR = 30.0, 78.0, 162.0, 210.0
TIP = (120.0, 12.0)
FACES = (
    ((XL, 124.0), (XCL, 134.0), (XCL, 318.0), (XL, 306.0)),       # left column face
    ((XCL, 134.0), (XCR, 134.0), (XCR, 318.0), (XCL, 318.0)),     # front column face
    ((XCR, 134.0), (XR, 124.0), (XR, 306.0), (XCR, 318.0)),       # right column face
    (TIP, (XCL, 134.0), (XL, 124.0)),                               # left point facet
    (TIP, (XCR, 134.0), (XCL, 134.0)),                              # front point facet
    (TIP, (XR, 124.0), (XCR, 134.0)),                               # right point facet
)
FACE_SHADE = (0.55, 1.0, 0.75, 0.7, 1.0, 0.85)    # the light comes from the front, a little left
# The growth lines: band b is the slab between CUTS[b + 1] (its top) and CUTS[b] (its bottom).
CUTS = (318.0, 254.0, 212.0, 172.0, 134.0, 72.0, 12.0)
BAND_LABELS = ("1", "2", "3-4", "5-7", "8-11", "12-16")
BAND_HUE = (0.06, 0.24, 0.42, 0.6, 0.78, 0.96)    # each band's place on the ramp, low to high
FACET_LIGHT = np.random.default_rng(23).uniform(0.45, 1.0, (len(FACES), len(BAND_LABELS), 2)).astype(np.float32)


def sd_convex(x, y, pts):
    """Signed distance to a convex polygon (exact near the edges, which is all the anti-aliasing
    needs): the largest of the distances outside each edge's line."""
    cx = sum(p[0] for p in pts) / len(pts)
    cy = sum(p[1] for p in pts) / len(pts)
    d = np.full(x.shape, -1e9, np.float32)
    for (ax, ay), (bx, by) in zip(pts, pts[1:] + pts[:1]):
        nx, ny = by - ay, ax - bx
        n = np.hypot(nx, ny)
        nx, ny = nx / n, ny / n
        if nx * (cx - ax) + ny * (cy - ay) > 0:
            nx, ny = -nx, -ny
        d = np.maximum(d, nx * (x - ax) + ny * (y - ay))
    return d


def band_of(y):
    """The band each y falls in (0 at the base, 5 at the tip)."""
    return np.clip(np.searchsorted(-np.asarray(CUTS[1:-1]), -y, side="right"), 0, 5)


def band_rect(b):
    """Band b's slab in hero coordinates: the crystal's width at that height, one pixel spare."""
    top, bot = CUTS[b + 1], CUTS[b]
    if b == 5:     # the point: as wide as the facets at the slab's bottom
        half = (XR - TIP[0]) * (bot - TIP[1]) / (124.0 - TIP[1])
        x0, x1 = TIP[0] - half, TIP[0] + half
    else:
        x0, x1 = XL, XR
    x0, x1 = int(np.floor(x0)) - 2, int(np.ceil(x1)) + 2
    return x0, int(top), x1 - x0, int(bot - top)


def face_span(f):
    xs = [p[0] for p in FACES[f]]
    return min(xs), max(xs)


def geometry(x, y):
    """Per pixel (hero coordinates): coverage of the crystal, the face it is on, its band, which
    side of the facet's diagonal it lies on, how far across the facet the light has come (0..1),
    and the distance to the nearest edge, growth line or facet diagonal."""
    ds = np.stack([sd_convex(x, y, list(p)) for p in FACES])
    face = np.argmin(ds, axis=0)
    inside = cov(ds.min(axis=0))
    band = band_of(y)
    side = np.zeros(x.shape, np.int64)
    grad = np.zeros(x.shape, np.float32)
    diag = np.full(x.shape, 1e9, np.float32)
    for f in range(len(FACES)):
        fx0, fx1 = face_span(f)
        for b in range(len(BAND_LABELS)):
            y0, y1 = CUTS[b + 1], CUTS[b]
            m = (face == f) & (band == b)
            if not m.any():
                continue
            # the facet's diagonal, leaning one way or the other from slab to slab
            if (f + b) % 2:
                ax, ay, bx, by = fx0, y1, fx1, y0
            else:
                ax, ay, bx, by = fx0, y0, fx1, y1
            cross = (bx - ax) * (y - ay) - (by - ay) * (x - ax)
            s = (cross > 0).astype(np.int64)
            side = np.where(m, s, side)
            u = np.clip((x - fx0) / max(fx1 - fx0, 1.0), 0, 1)
            v = np.clip((y1 - y) / max(y1 - y0, 1.0), 0, 1)
            g = np.where(s == 1, 0.35 * u + 0.65 * v, 1 - (0.35 * u + 0.65 * v))
            grad = np.where(m, g, grad)
            diag = np.where(m, np.minimum(diag, sd_capsule(x, y, ax, ay, bx, by, 0.0)), diag)
    edges = np.full(x.shape, 1e9, np.float32)
    for p in FACES:
        edges = np.minimum(edges, np.abs(sd_convex(x, y, list(p))))
    cuts = np.min(np.stack([np.abs(y - c) for c in CUTS[1:-1]]), axis=0)
    return inside, face, band, side, grad, edges, cuts, diag


def band_frame(art, b, t):
    """Band b's slab lit at level t: its facets filled in the band's colour, brighter across each
    facet towards the light, whitening as the partials ring hard; its edges glowing."""
    rx, ry, rw, rh = band_rect(b)
    cv = Canvas(rw, rh)
    if t <= 0.0:
        return cv
    x, y = cv.grid()
    X, Y = x + rx, y + ry
    inside, face, band, side, grad, edges, cuts, diag = geometry(X, Y)
    slab = inside * smooth(CUTS[b + 1] - 0.5, CUTS[b + 1] + 0.5, Y) * smooth(CUTS[b] + 0.5, CUTS[b] - 0.5, Y)
    lit = np.float32(t) ** 0.7
    shade = np.asarray(FACE_SHADE, np.float32)[face] * FACET_LIGHT[face, np.clip(band, 0, 5), side]
    light = lit * shade * (0.2 + 0.8 * grad ** 1.5)
    col = art.ramp(np.float32(BAND_HUE[b]))
    hot = col * (1 - 0.5 * light[..., None]) + WHITE * 0.5 * light[..., None]
    cv.over(slab, hot, 1.0)
    # the overlay's own alpha: the facets glaze the dark crystal rather than cover it
    cv.px[..., 3] *= np.clip(0.2 + 0.8 * light, 0, 1)
    cv.px[..., :3] *= np.clip(0.2 + 0.8 * light, 0, 1)[..., None]
    lines = np.maximum(cov(edges - 0.6), np.maximum(0.6 * cov(cuts - 0.5), 0.45 * cov(diag - 0.45))) * slab
    cv.add(lines, col * 0.4 + 0.6, lit)
    cv.add(blur(slab * light, 5.0) * slab, col, 0.6 * lit)
    return cv


def spark_frame(art, t):
    """The exciter's flare: a four-pointed star and its halo, at the crystal's face."""
    w, h = SPARK
    cv = Canvas(w, h)
    if t <= 0.0:
        return cv
    x, y = cv.grid()
    cx, cy = w - 12.0, h / 2
    s = 0.4 + 0.6 * t
    star = np.maximum(cov(sd_capsule(x, y, cx - 44 * s, cy, cx + 10 * s, cy, 1.0 * s)),
                      cov(sd_capsule(x, y, cx, cy - 32 * s, cx, cy + 32 * s, 1.0 * s)))
    star = np.maximum(star, 0.6 * cov(sd_capsule(x, y, cx - 13 * s, cy - 13 * s, cx + 9 * s, cy + 9 * s, 0.7 * s)))
    star = np.maximum(star, 0.6 * cov(sd_capsule(x, y, cx - 13 * s, cy + 13 * s, cx + 9 * s, cy - 9 * s, 0.7 * s)))
    core = cov(np.hypot(x - cx, y - cy) - 4.0 * s)
    col = art.key
    cv.add(np.exp(-((x - cx) ** 2 + (y - cy) ** 2) / (2 * (11 * s) ** 2)), col, 0.65 * t)
    cv.glow(star, col, 3.0, 0.9 * t)
    cv.over(star, col * 0.4 + 0.6, 0.85 * t)
    cv.over(core, WHITE, t)
    return cv


def exciter_curve(which, u):
    """CURVES["gx"]: the Exciter radio, what the object does over a moment. Strike: one hit and a
    ring that dies. Pluck: pulled aside, let go, ringing. Bow: the stick-slip saw, swelling in and
    held. Blow: a breath, noise that swells and fades."""
    if which == "Strike":
        r = np.where(u < 0.1, 0.0, np.exp(-(u - 0.1) * 4.5) * np.sin(2 * np.pi * 6 * (u - 0.1)))
        return 0.5 + 0.46 * r
    if which == "Pluck":
        pull = np.clip(u / 0.25, 0, 1)
        ring = np.exp(-(u - 0.25) * 3.5) * np.cos(2 * np.pi * 5 * (u - 0.25))
        return 0.5 + 0.44 * np.where(u < 0.25, pull, ring)
    if which == "Bow":
        saw = 2 * ((u * 6) % 1.0) - 1
        return 0.5 + 0.42 * np.clip(u / 0.35, 0, 1) * saw
    noise = np.random.default_rng(5).uniform(-1, 1, len(u))
    noise = np.convolve(noise, np.ones(3) / 3, mode="same")
    return 0.5 + 0.48 * np.sin(np.pi * np.clip(u, 0, 1)) ** 1.5 * noise


def scene(art, panel):
    px, py, pw, ph = panel
    W, H = HERO
    hero = (px + (pw - W) // 2, py + 104, W, H)
    hx, hy = hero[0], hero[1]
    bands = [band_rect(b) for b in range(len(BAND_LABELS))]
    spark = (hx + bands[0][0] - 2 - SPARK[0], hy + 236 - SPARK[1] // 2, *SPARK)
    level = (px + (pw - LEVEL[0]) // 2, hy + H + 44, *LEVEL)
    viz = [Viz(f"glass_band_{b + 1}.png", f"Viz P{b + 1}", BAND_FRAMES, (hx + r[0], hy + r[1], r[2], r[3]),
               lambda k, b=b: band_frame(art, b, k / (BAND_FRAMES - 1)))
           for b, r in enumerate(bands)]
    viz += [Viz("glass_spark.png", "Viz Exc", 32, spark, lambda k: spark_frame(art, k / 31)),
            Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31, *LEVEL))]

    def deco(cv):
        art.brand(cv, panel)
        x, y = cv.grid()
        X, Y = x - hx, y - hy
        near = (X > -40) & (X < W + 40) & (Y > -40) & (Y < H + 40)
        inside, face, band, side, grad, edges, cuts, diag = geometry(np.where(near, X, -999), np.where(near, Y, -999))
        inside = inside * near
        # a faint halo of the key colour round the crystal, then the dark glass, shaded by face
        cv.add(blur(inside, 14.0) * (1 - inside), art.key, 0.10)
        shade = np.asarray(FACE_SHADE, np.float32)[face]
        body = rgb("ff0a1532") * (0.7 + 0.5 * shade[..., None]) + art.ramp(np.float32(0.5)) * 0.05 * grad[..., None]
        cv.over(inside, body, 0.92)
        # a long reflection down the front face, left of centre
        streak = smooth(XCL + 6, XCL + 16, X) * smooth(XCL + 34, XCL + 22, X) * smooth(150, 190, Y) * smooth(318, 260, Y)
        cv.add(streak * inside, WHITE, 0.05)
        cv.over(cov(edges - 0.55) * near, WHITE, 0.2)
        cv.over(cov(cuts - 0.45) * inside, WHITE, 0.07)
        cv.over(cov(diag - 0.4) * inside, WHITE, 0.05)
        # the partials each slab carries, right of the crystal, and what the spark is
        for b, label in enumerate(BAND_LABELS):
            mid = (CUTS[b] + CUTS[b + 1]) / 2 + 4
            ex = XR + 14 if b < 4 else TIP[0] + (XR - TIP[0]) * (mid - TIP[1]) / (124.0 - TIP[1]) + 14
            col = art.ramp(np.float32(BAND_HUE[b]))
            art.text(cv, label, "grotesk:Medium", 10, hx + ex, hy + mid, col * 0.5 + 0.5, 0.7, tracking=1)
        art.caption(cv, "PARTIALS", hx + XR + 14, hy + CUTS[0] + 16, size=8, tracking=3, a=0.6)
        art.caption(cv, "EXCITER", spark[0] + spark[2] - 2, spark[1] + spark[3] + 14, anchor="rs", size=8,
                    tracking=3, a=0.6)
        art.caption(cv, "OUTPUT", level[0], level[1] - 14)
        art.pill(cv, level)
        art.spec_line(cv, px + 30, py + ph - 30)

    return Scene(tuple(viz), deco, (hx + W / 2, hy + H / 2))


peacock_art.SCENES["glass"] = scene
peacock_art.CURVES["gx"] = exciter_curve
peacock_art.PREVIEW_VIZ.update({"Viz P1": 0.86, "Viz P2": 0.7, "Viz P3": 0.58, "Viz P4": 0.44, "Viz P5": 0.3,
                                "Viz P6": 0.18, "Viz Exc": 0.55})
