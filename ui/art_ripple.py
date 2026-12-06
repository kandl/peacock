"""Ripple's visualisation panel: a field of 24 fine horizontal lines, one per band, lows at the
bottom. Each line carries one bright pulse: where it sits along the line is where that band's
echo lands (its delay past the base delay, from T at the left to 2T at the right), and how bright
it is is how much of that band is going round now. A falling Tilt draws a diagonal, Scatter a
spray, Steps a staircase; as the echoes come round the pulses flare one band after another, and
with Drift on each pulse slides along its line at its own pace.

Registered in peacock_art's tables, so peacock_skin.py finds it by importing this module.

Film strips (an Image follows one parameter each):

  ripple_echo_0..7.png  bound to Viz Echo 1-24   one band's pulse, 64 frames: 16 places along
                                                 the line times 4 brightness steps, frame =
                                                 place x 4 + step (the plugin's encoding); three
                                                 neighbouring bands share a strip and its colour
  ripple_gate.png       bound to Viz Freeze      the input gate at the lines' left end closing
                                                 as the loop freezes, 16 steps
  viz_level.png         bound to Viz Level       the wet meter

The lines, the guides and the labels are the background: they do not move, so they cost no
memory.
"""
from __future__ import annotations

import numpy as np

import peacock_art
from peacock_art import CAPTION, Scene, Viz
from peacock_raster import WHITE, Canvas, cov, rgb, sd_capsule, sd_rect, smooth

HERO = (640, 272)             # the field of lines
LEVEL = (300, 24)
SLOT = (262, 141)             # the lone Mix slot (peacock_art's COL_W x SLOT_H)
BANDS = 24
TINTS = 8                     # colour steps over the 24 lines: one strip per three bands
PLACES, STEPS = 16, 4         # the plugin's frame encoding (Ripple.cpp kVizPlaces, kVizSteps)
FRAMES = PLACES * STEPS
GATE_FRAMES = 16

# Hero coordinates. The lines run from X0 (an echo exactly on the base delay) to X1 (a whole
# base delay later); band 1 at the bottom, band 24 at the top.
X0, X1 = 92.0, 572.0
Y_LOW, Y_HIGH = 250.0, 22.0
TAIL = 52                     # room left of X0 for a pulse's tail
STRIP = (int(X1 - X0) + TAIL + 8, 12)
GATE = (54, 12, 22, 250)      # the gate's rectangle in the hero


def band_y(k):
    """Band k's line (k from 0, band 1 at the bottom)."""
    return Y_LOW + (Y_HIGH - Y_LOW) * k / (BANDS - 1)


def tint(art, t):
    """Tint t (0..TINTS-1) as a colour from the ramp's lit stretch (its first stop is near black)."""
    return art.ramp(np.float32(0.3 + 0.7 * (t + 0.5) / TINTS))


def echo_frame(art, f, t):
    """One band's pulse: frame f = place x 4 + step, in tint t. Step 0 is a dim mark that keeps
    the pattern readable in silence; steps 1-3 flare with a tail that says it is travelling."""
    w, h = STRIP
    cv = Canvas(w, h)
    x, y = cv.grid()
    place, step = divmod(f, STEPS)
    cx, cy = TAIL + (X1 - X0) * place / (PLACES - 1), h / 2
    col = tint(art, t)
    if step == 0:
        mark = cov(np.hypot(x - cx, y - cy) - 1.9)
        cv.glow(mark, col, 1.5, 0.3)
        cv.over(mark, col * 0.6 + 0.4, 0.55)
        return cv
    s = step / (STEPS - 1)
    tail = 16.0 + 34.0 * s
    streak = cov(sd_capsule(x, y, cx - tail, cy, cx, cy, 1.1)) * smooth(cx - tail, cx, x)
    cv.glow(streak, col, 2.0, 0.6 * s)
    cv.over(streak, col * 0.6 + 0.4, 0.4 + 0.5 * s)
    head = cov(np.hypot(x - cx, y - cy) - (1.8 + 1.4 * s))
    cv.glow(head, col, 2.0 + 1.2 * s, 0.7 + 0.3 * s)
    cv.over(head, col * (1.0 - s) + WHITE * s, 0.9)
    return cv


def gate_frame(art, t):
    """The input gate at the lines' left end, t from 0 (open, the input comes in) to 1 (shut,
    Freeze holds the loop): two jaws close over the lines and glow."""
    gw, gh = GATE[2], GATE[3]
    cv = Canvas(gw, gh)
    if t <= 0.0:
        return cv
    x, y = cv.grid()
    reach = (gh / 2 - 6) * t
    ice = rgb("ffe6dcff")
    for y0, y1 in ((4.0, 4.0 + reach), (gh - 4.0, gh - 4.0 - reach)):
        jaw = cov(sd_capsule(x, y, gw / 2, y0, gw / 2, y1, 1.6))
        cv.glow(jaw, art.key, 4, 0.7 * t)
        cv.over(jaw, ice, 0.4 + 0.5 * t)
    if t > 0.98:
        seal = cov(np.hypot(x - gw / 2, y - gh / 2) - 2.6)
        cv.glow(seal, art.key, 5, 0.9)
        cv.over(seal, WHITE, 0.9)
    return cv


def scene(art, panel):
    px, py, pw, ph = panel
    hx, hy = px + (pw - HERO[0]) // 2, py + 126
    hero = (hx, hy, *HERO)
    # The lone Mix slot takes the panel's bottom-left corner, as Prism's does; the wet meter sits
    # beside it.
    lone = (px + 22, py + ph - 22 - SLOT[1])
    right = lone[0] + SLOT[0]
    rw = px + pw - 22 - right
    level = (right + (rw - LEVEL[0]) // 2, lone[1] + 62, *LEVEL)
    echoes = tuple(Viz(f"ripple_echo_{k // 3}.png", f"Viz Echo {k + 1}", FRAMES,
                       (hx + int(X0) - TAIL, hy + int(round(band_y(k))) - STRIP[1] // 2, *STRIP),
                       lambda f, t=k // 3: echo_frame(art, f, t))
                   for k in range(BANDS))
    viz = echoes + (
        Viz("ripple_gate.png", "Viz Freeze", GATE_FRAMES, (hx + GATE[0], hy + GATE[1], GATE[2], GATE[3]),
            lambda k: gate_frame(art, k / (GATE_FRAMES - 1))),
        Viz("viz_level.png", "Viz Level", 32, level, lambda k: art.level(k / 31, *LEVEL)),
    )

    def deco(cv):
        art.brand(cv, panel)
        art.well(cv, hero, r=18, pad=10)
        art.caption(cv, "ECHOES", hx, hy - 20)
        art.caption(cv, "WET", level[0], level[1] - 14)
        art.pill(cv, level)
        x, y = cv.grid()
        X, Y = x - hx, y - hy

        # Guides: the base delay, its quarters and one more base delay, where Steps' stripes land
        # when Spread is 100 % and the time is synced.
        for q in (0.0, 0.25, 0.5, 0.75, 1.0):
            gx = X0 + (X1 - X0) * q
            guide = cov(sd_rect(X, Y, (gx - 0.5, Y_HIGH - 8, 1.0, Y_LOW - Y_HIGH + 16), 0.5))
            cv.over(guide, WHITE, 0.16 if q in (0.0, 1.0) else 0.06)
        # The lines, each in its band's colour; the gate's frame at their left end.
        for k in range(BANDS):
            line = cov(sd_rect(X, Y, (X0 - 14, band_y(k) - 0.5, X1 - X0 + 14, 1.0), 0.5))
            cv.over(line, tint(art, k // 3), 0.16)
        gx, gy, gw, gh = GATE
        frame = cov(np.abs(sd_rect(X, Y, (gx + gw / 2 - 5, gy, 10, gh), 5)) - 0.6)
        cv.over(frame, WHITE, 0.12)
        cv.glow(cov(np.abs(sd_rect(X, Y, (gx + gw / 2 - 5, gy, 10, gh), 5)) - 0.6), art.key, 4, 0.15)

        # Labels: the delay along the bottom, the bands' frequencies on the right.
        for q, label in ((0.0, "T"), (0.5, "1.5T"), (1.0, "2T")):
            art.text(cv, label, "grotesk:Medium", 10, hx + X0 + (X1 - X0) * q, hy + Y_LOW + 18,
                     rgb(CAPTION), 0.75, tracking=1, anchor="ms")
        art.text(cv, "IN", "grotesk:Medium", 9, hx + gx + gw / 2, hy + Y_LOW + 18, rgb(CAPTION), 0.6,
                 tracking=3, anchor="ms")
        for k, label in ((0, "100"), (8, "1k"), (20, "10k")):
            art.text(cv, label, "grotesk:Medium", 10, hx + X1 + 18, hy + band_y(k) + 4, rgb(CAPTION), 0.75,
                     tracking=1)
        art.text(cv, "HZ", "grotesk:Medium", 9, hx + X1 + 18, hy + Y_HIGH - 10, rgb(CAPTION), 0.6, tracking=3)
        art.spec_line(cv, hx, hy + HERO[1] + 24)

    return Scene(viz, deco, (hx + X0, hy + (Y_LOW + Y_HIGH) / 2), lone=lone)


def _preview(k):
    """A falling chirp mid-flight: Tilt at 70 %, a little drift, the high bands' echoes lit
    first and the flare running down towards the lows."""
    place = int(np.clip(round(15 * 0.7 * (1 - k / (BANDS - 1)) + 0.8 * np.sin(k * 1.9)), 0, PLACES - 1))
    step = int(np.clip(round(3.2 * np.exp(-((k - 15) / 5.0) ** 2) + 0.6 * (k > 18)), 0, STEPS - 1))
    return (place * STEPS + step) / (FRAMES - 1)


peacock_art.SCENES["ripple"] = scene
peacock_art.PREVIEW_VIZ.update({f"Viz Echo {k + 1}": _preview(k) for k in range(BANDS)})
