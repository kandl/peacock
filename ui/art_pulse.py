"""Pulse's visualisation panel: the 32-step grid, its playhead and the gate shutter.

Registers itself in peacock_art's SCENES, ICONS, CURVES and PREVIEW_VIZ tables, which
peacock_skin.py imports before it plans a skin (see docs/DESIGN.md "Skin contract").

What moves, and what it is bound to:

| Element | Parameter | Frames |
|---|---|---|
| 32 step bars, one film strip per step | Step 1..32 (normal float params) | 32 |
| span bar above the grid, with an end bracket | Length | 32 |
| playhead beam and bead under the grid | Viz Step | 32 |
| shutter lens: blades, core glow and gain arc | Viz Gain | 32 |
| output meter | Viz Level | 32 |

The grid fills the panel, so the two panel widths (700 px on PULSE and PATTERN, 426 px on the
step pages) need their own strips for anything as wide as the grid; the file names carry the
width so one plugin never gets two strips of the same name at different sizes. The lens and the
meter are the same size on every page and are drawn once.
"""
from __future__ import annotations

import numpy as np

from peacock_art import CAPTION, CURVES, ICONS, NAVY_BOT, PREVIEW_VIZ, SCENES, VALUE, Scene, Viz
from peacock_raster import (BLACK, KNOB_SWEEP, WHITE, Canvas, ang, arc_span, cov, grid, polar, ramp, rgb,
                            sd_arc, sd_capsule, sd_polyline, sd_rect, smooth)

CELLS = 32                  # steps in the grid
TINTS = 8                   # colour steps across the grid (one strip per tint, four cells each)
CELL_H = 96                 # height of a step bar
SPAN_H = 18                 # the Length bar above the grid
HEAD_H = 36                 # the playhead band below it
HEAD_LIFT = 10              # how far the band reaches up into the grid, so the beam touches a cell
LENS = 160                  # the gate shutter
METER = (300, 24)


# --------------------------------------------------------------------------- film strips


def step_cell(art, t, tint, w, h):
    """One step: a socket with a bar of height t, coloured by where the step sits in the bar."""
    cv = Canvas(w, h)
    x, y = cv.grid()
    col = art.ramp(np.float32((tint + 0.5) / TINTS))
    bw = max(w - 6, 5)
    bx = (w - bw) / 2
    socket = sd_rect(x, y, (bx, 3, bw, h - 6), min(bw / 2, 4))
    cv.over(cov(socket), BLACK, 0.32)
    cv.over(cov(np.abs(socket + 0.8) - 0.6), WHITE, 0.07)
    base = h - 5
    top = base - max(t, 0.014) * (h - 13)
    inner = sd_rect(x, y, (bx + 1, top, bw - 2, base - top), min((bw - 2) / 2, 3.5))
    m = cov(inner)
    cv.glow(m, col, 4, 0.25 + 0.55 * t)
    cv.over(m * (0.5 + 0.5 * smooth(base, top, y)), col * 0.68 + 0.14, 0.95)
    cap = cov(np.abs(y - top - 1.0) - 1.1) * cov(np.abs(x - w / 2) - (bw - 2) / 2)
    cv.glow(cap, col, 3, 1.1)
    cv.over(cap, col * 0.25 + 0.75)
    return cv


def span_bar(art, length, w, h):
    """Length: an iridescent span over the steps that play, with a bracket at the last one."""
    cv = Canvas(w, h)
    x, y = cv.grid()
    cw = w / CELLS
    end = min(length * cw, w - 1.0)
    mid = h / 2
    col = art.ramp(np.clip(x / w, 0, 1))
    live = cov(sd_rect(x, y, (1, mid - 1.5, max(end - 2, 1), 3), 1.5))
    cv.glow(live, col, 4, 0.8)
    cv.over(live, col * 0.65 + 0.3)
    dashed = cov(sd_rect(x, y, (end + 2, mid - 0.5, max(w - end - 3, 0), 1), 0.5))
    cv.over(dashed * (np.floor((x - end) / 7) % 2 == 0), WHITE, 0.14)
    bracket = sd_capsule(x, y, end, 2.5, end, h - 2.5, 1.1)
    flag = sd_capsule(x, y, end, 3.5, end - 7, 3.5, 1.1)
    m = cov(np.minimum(bracket, flag))
    cv.glow(m, art.key, 4, 1.1)
    cv.over(m, WHITE, 0.92)
    return cv


def playhead(art, cell, w, h):
    """Viz Step: a beam on the step that plays, a bead on the rail and a trail behind it."""
    cv = Canvas(w, h)
    x, y = cv.grid()
    cw = w / CELLS
    cx = (cell + 0.5) * cw
    rail = h - 9.0
    # a soft column of light on the step that plays, reaching up into the grid
    cv.add(np.exp(-((x - cx) / (0.75 * cw + 2.0)) ** 2) * np.exp(-((y - h) / (h * 0.9)) ** 2),
           art.key, 0.45)
    tw, th, ty = 6.5, 10.0, HEAD_LIFT + 1.0
    tri = np.maximum(np.maximum((np.abs(x - cx) - tw * (y - ty) / th) * (th / np.hypot(tw, th)),
                                y - (ty + th)), ty - y)
    mark = cov(tri)
    cv.glow(mark, art.key, 5, 1.3)
    cv.over(mark, WHITE)
    beam = cov(sd_capsule(x, y, cx, ty + th, cx, rail - 5.0, 1.0))
    cv.glow(beam, art.key, 4, 0.9)
    cv.over(beam, WHITE, 0.8)
    trail = np.exp(-(cx - x) / (2.6 * cw)) * (x < cx) * np.exp(-((y - rail) / 3.5) ** 2)
    cv.add(trail, art.ramp(np.clip(x / w, 0, 1)), 0.6)
    bead = cov(np.hypot(x - cx, y - rail) - 4.2)
    cv.glow(bead, art.key, 5, 1.3)
    cv.over(bead, WHITE)
    return cv


def gate_lens(art, t, S):
    """Viz Gain: a shutter whose blades open with the gate, round a core that lights with it."""
    cv = Canvas(S, S)
    x, y = grid(S, S, S / 2, S / 2)
    r, a = np.hypot(x, y), ang(x, y)
    R = S / 2 - 8
    inside = cov(r - R)
    cv.over(inside, ramp(np.clip((y + R) / (2 * R), 0, 1), [(0, "ff122a5e"), (1, "ff04091a")]), 0.88)

    # light through the slit: a bright band across the open part, brightest at the centre
    opening = R * 0.88 * t
    slit = inside * np.exp(-((y / (opening + 1.5)) ** 2)) * np.exp(-((r / (R * 0.95)) ** 2))
    cv.add(slit, art.ramp(np.clip((x + R) / (2 * R), 0, 1)), 0.30 + 0.55 * t)
    cv.add(np.exp(-(r / (R * (0.10 + 0.34 * t))) ** 2), art.key, 0.25 + 0.75 * t)

    # two glass blades, closing on the centre line
    blade = cov(np.maximum(opening - np.abs(y), r - R))
    cv.over(blade, ramp(np.clip((np.abs(y) - opening) / (R * 0.9), 0, 1),
                        [(0, "ff1b2a5c"), (1, "ff070d22")]), 0.94)
    edge = cov(np.abs(np.abs(y) - opening) - 0.8) * cov(r - R + 1.0)
    cv.glow(edge, art.ramp(np.clip((x + R) / (2 * R), 0, 1)), 3, 0.7)
    cv.over(edge, WHITE, 0.55)
    for s in (-1, 1):
        rib = cov(np.abs(np.abs(y) - (opening + R * 0.28)) - 0.5) * (np.sign(y) == s) * cov(r - R * 0.92)
        cv.over(rib, WHITE, 0.07)

    # the gain arc on the rim, read like a knob
    a0, a1 = arc_span(t, False)
    if a1 - a0 > 1e-3:
        arc = cov(sd_arc(x, y, R - 3.0, 4.5, a0, a1))
        hue = art.ramp(np.clip((a + KNOB_SWEEP) / (2 * KNOB_SWEEP), 0, 1))
        cv.glow(arc, hue, 4, 0.9)
        cv.over(arc, hue * 0.75 + 0.25)
    cv.over(cov(np.abs(r - R) - 1.0), WHITE, 0.22)
    cv.add(np.exp(-((r - R + 2.5) / 2.5) ** 2), art.ramp(np.clip((ang(x, y) + np.pi) / (2 * np.pi), 0, 1)), 0.5)
    cv.add(np.exp(-((r - R * 0.9) / 3.0) ** 2) * np.exp(-((ang(x, y) + 0.9) / 0.42) ** 2), WHITE, 0.35)
    return cv


# --------------------------------------------------------------------------- the scene


def scene_pulse(art, panel):
    px, py, pw, ph = panel
    wide = pw > 600
    cw = 20 if wide else 11
    gw = cw * CELLS
    gx = px + (30 if wide else int(round((pw - gw) / 2)))
    gy = py + 168
    grid_rect = (gx, gy, gw, CELL_H)
    span = (gx, gy - 26, gw, SPAN_H)
    head = (gx, gy + CELL_H - HEAD_LIFT, gw, HEAD_H)
    # The lens and the meter keep one size and one stacking on both panels, so they are drawn
    # once for the whole plugin. On the wide panel they stay left, clear of the Q-Link sidebar
    # (which can cover anything right of x 1025).
    lens = ((gx if wide else px + int(round((pw - LENS) / 2))), py + 322, LENS, LENS)
    meter = ((gx if wide else px + int(round((pw - METER[0]) / 2))), py + 540, *METER)
    spec_y = py + ph - 28

    viz = tuple(
        Viz(f"step_{k // (CELLS // TINTS)}_{cw}.png", f"Step {k + 1}", 32,
            (gx + k * cw, gy, cw, CELL_H),
            lambda f, t=k // (CELLS // TINTS): step_cell(art, f / 31, t, cw, CELL_H))
        for k in range(CELLS)
    ) + (
        Viz(f"span_{gw}.png", "Length", 32, span, lambda f: span_bar(art, f + 1, gw, SPAN_H)),
        Viz(f"playhead_{gw}.png", "Viz Step", 32, head, lambda f: playhead(art, f, gw, HEAD_H)),
        Viz("gate_lens.png", "Viz Gain", 32, lens, lambda f: gate_lens(art, f / 31, LENS)),
        Viz("viz_level.png", "Viz Level", 32, meter, lambda f: art.level(f / 31, *METER)),
    )

    def deco(cv):
        art.brand(cv, panel)
        x, y = cv.grid()
        art.well(cv, grid_rect, r=14, pad=8)
        # beat lines every four steps, and the floor the bars stand on
        for k in range(4, CELLS, 4):
            bx = gx + k * cw
            cv.over(cov(np.abs(x - bx) - 0.5) * (y > gy - 2) * (y < gy + CELL_H + 2), WHITE, 0.13)
        cv.over(cov(np.abs(y - gy - CELL_H - 1) - 0.5) * (x > gx) * (x < gx + gw), WHITE, 0.16)
        # the playhead's rail, with a step number under every beat
        rail = head[1] + HEAD_H - 9.0
        for k in range(0, CELLS, 4):
            art.text(cv, f"{k + 1}", "michroma", 8, gx + (k + 0.5) * cw, rail + 20, rgb(CAPTION), 0.7,
                     anchor="ms")
        cv.over(cov(np.abs(y - rail) - 0.5) * (x > gx) * (x < gx + gw), WHITE, 0.12)
        for k in range(CELLS + 1):
            tx = gx + k * cw
            cv.over(cov(np.abs(x - tx) - 0.5) * (np.abs(y - rail) < (4 if k % 4 == 0 else 2)), WHITE, 0.22)
        art.caption(cv, "32-STEP PATTERN", gx, span[1] - 12)
        art.caption(cv, "LENGTH", gx + gw, span[1] - 12, anchor="rs", a=0.7, size=9, tracking=3)
        art.lens_well(cv, lens, "GATE", rings=(0.5,))
        art.caption(cv, "OUTPUT", meter[0], meter[1] - 14)
        art.pill(cv, meter)
        art.spec_line(cv, gx, spec_y)
    return Scene(viz, deco, (lens[0] + LENS / 2, lens[1] + LENS / 2))


# --------------------------------------------------------------------------- icon and radio curve


def write_icon(cx, cy):
    """Write: a pattern dropped into the row of steps."""
    lines = [[(cx - 15, cy + 4), (cx - 15, cy + 13), (cx + 15, cy + 13), (cx + 15, cy + 4)],
             [(cx, cy - 15), (cx, cy + 2)],
             [(cx - 6, cy - 4), (cx, cy + 2), (cx + 6, cy - 4)]]
    for k in (-10, -5, 5, 10):
        lines.append([(cx + k, cy + 13), (cx + k, cy + 13 - (6 if k % 10 == 0 else 3))])
    return lines


def mode_curve(choice, u):
    """Gate: two open windows. Duck: two dips that recover. Both over two steps of u."""
    u = np.asarray(u, np.float32)
    phi = (u * 2.0) % 1.0
    if choice == "Gate":
        gate, edge = 0.62, 0.09
        rise = np.clip(phi / edge, 0, 1)
        fall = np.clip((gate - phi) / edge, 0, 1)
        return 0.06 + 0.94 * (0.5 - 0.5 * np.cos(np.pi * np.minimum(rise, fall)))
    t = np.clip(phi / 0.55, 0, 1)
    return 0.06 + 0.94 * (1.0 - np.exp(-4.0 * t)) / (1.0 - np.exp(-4.0))


SCENES["pulse"] = scene_pulse
ICONS["write"] = write_icon
CURVES["pm"] = mode_curve
PREVIEW_VIZ.update({"Viz Step": (6 + 0.5) / 32, "Viz Gain": 0.78, "Viz Level": 0.62})
