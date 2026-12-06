"""Moire's visualisation panel: the thing the plugin is named after, drawn.

Two rulings of fine lines lie over each other. One is fixed, the other's pitch is set by the
sweep, and where their lines drift in and out of step the broad bands of a moire appear. That is
not a metaphor for what Moire does, it is the same arithmetic: a phaser's notches are a comb in
frequency, the engine runs several of them at pitches the sweep pulls apart, and what you hear is
where those combs agree and disagree. The picture beats for the same reason the sound does.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

Six film strips, because an Image follows one parameter each:

  moire_grid_l.png   bound to Viz Sweep L   the left half of the field. The swept ruling's pitch
                                            comes from the sweep on a log ruler, 20 Hz at one
                                            end and 20 kHz at the other; at the middle of its
                                            travel the two rulings match and the whole half is
                                            one broad band, and either side of that the fringes
                                            close up and slide
  moire_grid_r.png   bound to Viz Sweep R   the right half, the same, so Stereo reads as the two
                                            halves beating out of step with each other
  moire_follow.png   bound to Viz Env       the follower, as a line of light running under the
                                            field
  moire_fringe.png   bound to Viz Fringe    how much feedback is in the loop, up the left edge:
                                            the fringes it draws get sharper as it rises, which
                                            is what feedback does to the notches
  moire_level.png    bound to Viz Level     what is leaving, up the right edge
  moire_wheel.png    bound to Viz LFO       the LFO's phase as a disc of spokes turning over a
                                            fixed disc of spokes -- a moire again, and the
                                            barber pole the Barber mode climbs

Why these pictures. Everything in the panel is one ruling against another, because every mode of
the plugin is: the phaser's notch pairs against each other, the flanger's comb against the dry,
the tape's moving head against its fixed one, and the barber's three voices against the one
ramp they share. The field is the sound, the two edges are how hard it is being driven and how
loud it comes out, and the wheel is what is moving it.

Memory: each half of the field is 16 frames of 288 x 196 (3.6 MiB), the follower 20 of 576 x 24
(1.1 MiB), the two edge gauges 16 of 16 x 196 (0.2 MiB each), the wheel 32 of 112 x 112
(1.5 MiB): 10.2 MiB of the skin's 40.
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import CAPTION, Scene, Viz
from peacock_raster import WHITE, Canvas, cov, polar, rgb, smooth

FIELD = (576, 196)            # the interference field, both halves
HALF = FIELD[0] // 2          # one half, one sweep
FIELD_FRAMES = 16
FOLLOW = (576, 24)
FOLLOW_FRAMES = 20
GAUGE = (16, 196)             # the two edges
GAUGE_FRAMES = 16
WHEEL = 112
WHEEL_FRAMES = 32
SLOT = (262, 141)             # the lone Mix slot (peacock_art's COL_W x SLOT_H)

W, H = FIELD
REF_PITCH = 10.0              # the even ruling, in pixels between lines
CHIRP = 0.19                  # how hard the other one stretches: CHIRP * HALF / REF_PITCH
                              # fringes between the sweep and the far edge, so about six
LINE = 1.15                   # half-width of a drawn line
DARK = rgb("ff0d1206")        # the field behind the rulings

# The ruler the sweep arrives on: viz units are log2(Hz) over 20 Hz..20 kHz (Moire.cpp, vizHz).
VIZ_LO, VIZ_SPAN = 4.321928, 9.965784


def hz_u(hz):
    """Where a frequency sits on the sweep's 0..1 ruler."""
    return (np.log2(hz) - VIZ_LO) / VIZ_SPAN


def ruling(xx, pitch, phase=0.0, width=LINE):
    """Coverage of a ruling of lines `pitch` apart, `phase` cycles along."""
    t = xx / pitch - phase
    return cov((np.abs((t % 1.0) - 0.5) - 0.5) * -pitch - width)


def field_frame(art, u, side):
    """One half of the field with the sweep at viz unit u. side 0 is the left, 1 the right.

    One ruling is even, at REF_PITCH. The other's pitch stretches as it crosses the field, and
    the place where the stretch brings it into step with the even one is the sweep: there the
    two agree, the beat has nowhere to go and the half is one broad band of light, and away from
    it on either side the fringes close up. So the bright band sits at the frequency the engine
    is sweeping, on the log ruler the deco marks, and the fringes either side of it are the rest
    of the band being pulled through.

    Written as phases rather than pitches: the stretched ruling's phase is x / p + the beat's,
    and the beat's is a quadratic with its flat point at the sweep. Its slope is the difference
    between the two rulings' local pitch, which is zero exactly where they match.
    """
    cv = Canvas(HALF, H)
    x, y = cv.grid()
    gx = x + side * HALF                                   # x across the whole field
    hue = art.ramp(np.clip(gx / W, 0, 1))
    cv.over(np.ones_like(x), DARK, 1.0)

    xs = u * HALF                                          # where the two rulings meet
    # A touch of tilt, so the bands lean across the field like a sheet held up to the light
    # rather than a test pattern; the two rulings lean opposite ways, which is what tips the
    # fringes over.
    tilt0 = 0.030 * (y - H / 2)
    tilt1 = -0.030 * (y - H / 2)
    beat = CHIRP * (x + tilt1 - xs) ** 2 / (HALF * REF_PITCH)        # cycles of fringe

    a = ruling(x + tilt0, REF_PITCH)
    b = ruling(x + tilt1, REF_PITCH, -beat)
    band = (0.5 + 0.5 * np.cos(2.0 * np.pi * beat)) ** 1.6
    # Fringes close together wash out, and that is why a moire shows you where two rulings
    # agree rather than a field of even stripes: only the broad band at the match carries any
    # contrast. The weight is the fringe's own width -- how slowly the beat turns, here.
    slope = 2.0 * CHIRP * np.abs(x + tilt1 - xs) / (HALF * REF_PITCH)       # cycles per pixel
    clarity = 1.0 / (1.0 + (45.0 * slope) ** 2)

    # The rulings, the even one dimmer, so it reads as the one being swept across.
    cv.over(a, hue * 0.30 + 0.22, 0.24 + 0.22 * band * clarity)
    cv.over(b, hue * 0.70 + 0.20, 0.30 + 0.44 * band * clarity)
    # Where they agree, light: a glow under the band and the crossings picked out white.
    cv.glow(band * clarity * (a + b), hue, 9, 0.42)
    cv.add(a * b, WHITE, 0.16 + 0.58 * band * clarity)
    # The dark between the bands, which is what makes them bands.
    cv.over((1.0 - band) * clarity, DARK, 0.55)
    # A short fade at the top and bottom edges so the field sits in its well.
    cv.over(smooth(22.0, 0.0, np.minimum(y, H - y)), DARK, 0.75)
    return cv


def follow_frame(art, s):
    """The follower, as a line of light that runs along under the field and brightens with it."""
    w, h = FOLLOW
    cv = Canvas(w, h)
    x, y = cv.grid()
    mid = h / 2
    reach = 4.0 + s * (w - 8.0)
    hue = art.ramp(np.clip(x / w, 0, 1))
    lit = smooth(reach + 1.5, reach - 1.5, x) * cov(np.abs(y - mid) - 3.0)
    cv.glow(lit, hue, 5, 0.55 * smooth(0.0, 0.08, s))
    cv.over(lit, hue * 0.7 + 0.2, 0.9)
    # The fringes it has passed, fading out behind the head of it.
    fr = ruling(x, 12.0) * cov(np.abs(y - mid) - 6.0) * smooth(reach + 1.0, reach - 14.0, x)
    cv.over(fr, hue * 0.5 + 0.3, 0.30)
    cv.over(cov(np.abs(x - reach) - 1.0) * cov(np.abs(y - mid) - 6.0) * smooth(0.0, 0.05, s),
            WHITE, 0.8)
    return cv


def gauge_frame(art, t, sharpen):
    """One edge gauge, filling from the bottom to t.

    `sharpen` draws the fringes it is made of harder as the value rises, which is what the one
    on the left is reading: feedback narrows the notches. The one on the right is a plain level.
    """
    w, h = GAUGE
    cv = Canvas(w, h)
    x, y = cv.grid()
    top = h - 4.0 - t * (h - 8.0)
    hue = art.ramp(np.clip(1.0 - y / h, 0, 1))
    inside = cov(np.abs(x - w / 2) - (w / 2 - 4)) * smooth(top - 1.0, top + 1.0, y) * (y < h - 3)
    cv.over(inside, hue * 0.35 + 0.12, 0.55)
    # The gauge is a stack of fringes, not a solid bar.
    width = (0.5 + 0.9 * t) if sharpen else 1.1
    fr = inside * cov((np.abs((y / 5.0 % 1.0) - 0.5) - 0.5) * -5.0 - width)
    cv.glow(fr, hue, 3, 0.35 + 0.35 * t)
    cv.over(fr, hue * 0.75 + 0.2, 0.9)
    cv.over(cov(np.abs(y - top) - 0.9) * cov(np.abs(x - w / 2) - (w / 2 - 4)) * smooth(0.0, 0.04, t),
            WHITE, 0.75)
    return cv


def wheel_frame(art, p):
    """The LFO's phase as one disc of spokes turned against another.

    Two radial rulings of slightly different counts make a moire that rotates as the phase runs,
    and a rotating moire is a barber pole: the fringes climb for ever without the spokes going
    anywhere, which is what the Barber mode does to the notches.
    """
    S = WHEEL
    cv = Canvas(S, S)
    x, y = cv.grid()
    nx, ny = x - S / 2, y - S / 2
    r = np.hypot(nx, ny)
    R = 0.42 * S
    disc = cov(r - R)
    a = np.arctan2(ny, nx) / (2.0 * np.pi)                  # turns

    hue = art.ramp(np.clip(0.15 + 0.7 * r / R, 0, 1))
    cv.over(disc, DARK, 0.92)
    # 19 spokes against 21: the beat goes round once per cycle of the phase.
    s0 = cov((np.abs(((a * 19.0) % 1.0) - 0.5) - 0.5) * -1.0 / 19.0 * 2.0 * np.pi * np.maximum(r, 1.0) - 0.8)
    s1 = cov((np.abs(((a * 21.0 - p) % 1.0) - 0.5) - 0.5) * -1.0 / 21.0 * 2.0 * np.pi * np.maximum(r, 1.0) - 0.8)
    beat = 0.5 + 0.5 * np.cos(2.0 * np.pi * (2.0 * a - p))
    cv.over(s0 * disc, hue * 0.35 + 0.22, 0.45)
    cv.over(s1 * disc, hue * 0.7 + 0.2, 0.55)
    cv.glow(beat ** 2.5 * (s0 + s1) * disc, hue, 6, 0.30)
    cv.add(s0 * s1 * disc, WHITE, 0.45)
    # The hub and the rim, so it reads as a wheel.
    cv.over(cov(r - 0.12 * S), DARK, 0.95)
    cv.over(cov(np.abs(r - 0.12 * S) - 0.7), hue * 0.6 + 0.3, 0.5)
    cv.over(cov(np.abs(r - R) - 0.7), WHITE, 0.18)
    # One mark on the rim at the phase, so a glance says where in the cycle it is.
    mx, my = polar(R - 3.0, 2.0 * np.pi * p)
    cv.over(cov(np.hypot(nx - mx, ny - my) - 2.0), WHITE, 0.75)
    return cv


def mode_curve(which, u):
    """CURVES["mo"]: the Mode radio, each drawn as what it does to a spectrum.

    Phaser is a handful of notches at the ratios an allpass chain puts them; Flanger the even
    comb of a delay; Tape the same comb falling away to nothing at the left, because the two
    heads cancel where they meet and there is no sound at zero offset; Barber a comb whose
    notches spread as they climb, the pattern that never comes back.
    """
    u = np.asarray(u, np.float32)
    if which == "Phaser":
        notch = sum(np.exp(-((u - c) / 0.04) ** 2) for c in (0.16, 0.38, 0.62, 0.86))
        return 0.12 + 0.72 * (1.0 - 0.88 * np.clip(notch, 0, 1))
    if which == "Flanger":
        return 0.12 + 0.72 * (0.12 + 0.88 * (0.5 - 0.5 * np.cos(2.0 * np.pi * 8.0 * u)))
    if which == "Tape":
        comb = 0.5 - 0.5 * np.cos(2.0 * np.pi * 8.0 * u)
        return 0.12 + 0.72 * (0.12 + 0.88 * comb) * smooth(0.02, 0.5, u)
    comb = 0.5 - 0.5 * np.cos(2.0 * np.pi * 6.5 * u ** 1.75)
    return 0.12 + 0.72 * (0.12 + 0.88 * comb)


def scene(art, panel):
    px, py, pw, ph = panel
    field = (px + (pw - W) // 2, py + 132, *FIELD)
    grid_l = (field[0], field[1], HALF, H)
    grid_r = (field[0] + HALF, field[1], HALF, H)
    follow = (field[0], field[1] + H + 46, *FOLLOW)
    fringe = (field[0] - GAUGE[0] - 12, field[1], *GAUGE)
    level = (field[0] + W + 12, field[1], *GAUGE)
    lone = (px + 22, py + ph - 22 - SLOT[1])
    right = lone[0] + SLOT[0]
    # Centred beside the slot and a little above its middle, so the lens's caption under it
    # stays inside the panel.
    wheel = (right + (px + pw - right - WHEEL) // 2, lone[1] + (SLOT[1] - WHEEL) // 2 - 8,
             WHEEL, WHEEL)
    viz = (
        Viz("moire_grid_l.png", "Viz Sweep L", FIELD_FRAMES, grid_l,
            lambda k: field_frame(art, k / (FIELD_FRAMES - 1), 0)),
        Viz("moire_grid_r.png", "Viz Sweep R", FIELD_FRAMES, grid_r,
            lambda k: field_frame(art, k / (FIELD_FRAMES - 1), 1)),
        Viz("moire_follow.png", "Viz Env", FOLLOW_FRAMES, follow,
            lambda k: follow_frame(art, k / (FOLLOW_FRAMES - 1))),
        Viz("moire_fringe.png", "Viz Fringe", GAUGE_FRAMES, fringe,
            lambda k: gauge_frame(art, k / (GAUGE_FRAMES - 1), True)),
        Viz("moire_level.png", "Viz Level", GAUGE_FRAMES, level,
            lambda k: gauge_frame(art, k / (GAUGE_FRAMES - 1), False)),
        # k / WHEEL_FRAMES: the phase is a cycle, so the last frame is one step before the first.
        Viz("moire_wheel.png", "Viz LFO", WHEEL_FRAMES, wheel,
            lambda k: wheel_frame(art, k / WHEEL_FRAMES)),
    )

    def deco(cv):
        art.brand(cv, panel)
        x, y = cv.grid()
        fx, fy = field[0], field[1]
        art.well(cv, field, r=18, pad=10)
        art.caption(cv, "MOIRE", fx, fy - 20)
        art.text(cv, "THE SWEEP AS THE BEAT BETWEEN TWO GRIDS", "grotesk:Medium", 10,
                 fx + W - 4, fy - 20, rgb(CAPTION), 0.6, tracking=4, anchor="rs")
        inside = (x >= fx) & (x < fx + W) & (y >= fy) & (y < fy + H)

        # The ruler the sweep arrives on, as faint dashes down the field, named at the foot.
        # The ruler the band stands on, once per half, marked under the field where it can be
        # read and dashed faintly across it where the band meets it.
        for side in (0, 1):
            for hz, label in ((100, "100"), (1000, "1K"), (10000, "10K")):
                lx = fx + (side + float(hz_u(hz))) * HALF
                dash = cov(np.abs(x - lx) - 0.5) * (((y - fy) % 10.0) < 5.0) * inside
                cv.over(dash, WHITE, 0.08)
                art.text(cv, label, "grotesk:Medium", 9, lx, fy + H + 14, rgb(CAPTION), 0.5,
                         tracking=1, anchor="ms")
        cv.over(cov(np.abs(x - (fx + HALF)) - 0.5) * inside, WHITE, 0.16)
        art.text(cv, "L", "michroma", 11, fx + 10, fy + H + 14, rgb(CAPTION), 0.75)
        art.text(cv, "R", "michroma", 11, fx + HALF + 10, fy + H + 14, rgb(CAPTION), 0.75)

        art.pill(cv, fringe)
        art.pill(cv, level)
        art.text(cv, "FRINGE", "grotesk:Medium", 9, fringe[0] + GAUGE[0] / 2, fy - 8,
                 rgb(CAPTION), 0.6, tracking=1, anchor="ms")
        art.text(cv, "OUT", "grotesk:Medium", 9, level[0] + GAUGE[0] / 2, fy - 8,
                 rgb(CAPTION), 0.6, tracking=1, anchor="ms")

        art.caption(cv, "FOLLOW", follow[0], follow[1] - 14)
        art.text(cv, "THE PLAYING, MOVING THE SWEEP", "grotesk:Medium", 10, follow[0] + W - 4,
                 follow[1] - 14, rgb(CAPTION), 0.6, tracking=4, anchor="rs")
        art.pill(cv, follow)
        art.spec_line(cv, field[0], follow[1] + FOLLOW[1] + 30)
        art.lens_well(cv, wheel, "LFO", rings=(0.5,))

    return Scene(viz, deco, (field[0] + W / 2, field[1] + H * 0.5), lone=lone)


peacock_art.SCENES["moire"] = scene
peacock_art.CURVES["mo"] = mode_curve
peacock_art.PREVIEW_VIZ.update({"Viz Sweep L": 0.43, "Viz Sweep R": 0.58, "Viz Env": 0.55,
                                "Viz Fringe": 0.4, "Viz Level": 0.72, "Viz LFO": 0.28})
