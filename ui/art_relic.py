"""Relic's visualisation panel: a loop of tape stretched between two guides. The top run is the
whole loop laid out from its start (left) to its end (right): its oxide darkens and flakes as
the tape ages, its dropouts show as gaps where the oxide has gone, and the play head travels
along it once a pass. The return run and the wraps round the guides are the same tape in the
shadow under the deck.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

The film strips (an Image follows one parameter each):

  relic_oxide.png   bound to Viz Wear       the top run's oxide at the tape's age, fresh (glossy
                                            amber) to worn (dark, matte, flaking)
  relic_gap.png     bound to Viz Drop 1..6  one dropout: frame 0 none, frames 1..32 a gap at
                                            the place (frame - 1) / 31 along the loop (Viz Drop
                                            = (1 + 31 x place) / 32). All six Images share the
                                            strip and the rect, so they cost one strip
  relic_head.png    bound to Viz Pos        the play head on the loop, a cycle of 32 places
  viz_level.png     bound to Viz Input      the input's peak onto the tape

Memory: the oxide is 16 frames of 420 x 36 (0.9 MiB), the gap 33 of the same (1.9 MiB), the
head 32 of 444 x 80 (4.3 MiB), the meter 32 of 300 x 24 (0.9 MiB).
"""
from __future__ import annotations

import math

import numpy as np

import peacock_art
from peacock_art import CAPTION, Scene, Viz
from peacock_raster import BLACK, WHITE, Canvas, blur, cov, rgb, sd_capsule, sd_rect, smooth

RUN = (420, 36)               # the top run: the loop from start to end
TAPE = 26.0                   # the tape's width inside the run's strip
EDGE = (RUN[1] - TAPE) / 2    # room for the tape's shadow and glow
WEAR_FRAMES = 16
GAP_FRAMES = 33               # none, then 32 places
POS_FRAMES = 32
HEAD_X, HEAD_TOP = 12, 40     # the head strip reaches this far past the run, and above it
HEAD = (RUN[0] + 2 * HEAD_X, RUN[1] + HEAD_TOP + 4)
R = 64                        # the guides: the tape's centre line wraps them at this radius
METER = (300, 24)
SLOT = (262, 141)             # the lone Mix slot (peacock_art's COL_W x SLOT_H)
FLAKES = 110

FRESH, WORN = rgb("ff8a6a4a"), rgb("ff3c271c")   # FRESH is the key; both follow the new ramp down
FILM = rgb("ff2b333a")        # the base film where the oxide has gone (the ramp's cold end, darker)
FILM_LIT = rgb("ff8d9aa3")


# ---------------------------------------------------------------- the tape


def _field(x, y, seed, scale):
    """A smooth fixed field in 0..1 (a few crossed sines): where the tape wears first."""
    rng = np.random.default_rng(seed)
    acc = np.zeros_like(x)
    for _ in range(5):
        fx, fy = rng.uniform(0.4, 1.0) / scale, rng.uniform(0.6, 1.6) / scale
        acc += np.sin(fx * x + rng.uniform(0, 6.3)) * np.sin(fy * y + rng.uniform(0, 6.3))
    return np.clip(0.5 + acc / 4.0, 0.0, 1.0)


def _flakes():
    """Where the oxide flakes off: a fixed place and an age to appear at, so a worn frame keeps
    every flake of a fresher one."""
    rng = np.random.default_rng(31)
    return [(rng.uniform(4, RUN[0] - 4), rng.uniform(EDGE + 3, EDGE + TAPE - 3), rng.uniform(0.9, 2.6),
             rng.uniform(1.4, 3.2), 0.12 + 0.88 * rng.uniform(0, 1) ** 0.8) for _ in range(FLAKES)]


FLAKE_LIST = _flakes()


def oxide_colour(art, x, y, u):
    """The oxide at age u on a straight run whose tape starts at y = EDGE: fresh amber with a
    gloss and a thin-film sheen, darkening, losing its gloss and going patchy as it ages."""
    a = float(u) ** 0.8
    col = FRESH[None, None, :] * (1 - a) + WORN[None, None, :] * a
    grey = col.mean(axis=-1, keepdims=True)
    col = col + (grey - col) * 0.45 * float(u)
    ty = y - EDGE
    col = col * (1.0 + 0.05 * np.sin(2 * np.pi * ty / 2.6))[..., None]          # the coating's grain
    patch = _field(x, y, 7, 9.0)
    col = col * (1.0 - 0.42 * float(u) * smooth(0.35, 0.9, patch))[..., None]    # wear comes in patches
    gloss = np.exp(-((ty - TAPE * 0.3) / 3.2) ** 2) * (1.0 - float(u)) ** 1.5
    col = col + WHITE * (0.2 * gloss)[..., None]
    sheen = art.ramp(np.clip(x / RUN[0], 0, 1))
    col = col + sheen * (0.09 * (1.0 - float(u)) * np.exp(-((ty - TAPE * 0.55) / 5.0) ** 2))[..., None]
    return col


def oxide_frame(art, u):
    """The top run at age u."""
    w, h = RUN
    cv = Canvas(w, h)
    x, y = cv.grid()
    band = cov(np.abs(y - h / 2) - TAPE / 2)
    # Worn edges: the tape's sides fray, more where it has worn most.
    fray = _field(x, y * 0.2, 13, 3.0)
    edge_d = TAPE / 2 - np.abs(y - h / 2)
    band = band * np.clip(edge_d / np.maximum(0.6, 3.5 * float(u) * fray), 0, 1) if u > 0 else band
    cv.over(blur(band, 3) * smooth(0, 6, y), BLACK, 0.45)
    cv.over(band, oxide_colour(art, x, y, u))
    # The flakes born by this age: base film showing through, its rim catching the light.
    for fx, fy, sh, sw, birth in FLAKE_LIST:
        if u < birth:
            continue
        grow = smooth(birth, birth + 0.12, u)
        d = np.hypot((x - fx) / (sw * (0.6 + 0.4 * grow)), (y - fy) / sh) - 1.0
        m = cov(d * sh) * band
        cv.over(m, FILM, 0.92 * grow)
        cv.over(cov(np.abs(d * sh + 0.3) - 0.35) * band, FILM_LIT, 0.14 * grow)
    # The tape's edges.
    cv.over(cov(np.abs(y - (h / 2 - TAPE / 2 + 0.6)) - 0.5) * smooth(0, 4, x) * smooth(w, w - 4, x), WHITE,
            0.22 * (1.0 - 0.6 * float(u)))
    cv.over(cov(np.abs(y - (h / 2 + TAPE / 2 - 0.6)) - 0.5) * band, BLACK, 0.35)
    return cv


def gap_frame(art, f):
    """Frame 0: no dropout. Frame f: the oxide gone over a short stretch at (f - 1) / 31 of the
    loop, ragged at its ends, the bare film glinting, a faint glow of the key around it."""
    w, h = RUN
    cv = Canvas(w, h)
    if f == 0:
        return cv
    x, y = cv.grid()
    gx = (f - 1) / (GAP_FRAMES - 2) * w
    band = cov(np.abs(y - h / 2) - TAPE / 2 + 0.4)
    # Torn ends: each side wanders slowly across the tape's width, its own way.
    left = gx - 6.5 - 2.0 * np.sin(0.42 * y + 1.3 * f) - 1.0 * np.sin(0.97 * y + 0.7 * f)
    right = gx + 6.5 + 2.0 * np.sin(0.37 * y + 2.1 * f) + 1.0 * np.sin(1.11 * y + 0.4 * f)
    d = np.maximum(left - x, x - right)
    m = cov(d) * band
    cv.glow(m, art.key, 6, 0.45)
    cv.over(m, FILM, 0.96)
    cv.add(m * np.exp(-((y - h / 2 + 4) / 3.5) ** 2), FILM_LIT, 0.22)
    cv.over(cov(np.abs(d + 0.6) - 0.6) * band, art.key * 0.5 + 0.5, 0.35)
    return cv


def head_frame(art, phase):
    """The play head at `phase` of the loop: a light through the tape, the head above it on its
    rail, and the trail of the last few cells it read."""
    w, h = HEAD
    cv = Canvas(w, h)
    x, y = cv.grid()
    hx = HEAD_X + phase * RUN[0]
    ty0, ty1 = HEAD_TOP + EDGE, HEAD_TOP + EDGE + TAPE
    on_tape = smooth(ty0 - 1, ty0 + 2, y) * smooth(ty1 + 1, ty1 - 2, y)
    behind = np.clip((hx - x) / 54.0, 0, 1)
    cv.add(on_tape * (x <= hx) * (1 - behind) ** 2 * (x >= HEAD_X), art.key, 0.22)
    cv.add(on_tape * np.exp(-((x - hx) / 7.0) ** 2), art.key, 0.55)
    line = cov(sd_capsule(x, y, hx, 18, hx, ty1 + 3, 0.9))
    cv.glow(line, art.key, 4, 1.0)
    cv.over(line, WHITE, 0.9)
    body = sd_rect(x, y, (hx - 11, 6, 22, 14), 4)
    cv.over(blur(cov(body), 2.5), BLACK, 0.5)
    cv.over(cov(body), rgb("ff1a2446"))
    cv.over(cov(np.abs(body + 0.6) - 0.6), WHITE, 0.3)
    gap = cov(sd_capsule(x, y, hx - 6, 13, hx + 6, 13, 0.8))
    cv.glow(gap, art.key, 3, 1.1)
    cv.over(gap, art.key * 0.5 + 0.5)
    return cv


# ---------------------------------------------------------------- the deck (static)


def draw_deck(art, cv, run_x, run_y):
    """The guides, the tape round them and the return run under the deck, the head's rail and
    its ruler, in page coordinates."""
    x, y = cv.grid()
    yc = run_y + RUN[1] / 2
    cx0, cx1, cy = run_x, run_x + RUN[0], yc + R
    shade = oxide_colour(art, x - run_x, y - (cy + R) + RUN[1] / 2, 0.3) * 0.42

    # The return run and the wraps: the same tape, dimmer.
    ret = cov(np.abs(y - (cy + R)) - TAPE / 2) * (x >= cx0) * (x <= cx1)
    rr0, rr1 = np.hypot(x - cx0, y - cy), np.hypot(x - cx1, y - cy)
    wrap = cov(np.abs(rr0 - R) - TAPE / 2) * (x < cx0) + cov(np.abs(rr1 - R) - TAPE / 2) * (x > cx1)
    tape = np.clip(ret + wrap, 0, 1)
    cv.over(blur(tape, 4), BLACK, 0.4)
    cv.over(tape, shade)
    cv.over(cov(np.abs(rr0 - (R + TAPE / 2 - 0.6)) - 0.5) * (x < cx0), WHITE, 0.1)
    cv.over(cov(np.abs(rr1 - (R + TAPE / 2 - 0.6)) - 0.5) * (x > cx1), WHITE, 0.1)

    # The guides, end on: a dark drum, a lit rim, a hub with three holes.
    rg = R - TAPE / 2 - 2
    for gx in (cx0, cx1):
        r = np.hypot(x - gx, y - cy)
        a = np.arctan2(y - cy, x - gx)
        disc = cov(r - rg)
        cv.over(disc, (rgb("ff1d2a52") * (1 - smooth(-rg, rg, y - cy))[..., None]
                       + rgb("ff0a1026") * smooth(-rg, rg, y - cy)[..., None]))
        cv.over(cov(np.abs(r - rg + 1.2) - 0.8), WHITE, 0.16)
        cv.add(cov(np.abs(r - rg + 3.5) - 1.0) * np.exp(-((a + 2.3) / 0.6) ** 2), WHITE, 0.25)
        cv.glow(cov(np.abs(r - rg + 1.2) - 0.8), art.key, 6, 0.18)
        for k in range(3):
            t = k * 2 * math.pi / 3 + 0.4
            hole = cov(np.hypot(x - gx - 24 * math.cos(t), y - cy - 24 * math.sin(t)) - 7)
            cv.over(hole, rgb("ff050916"), 0.9)
            cv.over(cov(np.abs(np.hypot(x - gx - 24 * math.cos(t), y - cy - 24 * math.sin(t)) - 7) - 0.5),
                    WHITE, 0.08)
        hub = cov(r - 9)
        cv.over(hub, rgb("ff2b3a6e"))
        cv.over(cov(np.abs(r - 9) - 0.6), WHITE, 0.3)
        cv.over(cov(r - 3), art.key * 0.6 + 0.4, 0.8)

    # The head's rail over the top run, and the loop's ruler on it: sixteenths, every fourth
    # longer (a one-bar loop's beats).
    rail_y = run_y - 22
    cv.over(cov(np.abs(y - rail_y) - 0.6) * (x > cx0 - 6) * (x < cx1 + 6), WHITE, 0.12)
    for k in range(17):
        tx = cx0 + RUN[0] * k / 16
        tall = 7 if k % 4 == 0 else 3.5
        cv.over(cov(sd_capsule(x, y, tx, rail_y - tall, tx, rail_y, 0.5)), WHITE, 0.3 if k % 4 == 0 else 0.16)
    # The top run's own shadow, so the strip lands on the deck.
    cv.over(blur(cov(np.abs(y - yc) - TAPE / 2) * (x >= cx0) * (x <= cx1), 4), BLACK, 0.35)


# ---------------------------------------------------------------- the Record radio and the buttons


def record_curve(which, u):
    """CURVES["rlc"]: Always is an echo train that dies away (Feedback keeps part of each pass);
    Capture one take, then that loop again and again; Hold every pass the same loop, wearing."""
    u = np.asarray(u, np.float32)

    def spike(c, hgt, wid=0.032):
        return hgt * np.exp(-((u - c) / wid) ** 2)

    if which == "Always":
        return 0.06 + sum(spike(c, hh) for c, hh in zip((0.1, 0.36, 0.62, 0.88), (0.9, 0.54, 0.32, 0.19)))
    if which == "Capture":
        take = 0.62 * smooth(0.03, 0.07, u) * (1 - smooth(0.27, 0.31, u))
        return 0.06 + take + sum(spike(c, 0.8) for c in (0.48, 0.68, 0.88))
    return 0.06 + sum(spike(c, hh, wd) for c, hh, wd in
                      zip((0.1, 0.36, 0.62, 0.88), (0.82, 0.74, 0.66, 0.58), (0.028, 0.036, 0.046, 0.058)))


def _circle(cx, cy, r, a0=0.0, a1=2 * math.pi, n=40):
    return [(cx + r * math.cos(t), cy + r * math.sin(t)) for t in np.linspace(a0, a1, n)]


def capture_icon(cx, cy):
    """ICONS["rlcapture"]: a loop with a record dot: record one loop."""
    a1 = math.radians(300)
    loop = _circle(cx, cy, 13, math.radians(-60), a1)
    ex, ey = loop[-1]
    tx, ty = -math.sin(a1), math.cos(a1)            # the direction the loop runs at its end
    nx, ny = math.cos(a1), math.sin(a1)
    head = [(ex - 6 * tx + 4 * nx, ey - 6 * ty + 4 * ny), (ex, ey), (ex - 6 * tx - 4 * nx, ey - 6 * ty - 4 * ny)]
    return [loop, head, _circle(cx, cy, 4.2, n=20)]


def restore_icon(cx, cy):
    """ICONS["rlrestore"]: a fresh reel, three spokes' holes and a glint."""
    lines = [_circle(cx - 2, cy + 2, 12.5)]
    for k in range(3):
        t = k * 2 * math.pi / 3 - math.pi / 2
        lines.append(_circle(cx - 2 + 6.5 * math.cos(t), cy + 2 + 6.5 * math.sin(t), 2.4, n=14))
    sx, sy = cx + 12, cy - 11
    lines.append([(sx - 5, sy), (sx + 5, sy)])
    lines.append([(sx, sy - 5), (sx, sy + 5)])
    return lines


# ---------------------------------------------------------------- the panel


def scene(art, panel):
    px, py, pw, ph = panel
    run_x = px + (pw - RUN[0]) // 2
    run_y = py + 168
    run = (run_x, run_y, *RUN)
    head = (run_x - HEAD_X, run_y - HEAD_TOP, *HEAD)
    lone = (px + 22, py + ph - 22 - SLOT[1])
    right = lone[0] + SLOT[0]
    meter = (right + (px + pw - right - METER[0]) // 2, lone[1] + 62, *METER)
    viz = (
        Viz("relic_oxide.png", "Viz Wear", WEAR_FRAMES, run, lambda k: oxide_frame(art, k / (WEAR_FRAMES - 1))),
        *(Viz("relic_gap.png", f"Viz Drop {n}", GAP_FRAMES, run, lambda k: gap_frame(art, k)) for n in range(1, 7)),
        # k / POS_FRAMES: the place is a cycle, so the last frame is one step before the first.
        Viz("relic_head.png", "Viz Pos", POS_FRAMES, head, lambda k: head_frame(art, k / POS_FRAMES)),
        Viz("viz_level.png", "Viz Input", 32, meter, lambda k: art.level(k / 31, *METER)),
    )
    well = (run_x - R - TAPE / 2 - 14, run_y - 44, RUN[0] + 2 * R + TAPE + 28, RUN[1] / 2 + 2 * R + TAPE / 2 + 58)

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, well, r=18, pad=10)
        art.caption(cv, "LOOP", well[0], well[1] - 20)
        art.text(cv, "START TO END  ·  THE OXIDE AS IT WEARS", "grotesk:Medium", 10, well[0] + well[2],
                 well[1] - 20, rgb(CAPTION), 0.6, tracking=4, anchor="rs")
        draw_deck(art, cv, run_x, run_y)
        art.spec_line(cv, well[0], well[1] + well[3] + 44)
        art.caption(cv, "INPUT", meter[0], meter[1] - 14)
        art.pill(cv, meter)

    return Scene(viz, deco, (run_x + RUN[0] / 2, run_y + RUN[1] / 2 + R), lone=lone)


peacock_art.SCENES["relic"] = scene
peacock_art.CURVES["rlc"] = record_curve
peacock_art.ICONS["rlcapture"] = capture_icon
peacock_art.ICONS["rlrestore"] = restore_icon
peacock_art.PREVIEW_VIZ.update({"Viz Wear": 0.42, "Viz Drop 1": (1 + 31 * 0.17) / 32, "Viz Drop 2": (1 + 31 * 0.58) / 32,
                                "Viz Drop 3": (1 + 31 * 0.83) / 32, "Viz Drop 4": 0.0, "Viz Drop 5": 0.0,
                                "Viz Drop 6": 0.0})
