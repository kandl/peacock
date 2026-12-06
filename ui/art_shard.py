"""Shard's visualisation panel: the grid, the history it cuts from and the edit playing.

Registers itself in peacock_art's SCENES, CURVES and PREVIEW_VIZ tables, which peacock_skin.py
imports before it plans a skin (see docs/DESIGN.md "Skin contract").

What moves, and what it is bound to:

| Element | Parameter | Frames |
|---|---|---|
| the bar's grid cells at the current Grid, the step playing lit | Viz Grid | 60 (4 + 8 + 16 + 32 cells) |
| a marker on the history tape where the slice playing was cut | Viz Slice | 34 (none, then 0..4 beats back in eighths) |
| the edit lens: repeats as segments round the ring, reversed, stop, spin, smear, freeze | Viz Event | 21 |
| output meter | Viz Level | 32 |

The history tape itself (four beats of a break, newest at the right) is drawn into the
background. Every image keeps one size on both panel widths (700 px with two Q-Link columns,
974 px on the one-column pages), so each is drawn once; all of it sits left of x 1025, where the
Q-Link sidebar can cover the panel.
"""
from __future__ import annotations

import numpy as np

from peacock_art import CAPTION, CURVES, PREVIEW_VIZ, SCENES, SLOT_H, Scene, Viz
from peacock_raster import (BLACK, WHITE, Canvas, ang, cov, grid, ramp, rgb, sd_arc, sd_box, sd_capsule,
                            sd_polyline, sd_rect, smooth)

GRID_W, GRID_H = 640, 34
OFFSETS = (0, 4, 12, 28)      # Viz Grid frames: the 1/4, 1/8, 1/16 and 1/32 grids, one frame per cell
GRID_FRAMES = 60
TAPE_W, TAPE_H = 640, 64
SLICE_FRAMES = 34             # Viz Slice: no slice, then 0..4 beats back in eighths of a beat
EVENT_FRAMES = 21             # Viz Event: thru, repeat x1..8, reverse x1..8, stop, spin, smear, freeze
LENS = 150
METER = (250, 22)


def grid_of(frame):
    g = 3 if frame >= 28 else (2 if frame >= 12 else (1 if frame >= 4 else 0))
    return g, frame - OFFSETS[g]


# --------------------------------------------------------------------------- film strips


def grid_cells(art, frame, w, h):
    """Viz Grid: the bar cut into the current grid's cells, the step playing lit, the steps
    already played this bar glowing behind it."""
    g, cell = grid_of(frame)
    cells = 4 << g
    cv = Canvas(w, h)
    x, y = cv.grid()
    cw = w / cells
    gap = 4.0 if cells <= 8 else (3.0 if cells <= 16 else 2.0)
    k = np.clip(np.floor(x / cw), 0, cells - 1)
    lx = x - (k + 0.5) * cw
    d = sd_box(lx, y - h / 2, (cw - gap) / 2, (h - 8) / 2, min((cw - gap) / 2, 5.0))
    m = cov(d)
    col = art.ramp(np.clip((k + 0.5) / cells, 0, 1))
    cv.over(m, BLACK, 0.32)
    cv.over(cov(np.abs(d + 0.8) - 0.6), WHITE, 0.08)
    played = m * (k < cell)
    cv.over(played * (0.25 + 0.35 * (k + 1) / (cell + 1)), col * 0.6 + 0.1, 1.0)
    now = m * (k == cell)
    cv.glow(now, art.key, 6, 1.1)
    cv.over(now, col * 0.55 + 0.45)
    cv.over(cov(np.abs(d + 1.0) - 0.8) * (k == cell), WHITE, 0.9)
    # the downbeat of every beat gets a brighter floor tick
    beat_start = (k * 4) % cells == 0
    tick = cov(np.abs(y - (h - 2.0)) - 0.8) * cov(np.abs(lx) - (cw - gap) / 2 + 1) * beat_start
    cv.over(tick, WHITE, 0.35)
    return cv


def tape_wave(w, h):
    """The history tape's picture: four beats of a break (kick, hats, snare), newest at the
    right. Deterministic; the same in every skin build."""
    rng = np.random.default_rng(23)
    n = int(w // 2)
    t = (np.arange(n) + 0.5) / n * 4.0            # beats, 0 = four beats ago
    env = np.zeros(n)
    for b in range(4):
        for at, amp, dec in ((0.0, 1.0, 5.0), (0.5, 0.35, 18.0), (0.75, 0.25, 22.0)):
            dt = t - (b + at)
            env += amp * np.exp(-np.maximum(dt, 0) * dec) * (dt >= 0)
        if b in (1, 3):
            dt = t - b
            env += 0.85 * np.exp(-np.maximum(dt, 0) * 7.0) * (dt >= 0)
    env = np.clip(env, 0, 1.2) / 1.2
    amp = env * (0.55 + 0.45 * rng.random(n)) + 0.04 * rng.random(n)
    return amp


def slice_marker(art, frame, w, h):
    """Viz Slice: where the slice playing was cut, on the tape: a beam at its start with a flag
    pointing the way it plays, over a lit band one eighth of a beat wide."""
    cv = Canvas(w, h)
    if frame == 0:
        return cv
    x, y = cv.grid()
    beats = (frame - 1) / 8.0
    xs = float(np.clip(w - beats * w / 4.0, 3.0, w - 3.0))
    band = cov(sd_rect(x, y, (xs, 3, min(w / 32, w - xs - 1), h - 6), 3)) if xs < w - 4 else 0 * x
    cv.add(band, art.key, 0.22)
    cv.add(np.exp(-((x - xs) / 9.0) ** 2) * smooth(h, 0, y), art.key, 0.35)
    beam = cov(sd_capsule(x, y, xs, 6, xs, h - 6, 1.2))
    cv.glow(beam, art.key, 4, 1.1)
    cv.over(beam, WHITE, 0.95)
    tri = cov(sd_polyline(x, y, [(xs, 4.0), (xs + 9.0, 8.5), (xs, 13.0)], 1.0))
    cv.glow(tri, art.key, 3, 1.0)
    cv.over(tri, WHITE)
    cv.over(cov(np.hypot(x - xs, y - (h - 6)) - 3.2), WHITE)
    return cv


def chevrons(x, y, cx, cy, s, back):
    """Two play chevrons (or two reversed) centred on (cx, cy), s px tall."""
    sign = -1.0 if back else 1.0
    d = np.full(x.shape, 1e9, np.float32)
    for off in (-0.45 * s, 0.25 * s):
        x0 = cx + sign * off
        d = np.minimum(d, sd_polyline(x, y, [(x0, cy - s / 2), (x0 + sign * 0.45 * s, cy), (x0, cy + s / 2)], 2.2))
    return d


def event_lens(art, code, S):
    """Viz Event: the edit playing. Repeats as lit segments round the ring (reversed ones with
    reversed chevrons), a tape stop as a spiral running down, a spin-up as one winding up, a
    smear as a cloud of grains, a freeze as a crystal."""
    cv = Canvas(S, S)
    x, y = grid(S, S, S / 2, S / 2)
    r, a = np.hypot(x, y), ang(x, y)
    R = S / 2 - 8
    inside = cov(r - R)
    cv.over(inside, ramp(np.clip((y + R) / (2 * R), 0, 1), [(0, "ff122a5e"), (1, "ff04091a")]), 0.88)
    hue = art.ramp(np.clip((a + np.pi) / (2 * np.pi), 0, 1))
    label = "THRU"
    if code == 0:
        dashes = cov(np.abs(r - R * 0.74) - 1.0) * (np.sin(a * 12) > 0)
        cv.over(dashes, WHITE, 0.16)
    elif code <= 16:
        n = (code - 1) % 8 + 1
        back = code > 8
        label = ("REV " if back else "") + f"x{n}"
        span = 2 * np.pi / n
        gap = min(0.22, span * 0.25)
        for k in range(n):
            a0 = -np.pi + k * span + gap / 2
            seg = cov(sd_arc(x, y, R * 0.74, 7.0, a0, a0 + span - gap))
            c = art.ramp(np.float32((k + 0.5) / n))
            cv.glow(seg, c, 4, 0.8 + 0.25 * (k == 0))
            cv.over(seg, c * 0.7 + 0.3)
        mark = cov(chevrons(x, y, 0.0, -4.0, 26.0, back))
        cv.glow(mark, art.key, 5, 1.1)
        cv.over(mark, WHITE)
    elif code in (17, 18):
        stop = code == 17
        label = "STOP" if stop else "SPIN"
        # a spiral: the radius shrinks one turn and a half in; the stroke thins as the tape slows
        u = np.linspace(0, 1, 140)
        rad = R * (0.80 - 0.46 * u)
        ang_ = -np.pi * 0.5 + 3.0 * np.pi * (u if stop else 1 - (1 - u) ** 2)
        pts = list(zip(rad * np.sin(ang_), -rad * np.cos(ang_)))
        speed = 1 - u if stop else 1 - (1 - u) ** 2
        for i in range(0, len(pts) - 1, 2):
            seg = cov(sd_capsule(x, y, *pts[i], *pts[i + 2 if i + 2 < len(pts) else i + 1], 0.6 + 2.4 * speed[i]))
            c = art.ramp(np.float32(u[i]))
            cv.add(seg, c, 0.5 + 0.5 * speed[i])
        end = pts[-1] if stop else pts[0]
        dot = cov(np.hypot(x - end[0], y - end[1]) - 4.0)
        cv.glow(dot, art.key, 5, 1.2)
        cv.over(dot, WHITE)
    elif code == 19:
        label = "SMEAR"
        rng = np.random.default_rng(5)
        acc = np.zeros(x.shape, np.float32)
        for _ in range(60):
            rr, aa = R * 0.62 * np.sqrt(rng.random()), rng.random() * 2 * np.pi
            gx, gy = rr * np.sin(aa), -rr * np.cos(aa) - 6
            acc += np.exp(-((x - gx) ** 2 + (y - gy) ** 2) / (2 * (1.2 + 2.2 * rng.random()) ** 2))
        cv.add(np.clip(acc, 0, 1.5), hue, 0.75)
        cv.add(np.exp(-(np.hypot(x, y + 6) / (R * 0.45)) ** 2), art.key, 0.35)
    else:
        label = "FREEZE"
        d = np.full(x.shape, 1e9, np.float32)
        for k in range(6):
            t = k * np.pi / 3
            ex, ey = np.sin(t), -np.cos(t)
            d = np.minimum(d, sd_capsule(x, y, 0, -6, ex * R * 0.55, ey * R * 0.55 - 6, 1.6))
            for f, l in ((0.45, 0.17), (0.7, 0.12)):
                bx, by = ex * R * 0.55 * f, ey * R * 0.55 * f - 6
                for s in (-1, 1):
                    tt = t + s * np.pi / 4
                    d = np.minimum(d, sd_capsule(x, y, bx, by, bx + np.sin(tt) * R * l, by - np.cos(tt) * R * l, 1.2))
        m = cov(d)
        cv.glow(m, art.key, 5, 0.9)
        cv.over(m, WHITE, 0.92)
        cv.over(cov(np.abs(r - R * 0.74) - 1.0), art.key * 0.5 + 0.5, 0.45)
    art.text(cv, label, "michroma", 10, S / 2, S / 2 + R * 0.56, WHITE, 0.85, tracking=2, anchor="ms")
    cv.over(cov(np.abs(r - R) - 1.0), WHITE, 0.22)
    cv.add(np.exp(-((r - R + 2.5) / 2.5) ** 2), hue, 0.5)
    cv.add(np.exp(-((r - R * 0.9) / 3.0) ** 2) * np.exp(-((a + 0.9) / 0.42) ** 2), WHITE, 0.3)
    return cv


# --------------------------------------------------------------------------- the scene


def scene_shard(art, panel):
    px, py, pw, ph = panel
    gx = px + 30
    grid_rect = (gx, py + 136, GRID_W, GRID_H)
    tape = (gx, py + 214, TAPE_W, TAPE_H)
    meter = (gx, py + 372, *METER)
    lens = (px + 306, py + 350, LENS, LENS)
    spec_y = py + 326
    lone = (px + 22, py + ph - 22 - SLOT_H)

    viz = (
        Viz("shard_grid.png", "Viz Grid", GRID_FRAMES, grid_rect, lambda f: grid_cells(art, f, GRID_W, GRID_H)),
        Viz("shard_slice.png", "Viz Slice", SLICE_FRAMES, tape, lambda f: slice_marker(art, f, TAPE_W, TAPE_H)),
        Viz("shard_event.png", "Viz Event", EVENT_FRAMES, lens, lambda f: event_lens(art, f, LENS)),
        Viz("viz_level.png", "Viz Level", 32, meter, lambda f: art.level(f / 31, *METER)),
    )

    def deco(cv):
        art.brand(cv, panel)
        x, y = cv.grid()
        art.caption(cv, "GRID", gx, grid_rect[1] - 14)
        art.caption(cv, "ONE BAR", gx + GRID_W, grid_rect[1] - 14, anchor="rs", a=0.7, size=9, tracking=3)
        art.well(cv, grid_rect, r=12, pad=6)

        # the history tape: four beats of the audio just played, newest at the right
        art.caption(cv, "HISTORY", gx, tape[1] - 14)
        art.caption(cv, "4 BEATS", gx + TAPE_W, tape[1] - 14, anchor="rs", a=0.7, size=9, tracking=3)
        art.well(cv, tape, r=12, pad=6)
        tx, ty, tw, th = tape
        amp = tape_wave(tw, th)
        n = len(amp)
        k = np.clip(((x - tx) / tw * n).astype(int), 0, n - 1)
        inside = (x >= tx) & (x < tx + tw) & (y >= ty) & (y < ty + th)
        mid = ty + th / 2
        bar = cov(np.abs(y - mid) - amp[k] * (th / 2 - 6)) * cov(np.abs(((x - tx) % 2.0) - 0.75) - 0.5) * inside
        age = np.clip((x - tx) / tw, 0, 1)
        cv.over(bar, art.ramp(age) * 0.7 + 0.15, 0.35 + 0.45 * age)
        cv.over(cov(np.abs(y - mid) - 0.4) * inside, WHITE, 0.10)
        for b in range(5):
            bx = tx + b * tw / 4
            cv.over(cov(np.abs(x - bx) - 0.5) * (y > ty - 2) * (y < ty + th + 6), WHITE, 0.16 if 0 < b < 4 else 0.10)
            art.text(cv, "NOW" if b == 4 else f"-{4 - b}", "michroma", 8, bx, ty + th + 22, rgb(CAPTION), 0.7,
                     anchor="rs" if b == 4 else ("ls" if b == 0 else "ms"))

        art.spec_line(cv, gx, spec_y)
        art.caption(cv, "OUTPUT", meter[0], meter[1] - 14)
        art.pill(cv, meter)
        art.lens_well(cv, lens, "EDIT", rings=(0.5,))

    return Scene(viz, deco, (lens[0] + LENS / 2, lens[1] + LENS / 2), lone)


# --------------------------------------------------------------------------- radio curve


def pitch_mode_curve(choice, u):
    """Step: four repeats, each a step higher. Glide: one continuous bend, like tape."""
    u = np.asarray(u, np.float32)
    if choice == "Step":
        return 0.1 + 0.8 * np.minimum(np.floor(u * 4.0), 3.0) / 3.0
    return 0.1 + 0.8 * (np.exp(2.2 * u) - 1.0) / (np.exp(2.2) - 1.0)


SCENES["shard"] = scene_shard
CURVES["shard"] = pitch_mode_curve
PREVIEW_VIZ.update({"Viz Grid": (OFFSETS[1] + 5 + 0.5) / GRID_FRAMES, "Viz Slice": (1 + 4 + 0.5) / SLICE_FRAMES,
                    "Viz Event": (4 + 0.5) / EVENT_FRAMES})
