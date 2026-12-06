"""Tide's visualisation panel: the sea at night. Two swells, A and B, rise and fall with their
filters' cutoffs; under them the swell running up the beach heaves with the envelope follower;
and the moon goes through its phases with the LFO.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

Four film strips, because an Image follows one parameter each:

  tide_wave_a.png   bound to Viz Cut A    filter A's swell, the left half of the sea. Its crest
                                          stands as high as the cutoff on the ruler (20 Hz at
                                          the waterline, 20 kHz at the top); flat calm when A
                                          is Off
  tide_wave_b.png   bound to Viz Cut B    filter B's, the right half, on the same ruler
  tide_swell.png    bound to Viz Follow   the follower's level, as water running up the sand
  tide_moon.png     bound to Viz LFO      the LFO's phase as the moon's: new as a cycle starts,
                                          full halfway through it

Why these pictures. A filter that moves is a tide: the LFO is the moon that pulls it, the
follower is the swell the music sends in, and the two filters are two waves, side by side as
they are in Stereo routing, A on the left and B on the right. Each half of the sea is its own
strip; both waves fall to the same waterline, flat, at the seam, so the strips meet without an
edge.

Memory: each wave is 20 frames of 288 x 196 (4.3 MiB), the swell 24 of 576 x 26 (1.4 MiB) and
the moon 32 of 112 x 112 (1.5 MiB).
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import CAPTION, Scene, Viz
from peacock_raster import WHITE, Canvas, cov, rgb, sd_polyline, smooth

SEA = (576, 196)              # both waves
HALF = SEA[0] // 2            # one wave
WAVE_FRAMES = 20
SWELL = (576, 26)
SWELL_FRAMES = 24
MOON = 112
MOON_FRAMES = 32
SLOT = (262, 141)             # the lone Mix slot (peacock_art's COL_W x SLOT_H)

W, H = SEA
WATERLINE = H - 8.0           # 20 Hz, and where a calm sea lies
TOP = 14.0                    # 20 kHz
DEEP = rgb("ff050a1c")        # the water's dark under the surface

# The ruler: viz units are log2(Hz) over 20 Hz..20 kHz (Tide.cpp, unit()).
VIZ_LO, VIZ_SPAN = 4.321928, 9.965784
RULER = ((100, "100"), (1000, "1K"), (10000, "10K"))


def level_y(u):
    """The height a cutoff at viz unit u stands at."""
    return WATERLINE + (TOP - WATERLINE) * u


def hz_y(hz):
    return level_y((np.log2(hz) - VIZ_LO) / VIZ_SPAN)


def surface(xs, u, phase):
    """One swell's surface over its half, x in the half's own pixels: a rounded crest at the
    cutoff's height that falls to the waterline at both edges with zero slope, so two halves
    side by side meet flat. Small ripples ride it, more of them the higher it stands; `phase`
    sets where they sit, so neighbouring frames do not show the same ripples sliding."""
    t = np.clip(xs / HALF, 0.0, 1.0)
    bump = np.sin(np.pi * t) ** 1.8
    ripple = (0.6 + 1.6 * u) * np.sin(2 * np.pi * xs / 23.0 + phase) * np.sin(np.pi * t) ** 0.6
    return WATERLINE - (WATERLINE - level_y(u)) * bump + ripple * (0.3 + bump), bump


def wave_frame(art, u, side):
    """Frame of a wave strip at viz unit u. side 0 is A (the left half), 1 is B."""
    cv = Canvas(HALF, H)
    x, y = cv.grid()
    gx = x + side * HALF                                   # x across the whole sea
    hue = art.ramp(np.clip(gx / W, 0, 1))
    phase = 5.0 * u + 1.7 * side

    xs = np.linspace(-2.0, HALF + 2.0, 120)
    ys, bump = surface(xs, u, phase)
    surf = np.interp(x, xs, ys)
    bx = np.interp(x, xs, bump)
    below = y - surf                                       # px under the surface

    # The body: light near the surface that dies away into the dark, so a high crest reads as a
    # tall wall of water and a low one as a skin over the deep.
    body = smooth(-1.0, 1.0, below)
    cv.over(body, DEEP, 0.55)
    cv.add(body * np.exp(-np.maximum(below, 0) / 34.0), hue, 0.22 + 0.10 * u)

    # Its layers: lines that follow the surface down, further apart under the crest, like the
    # face of a swell seen from the side.
    for k, depth in enumerate((9.0, 21.0, 37.0, 58.0)):
        yk = surf + depth * (0.55 + 0.9 * bx)
        line = cov(np.abs(y - yk) - 0.55) * (yk < WATERLINE + 6)
        cv.over(line, hue * 0.6 + 0.3, 0.20 * (1.0 - k / 4.5) * (0.35 + 0.65 * bx))

    # The surface itself, lit, with foam along the top of the crest.
    pts = list(zip(xs, ys))
    d = sd_polyline(x, y, pts, 0.0)
    line = cov(d - 1.15)
    cv.glow(line, hue, 6, 0.30 + 0.30 * u)
    cv.over(line, hue * 0.45 + 0.52, 0.85)
    crest = cov(d - 0.6) * smooth(0.55, 0.95, bx)
    cv.over(crest, WHITE, 0.25 + 0.55 * u)

    # Spray over a high crest: a few drops, more the higher it stands.
    rng = np.random.default_rng(31 + side)
    drops = rng.uniform(0.3, 0.7, 14)
    lift = rng.uniform(3.0, 14.0, 14)
    for k in range(int(round(14 * smooth(0.45, 1.0, u)))):
        dx = drops[k] * HALF
        dy = float(np.interp(dx, xs, ys)) - lift[k] * (0.4 + u)
        dot = cov(np.hypot(x - dx, y - dy) - 0.9)
        cv.glow(dot, hue, 2.5, 0.5)
        cv.over(dot, WHITE, 0.55)
    return cv


def swell_frame(art, s):
    """Frame of the swell strip: water up the beach to the follower's level s, its edge
    heaving more as it rises."""
    w, h = SWELL
    cv = Canvas(w, h)
    x, y = cv.grid()
    reach = 6.0 + s * (w - 12.0)                          # how far up the sand it runs
    edge = reach + (2.0 + 9.0 * s) * np.sin(2 * np.pi * y / 17.0 + 3.0 * s)
    wet = smooth(edge + 1.0, edge - 1.0, x) * cov(np.abs(y - h / 2) - (h / 2 - 4))
    hue = art.ramp(np.clip(x / w, 0, 1))
    cv.glow(wet, hue, 4, 0.55 * smooth(0.0, 0.08, s))
    cv.over(wet, hue * 0.7 + 0.2, 0.85)
    # The foam line along its edge, and the lines of the backwash behind it.
    foam = cov(np.abs(x - edge) - 1.2) * cov(np.abs(y - h / 2) - (h / 2 - 4))
    cv.over(foam * smooth(0.0, 0.05, s), WHITE, 0.75)
    for k in (0.3, 0.55, 0.8):
        back = cov(np.abs(x - (edge - k * reach) - 2.5 * np.sin(2 * np.pi * y / 13.0 + k * 9)) - 0.5)
        cv.over(back * wet, WHITE, 0.16 * (1.0 - k))
    return cv


def moon_frame(art, p):
    """Frame of the moon at LFO phase p: new at 0, waxing (lit on the right) to full at 0.5,
    waning (lit on the left) back to new."""
    S = MOON
    cv = Canvas(S, S)
    x, y = cv.grid()
    R = 0.31 * S
    nx, ny = (x - S / 2) / R, (y - S / 2) / R
    r = np.hypot(nx, ny)
    disc = cov((r - 1.0) * R)
    half = np.sqrt(np.clip(1.0 - ny * ny, 0.0, 1.0))
    k = float(np.cos(2 * np.pi * p))
    edge = (nx - k * half) if p <= 0.5 else (-k * half - nx)
    lit = smooth(-1.4, 1.4, edge * R) * disc
    shown = 0.5 - 0.5 * k                                  # how much of the face is lit

    pale = art.ramp(np.float32(1.0))
    cv.glow(lit, pale, 10, 0.25 + 0.45 * shown)
    cv.over(disc, rgb("ff0a1230"), 0.92)
    cv.add(disc, art.key, 0.05)                            # earthshine on the dark side
    # The seas on its face, so it reads as the moon and not a lamp.
    maria = sum(a * np.exp(-((nx - mx) ** 2 + (ny - my) ** 2) / (sr * sr))
                for mx, my, sr, a in ((-0.28, -0.22, 0.30, 0.9), (0.18, -0.35, 0.22, 0.7),
                                      (0.05, 0.12, 0.28, 0.8), (-0.35, 0.38, 0.18, 0.6), (0.42, 0.25, 0.16, 0.5)))
    face = pale * 0.55 + 0.45 - 0.16 * np.clip(maria, 0, 1)[..., None]
    cv.over(lit, face, 0.95)
    cv.over(cov(np.abs(r - 1.0) * R - 0.6), WHITE, 0.16)
    return cv


def routing_curve(which, u):
    """CURVES["trt"]: the Routing radio. Serial is one filter after the other, a single peak
    with steep sides; Parallel the two at once, two peaks in one spectrum; Stereo the two kept
    apart, a band on the left and a band on the right."""
    u = np.asarray(u, np.float32)

    def peak(c, w):
        return np.exp(-((u - c) / w) ** 2)

    if which == "Serial":
        return 0.12 + 0.72 * peak(0.5, 0.16) ** 2.2
    if which == "Parallel":
        return 0.12 + 0.72 * np.maximum(peak(0.3, 0.12), 0.85 * peak(0.7, 0.12))
    left = smooth(0.04, 0.14, u) * (1.0 - smooth(0.38, 0.46, u))
    right = smooth(0.54, 0.62, u) * (1.0 - smooth(0.86, 0.96, u))
    return 0.12 + 0.72 * (left + 0.85 * right)


def scene(art, panel):
    px, py, pw, ph = panel
    sea = (px + (pw - W) // 2, py + 132, *SEA)
    wave_a = (sea[0], sea[1], HALF, H)
    wave_b = (sea[0] + HALF, sea[1], HALF, H)
    swell = (sea[0], sea[1] + H + 46, *SWELL)
    lone = (px + 22, py + ph - 22 - SLOT[1])
    right = lone[0] + SLOT[0]
    # Centred beside the slot and a little above its middle, so the lens's caption under it
    # stays inside the panel.
    moon = (right + (px + pw - right - MOON) // 2, lone[1] + (SLOT[1] - MOON) // 2 - 8, MOON, MOON)
    viz = (
        Viz("tide_wave_a.png", "Viz Cut A", WAVE_FRAMES, wave_a,
            lambda k: wave_frame(art, k / (WAVE_FRAMES - 1), 0)),
        Viz("tide_wave_b.png", "Viz Cut B", WAVE_FRAMES, wave_b,
            lambda k: wave_frame(art, k / (WAVE_FRAMES - 1), 1)),
        Viz("tide_swell.png", "Viz Follow", SWELL_FRAMES, swell,
            lambda k: swell_frame(art, k / (SWELL_FRAMES - 1))),
        # k / MOON_FRAMES: the phase is a cycle, so the last frame is one step before the first.
        Viz("tide_moon.png", "Viz LFO", MOON_FRAMES, moon, lambda k: moon_frame(art, k / MOON_FRAMES)),
    )

    def deco(cv):
        art.brand(cv, panel)
        x, y = cv.grid()
        sx, sy = sea[0], sea[1]
        art.well(cv, sea, r=18, pad=10)
        art.caption(cv, "TIDE", sx, sy - 20)
        art.text(cv, "CUTOFF AS THE HEIGHT OF THE WAVE", "grotesk:Medium", 10, sx + W - 4, sy - 20, rgb(CAPTION),
                 0.6, tracking=4, anchor="rs")
        inside = (x >= sx) & (x < sx + W) & (y >= sy) & (y < sy + H)

        # A few stars over the sea, and the ruler the waves stand against: 100 Hz, 1 kHz and
        # 10 kHz as faint dashed lines, named at the right edge.
        rng = np.random.default_rng(5)
        for _ in range(26):
            stx, sty = sx + rng.uniform(8, W - 8), sy + rng.uniform(6, H * 0.45)
            cv.over(cov(np.hypot(x - stx, y - sty) - rng.uniform(0.4, 0.9)), WHITE, rng.uniform(0.08, 0.25))
        for hz, label in RULER:
            ly = sy + float(hz_y(hz))
            dash = cov(np.abs(y - ly) - 0.5) * (((x - sx) % 9.0) < 4.5) * inside * (x < sx + W - 34)
            cv.over(dash, WHITE, 0.07)
            art.text(cv, label, "grotesk:Medium", 9, sx + W - 6, ly + 3, rgb(CAPTION), 0.55, tracking=1, anchor="rs")
        cv.over(cov(np.abs(y - (sy + WATERLINE)) - 0.5) * inside, WHITE, 0.10)
        art.text(cv, "A", "michroma", 11, sx + 12, sy + 22, rgb(CAPTION), 0.7)
        art.text(cv, "B", "michroma", 11, sx + HALF + 12, sy + 22, rgb(CAPTION), 0.7)

        art.caption(cv, "SWELL", swell[0], swell[1] - 14)
        art.text(cv, "THE FOLLOWER", "grotesk:Medium", 10, swell[0] + W - 4, swell[1] - 14, rgb(CAPTION), 0.6,
                 tracking=4, anchor="rs")
        art.pill(cv, swell)
        art.spec_line(cv, sea[0], swell[1] + SWELL[1] + 30)
        art.lens_well(cv, moon, "LFO", rings=(0.5,))

    return Scene(viz, deco, (sea[0] + W / 2, sea[1] + H * 0.55), lone=lone)


peacock_art.SCENES["tide"] = scene
peacock_art.CURVES["trt"] = routing_curve
peacock_art.PREVIEW_VIZ.update({"Viz Cut A": 0.58, "Viz Cut B": 0.4, "Viz Follow": 0.62, "Viz LFO": 0.31})
