"""Veil's visualisation panel: a hanging veil whose threads are the voices, and a hem that
sways with the LFO.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

Two film strips share the hero rectangle, because an Image can follow one parameter each:

  veil_voices.png   bound to Voices    the threads, one per voice, at rest
  veil_hem.png      bound to Viz Phase the lower band: the hem wave, its mist and its beads,
                    which travel to the right once per LFO cycle

The threads fade out where the hem strip begins, so the two read as one piece of cloth. The
hem is drawn across the whole width rather than per thread, which is what lets it animate
without knowing the voice count.
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import CAPTION, VALUE, Scene, Viz
from peacock_raster import (WHITE, Canvas, cov, ramp, rgb, sd_capsule, sd_polyline, smooth)

HERO = (640, 300)             # the veil
HEM = (640, 160)              # the lower band of the hero, redrawn per LFO phase
HEM_TOP = 140                 # where that band starts inside the hero
MODE = (320, 70)              # the motion signature of the current Mode
LEVEL = (300, 24)
PHASE_FRAMES = 32
COUNTS = (2, 3, 4, 6)         # the Voices choices
WAVE_PX = 300.0               # hem wavelength, so two crests cross the 640 px hero
THREAD_TOP, THREAD_END = 26.0, 232.0


def thread_xs(n, w=HERO[0], margin=58.0):
    """Where the threads hang: evenly spread, as the voices' pans are."""
    span = w - 2 * margin
    return [margin + span * (i / (n - 1)) for i in range(n)]


def thread_points(x0, k, y0=THREAD_TOP, y1=THREAD_END, bow=7.0):
    """One thread at rest: a gentle bow, leaning its own way."""
    t = np.linspace(0.0, 1.0, 44)
    lean = np.sin(np.pi * t) * float(np.sin(1.3 + k * 2.1))
    return list(zip(x0 + bow * lean, y0 + (y1 - y0) * t))


def hem_y(x, phase):
    """The hem's height at x, for an LFO phase in turns. Two sines, so the crest shape
    changes as it travels instead of sliding rigidly."""
    k = 2 * np.pi / WAVE_PX
    a = 2 * np.pi * phase
    return 76.0 + 15.0 * np.sin(k * x - a) + 5.0 * np.sin(2.0 * k * x - 1.7 * a)


def veil_frame(art, i):
    """The threads for voice count COUNTS[i], at rest."""
    n = COUNTS[i]
    w, h = HERO
    cv = Canvas(w, h)
    x, y = cv.grid()
    xs = thread_xs(n)
    lo, hi = xs[0], xs[-1]

    # The cloth behind the threads: an iridescent wash between the outer two, with soft
    # vertical folds, hanging from the rail and thinning towards the hem.
    hue = art.ramp(np.clip((x - lo) / max(hi - lo, 1.0), 0, 1))
    sheet = (smooth(lo - 76, lo + 6, x) * smooth(hi + 76, hi - 6, x)
             * smooth(14, 74, y) * smooth(THREAD_END + 36, 128, y))
    folds = 0.72 + 0.28 * np.cos(2 * np.pi * (x - lo) / 47.0)
    cv.add(sheet * folds, hue, 0.105 + 0.006 * n)
    cv.add(sheet * np.exp(-((y - 96) / 70.0) ** 2), WHITE, 0.022)

    # The weave: faint horizontals, fading downwards.
    for yy in range(56, 232, 22):
        band = cov(np.abs(y - yy) - 0.5) * smooth(lo - 24, lo + 10, x) * smooth(hi + 24, hi - 10, x)
        cv.over(band * smooth(THREAD_END + 6, 56, y), WHITE, 0.055)

    # The rail the veil hangs from.
    rail = cov(sd_capsule(x, y, 34, 16, w - 34, 16, 1.6))
    cv.over(rail, ramp(np.clip(x / w, 0, 1), [(0, "ff2b3a72"), (0.5, "ff45599e"), (1, "ff2b3a72")]))
    cv.over(cov(sd_capsule(x, y, 34, 13, w - 34, 13, 0.5)), WHITE, 0.18)

    # A thread is a ribbon: widest at its anchor, drawn out thin by the time the hem takes
    # over, with a beam of its own colour behind it.
    drop = np.clip((y - THREAD_TOP) / (THREAD_END - THREAD_TOP), 0, 1)
    radius = 3.4 - 2.1 * drop
    for k, x0 in enumerate(xs):
        u = k / max(n - 1, 1)
        col = art.ramp(np.float32(0.05 + 0.9 * u))
        fade = smooth(THREAD_END, 172, y)          # hand the thread over to the hem strip
        cv.add(np.exp(-((x - x0) / 19.0) ** 2) * fade * smooth(10, 50, y), col, 0.22)
        d = sd_polyline(x, y, thread_points(x0, k), 0.0)
        thread = cov(d - radius)
        cv.glow(thread * fade, col, 8, 0.9)
        cv.over(thread * fade, col * 0.78 + 0.18, 0.95)
        cv.over(cov(d - radius * 0.3) * fade * smooth(190, 40, y), WHITE, 0.55)
        # the anchor, and the glow it spills on the rail
        anchor = cov(np.hypot(x - x0, y - 16) - 4.4)
        cv.glow(anchor, col, 6, 1.3)
        cv.over(anchor, WHITE, 0.95)
    return cv


def hem_frame(art, phase):
    """The travelling hem, its mist and its beads. Transparent elsewhere: the threads of the
    veil_voices frame underneath show through."""
    w, h = HEM
    cv = Canvas(w, h)
    x, y = cv.grid()
    col = art.ramp(np.clip(x / w, 0, 1))
    line_y = hem_y(x, phase)

    # Light caught on the cloth above the hem, travelling with it.
    k = 2 * np.pi / WAVE_PX
    glint = 0.5 + 0.5 * np.sin(1.5 * k * x - 2 * np.pi * phase)
    cv.add(glint ** 6 * np.exp(-np.maximum(line_y - y, 0.0) / 34.0) * smooth(0, 26, y), col, 0.22)

    # The mist the hem drags below itself, and the echo of the fold under that: the cloth
    # does not stop at the hem, it falls away into the dark.
    below = cov(line_y - y)
    cv.add(np.exp(-np.maximum(y - line_y, 0.0) / 44.0) * below, col, 0.16)
    for lag, amp, a in ((30.0, 6.0, 0.30), (62.0, 9.0, 0.14)):
        echo_y = line_y + lag + amp * np.sin(k * x - 2 * np.pi * phase - 0.9 * lag / 30.0)
        cv.add(cov(np.abs(y - echo_y) - 1.0) * smooth(h, 60, y), col, a)

    # The hem itself.
    m = cov(np.abs(y - line_y) - 1.5)
    cv.glow(m, col, 8, 0.95)
    cv.over(m, col * 0.35 + 0.65, 0.95)

    # Beads on the crests. A crest sits where sin(k x - 2 pi phase) peaks, so they slide one
    # wavelength to the right per LFO cycle.
    for j in range(-1, 3):
        bx = WAVE_PX * (phase + j) + WAVE_PX * 0.25
        if not -14.0 < bx < w + 14.0:
            continue
        by = float(hem_y(np.float32(bx), phase))
        bead = cov(np.hypot(x - bx, y - by) - 3.6)
        cv.glow(bead, art.key, 6, 1.3)
        cv.over(bead, WHITE, 0.95)
    return cv


MODE_NAMES = ("CHORUS", "ENSEMBLE", "DIMENSION")


def mode_shapes(i, u):
    """What each mode does to a voice over two LFO cycles: (curve in -1..1, colour position)."""
    if i == 0:                                        # Chorus: sines, phases spread
        return [(np.sin(2 * np.pi * (2 * u + p)), t) for t, p in ((0.0, 0.0), (0.5, 1 / 3), (1.0, 2 / 3))]
    if i == 1:                                        # Ensemble: slow sine plus the shimmer
        return [(0.8 * np.sin(2 * np.pi * (2 * u + p)) + 0.2 * np.sin(2 * np.pi * (14.6 * u + p)), t)
                for t, p in ((0.0, 0.0), (1.0, 0.5))]
    trg = 4 * np.abs(((2 * u) % 1.0) - 0.5) - 1       # Dimension: an antiphase triangle pair
    return [(trg, 0.0), (-trg, 1.0)]


def mode_frame(art, i):
    w, h = MODE
    cv = Canvas(w, h)
    x, y = cv.grid()
    u = np.linspace(0.0, 1.0, 220)
    x0, x1, mid, amp = 8.0, w - 112.0, h / 2, 19.0
    cv.over(cov(np.abs(y - mid) - 0.4) * (x > x0) * (x < x1), WHITE, 0.10)
    for curve, tint in mode_shapes(i, u):
        col = art.ramp(np.float32(0.12 + 0.76 * tint))
        pts = list(zip(x0 + u * (x1 - x0), mid - amp * np.asarray(curve, np.float32)))
        line = cov(sd_polyline(x, y, pts, 1.0))
        cv.glow(line, col, 3, 0.55)
        cv.over(line, col * 0.45 + 0.55, 0.95)
    art.text(cv, MODE_NAMES[i], "michroma", 8, w - 6, mid + 4, rgb(VALUE), 0.85, tracking=1.6, anchor="rs")
    return cv


def mode_curve(which, u):
    """CURVES["vm"]: the Mode radio shows one voice's movement over a cycle and a half."""
    i = MODE_NAMES.index(which.upper())
    curve = mode_shapes(i, 0.75 * u)[0][0]
    return 0.5 + 0.5 * np.asarray(curve, np.float32)


def character_curve(which, u):
    """CURVES["vc"]: a sine through each Character, for the radio buttons. Warm flattens it,
    BBD flattens it harder and lands it late and a little smaller: the bucket brigade's loss."""
    if which == "Clean":
        s = np.sin(2 * np.pi * u)
    elif which == "Warm":
        s = np.tanh(2.2 * np.sin(2 * np.pi * u)) / np.tanh(2.2)
    else:
        s = 0.88 * np.tanh(2.8 * np.sin(2 * np.pi * (u - 0.06))) / np.tanh(2.8)
    return 0.5 + 0.5 * s


def scene(art, panel):
    px, py, pw, ph = panel
    hero = (px + 30, py + 128, *HERO)
    hem = (hero[0], hero[1] + HEM_TOP, *HEM)
    mode = (px + 30, py + 476, *MODE)
    level = (px + pw - 30 - LEVEL[0], py + 476, *LEVEL)
    viz = (
        Viz("veil_voices.png", "Voices", len(COUNTS), hero, lambda k: veil_frame(art, k)),
        # k / PHASE_FRAMES, not k / (frames - 1): the phase is a cycle, so the last frame must
        # be one step before the first, not a copy of it.
        Viz("veil_hem.png", "Viz Phase", PHASE_FRAMES, hem, lambda k: hem_frame(art, k / PHASE_FRAMES)),
        Viz("veil_mode.png", "Mode", 3, mode, lambda k: mode_frame(art, k)),
        Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31, *LEVEL)),
    )

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, hero, r=18, pad=10)
        art.caption(cv, "THREADS", hero[0], hero[1] - 20)
        art.caption(cv, "MOTION", mode[0], mode[1] - 14)
        art.well(cv, mode, r=12, pad=6)
        art.caption(cv, "WET", level[0], level[1] - 14)
        art.pill(cv, level)
        art.spec_line(cv, px + 30, py + ph - 30)

    return Scene(viz, deco, (hero[0] + HERO[0] / 2, hero[1] + HERO[1] * 0.6))


peacock_art.SCENES["veil"] = scene
peacock_art.CURVES["vm"] = mode_curve
peacock_art.CURVES["vc"] = character_curve
peacock_art.PREVIEW_VIZ["Viz Phase"] = 0.3
peacock_art.PREVIEW_VIZ["Viz Level"] = 0.62
