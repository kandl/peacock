"""Orbit's visualisation panel: the current algorithm as an orbital diagram, each operator lit
by its own envelope, and under it the sounding voices and the output level.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

The diagram reads from the middle out. The sun in the middle is the voice's output. Carriers
sit on the inner orbit with a spoke into the sun; modulators orbit further out, one ring per
step away from a carrier, with a curved path into what they modulate. D carries a small loop:
its self-feedback.

Film strips (an Image follows one parameter each):

  orbit_algo.png       bound to Algorithm   the rings, paths, spokes and unlit nodes, one frame
                                            per algorithm, with its number, name and graph
  orbit_node_a..d.png  bound to Viz Env X   the light on one operator's node, 16 steps of its
                                            envelope. Each algorithm puts the node elsewhere,
                                            so every algorithm has its own four Images of the
                                            same four files, shown only while Algorithm is that
                                            algorithm (IndexedEnabling, as Plume's wave bars)
  orbit_voices.png     bound to Viz Voices  eight beads, one per sounding voice
  viz_level.png        bound to Viz Level   the output meter

The node files are shared by all eight algorithms, so the lights cost 4 x 16 small frames
rather than 32 strips.
"""
from __future__ import annotations

import math

import numpy as np

import peacock_art
from peacock_art import CAPTION, VALUE, Scene, Viz
from peacock_raster import WHITE, Canvas, cov, rgb, sd_capsule, sd_polyline, smooth

HERO = (366, 366)
NODE = 64                      # a node light's square
NODE_R = 16.0                  # a node's disc
ENV_FRAMES = 16
VOICES = (172, 24)
LEVEL = (172, 24)
RINGS = (50.0, 102.0, 150.0)   # inner orbit (carriers), then one ring per step outwards

ALGOS = ("Stack", "Pair", "Fork", "Twins", "Crown", "Trio", "Tower", "Organ")
OPS = "ABCD"
HUE = {"A": 0.08, "B": 0.36, "C": 0.64, "D": 0.92}     # each operator's place on the ramp

# Per algorithm: the paths X->Y, and each operator's (ring, angle in degrees clockwise from 12
# o'clock). Carriers on ring 0; a modulator one ring further out than what it feeds and 30 to
# 45 degrees round from it, so every path is at least 34 px between the nodes and the chains
# wind outwards like spiral arms.
LAYOUT = {
    "Stack": ([("D", "C"), ("C", "B"), ("B", "A")],
              {"A": (0, 180), "B": (1, 225), "C": (2, 262), "D": (2, 312)}),
    "Pair": ([("C", "B"), ("D", "B"), ("B", "A")],
             {"A": (0, 180), "B": (1, 225), "C": (2, 195), "D": (2, 255)}),
    "Fork": ([("D", "C"), ("C", "A"), ("B", "A")],
             {"A": (0, 180), "B": (1, 135), "C": (1, 225), "D": (2, 255)}),
    "Twins": ([("D", "C"), ("B", "A")],
              {"A": (0, 270), "B": (1, 225), "C": (0, 90), "D": (1, 45)}),
    "Crown": ([("D", "A"), ("D", "B"), ("D", "C")],
              {"A": (0, 270), "B": (0, 0), "C": (0, 90), "D": (2, 0)}),
    "Trio": ([("D", "C")],
             {"A": (0, 240), "B": (0, 0), "C": (0, 120), "D": (1, 165)}),
    "Tower": ([("D", "C"), ("C", "B")],
              {"A": (0, 270), "B": (0, 90), "C": (1, 135), "D": (2, 165)}),
    "Organ": ([], {"A": (0, 315), "B": (0, 45), "C": (0, 135), "D": (0, 225)}),
}


def carriers(algo):
    edges, _ = LAYOUT[algo]
    return [op for op in OPS if not any(a == op for a, _ in edges)]


def node_xy(algo, op):
    """Node centre relative to the hero's centre."""
    ring, deg = LAYOUT[algo][1][op]
    a = math.radians(deg)
    r = RINGS[ring]
    return r * math.sin(a), -r * math.cos(a)


def op_col(art, op):
    return art.ramp(np.float32(HUE[op]))


def graph_text(algo):
    edges, _ = LAYOUT[algo]
    if not edges:
        return "NO MODULATION"
    # Chains read left to right: D>C>B>A rather than D>C C>B B>A.
    out, used = [], set()
    for a, b in edges:
        if (a, b) in used:
            continue
        chain = [a, b]
        used.add((a, b))
        while True:
            nxt = [(p, q) for p, q in edges if p == chain[-1] and (p, q) not in used]
            if len(nxt) != 1 or len([1 for p, _ in edges if p == chain[-1]]) != 1:
                break
            used.add(nxt[0])
            chain.append(nxt[0][1])
        out.append(">".join(chain))
    return "  ".join(out)


def path_points(p0, p1, bend, n=40):
    """A quadratic curve from p0 to p1, bowed sideways by `bend` px, trimmed to the node edges."""
    (x0, y0), (x1, y1) = p0, p1
    mx, my = (x0 + x1) / 2, (y0 + y1) / 2
    dx, dy = x1 - x0, y1 - y0
    ln = math.hypot(dx, dy) or 1.0
    cx, cy = mx - dy / ln * bend, my + dx / ln * bend
    t = np.linspace(0.0, 1.0, n)
    xs = (1 - t) ** 2 * x0 + 2 * (1 - t) * t * cx + t ** 2 * x1
    ys = (1 - t) ** 2 * y0 + 2 * (1 - t) * t * cy + t ** 2 * y1
    keep = (np.hypot(xs - x0, ys - y0) > NODE_R + 5) & (np.hypot(xs - x1, ys - y1) > NODE_R + 6)
    return list(zip(xs[keep], ys[keep]))


def algo_frame(art, k):
    """The orbital diagram of algorithm k with every node unlit."""
    algo = ALGOS[k]
    edges, places = LAYOUT[algo]
    car = carriers(algo)
    w, h = HERO
    cv = Canvas(w, h)
    x, y = cv.grid()
    cx, cy = w / 2, h / 2
    r = np.hypot(x - cx, y - cy)
    a = np.arctan2(x - cx, -(y - cy))

    # The orbits: faint rings with a fine tick crown, brighter where a node sits on them.
    used = {ring for ring, _ in places.values()}
    for i, R in enumerate(RINGS):
        ring = cov(np.abs(r - R) - 0.5)
        cv.over(ring, WHITE, 0.16 if i in used else 0.06)
        if i in used:
            ticks = cov(np.abs(np.sin(a * 36)) / 36 * r - 0.5) * (np.abs(r - R) < 3.0)
            cv.over(ticks, WHITE, 0.10)

    # The sun: the voice's output.
    core = cov(r - 10.0)
    cv.glow(core, art.key, 14, 0.8)
    cv.add(np.exp(-(r / 26.0) ** 2), art.key, 0.35)
    cv.over(core, art.key * 0.4 + 0.6, 0.95)
    cv.over(cov(np.abs(r - 15.0) - 0.6), WHITE, 0.25)

    pos = {op: (cx + node_xy(algo, op)[0], cy + node_xy(algo, op)[1]) for op in OPS}

    # Spokes: carriers into the sun.
    for op in car:
        px, py = pos[op]
        d = math.hypot(px - cx, py - cy)
        ux, uy = (px - cx) / d, (py - cy) / d
        s = cov(sd_capsule(x, y, cx + ux * 18, cy + uy * 18, px - ux * (NODE_R + 5), py - uy * (NODE_R + 5), 1.1))
        cv.glow(s, op_col(art, op), 4, 0.5)
        cv.over(s, op_col(art, op) * 0.5 + 0.5, 0.55)

    # Modulation paths, bowed so two paths into one node fan out, brightening into the target,
    # with an arrowhead where they arrive.
    for i, (src, dst) in enumerate(edges):
        siblings = [e for e in edges if e[1] == dst]
        j = siblings.index((src, dst))
        bend = (j - (len(siblings) - 1) / 2) * 26.0 + (10.0 if len(siblings) == 1 else 0.0)
        pts = path_points(pos[src], pos[dst], bend)
        if len(pts) < 2:
            continue
        d = sd_polyline(x, y, pts, 0.0)
        line = cov(d - 1.3)
        # Colour runs from the source's hue to the target's along the path.
        sx, sy = pos[src]
        tx, ty = pos[dst]
        span = max(math.hypot(tx - sx, ty - sy), 1.0)
        u = np.clip(((x - sx) * (tx - sx) + (y - sy) * (ty - sy)) / span ** 2, 0, 1)
        col = op_col(art, src)[None, None, :] * (1 - u[..., None]) + op_col(art, dst)[None, None, :] * u[..., None]
        cv.glow(line, col, 5, 0.7)
        cv.over(line, col * 0.55 + 0.45, 0.9)
        (ax, ay), (bx, by) = pts[-2], pts[-1]
        ln = math.hypot(bx - ax, by - ay) or 1.0
        ux, uy = (bx - ax) / ln, (by - ay) / ln
        head = [(bx - 8 * ux - 5 * uy, by - 8 * uy + 5 * ux), (bx + 1.5 * ux, by + 1.5 * uy),
                (bx - 8 * ux + 5 * uy, by - 8 * uy - 5 * ux)]
        arrow = cov(sd_polyline(x, y, head, 1.2))
        cv.over(arrow, op_col(art, dst) * 0.4 + 0.6, 0.95)

    # D's self-feedback: a small loop beside it, along its orbit (outwards would leave the
    # hero) and on the side away from what D modulates.
    dx, dy = pos["D"]
    ox, oy = dx - cx, dy - cy
    dl = math.hypot(ox, oy) or 1.0
    rx, ry = ox / dl, oy / dl
    tx, ty = -ry, rx                                   # clockwise along the orbit
    targets = [pos[b] for a, b in edges if a == "D"] or [(cx, cy)]
    ax_ = dx - sum(p[0] for p in targets) / len(targets)
    ay_ = dy - sum(p[1] for p in targets) / len(targets)
    side = -1.0 if ax_ * tx + ay_ * ty < -1e-3 else 1.0
    lx, ly = dx + side * tx * (NODE_R + 9), dy + side * ty * (NODE_R + 9)
    loop = cov(np.abs(np.hypot(x - lx, y - ly) - 8.0) - 0.9)
    loop *= np.hypot(x - dx, y - dy) > NODE_R + 2
    cv.glow(loop, op_col(art, "D"), 3, 0.6)
    cv.over(loop, op_col(art, "D") * 0.5 + 0.5, 0.8)

    # Nodes, unlit: a dark disc, a ring in the operator's colour (double for a carrier), the
    # letter.
    for op in OPS:
        px, py = pos[op]
        rr = np.hypot(x - px, y - py)
        col = op_col(art, op)
        cv.over(cov(rr - NODE_R - 3), rgb("ff050916"), 0.85)
        cv.over(cov(rr - NODE_R), rgb("ff101a3c"), 1.0)
        cv.over(cov(np.abs(rr - NODE_R) - 0.9), col, 0.75)
        if op in car:
            cv.over(cov(np.abs(rr - NODE_R - 5) - 0.6), col, 0.45)
        art.text(cv, op, "michroma", 13, px, py + 5.5, col * 0.5 + 0.5, 0.85, anchor="ms")

    # Number and name top left, the graph bottom right.
    art.text(cv, f"{k + 1:02d}", "michroma", 10, 12, 22, rgb(CAPTION), 0.8, tracking=2)
    art.text(cv, algo.upper(), "michroma", 13, 44, 22, rgb(VALUE), 0.95, tracking=3)
    art.text(cv, graph_text(algo), "grotesk:Medium", 11, w - 12, h - 12, rgb(CAPTION), 0.85, tracking=1.5,
             anchor="rs")
    car_text = "CARRIER " + car[0] if len(car) == 1 else "CARRIERS " + " ".join(car)
    art.text(cv, car_text, "grotesk:Medium", 11, 12, h - 12, rgb(CAPTION), 0.85, tracking=1.5)
    return cv


def node_frame(art, op, t):
    """The light on one node at envelope level t: a halo and a tint inside the ring, the letter
    brightening to white. Transparent at t = 0, so the unlit node shows through."""
    cv = Canvas(NODE, NODE)
    if t <= 0.0:
        return cv
    x, y = cv.grid()
    c = NODE / 2
    rr = np.hypot(x - c, y - c)
    col = op_col(art, op)
    halo = cov(rr - NODE_R - 1) * smooth(NODE_R - 6, NODE_R + 1, rr)
    cv.glow(cov(rr - NODE_R), col, 6, 0.9 * t)
    cv.add(halo, col, 0.5 * t)
    cv.add(cov(rr - NODE_R + 2) * np.exp(-(rr / 12.0) ** 2), col, 0.55 * t)
    cv.over(cov(np.abs(rr - NODE_R) - 1.1), col * 0.5 + 0.5, t)
    art.text(cv, op, "michroma", 13, c, c + 5.5, WHITE, 0.25 + 0.75 * t, anchor="ms")
    return cv


def voices_frame(art, n):
    """n of eight beads lit."""
    w, h = VOICES
    cv = Canvas(w, h)
    x, y = cv.grid()
    step = (w - 24) / 7
    for i in range(8):
        bx = 12 + i * step
        m = cov(np.hypot(x - bx, y - h / 2) - 5.0)
        if i < n:
            col = art.ramp(np.float32(0.1 + 0.8 * i / 7))
            cv.glow(m, col, 4, 1.0)
            cv.over(m, col * 0.5 + 0.5)
        else:
            cv.over(cov(np.abs(np.hypot(x - bx, y - h / 2) - 4.5) - 0.6), WHITE, 0.22)
    return cv


def filter_curve(which, u):
    """CURVES["of"]: the Filter radio. LP 24 falls twice as steeply as LP 12."""
    f = u * 4 - 2
    if which == "LP 24":
        c = 1 / (1 + (2 ** (2 * (f - 0.2))) ** 2)
    elif which == "LP 12":
        c = 1 / np.sqrt(1 + (2 ** (2 * (f - 0.2))) ** 2)
    elif which == "HP":
        c = 1 / np.sqrt(1 + (2 ** (-2 * (f + 0.2))) ** 2)
    else:
        c = 1 / np.sqrt(1 + (2.2 * f) ** 2)
    peak = {"LP 24": 0.25, "LP 12": 0.25, "HP": -0.25, "BP": 0.0}[which]
    c = c + 0.25 * np.exp(-((f - peak) / 0.18) ** 2)
    return c / c.max()


def env(u, t0, a=0.04, d=0.5):
    """An attack-decay bump starting at t0."""
    s = np.clip((u - t0) / a, 0, 1)
    return np.where(u < t0, 0.0, np.where(u < t0 + a, s, np.exp(-(u - t0 - a) / d)))


def voice_curve(which, u):
    """CURVES["ov"]: the voice Mode radio. Poly: three notes overlap and add. Mono: each new note
    cuts the last and starts its envelope again. Legato: one envelope, the pitch slides. Poly2:
    notes overlap, and the first key pressed again restarts its own voice instead of adding one."""
    if which == "Poly":
        c = 0.45 * (env(u, 0.05) + env(u, 0.35) + env(u, 0.62))
    elif which == "Poly2":
        c = 0.45 * (np.where(u < 0.62, env(u, 0.05), env(u, 0.62)) + env(u, 0.35))
    elif which == "Mono":
        c = np.where(u < 0.35, env(u, 0.05), np.where(u < 0.62, env(u, 0.35), env(u, 0.62)))
        c = 0.9 * c
    else:
        c = 0.9 * env(u, 0.05, d=1.6) + 0.08 * (env(u, 0.35, 0.08, 0.12) + env(u, 0.62, 0.08, 0.12))
    return np.clip(c, 0, 1)


def opmode_curve(which, u):
    """CURVES["om"]: the operator Mode radio, a sine carrier with a slower input. FM bends its
    phase; Ring multiplies it by the input; Fold folds the sum back at the rails."""
    car = 2 * np.pi * 3 * u
    inp = np.sin(2 * np.pi * u)
    if which == "FM":
        s = np.sin(car + 2.2 * inp)
    elif which == "Ring":
        s = np.sin(car) * inp
    else:
        v = 1.9 * (0.6 * np.sin(car) + 0.6 * inp)
        s = np.abs(((v + 1) % 4) - 2) - 1           # triangle folder: plain inside +-1
    return 0.5 + 0.45 * s


def scene(art, panel):
    px, py, pw, ph = panel
    # Centred, with the meters under the hero's edges: on PLAY the panel is twice as wide, and
    # anything pinned to the panel's edges would drift apart there.
    hero = (px + (pw - HERO[0]) // 2, py + 116, *HERO)
    voices = (hero[0], py + 532, *VOICES)
    level = (hero[0] + HERO[0] - LEVEL[0], py + 532, *LEVEL)
    hcx, hcy = hero[0] + HERO[0] / 2, hero[1] + HERO[1] / 2
    viz = [Viz("orbit_algo.png", "Algorithm", len(ALGOS), hero, lambda k: algo_frame(art, k))]
    for algo in ALGOS:
        for op in OPS:
            nx, ny = node_xy(algo, op)
            rect = (int(round(hcx + nx - NODE / 2)), int(round(hcy + ny - NODE / 2)), NODE, NODE)
            viz.append(Viz(f"orbit_node_{op.lower()}.png", f"Viz Env {op}", ENV_FRAMES, rect,
                           lambda k, op=op: node_frame(art, op, k / (ENV_FRAMES - 1)), ("Algorithm", algo)))
    viz += [Viz("orbit_voices.png", "Viz Voices", 9, voices, lambda k: voices_frame(art, k)),
            Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31, *LEVEL))]

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, hero, r=22, pad=6)
        art.caption(cv, "VOICES", voices[0], voices[1] - 14)
        art.caption(cv, "OUTPUT", level[0], level[1] - 14)
        art.pill(cv, level)
        art.spec_line(cv, hero[0], py + ph - 30)

    return Scene(tuple(viz), deco, (hcx, hcy))


peacock_art.SCENES["orbit"] = scene
peacock_art.CURVES["of"] = filter_curve
peacock_art.CURVES["ov"] = voice_curve
peacock_art.CURVES["om"] = opmode_curve
for _op, _v in zip(OPS, (0.9, 0.5, 0.75, 0.3)):
    peacock_art.PREVIEW_VIZ[f"Viz Env {_op}"] = _v
peacock_art.PREVIEW_VIZ["Viz Voices"] = 3 / 8
