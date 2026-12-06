"""Felt's visualisation panel: the string plate of an upright piano with its front off, seen from
the player's side. Twelve groups of strings stand across it, the long bass ones on the left and the
short treble on the right, each lighting as the keys in its stretch of the keyboard ring; a hammer
under each group leans in while it sounds. Under the plate the tape's needle leans off centre with
the wow, and the output meter sits below that.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

Film strips (an Image follows one parameter each):

  felt_band_1..12.png  bound to Viz K1..K12  one group of strings and its hammer; 24 steps. The
                                             groups are the keyboard in twelve equal stretches of
                                             seven and a third semitones, A0 at the left to C8 at
                                             the right, which is what the engine's bands are
  felt_wow.png         bound to Viz Wow      the tape's needle, centre is in tune
  viz_level.png        bound to Viz Level    the output meter

The plate itself, dark, with its frame, bridges, tuning pins and hammer rail, is in the page
background; the groups only add light, so at rest the background shows through them. The groups do
not overlap (an Image is a rectangle): each is its own column, bottom-aligned on the hammer rail,
and its height is that group's string length. Twelve strips of 24 frames cost 6.0 MiB of the
plugin's 40.
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import Scene, Viz
from peacock_raster import WHITE, Canvas, blur, cov, rgb, sd_capsule, sd_rect, smooth

BANDS = 12
COL_W = 26                          # one group's column, including the gap to the next
HERO_W = BANDS * COL_W              # 312
HERO_H = 300                        # the plate, from the tuning pins to under the hammer rail
RAIL = 44                           # the bottom strip of every column: the hammer and its rail
WOW = (300, 26)
LEVEL = (300, 24)
BAND_FRAMES = 24

# The strings in a group, as a fraction of the column: three for the middle and treble, two for
# the longest bass groups (a real upright strings its lowest notes singly or in pairs).
STRING_X = (0.235, 0.5, 0.765)


def band_len(b):
    """Group b's string length in pixels: the bass is long, the treble short, the curve of the
    plate's bridge between them."""
    u = b / (BANDS - 1.0)
    return float(round(RAIL + (HERO_H - RAIL) * (0.30 + 0.70 * (1.0 - u) ** 0.85)))


def band_rect(b):
    """Group b's column in hero coordinates, bottom-aligned on the hammer rail."""
    h = band_len(b)
    return b * COL_W, int(HERO_H - h), COL_W, int(h)


def band_hue(b):
    return np.float32(0.04 + 0.92 * b / (BANDS - 1.0))


def strings_of(b):
    return STRING_X if b >= 2 else STRING_X[::2]


def band_frame(art, b, t):
    """Group b at level t: its strings lit along their length, brightest where the hammer struck
    them, and the hammer leaning in under them."""
    x0, y0, w, h = band_rect(b)
    cv = Canvas(w, h)
    if t <= 0.0:
        return cv
    x, y = cv.grid()
    col = art.ramp(band_hue(b))
    lit = np.float32(t) ** 0.75
    top, bot = 3.0, h - RAIL + 6.0          # the speaking length, pin to bridge
    # the strings: a hard core and the light coming off them, strongest near the hammer
    near = 0.35 + 0.65 * smooth(top - 10, bot, y) ** 2
    core = np.zeros(x.shape, np.float32)
    for u in strings_of(b):
        sx = u * w
        core = np.maximum(core, cov(sd_capsule(x, y, sx, top, sx, bot, 0.75 + 0.35 * lit)))
    body = core * near
    cv.glow(body, col, 3.5, 0.8 * lit)
    cv.over(body, col * 0.45 + 0.55 * WHITE, 0.5 + 0.5 * lit)
    # a wash across the whole group, as a plate lights up round a ringing string
    cv.add(blur(body, 9.0), col, 0.45 * lit)
    # the hammer: a felt head on its shank, leaning towards the strings as the key goes down
    hy = h - RAIL * 0.52 + 7.0 * (1.0 - lit)
    cx = 0.5 * w
    head = cov(sd_rect(x, y, (cx - 7.0, hy - 5.0, 14.0, 10.0), 4.5))
    shank = cov(sd_capsule(x, y, cx, hy + 5.0, cx, h - 5.0, 1.1))
    cv.over(shank, col * 0.3 + 0.2, 0.55 * lit)
    cv.glow(head, col, 4.0, 0.7 * lit)
    cv.over(head, col * 0.55 + 0.45 * WHITE, 0.35 + 0.6 * lit)
    return cv


def wow_frame(art, t):
    """The tape's needle: in tune at the centre, leaning with the wow, the lean drawn as a bar out
    of the middle so a glance says how far and which way."""
    w, h = WOW
    cv = Canvas(w, h)
    x, y = cv.grid()
    mid, cy = w / 2, h / 2
    px = 8.0 + np.float32(t) * (w - 16.0)
    off = abs(float(t) - 0.5) * 2.0
    col = art.ramp(np.float32(0.25 + 0.7 * off))
    lo, hi = min(mid, float(px)), max(mid, float(px))
    if hi - lo > 0.7:
        bar = cov(sd_rect(x, y, (lo, cy - 2.5, hi - lo, 5.0), 2.5))
        cv.add(blur(bar, 4.0), col, 0.5)
        cv.over(bar, col * 0.7 + 0.3, 0.75)
    needle = cov(sd_rect(x, y, (float(px) - 1.3, 3.0, 2.6, h - 6.0), 1.3))
    cv.glow(needle, col, 4.0, 0.9)
    cv.over(needle, col * 0.35 + 0.65 * WHITE, 0.95)
    return cv


def model_curve(which, u):
    """CURVES["ft"]: the Model radio, what one note of each does over a moment. Felt: a struck
    string, a soft onset and a long ring. Tine: two partials an octave apart, beating as the tone
    bar rings on. Reed: odd partials, a flatter and gritter wave. Toy: a short bright ping over in
    no time."""
    if which == "Felt":
        env = np.clip(u / 0.04, 0, 1) * np.exp(-u * 2.2)
        wave = np.sin(2 * np.pi * 4.5 * u) + 0.45 * np.sin(2 * np.pi * 9 * u)
        return 0.5 + 0.33 * env * wave
    if which == "Tine":
        env = np.clip(u / 0.03, 0, 1) * np.exp(-u * 1.6)
        wave = np.sin(2 * np.pi * 4 * u) + 0.7 * np.sin(2 * np.pi * 8.1 * u)
        return 0.5 + 0.28 * env * wave
    if which == "Reed":
        env = np.clip(u / 0.02, 0, 1) * np.exp(-u * 3.4)
        wave = (np.sin(2 * np.pi * 4 * u) + np.sin(2 * np.pi * 12 * u) / 3
                + np.sin(2 * np.pi * 20 * u) / 5)
        return 0.5 + 0.38 * env * wave
    env = np.clip(u / 0.015, 0, 1) * np.exp(-u * 7.5)
    wave = np.sin(2 * np.pi * 11 * u) + 0.5 * np.sin(2 * np.pi * 30 * u)
    return 0.5 + 0.3 * env * wave


def scene(art, panel):
    px, py, pw, ph = panel
    hx, hy = px + (pw - HERO_W) // 2, py + 104
    rects = [band_rect(b) for b in range(BANDS)]
    wow = (px + (pw - WOW[0]) // 2, hy + HERO_H + 52, *WOW)
    level = (px + (pw - LEVEL[0]) // 2, wow[1] + WOW[1] + 58, *LEVEL)
    viz = [Viz(f"felt_band_{b + 1}.png", f"Viz K{b + 1}", BAND_FRAMES,
               (hx + r[0], hy + r[1], r[2], r[3]),
               lambda k, b=b: band_frame(art, b, k / (BAND_FRAMES - 1)))
           for b, r in enumerate(rects)]
    viz += [Viz("felt_wow.png", "Viz Wow", 32, wow, lambda k: wow_frame(art, k / 31)),
            Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31, *LEVEL))]

    def deco(cv):
        art.brand(cv, panel)
        x, y = cv.grid()
        X, Y = x - hx, y - hy
        plate = (hx - 10, hy - 14, HERO_W + 20, HERO_H + 28)
        d = sd_rect(x, y, plate, 10)
        # the iron frame and the dark felt behind the strings
        cv.over(cov(d), rgb("ff0a0710"), 0.92)
        cv.over(cov(d) * smooth(plate[1] + 30, plate[1], y), rgb("ff000000"), 0.3)
        cv.over(cov(np.abs(d + 1.0) - 0.7), WHITE, 0.10)
        cv.add(blur(cov(d), 16.0) * (1 - cov(d)), art.key, 0.09)
        for b in range(BANDS):
            rx, ry, rw, rh = rects[b]
            col = art.ramp(band_hue(b))
            top, bot = hy + ry + 3.0, hy + HERO_H - RAIL + 6.0
            # the strings at rest, the tuning pin above each and the bridge pin below
            for u in strings_of(b):
                sx = hx + rx + u * rw
                cv.over(cov(sd_capsule(x, y, sx, top, sx, bot, 0.6)), col * 0.5 + 0.5, 0.17)
                cv.over(cov(np.hypot(x - sx, y - top) - 2.0), col * 0.4 + 0.6, 0.22)
                cv.over(cov(np.hypot(x - sx, y - bot) - 1.4), WHITE, 0.13)
            # the hammer at rest, and the rail it sits on
            hyy = hy + HERO_H - RAIL * 0.52 + 7.0
            cxx = hx + rx + 0.5 * rw
            cv.over(cov(sd_rect(x, y, (cxx - 7.0, hyy - 5.0, 14.0, 10.0), 4.5)), col * 0.22 + 0.10, 0.55)
            cv.over(cov(sd_capsule(x, y, cxx, hyy + 5.0, cxx, hy + HERO_H - 5.0, 1.1)), WHITE, 0.07)
        # the bridge the strings break over, and the hammer rail under them
        bridge = sd_rect(x, y, (hx - 4, hy + HERO_H - RAIL + 2.0, HERO_W + 8, 5.0), 2.5)
        cv.over(cov(bridge), rgb("ff1a1118"), 0.9)
        cv.over(cov(np.abs(bridge + 0.8) - 0.6), WHITE, 0.12)
        rail = sd_rect(x, y, (hx - 4, hy + HERO_H - 8.0, HERO_W + 8, 6.0), 3.0)
        cv.over(cov(rail), rgb("ff140d14"), 0.9)
        cv.over(cov(np.abs(rail + 0.8) - 0.6), WHITE, 0.10)
        # what the groups are, and which way the keyboard runs
        art.caption(cv, "STRINGS", hx + HERO_W / 2, hy + HERO_H + 20, anchor="ms", size=8, tracking=3, a=0.6)
        art.text(cv, "A0", "grotesk:Medium", 10, hx + 2, hy + HERO_H + 20,
                 art.ramp(band_hue(0)) * 0.5 + 0.5, 0.7, tracking=1)
        art.text(cv, "C8", "grotesk:Medium", 10, hx + HERO_W - 2, hy + HERO_H + 20,
                 art.ramp(band_hue(BANDS - 1)) * 0.5 + 0.5, 0.7, tracking=1, anchor="rs")
        art.caption(cv, "TAPE", wow[0], wow[1] - 14, size=8, tracking=3, a=0.6)
        art.caption(cv, "FLAT", wow[0], wow[1] + wow[3] + 16, size=8, tracking=2, a=0.45)
        art.caption(cv, "SHARP", wow[0] + wow[2], wow[1] + wow[3] + 16, anchor="rs", size=8, tracking=2, a=0.45)
        cv.over(cov(np.abs(x - (wow[0] + wow[2] / 2)) - 0.6) * smooth(wow[1] - 5, wow[1] + 2, y)
                * smooth(wow[1] + wow[3] + 5, wow[1] + wow[3] - 2, y), WHITE, 0.22)
        art.pill(cv, wow)
        art.caption(cv, "OUTPUT", level[0], level[1] - 14)
        art.pill(cv, level)
        art.spec_line(cv, px + 30, py + ph - 30)

    return Scene(tuple(viz), deco, (hx + HERO_W / 2, hy + HERO_H * 0.55))


peacock_art.SCENES["felt"] = scene
peacock_art.CURVES["ft"] = model_curve
peacock_art.PREVIEW_VIZ.update({f"Viz K{b + 1}": v for b, v in enumerate(
    (0.18, 0.34, 0.86, 0.52, 0.7, 0.96, 0.44, 0.62, 0.26, 0.38, 0.14, 0.08))})
peacock_art.PREVIEW_VIZ["Viz Wow"] = 0.68
