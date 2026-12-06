"""Helix's visualisation panel: a double helix turning on its axis, and under it the loop's
comb peaks marching along the frequency ruler.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

One film strip carries the whole hero rectangle:

  helix_coil.png   bound to Viz Phase   the coil, its rungs, the beads at the crossings and the
                   comb below them, all of which travel one step per turn of the spiral

It is one image rather than two stacked ones because an Image can follow one parameter each and
both halves follow the same one, and because 24 frames of 640 x 216 is 13 MiB of the plugin's
40 MiB: a second animated strip would not fit beside the knob film strips.

Why these two pictures. The coil is the shifter: Viz Phase advances once per sweep, so the
strands travel along the axis and never arrive, which is what a single-sideband shifter in a
feedback loop sounds like. The comb is what the loop does to the spectrum: its peaks sit one
loop delay apart and slide by one whole spacing every 1 / Shift seconds, in the direction of
the shift. The plugin drives Viz Phase backwards when Direction is Down, so both pictures
reverse without the skin being told which way the sweep goes.
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import CAPTION, Scene, Viz
from peacock_raster import WHITE, Canvas, cov, ramp, rgb, sd_capsule, sd_polyline, smooth

HERO = (640, 216)             # the coil and the comb
PHASE_FRAMES = 24
LEVEL = (300, 24)

W, H = HERO
MARGIN = 26.0                 # where the axis starts and ends
MID = 84.0                    # the coil's axis
AMP = 56.0                    # how far the strands swing off it
TURN_PX = 212.0               # axis length of one turn, so three turns cross the hero
K = 2 * np.pi / TURN_PX
RUNG_PX = 24.0                # spacing of the rungs along the axis

COMB_TOP, COMB_BASE = 152.0, 206.0
COMB_PX = 46.0                # spacing of the comb peaks: one loop delay apart
GAP = rgb("ff060b18")         # the gap carved round the near strand at a crossing


def strand(phase, sign, x0, x1, n=64):
    """A piece of one strand between x0 and x1, as (points, mean depth). Depth is +1 at the
    front of the coil and -1 at the back; the strands are half a turn apart, so one is in front
    wherever the other is behind. y = MID - sign * AMP * sin(theta) puts them on opposite sides
    of the axis."""
    xs = np.linspace(x0, x1, n)
    theta = K * xs - 2 * np.pi * phase
    ys = MID - sign * AMP * np.sin(theta)
    return list(zip(xs, ys)), float(np.mean(sign * np.cos(theta)))


def zones(phase):
    """The hero split at the crossings, where the strands swap places. cos(theta) changes sign
    at theta = pi/2 + m pi, so inside one zone the same strand is in front throughout and the
    two can simply be drawn back first, which is what makes the coil read as solid."""
    edges = []
    m = -2
    while True:
        xe = (np.pi / 2 + m * np.pi + 2 * np.pi * phase) / K
        m += 1
        if xe > W + TURN_PX:
            break
        edges.append(xe)
    lo, hi = MARGIN - 4.0, W - MARGIN + 4.0
    cuts = [lo] + [e for e in edges if lo < e < hi] + [hi]
    # One pixel of overlap at each joint, so no seam shows where two pieces meet.
    return [(a - 1.0, b + 1.0) for a, b in zip(cuts, cuts[1:])]


def comb_peaks(phase):
    """Where the loop's comb peaks are, in x. They sit COMB_PX apart and slide one whole
    spacing per turn of the spiral, which is what makes the sweep endless: the pattern after a
    full turn is the pattern it started from, one peak over."""
    first = MARGIN + COMB_PX * (phase % 1.0)
    return np.arange(first, W - MARGIN + COMB_PX, COMB_PX)


def coil_frame(art, phase):
    cv = Canvas(W, H)
    x, y = cv.grid()
    hue = art.ramp(np.clip((x - MARGIN) / (W - 2 * MARGIN), 0, 1))

    # The axis the coil turns on, and the haze the strands leave around it.
    axis = cov(sd_capsule(x, y, MARGIN, MID, W - MARGIN, MID, 0.5))
    cv.over(axis, WHITE, 0.10)
    cv.add(np.exp(-((y - MID) / (AMP * 0.92)) ** 2) * smooth(MARGIN - 20, MARGIN + 24, x)
           * smooth(W - MARGIN + 20, W - MARGIN - 24, x), hue, 0.055)

    # The coil fades into the dark at both ends rather than stopping at a cut edge: it carries
    # on past the window, which is the whole idea of the effect.
    fade = smooth(MARGIN - 2, MARGIN + 34, x) * smooth(W - MARGIN + 2, W - MARGIN - 34, x)

    # The rungs, drawn before the strands so the strands sit on top of them. A rung spans the
    # coil at a fixed point on the axis, so it is longest when the strands are furthest apart
    # and vanishes to nothing as they cross.
    for xr in np.arange(MARGIN + 10, W - MARGIN, RUNG_PX):
        theta = K * xr - 2 * np.pi * phase
        half = AMP * float(np.sin(theta))
        if abs(half) < 3.0:
            continue
        rung = cov(sd_capsule(x, y, xr, MID - half, xr, MID + half, 0.8))
        cv.over(rung * fade, art.ramp(np.float32(np.clip((xr - MARGIN) / (W - 2 * MARGIN), 0, 1))),
                0.10 + 0.26 * abs(half) / AMP)

    # The two strands, one zone at a time, back one first. Each is a ribbon whose width and
    # brightness follow its depth, and the front one is opaque, so it hides the back one where
    # they cross: that occlusion is what turns two sine waves into a coil.
    # Width and brightness follow the depth at each pixel, not an average over the piece: the
    # depth is continuous, so a per-piece figure would step at every zone edge and leave a
    # visible nub at the top of each arc.
    turn = K * x - 2 * np.pi * phase
    for x0, x1 in zones(phase):
        pieces = [(strand(phase, sign, x0, x1), sign) for sign in (1.0, -1.0)]
        ordered = sorted(pieces, key=lambda p: p[0][1])
        for front, ((pts, mean_depth), sign) in enumerate(ordered):
            depth = sign * np.cos(turn)
            near = (depth + 1.0) * 0.5
            # A gentle taper only. The occlusion at the crossings is what says which strand is
            # in front; if the width says it too the far strand thins away to a scratch.
            radius = 2.7 + 0.85 * depth
            d = sd_polyline(x, y, pts, 0.0)
            if front:
                # Carve a dark gap around the near strand before drawing it, so the far one is
                # seen to pass behind rather than to meet it. Without this the crossings are
                # ambiguous and the coil flattens into two sine waves.
                #
                # Only at the crossings, which is where sin(turn) is zero and the strands are
                # close enough to touch. Carried along the whole arc it would instead bite into
                # the neighbouring piece of its own strand where the two pieces overlap, and
                # leave a notch at the top of every arc.
                at_cross = np.exp(-(np.sin(turn) / 0.5) ** 2)
                cv.over(cov(d - (radius + 2.4)) * fade * at_cross, GAP, 0.80)
            line = cov(d - radius) * fade
            cv.glow(line, hue, 7, 0.40 + 0.30 * near)
            cv.over(line, hue * 0.5 + 0.46, 0.82 + 0.18 * near)
            cv.over(cov(d - radius * 0.34) * fade, WHITE, 0.34 + 0.34 * near)

    # The comb the feedback loop makes of the spectrum, on its own ruler. Peaks slide; the
    # ruler does not.
    base = cov(sd_capsule(x, y, MARGIN, COMB_BASE, W - MARGIN, COMB_BASE, 0.6))
    cv.over(base, WHITE, 0.16)
    for xp in comb_peaks(phase):
        if xp > W - MARGIN:
            continue
        u = float(np.clip((xp - MARGIN) / (W - 2 * MARGIN), 0, 1))
        # Taller in the middle of the band and shorter at the edges, so the comb reads as a
        # spectrum with a shape rather than a row of identical sticks.
        top = COMB_BASE - (COMB_BASE - COMB_TOP) * (0.45 + 0.55 * float(np.sin(np.pi * u)) ** 0.7)
        col = art.ramp(np.float32(u))
        peak = cov(sd_capsule(x, y, xp, top, xp, COMB_BASE, 1.4))
        cv.glow(peak, col, 5, 0.6)
        cv.over(peak, col * 0.5 + 0.5, 0.9)
        cap = cov(np.hypot(x - xp, y - top) - 2.2)
        cv.glow(cap, col, 5, 0.9)
        cv.over(cap, WHITE, 0.75)
    return cv


def direction_curve(which, u):
    """CURVES["dir"]: the barber pole as a glyph. A ramp that climbs and wraps round, so the
    button says "rises for ever" rather than "rises"; Down is the same ramp falling."""
    saw = (2.0 * u) % 1.0
    return 0.12 + 0.76 * (saw if which == "Up" else 1.0 - saw)


def scene(art, panel):
    px, py, pw, ph = panel
    # Centred, and the level centred under the hero: the panel is wider on the page that has
    # only one column of controls, and anything pinned to its edges drifts apart there.
    hero = (px + (pw - W) // 2, py + 150, *HERO)
    level = (px + (pw - LEVEL[0]) // 2, hero[1] + H + 60, *LEVEL)
    viz = (
        # k / PHASE_FRAMES, not k / (frames - 1): the phase is a cycle, so the last frame must
        # be one step before the first, not a copy of it.
        Viz("helix_coil.png", "Viz Phase", PHASE_FRAMES, hero,
            lambda k: coil_frame(art, k / PHASE_FRAMES)),
        Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31, *LEVEL)),
    )

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, hero, r=18, pad=10)
        art.caption(cv, "SPIRAL", hero[0], hero[1] - 20)
        art.caption(cv, "WET", level[0], level[1] - 14)
        art.pill(cv, level)
        # The comb's ruler, named where it sits. The ticks themselves travel, so they belong to
        # the film strip; the labels do not move, so they belong here and cost no memory.
        art.text(cv, "FREQUENCY", "grotesk:Medium", 10, hero[0] + 14, hero[1] + COMB_BASE + 22,
                 rgb(CAPTION), 0.75, tracking=4)
        art.text(cv, "ONE LOOP DELAY APART", "grotesk:Medium", 10,
                 hero[0] + HERO[0] - 14, hero[1] + COMB_BASE + 22, rgb(CAPTION), 0.6,
                 tracking=4, anchor="rs")
        art.spec_line(cv, px + 30, py + ph - 30)

    return Scene(viz, deco, (hero[0] + W / 2, hero[1] + MID))


peacock_art.SCENES["helix"] = scene
peacock_art.CURVES["dir"] = direction_curve
peacock_art.PREVIEW_VIZ["Viz Phase"] = 0.28
peacock_art.PREVIEW_VIZ["Viz Level"] = 0.66
