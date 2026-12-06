"""Swarm's visualisation panel: a murmuration at dusk over a still sea. The horizon is the
pitch of the input; every voice of the cloud is a bird in its own column of sky, above the
horizon when it is sharp, below it when it is flat, so a cloud fans out around the line as
Detune widens it and the birds rise and fall as Drift and Wobble move them. Under the columns
each voice's level glints on the water. A far flock hangs in the sky behind them, painted.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

Film strips (an Image follows one parameter each; voices share strips, so they are small):

  swarm_bird_a.png, swarm_bird_b.png  bound to Viz Pitch n  one voice's column, 42 frames:
                                      frame 0 off (empty), 1..41 the bird's height, 21 on the
                                      horizon (the plugin writes frame / 41, see kPitchFrames in
                                      plugins/Swarm/src/Swarm.cpp). Odd voices fly as gulls,
                                      even ones as starlings; the bird takes the ramp's colour
                                      for its height and beats its wings from frame to frame.
  swarm_light.png                     bound to Viz Amp n    that voice's glint on the water,
                                      16 frames, longer and brighter as it gets louder
  viz_level.png                       bound to Viz Level    the wet meter
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import CAPTION, NAVY_BOT, Scene, Viz
from peacock_raster import WHITE, Canvas, cov, rgb, sd_capsule, sd_polyline, sd_rect, splat

HERO = (380, 330)
VOICES = 16
COL = (18, 232)                # one voice's column of sky
COL_TOP = 34                   # the columns' top, in the hero
COL_X0 = (HERO[0] - VOICES * COL[0]) // 2
PITCH_FRAMES = 42              # 0 off, then 1..41 bottom to top
HORIZON_FRAME = 21
EDGE = 10                      # the lowest and highest birds sit this far inside the column
STEP = (COL[1] - 2 * EDGE) / (PITCH_FRAMES - 2)
HORIZON = COL_TOP + COL[1] // 2        # the horizon's y in the hero, where frame 21 flies
LIGHT = (18, 14)
LIGHT_TOP = COL_TOP + COL[1] + 8
AMP_FRAMES = 16
METER = (172, 24)
SLOT = (262, 141)             # the lone Mix slot (peacock_art's COL_W x SLOT_H)
DUSK_DARK = "ff050817"         # the far flock's silhouette


def bird_y(k):
    """The bird's height in its column at frame k (1..41): 21 on the horizon, 41 at the top."""
    return COL[1] / 2 - (k - HORIZON_FRAME) * STEP


def bird_frame(art, k, kind):
    """One voice's column at frame k: empty when off, else a bird at its height. kind 0 is a
    gull (long bowed wings), 1 a starling (a short swept chevron)."""
    w, h = COL
    cv = Canvas(w, h)
    if k == 0:
        return cv
    x, y = cv.grid()
    cx, cy = w / 2, bird_y(k)
    t = (k - 1) / (PITCH_FRAMES - 2)
    col = art.ramp(np.float32(t))
    pose = k % 3                                   # the wingbeat, so a moving bird flaps
    if kind == 0:
        lift = (2.8, 1.2, -0.6)[pose]
        elbow = cy - 2.6 + 0.5 * pose
        pts = [(cx - 6.5, cy - lift), (cx - 3.2, elbow), (cx, cy + 0.6), (cx + 3.2, elbow), (cx + 6.5, cy - lift)]
    else:
        lift = (1.8, 0.3, -1.2)[pose]
        pts = [(cx - 5.5, cy + 1.2 - lift), (cx - 1.7, cy - 1.0), (cx, cy + 0.4), (cx + 1.7, cy - 1.0),
               (cx + 5.5, cy + 1.2 - lift)]
    m = cov(sd_polyline(x, y, pts, 0.75))
    cv.glow(m, col, 2.4, 0.8)
    cv.over(m, col * 0.55 + 0.45, 0.95)
    return cv


def light_frame(art, k):
    """A voice's level as a glint on the water: frame 0 dark, 15 a long bright streak."""
    w, h = LIGHT
    cv = Canvas(w, h)
    if k == 0:
        return cv
    x, y = cv.grid()
    s = k / (AMP_FRAMES - 1)
    half = 1.5 + 5.5 * s
    cx, cy = w / 2, h / 2
    streak = cov(sd_capsule(x, y, cx - half, cy, cx + half, cy, 0.7))
    broken = streak * (0.55 + 0.45 * np.cos(1.9 * (x - cx)))    # the ripples break it up
    cv.glow(streak, art.key, 2.0, 0.3 + 0.5 * s)
    cv.over(broken, art.key * 0.5 + 0.5, 0.25 + 0.7 * s)
    return cv


# ------------------------------------------------------------------------------- scene

def far_flock(cv, hero, above):
    """The painted murmuration: a few hundred dark specks in one long, twisting ribbon, thick in
    the middle and thin at its ends, high in the sky."""
    hx, hy, _, _ = hero
    rng = np.random.default_rng(31)
    n = 900
    s = rng.random(n)
    cx = hx + 70 + 240 * s
    cy = hy + 66 + 24 * np.sin(2 * np.pi * (0.85 * s + 0.15)) + 9 * np.sin(2 * np.pi * 2.3 * s)
    thick = 5 + 30 * np.sin(np.pi * s) ** 1.4 * (0.6 + 0.4 * np.cos(2 * np.pi * 1.6 * s))
    g = np.clip(rng.normal(0.0, 0.42, n), -1, 1)
    acc = np.zeros(cv.px.shape[:2], np.float32)
    for px, py in zip(cx + 0.35 * thick * g * np.cos(2 * np.pi * s), cy + thick * g):
        splat(acc, px, py, 0.55, 0.9)
    cv.over(np.clip(acc, 0, 1) * above, rgb(DUSK_DARK), 0.5)


def dusk(art, cv, hero):
    """The sky darkening upwards, the horizon, the sea with the sky's glow and its ripples, and
    a dot on the horizon under every column."""
    hx, hy, hw, hh = hero
    x, y = cv.grid()
    inside = cov(sd_rect(x, y, hero, 18))
    hz = hy + HORIZON
    above = inside * (y < hz)
    t = np.clip((y - hy) / HORIZON, 0, 1)
    cv.over(above, art.ramp(np.float32(0.0)) * 0.22, 0.6 * (1 - t))
    cv.over(above, art.ramp(np.float32(1.0)), 0.3 * t ** 2.4)
    cv.over(above, art.ramp(np.float32(0.75)), 0.16 * t ** 8)
    far_flock(cv, hero, above)
    below = inside * (y >= hz)
    cv.over(below, rgb(NAVY_BOT), 0.82)
    cv.over(below, art.ramp(np.float32(1.0)), 0.16 * np.exp(-(y - hz) / 10))
    rip = np.zeros(x.shape, np.float32)
    for i in range(14):
        ry = hz + 7 + 11 * i
        if ry > hy + hh - 12:
            break
        seg = cov(np.abs(y - ry) - 0.45) * (np.sin(x * (0.09 + 0.013 * i) + 1.7 * i) > 0.35)
        rip = np.maximum(rip, seg * (1 - i / 14))
    cv.over(rip * below, WHITE, 0.07)
    cv.over(cov(np.abs(y - hz) - 0.6) * inside, art.key, 0.5)
    for v in range(VOICES):
        cx = hx + COL_X0 + (v + 0.5) * COL[0]
        cv.over(cov(np.hypot(x - cx, y - hz) - 1.1) * inside, art.key, 0.55)


def scene(art, panel):
    px, py, pw, ph = panel
    hx = px + (pw - HERO[0]) // 2
    hero = (hx, py + 92, *HERO)
    cols = [(hx + COL_X0 + v * COL[0], hero[1] + COL_TOP, *COL) for v in range(VOICES)]
    lights = [(c[0], hero[1] + LIGHT_TOP, *LIGHT) for c in cols]
    # Mix sits in the panel on every page, as the other effects' skins have it, with the wet
    # meter beside it (Relic's and Comet's layout).
    lone = (px + 22, py + ph - 22 - SLOT[1])
    right = lone[0] + SLOT[0]
    level = (right + (px + pw - right - METER[0]) // 2, lone[1] + 62, *METER)
    viz = [Viz(f"swarm_bird_{'ab'[v % 2]}.png", f"Viz Pitch {v + 1}", PITCH_FRAMES, cols[v],
               lambda k, kind=v % 2: bird_frame(art, k, kind)) for v in range(VOICES)]
    viz += [Viz("swarm_light.png", f"Viz Amp {v + 1}", AMP_FRAMES, lights[v], lambda k: light_frame(art, k))
            for v in range(VOICES)]
    viz.append(Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31, *METER)))

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, hero, r=22, pad=8)
        dusk(art, cv, hero)
        hz = hero[1] + HORIZON
        art.caption(cv, "SHARP", hx + COL_X0, hero[1] + 24, size=8, tracking=3, a=0.6)
        art.caption(cv, "FLAT", hx + COL_X0, hero[1] + HERO[1] - 14, size=8, tracking=3, a=0.6)
        art.text(cv, "IN TUNE", "grotesk:Medium", 8, hx + HERO[0] - 6, hz - 5, rgb(CAPTION), 0.7, tracking=1,
                 anchor="rs")
        art.caption(cv, "WET", level[0], level[1] - 14)
        art.pill(cv, level)

    return Scene(tuple(viz), deco, (hx + HERO[0] / 2, hero[1] + HORIZON), lone=lone)


peacock_art.SCENES["swarm"] = scene
# Init-like: twelve voices fanned out round the horizon, a little drift on each.
_PREVIEW_PITCH = (13, 29, 27, 15, 16, 26, 31, 11, 18, 25, 23, 19, 0, 0, 0, 0)
_PREVIEW_AMP = (12, 11, 13, 12, 10, 12, 9, 11, 13, 10, 12, 11, 0, 0, 0, 0)
peacock_art.PREVIEW_VIZ.update({f"Viz Pitch {v + 1}": f / (PITCH_FRAMES - 1) for v, f in enumerate(_PREVIEW_PITCH)})
peacock_art.PREVIEW_VIZ.update({f"Viz Amp {v + 1}": a / (AMP_FRAMES - 1) for v, a in enumerate(_PREVIEW_AMP)})
peacock_art.PREVIEW_VIZ["Viz Level"] = 0.62
