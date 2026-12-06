"""Flare's visualisation panel: a star whose corona takes the shape and colour of the circuit,
and a white-hot plasma at its heart that swells as the circuit is driven harder.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

Two film strips share the hero rectangle, because an Image can follow one parameter each:

  flare_corona.png   bound to Circuit    the corona, one frame per circuit, in its colour:
                                         Tube a soft amber bloom, Fuzz broken spikes (its gate
                                         cuts them), Fold a rosette of folded loops, Rectify
                                         gold petals at twice the count (the octave), Shred a
                                         corona of square cells, Slew a ring of slanted teeth
  flare_plasma.png   bound to Viz Heat   the core: an ember at rest, a white-hot disk that grows,
                                         throws coronal loops and spicules as the circuit works
                                         harder. Drawn in warm white, so the corona's colour
                                         shows round it and through its loops.

Under the hero: the input and output levels (Viz In, Viz Out) side by side, and the Motion
bar (Viz Motion), a bead that swings either side of the centre as the LFO and the envelope
move the circuit.
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import CAPTION, Scene, Viz
from peacock_raster import WHITE, Canvas, cov, rgb, sd_capsule, sd_polyline, smooth

HERO = (560, 250)             # the corona
PLASMA = (300, 250)           # the core, centred in the hero
HEAT_FRAMES = 24
LEVEL = (260, 22)
MOTION = (300, 22)
MOTION_FRAMES = 32
SLOT = (262, 141)             # the lone Mix slot (peacock_art's COL_W x SLOT_H)

W, H = HERO
CX, CY = W / 2.0, H / 2.0
R0 = 44.0                     # the core's rim at full heat; the corona starts here
CIRCUITS = ("Tube", "Fuzz", "Fold", "Rectify", "Shred", "Slew")
COLOURS = {"Tube": "ffffa23d", "Fuzz": "ffff3d3d", "Fold": "ffff3dc8",
           "Rectify": "ffffc23d", "Shred": "ff9a5aff", "Slew": "ffff6a8a"}
HOT = np.array([1.0, 0.95, 0.86], np.float32)      # the plasma's white
EMBER = np.array([1.0, 0.62, 0.34], np.float32)    # its glow


def polar(cv, cx, cy):
    x, y = cv.grid()
    return x, y, np.hypot(x - cx, y - cy), np.arctan2(y - cy, x - cx)


def curve_dist(r, th, rfun, dr):
    """Distance from each pixel to the closed curve r = rfun(theta), measured along the radius
    and corrected by the curve's slope (dr = d rfun / d theta), so steep teeth keep their width."""
    rc = rfun(th)
    return np.abs(r - rc) / np.sqrt(1.0 + (dr(th) / np.maximum(rc, 1.0)) ** 2)


def base_halo(cv, r, col, a=0.38, reach=46.0):
    """The circuit's light round the core, common to every corona."""
    cv.add(np.exp(-np.maximum(r - R0 * 0.7, 0.0) / reach) * smooth(R0 * 0.35, R0 * 0.9, r), col, a)


# ---------------------------------------------------------------- the coronas, one per circuit

def corona_tube(cv, x, y, r, th, col):
    """A soft bloom with ripples: the supply sagging and recovering."""
    base_halo(cv, r, col, 0.55, 40.0)
    swell = 1.0 + 0.12 * np.sin(9 * th + 0.6) + 0.07 * np.sin(4 * th - 1.1)
    cv.add(np.exp(-np.maximum(r - R0, 0.0) / (30.0 * swell)) * smooth(R0 - 6, R0 + 4, r), col, 0.35)
    for k, (dr, a) in enumerate(((16.0, 0.34), (32.0, 0.22), (50.0, 0.13), (70.0, 0.07))):
        ring = cov(np.abs(r - (R0 + dr + 2.0 * np.sin(5 * th + k))) - 0.9)
        cv.glow(ring, col, 4, a)
        cv.over(ring, col * 0.6 + 0.4, a)


def corona_fuzz(cv, x, y, r, th, col):
    """Hard spikes that stop and start: transistors clipping, the gate cutting the decays."""
    base_halo(cv, r, col, 0.40, 30.0)
    rng = np.random.default_rng(23)
    n = 44
    for i in range(n):
        a = 2 * np.pi * (i + 0.35 * rng.uniform(-1, 1)) / n
        length = 22.0 + 48.0 * rng.uniform() ** 1.4
        c, s = np.cos(a), np.sin(a)
        r_at = R0 + 3.0
        while r_at < R0 + length:
            seg = min(5.0 + 12.0 * rng.uniform(), R0 + length - r_at)
            fade = 1.0 - (r_at - R0) / 90.0
            d = sd_capsule(x, y, CX + c * r_at, CY + s * r_at, CX + c * (r_at + seg), CY + s * (r_at + seg), 0.9)
            line = cov(d)
            cv.glow(line, col, 3, 0.55 * fade)
            cv.over(line, col * 0.55 + 0.45, 0.85 * fade)
            r_at += seg + 3.0 + 7.0 * rng.uniform()   # the gate's gap


def corona_fold(cv, x, y, r, th, col):
    """A rosette: the same loop folded back on itself, again and again."""
    base_halo(cv, r, col, 0.36, 36.0)
    for k, (rad, amp, lobes, ph, a) in enumerate(((R0 + 18, 9.0, 5, 0.0, 0.95), (R0 + 32, 12.0, 7, 0.7, 0.7),
                                                   (R0 + 46, 13.0, 9, 1.9, 0.48), (R0 + 60, 9.0, 11, 0.3, 0.3))):
        d = curve_dist(r, th, lambda t: rad + amp * np.sin(lobes * t + ph),
                       lambda t: amp * lobes * np.cos(lobes * t + ph))
        line = cov(d - 1.1)
        cv.glow(line, col, 5, 0.6 * a)
        cv.over(line, col * 0.55 + 0.45, a)


def corona_rectify(cv, x, y, r, th, col):
    """Petals at twice the count: the negative half folded up, the octave."""
    base_halo(cv, r, col, 0.40, 34.0)
    for lobes, reach, a in ((6, 66.0, 1.0), (12, 34.0, 0.55)):
        rf = lambda t, lobes=lobes, reach=reach: R0 + 4.0 + reach * np.abs(np.sin(lobes / 2 * t)) ** 1.6
        drf = lambda t, lobes=lobes, reach=reach: (reach * 1.6 * (lobes / 2) * np.abs(np.sin(lobes / 2 * t)) ** 0.6
                                                   * np.sign(np.sin(lobes / 2 * t)) * np.cos(lobes / 2 * t))
        inside = smooth(1.0, -1.0, r - rf(th)) * smooth(R0 - 2, R0 + 8, r)
        cv.add(inside * np.exp(-(r - R0) / 40.0), col, 0.30 * a)
        line = cov(curve_dist(r, th, rf, drf) - 1.0) * smooth(R0 - 2, R0 + 6, r)
        cv.glow(line, col, 4, 0.55 * a)
        cv.over(line, col * 0.5 + 0.5, 0.9 * a)


def corona_shred(cv, x, y, r, th, col):
    """A corona of square cells: the signal cut into steps that follow its own level."""
    base_halo(cv, r, col, 0.32, 28.0)
    cell = 9.0
    gx, gy = np.floor(x / cell), np.floor(y / cell)
    mx, my = (gx + 0.5) * cell, (gy + 0.5) * cell
    rc, tc = np.hypot(mx - CX, my - CY), np.arctan2(my - CY, mx - CX)
    bucket = np.floor((tc + np.pi) / (2 * np.pi) * 28.0)
    h = np.sin(bucket * 12.9898 + 4.1) * 43758.5453
    reach = 16.0 + 56.0 * (h - np.floor(h)) ** 1.3
    lit = (rc > R0 + 2) & (rc < R0 + reach)
    bright = np.clip(1.0 - (rc - R0) / (reach + 6.0), 0.0, 1.0) * lit
    inner = (np.abs(x - mx) < cell / 2 - 1.2) & (np.abs(y - my) < cell / 2 - 1.2)
    blocks = inner * bright
    cv.glow(blocks.astype(np.float32), col, 4, 0.5)
    cv.over(blocks.astype(np.float32), col * 0.6 + 0.4, 0.9)


def corona_slew(cv, x, y, r, th, col):
    """A ring of slanted teeth, slow up and fast down: an op-amp that cannot keep up."""
    base_halo(cv, r, col, 0.38, 34.0)

    def tooth(t, n):
        s = (n * t / (2 * np.pi)) % 1.0
        return np.where(s < 0.78, s / 0.78, (1.0 - s) / 0.22)

    def dtooth(t, n):
        s = (n * t / (2 * np.pi)) % 1.0
        return np.where(s < 0.78, 1 / 0.78, -1 / 0.22) * n / (2 * np.pi)

    for rad, amp, n, a in ((R0 + 14, 22.0, 10, 1.0), (R0 + 40, 16.0, 16, 0.55), (R0 + 60, 9.0, 22, 0.3)):
        d = curve_dist(r, th + 0.2, lambda t: rad + amp * tooth(t, n), lambda t: amp * dtooth(t, n))
        line = cov(d - 1.0)
        cv.glow(line, col, 4, 0.6 * a)
        cv.over(line, col * 0.55 + 0.45, a)


CORONAS = (corona_tube, corona_fuzz, corona_fold, corona_rectify, corona_shred, corona_slew)


def corona_frame(art, i):
    cv = Canvas(W, H)
    x, y, r, th = polar(cv, CX, CY)
    col = rgb(COLOURS[CIRCUITS[i]])
    CORONAS[i](cv, x, y, r, th, col)
    # The core's seat: darker inside the rim, so the plasma reads as light on top of it.
    cv.over(cov(r - (R0 - 2.0)), rgb("ff0a0710"), 0.55)
    cv.over(cov(np.abs(r - R0) - 0.8), col * 0.5 + 0.5, 0.35)
    return cv


# ---------------------------------------------------------------- the plasma

LOOPS = [(a, w, h) for a, w, h in zip(np.random.default_rng(5).uniform(0, 2 * np.pi, 14),
                                          np.random.default_rng(6).uniform(0.35, 0.85, 14),
                                          np.random.default_rng(7).uniform(0.45, 1.0, 14))]
SPICULES = [(a, h) for a, h in zip(np.random.default_rng(8).uniform(0, 2 * np.pi, 48),
                                   np.random.default_rng(9).uniform(0.2, 1.0, 48))]


def plasma_frame(art, heat):
    """The core at heat 0..1: an ember at rest, a white-hot disk that grows, loops and spicules
    that leave it as the circuit is driven harder. Every frame holds the previous one's loops,
    so the strip grows rather than jumps."""
    pw, ph = PLASMA
    cv = Canvas(pw, ph)
    cx, cy = pw / 2.0, CY
    x, y, r, th = polar(cv, cx, cy)
    h = float(heat)
    rc = 13.0 + (R0 - 13.0) * h ** 0.85

    # Loops first, behind the disk: arcs from the rim out and back, more and taller with heat.
    n = int(round(2 + 12 * h))
    for a, w, tall in LOOPS[:n]:
        t = np.linspace(0.0, 1.0, 40)
        ang = a - w / 2 + w * t
        rad = rc + (6.0 + 46.0 * h) * tall * np.sin(np.pi * t) ** 0.8
        pts = list(zip(cx + rad * np.cos(ang), cy + rad * np.sin(ang)))
        line = cov(sd_polyline(x, y, pts, 0.0) - (0.6 + 0.8 * h))
        cv.glow(line, EMBER, 5, 0.25 + 0.35 * h)
        cv.over(line, HOT, 0.35 + 0.45 * h)
    if h > 0.3:   # spicules: the surface boiling
        k = int(round(48 * (h - 0.3) / 0.7))
        for a, tall in SPICULES[:k]:
            r1 = rc + 3.0 + 22.0 * h * tall
            d = sd_capsule(x, y, cx + rc * np.cos(a), cy + rc * np.sin(a), cx + r1 * np.cos(a), cy + r1 * np.sin(a), 0.6)
            cv.over(cov(d), HOT, 0.35 + 0.4 * h)

    # The disk: limb darkened, white at the centre, its glow spreading with heat.
    disk = cov(r - rc)
    limb = np.clip(1.0 - (r / max(rc, 1.0)) ** 2, 0.0, 1.0)
    cv.glow(disk, EMBER, 8.0 + 16.0 * h, 0.45 + 0.55 * h)
    cv.over(disk, EMBER * (0.55 + 0.45 * limb[..., None]) + HOT * 0.0, 0.55 + 0.45 * h)
    cv.over(disk * limb, HOT, 0.25 + 0.75 * h)
    cv.add(disk * limb ** 2, WHITE, 0.15 + 0.6 * h)
    return cv


# ---------------------------------------------------------------- the motion bar

def motion_frame(art, t):
    """The Motion, bipolar: a bead left or right of the centre by how far the LFO and the
    envelope push the circuit, with a fill from the centre to it."""
    w, h = MOTION
    cv = Canvas(w, h)
    x, y = cv.grid()
    mid, pad = w / 2.0, 10.0
    yc = h / 2.0
    cv.over(cov(sd_capsule(x, y, pad, yc, w - pad, yc, 0.6)), WHITE, 0.12)
    cv.over(cov(sd_capsule(x, y, mid, yc - 6, mid, yc + 6, 0.6)), WHITE, 0.28)
    xb = pad + (w - 2 * pad) * float(t)
    if abs(xb - mid) > 1.0:
        fill = cov(sd_capsule(x, y, min(xb, mid), yc, max(xb, mid), yc, 2.6))
        col = art.ramp(np.clip(np.abs(x - mid) / (w / 2 - pad), 0, 1))
        cv.glow(fill, col, 4, 0.7)
        cv.over(fill, col * 0.7 + 0.3, 0.85)
    bead = cov(np.hypot(x - xb, y - yc) - 5.0)
    cv.glow(bead, art.key, 5, 0.9)
    cv.over(bead, WHITE, 0.9)
    return cv


# ---------------------------------------------------------------- radio curves and icons

def band_curve(which, u):
    """CURVES["flb"]: the Band radio. What reaches the circuit, over frequency: everything, the
    lows below the crossover, or the highs above it."""
    u = np.asarray(u, np.float32)
    if which == "Low":
        return 0.12 + 0.72 * (1.0 - smooth(0.38, 0.62, u))
    if which == "High":
        return 0.12 + 0.72 * smooth(0.38, 0.62, u)
    return 0.84 + 0.0 * u


def tune_icon(cx, cy):
    """ICONS["fbtune"]: a tuning fork, the loop tuned to a note."""
    t = np.linspace(np.pi, 2 * np.pi, 14)
    bend = [(cx + 7 * np.cos(a), cy + 2 - 7 * np.sin(a)) for a in t]
    fork = [(cx - 7, cy - 14)] + bend + [(cx + 7, cy - 14)]
    return [fork, [(cx, cy + 9), (cx, cy + 16)]]


# ---------------------------------------------------------------- the scene

def scene(art, panel):
    px, py, pw, ph = panel
    hero = (px + (pw - W) // 2, py + 126, *HERO)
    plasma = (hero[0] + (W - PLASMA[0]) // 2, hero[1], *PLASMA)
    # The lone Mix slot takes the panel's bottom-left corner, as Iris, Tide, Relic and Comet do.
    # The hero fills the panel's width, so the three strips stack in the band right of the slot
    # and the spec line sits between the hero's well and the slot's Q-Link rectangle.
    lone = (px + 22, py + ph - 22 - SLOT[1])
    right = lone[0] + SLOT[0]
    rw = px + pw - 22 - right
    lv_in = (right + (rw - LEVEL[0]) // 2, lone[1] - 5, *LEVEL)
    lv_out = (lv_in[0], lv_in[1] + 62, *LEVEL)
    motion = (right + (rw - MOTION[0]) // 2, lv_out[1] + 62, *MOTION)
    viz = (
        Viz("flare_corona.png", "Circuit", len(CIRCUITS), hero, lambda k: corona_frame(art, k)),
        Viz("flare_plasma.png", "Viz Heat", HEAT_FRAMES, plasma, lambda k: plasma_frame(art, k / (HEAT_FRAMES - 1))),
        Viz("viz_level.png", "Viz In", 32, lv_in, lambda k: art.level(k / 31, *LEVEL)),
        Viz("viz_level.png", "Viz Out", 32, lv_out, lambda k: art.level(k / 31, *LEVEL)),
        Viz("flare_motion.png", "Viz Motion", MOTION_FRAMES, motion, lambda k: motion_frame(art, k / (MOTION_FRAMES - 1))),
    )

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, hero, r=18, pad=10)
        art.caption(cv, "CORONA", hero[0], hero[1] - 20)
        art.text(cv, "HEAT AT THE CORE", "grotesk:Medium", 10, hero[0] + W - 4, hero[1] - 20, rgb(CAPTION), 0.6,
                 tracking=4, anchor="rs")
        art.caption(cv, "IN", lv_in[0], lv_in[1] - 14)
        art.caption(cv, "OUT", lv_out[0], lv_out[1] - 14)
        art.pill(cv, lv_in)
        art.pill(cv, lv_out)
        art.caption(cv, "MOTION", motion[0], motion[1] - 14)
        art.text(cv, "LFO AND ENVELOPE", "grotesk:Medium", 10, motion[0] + MOTION[0] - 4, motion[1] - 14,
                 rgb(CAPTION), 0.6, tracking=4, anchor="rs")
        art.pill(cv, motion)
        art.spec_line(cv, hero[0], hero[1] + H + 24)

    return Scene(viz, deco, (hero[0] + CX, hero[1] + CY), lone=lone)


peacock_art.SCENES["flare"] = scene
peacock_art.CURVES["flb"] = band_curve
peacock_art.ICONS["fbtune"] = tune_icon
peacock_art.PREVIEW_VIZ["Viz Heat"] = 0.62
peacock_art.PREVIEW_VIZ["Viz In"] = 0.7
peacock_art.PREVIEW_VIZ["Viz Out"] = 0.66
peacock_art.PREVIEW_VIZ["Viz Motion"] = 0.74
