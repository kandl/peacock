"""Mirage's visualisation panel: a mirage over a desert horizon at dusk. Above the horizon the
eight voices hang as bands of heat shimmer, one band a voice: a sounding voice shimmers, and a
glint runs along its band to show how far its pitch has wandered from the note (left flat,
right sharp, the middle in tune). An idle voice is a faint dotted line.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

Film strips (an Image follows one parameter each):

  mirage_band_1..8.png  bound to Viz Voice n  one voice's band, 32 frames: frame 0 idle, frames
                                              1..31 sounding, the glint at the voice's pitch
                                              offset (the plugin writes (1 + 30 s) / 31, where
                                              s = 0.5 + 0.5 tanh(cents / 35))
  viz_level.png         bound to Viz Level    the output meter

Each band has its own colour from the ramp, so the eight strips are 5.9 MiB in all.
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import CAPTION, NAVY_BOT, Scene, Viz
from peacock_raster import WHITE, Canvas, blur, cov, rgb, sd_polyline, sd_rect, smooth

HERO = (360, 330)
BAND = (320, 18)
BAND_FRAMES = 32
VOICES = 8
BAND_TOP = 54                  # the first band's top, in the hero
BAND_STEP = 22
HORIZON = 250                  # the horizon's y in the hero
SUN_R = 30
MARGIN = 14                    # the glint's travel stops this far from a band's ends
METER = (172, 24)


def band_hue(v):
    return np.float32(0.1 + 0.8 * v / (VOICES - 1))


def glint_x(s):
    return MARGIN + s * (BAND[0] - 2 * MARGIN)


def band_frame(art, v, k):
    """Voice v's band at frame k: idle at 0, else sounding with its pitch offset s = (k-1)/30."""
    w, h = BAND
    cv = Canvas(w, h)
    x, y = cv.grid()
    mid = h / 2
    ends = smooth(0, 22, x) * smooth(w, w - 22, x)
    if k == 0:
        dots = cov(np.abs(y - mid) - 0.5) * (np.mod(x, 7) < 2.5) * ends
        cv.over(dots, WHITE, 0.16)
        return cv
    s = (k - 1) / (BAND_FRAMES - 2)
    col = art.ramp(band_hue(v))
    gx = glint_x(s)
    # The shimmer: a ripple whose phase moves with the offset, so a drifting voice wavers.
    ph = 2 * np.pi * x / 38 + 5 * np.pi * s + 1.3 * v
    swell = 0.55 + 0.45 * np.sin(2 * np.pi * x / w * 1.5 + 0.9 * v)
    yc = mid + 2.6 * np.sin(ph) * swell
    line = cov(np.abs(y - yc) - 0.75) * ends
    near = 0.3 + 0.7 * np.exp(-((x - gx) / 64) ** 2)
    cv.glow(line * near, col, 2.5, 0.7)
    cv.over(line * near, col * 0.7 + 0.3, 0.9)
    gy = mid + 2.6 * np.sin(2 * np.pi * gx / 38 + 5 * np.pi * s + 1.3 * v) * \
        (0.55 + 0.45 * np.sin(2 * np.pi * gx / w * 1.5 + 0.9 * v))
    glint = cov(np.hypot((x - gx) / 2.4, y - gy) - 2.4)
    cv.glow(glint, col, 4.0, 1.0)
    cv.over(glint, col * 0.35 + 0.65)
    return cv


def filter_curve(which, u):
    """CURVES["mrf"]: the Filter radio, its response over frequency. LP 24 falls twice as
    steeply as LP 12; SVF, at the middle of its Morph, is a notch between a low and a high pass."""
    f = u * 4 - 2
    if which == "LP 24":
        c = 1 / (1 + (2 ** (2 * (f - 0.2))) ** 2) + 0.22 * np.exp(-((f - 0.2) / 0.2) ** 2)
    elif which == "LP 12":
        c = 1 / np.sqrt(1 + (2 ** (2 * (f - 0.2))) ** 2)
    else:
        c = np.abs(f) / np.sqrt(f * f + 0.35)
    return c / c.max()


# ------------------------------------------------------------------------------- icons

def sync_icon(cx, cy):
    """ICONS["mrsync"]: Sync. A saw that starts over at each of the master's beats (the ticks)."""
    pts = []
    for x0 in (-15, -5, 5):
        pts += [(cx + x0, cy + 9), (cx + x0 + 7.5, cy - 9), (cx + x0 + 10, cy - 3)]
    pts.append((cx + 15, cy + 9))
    return [pts] + [[(cx + t, cy + 12), (cx + t, cy + 15)] for t in (-15, -5, 5, 15)]


def pitch_icon(cx, cy):
    """ICONS["mrpitch"]: PM>Pitch. A wave whose cycles crowd together, under an arrow."""
    u = np.linspace(0, 1, 40)
    wave = list(zip(cx - 15 + 30 * u, cy + 5 - 6 * np.sin(2 * np.pi * (1.2 * u + 2.2 * u * u))))
    return [wave, [(cx - 9, cy - 11), (cx + 9, cy - 11)], [(cx + 5, cy - 14), (cx + 9, cy - 11), (cx + 5, cy - 8)]]


def pw_icon(cx, cy):
    """ICONS["mrpw"]: PM>PW. A pulse with arrows either side of its edge."""
    pulse = [(cx - 15, cy + 8), (cx - 15, cy - 6), (cx - 1, cy - 6), (cx - 1, cy + 8), (cx + 15, cy + 8),
             (cx + 15, cy - 6)]
    return [pulse, [(cx - 7, cy + 13), (cx - 4, cy + 15), (cx - 7, cy + 17)],
            [(cx + 5, cy + 13), (cx + 2, cy + 15), (cx + 5, cy + 17)]]


def cutoff_icon(cx, cy):
    """ICONS["mrcut"]: PM>Filter. A low pass whose corner an arrow moves."""
    u = np.linspace(0, 1, 32)
    f = u * 4 - 2
    c = 1 / np.sqrt(1 + (2 ** (2 * f)) ** 2)
    curve = list(zip(cx - 15 + 30 * u, cy + 10 - 18 * c))
    return [curve, [(cx - 4, cy + 15), (cx + 8, cy + 15)], [(cx + 4, cy + 12), (cx + 8, cy + 15), (cx + 4, cy + 18)]]


# ------------------------------------------------------------------------------- scene

def sky(art, cv, hero):
    """The dusk: sky, the sun half under the horizon, the far dunes, the ground's reflection."""
    hx, hy, hw, hh = hero
    x, y = cv.grid()
    inside = cov(sd_rect(x, y, hero, 18))
    t = np.clip((y - hy) / HORIZON, 0, 1)
    above = inside * (y < hy + HORIZON)
    cv.over(above, art.ramp(np.float32(0.0)) * 0.25, 0.55 * (1 - t))
    cv.over(above, art.ramp(np.float32(0.5)), 0.30 * t ** 2.2)
    sx, sy = hx + hw / 2, hy + HORIZON
    rs = np.hypot(x - sx, y - sy)
    sun = cov(rs - SUN_R) * above
    cv.add(blur(sun, 18) * above, art.ramp(np.float32(0.5)), 0.6)
    cv.over(sun, art.ramp(np.float32(0.55)) * 0.6 + 0.4, 0.85)
    # Far dunes: two low swells along the horizon, darker than the sky behind them.
    u = (x - hx) / hw
    dune = hy + HORIZON - 7 - 5 * np.sin(2 * np.pi * (u * 1.3 + 0.1)) ** 2 - 4 * np.sin(2 * np.pi * u * 3.1) ** 2
    cv.over(cov(dune - y) * inside * (y < hy + HORIZON + 1), rgb("ff0b0f24"), 0.92)
    # The ground: dark, with the sun's reflection broken into short shimmering strokes.
    below = inside * (y >= hy + HORIZON)
    cv.over(below, rgb(NAVY_BOT), 0.85)
    rng = np.random.default_rng(23)
    strokes = np.zeros(x.shape, np.float32)
    for k in range(9):
        ry = hy + HORIZON + 6 + k * 8
        half = (26 - 2.2 * k) * (0.8 + 0.4 * rng.random())
        off = (rng.random() - 0.5) * 8
        strokes = np.maximum(strokes, cov(sd_polyline(x, y, [(sx + off - half, ry), (sx + off + half, ry)], 0.9)) *
                             (1 - k / 10))
    cv.add(blur(strokes, 1.2) * below, art.ramp(np.float32(0.55)), 0.55)
    cv.over(cov(np.abs(y - (hy + HORIZON)) - 0.6) * inside, art.ramp(np.float32(0.6)), 0.55)


def scene(art, panel):
    px, py, pw, ph = panel
    hx = px + (pw - HERO[0]) // 2
    hero = (hx, py + 104, *HERO)
    bx = hx + (HERO[0] - BAND[0]) // 2
    bands = [(bx, hero[1] + BAND_TOP + v * BAND_STEP, *BAND) for v in range(VOICES)]
    level = (hx + HERO[0] - METER[0], hero[1] + HERO[1] + 48, *METER)
    viz = [Viz(f"mirage_band_{v + 1}.png", f"Viz Voice {v + 1}", BAND_FRAMES, bands[v],
               lambda k, v=v: band_frame(art, v, k)) for v in range(VOICES)]
    viz.append(Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31, *METER)))

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, hero, r=22, pad=8)
        sky(art, cv, hero)
        x, y = cv.grid()
        for v, (rx, ry, rw, rh) in enumerate(bands):
            col = art.ramp(band_hue(v))
            art.text(cv, str(v + 1), "michroma", 7, rx - 2, ry + rh / 2 + 3, col * 0.5 + 0.5, 0.75, anchor="rs")
        gy = hero[1] + HERO[1] - 14
        for s, label, anchor in ((0.0, "FLAT", "ls"), (0.5, "IN TUNE", "ms"), (1.0, "SHARP", "rs")):
            tx = bx + glint_x(s)
            art.text(cv, label, "grotesk:Medium", 9, tx + (-4 if anchor == "ls" else 4 if anchor == "rs" else 0), gy,
                     rgb(CAPTION), 0.6, tracking=2, anchor=anchor)
            cv.over(cov(np.abs(x - tx) - 0.5) * (y > gy - 24) * (y < gy - 14), WHITE, 0.3)
        art.caption(cv, "VOICES", hx + 4, hero[1] + 22, size=9, tracking=4, a=0.6)
        art.caption(cv, "OUTPUT", level[0], level[1] - 14)
        art.pill(cv, level)
        art.spec_line(cv, hx, py + ph - 30)

    return Scene(tuple(viz), deco, (hx + HERO[0] / 2, hero[1] + HORIZON))


peacock_art.SCENES["mirage"] = scene
peacock_art.CURVES["mrf"] = filter_curve
peacock_art.ICONS["mrsync"] = sync_icon
peacock_art.ICONS["mrpitch"] = pitch_icon
peacock_art.ICONS["mrpw"] = pw_icon
peacock_art.ICONS["mrcut"] = cutoff_icon
peacock_art.PREVIEW_VIZ.update({"Viz Voice 1": 17 / 31, "Viz Voice 2": 12 / 31, "Viz Voice 3": 21 / 31,
                                "Viz Voice 4": 15 / 31, "Viz Voice 5": 9 / 31, "Viz Voice 6": 0.0,
                                "Viz Voice 7": 19 / 31, "Viz Voice 8": 0.0})
