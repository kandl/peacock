"""Aura's visualisation panel: an aurora over a dark sky. Sixteen curtains of light stand side by
side, the lowest partials on the left and the highest on the right; each one brightens with its
band's energy, and the taller it burns the further its colour climbs the ramp, green at the foot
and red at the top, the way a real curtain does. Above them a ruler carries the spectral filter's
Emphasis peak, which slides across the partials as Cutoff moves. The output meter is under the sky.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

Film strips (an Image follows one parameter each):

  aura_band_1..16.png  bound to Viz B1..B16  one curtain each, 18 steps. Band b covers partials
                                             1..8 one by one, then the other sixteen in pairs
  aura_cut.png         bound to Viz Cut      the filter's peak on the partial ruler, 32 steps
  viz_level.png        bound to Viz Level    the output meter

The sky, its stars, the horizon and the ruler's ticks are in the page background: the curtains
only add light, so at rest the sky shows through where they stand. A curtain is a rectangle of
its own, so the rectangles do not overlap and each one owns a slice of the sky.

Sixteen curtains of 18 frames at 24 x 300 cost 7.9 MiB of the plugin's 40.
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import Scene, Viz
from peacock_raster import WHITE, Canvas, blur, cov, rgb, sd_capsule, sd_rect, smooth

BANDS = 16
CURTAIN = (24, 300)                 # one curtain's box
SKY = (BANDS * CURTAIN[0], CURTAIN[1])
RULER = (SKY[0], 26)
LEVEL = (300, 24)
BAND_FRAMES = 18
CUT_FRAMES = 32

# What each curtain stands for: the first eight partials alone, the other sixteen in pairs
# (aura_engine.h's bandOf). The labels run under the ruler.
BAND_LABELS = tuple(str(b + 1) for b in range(8)) + tuple("%d-%d" % (9 + 2 * k, 10 + 2 * k) for k in range(8))

# Each curtain's own shape, fixed: where its folds sit, how far it leans and how high it can
# reach. A curtain is never a straight bar, and no two are alike.
_rng = np.random.default_rng(1511)
LEAN = _rng.uniform(-2.4, 2.4, BANDS).astype(np.float32)          # px of lean per 100 px of height
FOLD = _rng.uniform(0.0, 1.0, BANDS).astype(np.float32)           # the fold's phase
FOLDN = _rng.uniform(1.4, 2.6, BANDS).astype(np.float32)          # folds over the curtain's height
REACH = _rng.uniform(0.82, 1.0, BANDS).astype(np.float32)         # how much of the box it fills
FLICK = _rng.uniform(0.0, 1.0, (BANDS, 5)).astype(np.float32)     # the flickers up its length


def curtain_x(b, v):
    """The curtain's centre line across its box: v is 0 at the foot and 1 at the top."""
    w = CURTAIN[0]
    return w / 2 + LEAN[b] * v * CURTAIN[1] / 100.0 + 2.2 * np.sin(2 * np.pi * (FOLD[b] + FOLDN[b] * v))


def curtain_frame(art, b, t):
    """Curtain b burning at level t: a ribbon of light from the foot of the sky upwards, its
    colour climbing the ramp as it rises, its edges feathered, with a hot line at its foot."""
    w, h = CURTAIN
    cv = Canvas(w, h)
    if t <= 0.0:
        return cv
    x, y = cv.grid()
    v = np.clip((h - y) / h, 0, 1)                     # 0 at the foot, 1 at the top
    top = np.float32(0.18 + 0.68 * t) * REACH[b]       # how high this level reaches
    # the ribbon: a soft-edged vertical band that fades out at `top` and is widest at the foot
    cx = curtain_x(b, v)
    half = 0.5 * w * (0.42 + 0.30 * v) * (0.55 + 0.45 * t)
    body = cov(np.abs(x - cx) - half)
    body = body * smooth(top + 0.10, top - 0.30, v)    # the long fade to nothing at its tip
    body = body * smooth(-0.02, 0.06, v)               # and a hair of fade into the horizon
    # the flickers: a few bright and dark passages up the curtain, its shimmer standing still
    flick = np.ones_like(v)
    for k in range(FLICK.shape[1]):
        c = 0.12 + 0.2 * k
        flick = flick * (1.0 + (0.5 * FLICK[b, k] - 0.25) * np.exp(-((v - c) / 0.09) ** 2))
    lit = np.float32(t) ** 0.75
    # green at the foot, through the ramp as it climbs: a tall curtain reddens at its tip
    col = art.ramp(np.clip(0.22 + 0.76 * (v / np.maximum(top, 0.2)) ** 0.8, 0, 1))
    glow = np.clip(body * flick * (0.45 + 0.55 * (1 - v)), 0, 1)
    cv.add(blur(glow, 3.2), col, 0.6 * lit)
    cv.over(glow, col * 0.74 + 0.26 * WHITE, 0.72 * lit)
    # the foot: where a curtain is brightest, a short hot line on the horizon
    foot = cov(np.abs(x - curtain_x(b, 0.0)) - half[-1] * 0.8) * smooth(0.10, 0.0, v)
    cv.add(blur(foot, 2.4), art.ramp(np.float32(0.3)), 0.6 * lit)
    cv.over(foot, WHITE, 0.5 * lit * lit)
    return cv


def cut_frame(art, t):
    """The spectral filter's peak on the partial ruler: a bright notch at t across the bands, with
    the sky above it lifted a little, so a Cutoff sweep reads as a bar travelling the partials."""
    w, h = RULER
    cv = Canvas(w, h)
    x, y = cv.grid()
    cx = 2.0 + t * (w - 4.0)
    col = art.key
    mark = cov(np.abs(x - cx) - 1.6)
    cv.add(np.exp(-((x - cx) / 9.0) ** 2), col, 0.34)
    cv.glow(mark, col, 2.6, 0.9)
    cv.over(mark, col * 0.45 + 0.55 * WHITE, 0.95)
    # a little chevron under it, pointing at the band it sits on
    tip = cov(np.maximum(sd_capsule(x, y, cx - 5, h - 8.0, cx, h - 2.0, 0.9),
                         sd_capsule(x, y, cx + 5, h - 8.0, cx, h - 2.0, 0.9)))
    cv.over(tip, col * 0.5 + 0.5, 0.8)
    return cv


def scene(art, panel):
    px, py, pw, ph = panel
    sw, sh = SKY
    sx = px + (pw - sw) // 2
    ruler_y = py + 108
    sy = ruler_y + RULER[1] + 14
    level = (px + (pw - LEVEL[0]) // 2, sy + sh + 46, *LEVEL)
    viz = [Viz(f"aura_band_{b + 1}.png", f"Viz B{b + 1}", BAND_FRAMES,
               (sx + b * CURTAIN[0], sy, CURTAIN[0], CURTAIN[1]),
               lambda k, b=b: curtain_frame(art, b, k / (BAND_FRAMES - 1)))
           for b in range(BANDS)]
    viz += [Viz("aura_cut.png", "Viz Cut", CUT_FRAMES, (sx, ruler_y, *RULER),
                lambda k: cut_frame(art, k / (CUT_FRAMES - 1))),
            Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31, *LEVEL))]

    def deco(cv):
        art.brand(cv, panel)
        x, y = cv.grid()
        X, Y = x - sx, y - sy
        sky = cov(sd_rect(x, y, (sx, sy, sw, sh), 8.0))
        # the night, and the thin blue it keeps overhead
        cv.over(sky, rgb("ff050a18"), 0.92)
        up = np.clip(1.0 - Y / sh, 0, 1)
        cv.add(sky * up ** 2.2, rgb("ff10284a"), 0.5)
        # stars: a fixed scatter, fewer and fainter near the horizon
        srng = np.random.default_rng(404)
        for _ in range(70):
            ux, uy = srng.uniform(2, sw - 2), srng.uniform(0, sh) ** 1.7 / sh ** 0.7
            r = srng.uniform(0.4, 1.0)
            a = srng.uniform(0.3, 0.95) * (0.25 + 0.75 * (1 - uy / sh))
            cv.add(cov(np.hypot(X - ux, Y - uy) - r), WHITE, a)
        # the horizon, and the ground's faint lift under it
        cv.over(cov(np.abs(Y - sh) - 0.6) * sky, WHITE, 0.16)
        cv.add(blur(sky * smooth(sh - 26.0, sh, Y), 7.0), art.ramp(np.float32(0.25)), 0.10)
        cv.over(cov(np.abs(sd_rect(x, y, (sx, sy, sw, sh), 8.0) + 0.8) - 0.6), WHITE, 0.10)
        # the partial ruler over the sky: a tick per band, every other one labelled
        for b in range(BANDS):
            tx = sx + b * CURTAIN[0] + CURTAIN[0] / 2
            tall = 7.0 if b % 2 == 0 else 4.0
            cv.over(cov(np.abs(x - tx) - 0.55) * smooth(ruler_y + 1.0, ruler_y + 2.0, y) *
                    smooth(ruler_y + tall + 1.0, ruler_y + tall, y), WHITE, 0.26)
            if b % 2 == 0:
                art.text(cv, BAND_LABELS[b], "grotesk:Medium", 8, tx, ruler_y + RULER[1] + 1,
                         art.ramp(np.float32(0.2 + 0.7 * b / (BANDS - 1))) * 0.5 + 0.5, 0.6,
                         tracking=0.4, anchor="ms")
        cv.over(cov(np.abs(y - (ruler_y + 1.0)) - 0.5) * smooth(sx - 1.0, sx + 1.0, x) *
                smooth(sx + sw + 1.0, sx + sw - 1.0, x), WHITE, 0.12)
        art.caption(cv, "PARTIALS", sx, ruler_y - 14, size=8, tracking=3, a=0.6)
        art.caption(cv, "FILTER", sx + sw, ruler_y - 14, anchor="rs", size=8, tracking=3, a=0.6)
        art.caption(cv, "OUTPUT", level[0], level[1] - 14)
        art.pill(cv, level)
        art.spec_line(cv, px + 30, py + ph - 30)

    return Scene(tuple(viz), deco, (sx + sw / 2, sy + sh * 0.62))


peacock_art.SCENES["aura"] = scene
peacock_art.PREVIEW_VIZ.update({f"Viz B{b + 1}": v for b, v in enumerate(
    (0.92, 0.84, 0.70, 0.62, 0.55, 0.48, 0.44, 0.38, 0.34, 0.30, 0.27, 0.23, 0.20, 0.16, 0.12, 0.08))})
peacock_art.PREVIEW_VIZ["Viz Cut"] = 0.62
