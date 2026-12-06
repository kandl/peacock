"""Ember's visualisation panel: a coal that kindles. Its seams glow first; as the filter opens,
the drive and feedback rise and the note sounds, the whole surface heats from the centre out to
amber and white, and sparks lift off it. Under it the filter's low-pass silhouette slides along
the frequency ruler with the cutoff, and three small coals show which oscillators are at work.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

Film strips (an Image follows one parameter each):

  ember_core.png    bound to Viz Heat    the coal, 20 steps from cold to white-hot. The plugin
                                         sends the amp envelope times a heat made of the cutoff,
                                         the drive, the feedback and the resonance
  ember_cutoff.png  bound to Viz Cutoff  a 24 dB low-pass curve with its corner at the cutoff
                                         (20 Hz to 20 kHz, log), 48 steps; the cutoff the voice
                                         hears, after the envelope, the LFO, key tracking and drift
  ember_coal.png    bound to Viz Osc n   one oscillator's activity, 16 steps (one strip, three
                                         Images)
  viz_level.png     bound to Viz Level   the output meter

The frames are drawn from fixed seeds, so the coal's seams and the sparks stay put from frame
to frame and only the heat moves.
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import CAPTION, Scene, Viz
from peacock_raster import BLACK, WHITE, Canvas, blur, cov, rgb, sd_capsule, smooth

CORE = (260, 236)
HEAT_FRAMES = 20
CUT = (380, 46)
CUT_FRAMES = 48
COAL = (64, 40)
COAL_FRAMES = 16
METER = (150, 24)

CW, CH = CORE
CX, CY = CW / 2.0, CH * 0.58
R = 74.0                       # the coal's mean radius
SQUASH = 0.8                   # it lies on its side
UNLIT = rgb("ff120b12")        # cold coal
HOT = rgb("fffff2d8")          # white heat
DECADES = (100, 1000, 10000)
LOG20, SPAN = np.log2(20.0), np.log2(1000.0)


def _seeds():
    """The coal's cells: 15 points inside it, the same every frame."""
    rng = np.random.default_rng(1729)
    r = R * 0.92 * np.sqrt(rng.random(15))
    a = rng.random(15) * 2 * np.pi
    return np.stack([CX + r * np.cos(a), CY + SQUASH * r * np.sin(a)], 1)


def _sparks():
    """18 sparks: x offset, height above the coal, size, hue; drawn in order as the heat rises."""
    rng = np.random.default_rng(31)
    return [(float(rng.normal(0, R * 0.42)), float(8 + rng.random() * 68), float(0.9 + rng.random() * 1.1),
             float(rng.random())) for _ in range(18)]


SEEDS, SPARKS = _seeds(), _sparks()


def core_frame(art, h):
    """The coal at heat h (0..1)."""
    cv = Canvas(*CORE)
    x, y = cv.grid()
    dx, dy = x - CX, (y - CY) / SQUASH
    r, th = np.hypot(dx, dy), np.arctan2(dy, dx)
    rim = R * (1 + 0.07 * np.sin(3 * th + 0.6) + 0.045 * np.sin(5 * th + 2.1) + 0.025 * np.sin(9 * th + 0.3))
    d = (r - rim) * SQUASH                       # about the distance to the rim, negative inside
    body = cov(d)
    centre = np.exp(-(r / (0.78 * R)) ** 2)
    shade = smooth(CY - R * SQUASH, CY + R * SQUASH, y)          # the underside is cooler

    # The seams: where the two nearest cells meet.
    dist = np.sort(np.stack([np.hypot(x - sx, y - sy) for sx, sy in SEEDS]), axis=0)
    seam = np.exp(-(((dist[1] - dist[0]) * 0.5) / 1.3) ** 2) * cov(d + 3)

    t_surf = np.clip(1.35 * h - 0.5 + 0.6 * centre - 0.25 * shade, 0, 1)
    t_seam = np.clip(0.28 + 0.8 * h + 0.25 * centre - 0.1 * shade, 0, 1)

    # The bed it rests on, and the light it throws round itself.
    bed = blur(cov(np.hypot((x - CX) / 1.7, y - (CY + R * SQUASH * 0.92)) - R * 0.42), 9)
    cv.over(bed, BLACK, 0.55)
    cv.glow(body, art.ramp(np.float32(0.42 + 0.4 * h)), 9 + 24 * h, 0.08 + 0.75 * h)

    cv.over(body, UNLIT)
    cv.over(body * np.clip(1.6 * t_surf, 0, 1), art.ramp(0.2 + 0.8 * t_surf))
    cv.glow(seam, art.ramp(np.float32(0.3 + 0.6 * h)), 2.5, 0.35 + 0.65 * h)
    cv.over(seam, art.ramp(0.25 + 0.75 * t_seam), 0.55 + 0.45 * h)
    cv.add(np.exp(-(r / (0.42 * R)) ** 2) * body, HOT, max(0.0, h - 0.45) * 1.3)
    top = cov(np.abs(d + 0.9) - 0.7) * (dy < 0)
    cv.over(top, art.ramp(np.float32(0.5 + 0.4 * h)), 0.12 + 0.35 * h)

    # Sparks lift off as it heats: two when cold, all eighteen white-hot. Each is a soft mote
    # with a faint trail that fades below it, dimmer the higher it has drifted.
    for k, (ox, hgt, size, hue) in enumerate(SPARKS[:int(round(2 + 16 * h))]):
        sx = CX + ox * (0.8 + 0.5 * hgt / 76)
        sy = CY - R * SQUASH * 0.8 - hgt
        if sy < 6 or not 6 < sx < CW - 6:
            continue
        col = art.ramp(np.float32(0.62 + 0.38 * hue))
        tail = 6 + 5 * size
        trail = cov(sd_capsule(x, y, sx, sy, sx - 0.05 * ox, sy + tail, 0.45 * size)) * smooth(sy + tail, sy, y)
        mote = np.exp(-(np.hypot(x - sx, y - sy) / size) ** 2)
        a = (0.3 + 0.7 * h) * (1 - 0.6 * hgt / 76)
        cv.glow(mote, col, 2.5, 1.4 * a)
        cv.add(trail, col, 0.3 * a)
        cv.add(mote, col * 0.5 + 0.5, a)
    return cv


def cutoff_x(v, w):
    return 8 + v * (w - 16)


def cutoff_frame(art, v):
    """A 24 dB low-pass with a little resonance, its corner at v (0..1 = 20 Hz..20 kHz)."""
    w, h = CUT
    cv = Canvas(w, h)
    x, y = cv.grid()
    xc = cutoff_x(v, w)
    oct_px = (w - 16) / SPAN
    o = (x - xc) / oct_px
    resp = 1 / np.sqrt(1 + (2.0 ** o) ** 8) + 0.16 * np.exp(-(o / 0.22) ** 2)
    base, top = h - 4.0, 6.0
    yc = base - (base - top) * resp / 1.16
    col = art.ramp(np.clip(x / w, 0, 1))
    fill = cov(yc - y) * cov(y - base) * cov(4 - x) * cov(x - (w - 4))
    cv.over(fill * smooth(base, top, y), col, 0.32)
    line = cov(np.abs(y - yc) - 0.9) * cov(4 - x) * cov(x - (w - 4))
    cv.glow(line, col, 3, 0.7)
    cv.over(line, col * 0.7 + 0.3, 0.95)
    sy = base - (base - top) * (1 / np.sqrt(2) + 0.16) / 1.16
    spark = cov(np.hypot(x - xc, y - sy) - 3.2)
    cv.glow(spark, art.key, 5, 1.0)
    cv.over(spark, art.key * 0.4 + 0.6)
    return cv


def coal_frame(art, t):
    """One oscillator's coal: dark when silent, glowing as it works."""
    w, h = COAL
    cv = Canvas(w, h)
    x, y = cv.grid()
    r = np.hypot((x - w / 2) / 1.35, y - h / 2)
    body = cov(r - 11)
    cv.glow(body, art.ramp(np.float32(0.35 + 0.5 * t)), 4 + 6 * t, 0.9 * t)
    cv.over(body, UNLIT)
    cv.over(body * np.exp(-(r / 9) ** 2), art.ramp(np.float32(0.25 + 0.75 * t)), min(1.0, 1.3 * t))
    cv.over(cov(np.abs(r - 11) - 0.6), WHITE, 0.12 + 0.2 * t)
    return cv


# ------------------------------------------------------------------------------- radio curves

def filter_curve(which, u):
    """CURVES["emf"]: the Filter radio. Ladder: four poles and a resonant peak. SVF: two poles,
    round and open. Scream: two poles under a tall narrow peak that clips flat."""
    f = u * 4 - 2.2
    if which == "Ladder":
        c = 1 / np.sqrt(1 + (2.0 ** f) ** 8) + 0.32 * np.exp(-(f / 0.22) ** 2)
    elif which == "SVF":
        c = 1 / np.sqrt(1 + (2.0 ** f) ** 4)
    else:
        c = np.minimum(1 / np.sqrt(1 + (2.0 ** f) ** 4) + 0.75 * np.exp(-(f / 0.16) ** 2), 1.45)
    return c / c.max()


def priority_curve(which, u):
    """CURVES["emp"]: the Priority radio. Three keys pressed one after another, middle, high,
    low: the pitch that sounds. Last follows each new key; Low keeps the lowest; High the
    highest."""
    mid, high, low = 0.5, 0.88, 0.12
    steps = {"Last": (mid, high, low), "Low": (mid, mid, low), "High": (mid, high, high)}[which]
    return np.where(u < 0.36, steps[0], np.where(u < 0.68, steps[1], steps[2]))


def noise_curve(which, u):
    """CURVES["emn"]: Noise Color, its spectrum over frequency: white flat, pink falling."""
    rng = np.random.default_rng(5)
    jag = 0.07 * rng.standard_normal(len(u))
    return np.clip((0.62 if which == "White" else 0.92 - 0.62 * u) + jag, 0, 1)


def wheel_curve(which, u):
    """CURVES["emw"]: Wheel Dest. Vibrato: a wobble that deepens as the wheel comes up. Cutoff:
    a low-pass whose corner moves up."""
    if which == "Vibrato":
        return 0.5 + 0.42 * u * np.sin(2 * np.pi * 4.5 * u)
    return 1 / np.sqrt(1 + (2.0 ** (u * 4 - 2.6)) ** 6)


# ------------------------------------------------------------------------------- icons

def lo_icon(cx, cy):
    """ICONS["emlo"]: Osc3 Lo. One slow cycle, and a floor under it."""
    u = np.linspace(0, 1, 28)
    return [list(zip(cx - 15 + 30 * u, cy - 1 - 9 * np.sin(2 * np.pi * u))), [(cx - 15, cy + 13), (cx + 15, cy + 13)]]


def sync_icon(cx, cy):
    """ICONS["emsync"]: Sync 2>1. A saw that starts over before it finishes, at the master's
    beat (the tick marks)."""
    pts = []
    for k, x0 in enumerate((-15, -5, 5)):
        pts += [(cx + x0, cy + 9), (cx + x0 + 7.5, cy - 9), (cx + x0 + 10, cy - 3)]
    pts.append((cx + 15, cy + 9))
    return [pts] + [[(cx + t, cy + 12), (cx + t, cy + 15)] for t in (-15, -5, 5, 15)]


def legato_icon(cx, cy):
    """ICONS["emleg"]: Legato. Two notes under one slur."""
    u = np.linspace(0, 1, 24)
    slur = list(zip(cx - 13 + 26 * u, cy - 4 - 10 * np.sin(np.pi * u)))
    heads = []
    for hx, hy in ((-9, 8), (9, 2)):
        t = np.linspace(0, 2 * np.pi, 16)
        heads.append(list(zip(cx + hx + 4.2 * np.cos(t), cy + hy + 3.0 * np.sin(t))))
    return [slur] + heads


def glide_icon(cx, cy):
    """ICONS["emglide"]: Glide Auto. A pitch that slides from one held note to the next only
    where the two overlap (the brackets)."""
    return [[(cx - 15, cy + 8), (cx - 6, cy + 8), (cx + 6, cy - 8), (cx + 15, cy - 8)],
            [(cx - 7, cy + 13), (cx - 7, cy + 15), (cx + 7, cy + 15), (cx + 7, cy + 13)]]


# ------------------------------------------------------------------------------- scene

def scene(art, panel):
    px, py, pw, ph = panel
    core = (px + (pw - CW) // 2, py + 110, *CORE)
    cx0 = px + (pw - CUT[0]) // 2
    cut = (cx0, core[1] + CH + 48, *CUT)
    row = cut[1] + CUT[1] + 52
    coals = [(cx0 + k * 76, row - 8, *COAL) for k in range(3)]
    level = (cx0 + CUT[0] - METER[0], row, *METER)
    viz = [Viz("ember_core.png", "Viz Heat", HEAT_FRAMES, core, lambda k: core_frame(art, k / (HEAT_FRAMES - 1))),
           Viz("ember_cutoff.png", "Viz Cutoff", CUT_FRAMES, cut, lambda k: cutoff_frame(art, k / (CUT_FRAMES - 1)))]
    viz += [Viz("ember_coal.png", f"Viz Osc {k + 1}", COAL_FRAMES, coals[k],
                lambda f: coal_frame(art, f / (COAL_FRAMES - 1))) for k in range(3)]
    viz.append(Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31, *METER)))

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, (cut[0], core[1], CUT[0], CH), r=20, pad=8)
        art.caption(cv, "HEAT", core[0] - (CUT[0] - CW) // 2 + 2, core[1] + 14, size=9, tracking=4, a=0.6)
        art.text(cv, "FILTER  ·  DRIVE  ·  FEEDBACK", "grotesk:Medium", 9, cut[0] + CUT[0] - 2, core[1] + 14,
                 rgb(CAPTION), 0.5, tracking=2, anchor="rs")
        art.caption(cv, "CUTOFF", cut[0], cut[1] - 12)
        art.well(cv, cut, r=10, pad=5)
        x, y = cv.grid()
        for f in DECADES:
            tx = cut[0] + cutoff_x((np.log2(f) - LOG20) / SPAN, CUT[0])
            cv.over(cov(np.abs(x - tx) - 0.5) * (y > cut[1] + CUT[1] + 6) * (y < cut[1] + CUT[1] + 11), WHITE, 0.3)
            label = {100: "100", 1000: "1K", 10000: "10K"}[f]
            art.text(cv, label, "grotesk:Medium", 9, tx, cut[1] + CUT[1] + 23, rgb(CAPTION), 0.6, tracking=1,
                     anchor="ms")
        art.caption(cv, "OSC", coals[0][0] + 2, row - 16)
        for k, c in enumerate(coals):
            art.text(cv, str(k + 1), "michroma", 9, c[0] + COAL[0] / 2, c[1] + COAL[1] + 13, rgb(CAPTION), 0.7,
                     anchor="ms")
        art.caption(cv, "OUTPUT", level[0], level[1] - 14)
        art.pill(cv, level)
        art.spec_line(cv, px + 30, py + ph - 30)

    return Scene(tuple(viz), deco, (core[0] + CX, core[1] + CY))


peacock_art.SCENES["ember"] = scene
peacock_art.CURVES["emf"] = filter_curve
peacock_art.CURVES["emp"] = priority_curve
peacock_art.CURVES["emn"] = noise_curve
peacock_art.CURVES["emw"] = wheel_curve
peacock_art.ICONS["emlo"] = lo_icon
peacock_art.ICONS["emsync"] = sync_icon
peacock_art.ICONS["emleg"] = legato_icon
peacock_art.ICONS["emglide"] = glide_icon
peacock_art.PREVIEW_VIZ.update({"Viz Cutoff": 0.58, "Viz Osc 1": 0.9, "Viz Osc 2": 0.55, "Viz Osc 3": 0.2})
