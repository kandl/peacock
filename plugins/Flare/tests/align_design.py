"""The wet path's phase alignment (flare_dsp.h WetAlign), designed and checked.

    .venv/bin/python -I plugins/Flare/tests/align_design.py

At small signal the 4x round trip (outer halfband pair, inner pair, the ADAA's two-point mean)
is linear and time-invariant at the base rate; pair() below is its exact response, image term
included. Its group delay rises from 3.2 samples at DC to 6.5 at 16 kHz, so a
dry signal delayed by whole samples would comb against it. WetAlign is a fixed base-rate
allpass after it (one first-order and two second-order sections) that straightens that phase
into kAlignDelay whole samples. The design is in normalised frequency, so it holds at every
sample rate; it is fitted from 20 Hz to 18 kHz at 44.1 kHz (the widest that band gets).

Prints the fit's worst phase error, the coefficients as flare_dsp.h holds them, and the error of
the coefficients flare_dsp.h does hold (rounded to float).
"""
import os
import re

import numpy as np
from scipy.optimize import least_squares, minimize

HERE = os.path.dirname(os.path.abspath(__file__))
DSP = os.path.join(HERE, "..", "src", "flare_dsp.h")
OUTER = [0.068204076045, 0.240270357972, 0.448676235926, 0.641122367146, 0.799997563690, 0.934482235535]
INNER = [0.072113, 0.29035, 0.689012]
DELAY = 10            # kAlignDelay
SR, F_LO, F_HI = 44100.0, 20.0, 18000.0


def ap1(c, w):
    z1 = np.exp(-1j * w)
    return (c + z1) / (1 + c * z1)


def ap2(a1, a2, w):
    z1 = np.exp(-1j * w)
    return (a2 + a1 * z1 + z1 * z1) / (1 + a1 * z1 + a2 * z1 * z1)


def halfband(cs, th):
    """H(th) of the polyphase halfband at its own rate: even coefficients one branch, odd the other."""
    h0 = np.ones_like(th, dtype=complex)
    h1 = np.ones_like(th, dtype=complex)
    for c in cs[0::2]:
        h0 *= ap1(c, 2 * th)
    for c in cs[1::2]:
        h1 *= ap1(c, 2 * th)
    return h0 + np.exp(-1j * th) * h1


def pair(cs, w, mid):
    """Up (zero-stuff, H) -> mid at twice the rate -> down (H / 2, the odd phase), at the lower rate."""
    th = w / 2
    return 0.25 * np.exp(1j * th) * (halfband(cs, th) ** 2 * mid(th) - halfband(cs, th + np.pi) ** 2 * mid(th + np.pi))


def round_trip(w):
    adaa = lambda p: 0.5 * (1 + np.exp(-1j * p))
    return pair(OUTER, w, lambda th: pair(INNER, th, adaa))


def align(c, w):
    """c = first-order coefficient, then (a1, a2) of each second-order section."""
    return ap1(c[0], w) * ap2(c[1], c[2], w) * ap2(c[3], c[4], w)


def error_deg(c, w):
    return np.degrees(np.angle(round_trip(w) * align(c, w) * np.exp(1j * w * DELAY)))


def fit():
    w = 2 * np.pi * np.linspace(F_LO, F_HI, 600) / SR
    base = round_trip(w) * np.exp(1j * w * DELAY)

    def unpack(p):   # poles as radius and angle, so every section stays stable
        return [p[0], -2 * p[1] * np.cos(p[2]), p[1] ** 2, -2 * p[3] * np.cos(p[4]), p[3] ** 2]

    def res(p):
        return np.angle(base * align(unpack(p), w))

    rng = np.random.default_rng(1)
    best = None
    for _ in range(60):
        p0 = [rng.uniform(-0.9, 0.9), rng.uniform(0.2, 0.95), rng.uniform(0.05, 3.0),
              rng.uniform(0.2, 0.95), rng.uniform(0.05, 3.0)]
        r = least_squares(res, p0, bounds=([-0.98, 0, 0, 0, 0], [0.98, 0.98, np.pi, 0.98, np.pi]))
        worst = np.max(np.abs(r.fun))
        if best is None or worst < best[0]:
            best = (worst, r.x)
    p = best[1]
    for power in (4, 8, 16, 32):   # towards minimax
        p = minimize(lambda q: np.sum(np.abs(res(q)) ** power) ** (1.0 / power), p, method="Nelder-Mead",
                     options={"maxiter": 20000, "xatol": 1e-9, "fatol": 1e-12}).x
    c = unpack(p)
    assert abs(c[0]) < 1 and all(0 <= a2 < 1 for a2 in c[2::2]), "an unstable section: %s" % c
    return c


def held():
    """The coefficients flare_dsp.h holds."""
    src = open(DSP).read()
    m = re.search(r"kAlignCoefs\[5\]\s*=\s*\{([^}]*)\}", src)
    return [float(np.float32(float(v.strip().rstrip("f")))) for v in m.group(1).split(",")]


def main():
    w = 2 * np.pi * np.linspace(F_LO, F_HI, 2000) / SR
    gd = -np.gradient(np.unwrap(np.angle(round_trip(w))), w)
    print("round trip group delay: %.2f samples at DC, %.2f at 16 kHz (44.1 kHz)" % (
        gd[0], np.interp(2 * np.pi * 16000 / SR, w, gd)))
    c = fit()
    print("fit: worst phase error %.2f deg, 20 Hz..18 kHz at 44.1 kHz, delay %d samples" % (
        np.max(np.abs(error_deg(c, w))), DELAY))
    print("    constexpr float kAlignCoefs[5] = {%s};" % ", ".join("%.7ff" % v for v in c))
    h = held()
    e = error_deg(h, w)
    print("flare_dsp.h: worst %.2f deg (at %.0f Hz); at 1, 5, 10, 16 kHz: %s" % (
        np.max(np.abs(e)), w[np.argmax(np.abs(e))] * SR / (2 * np.pi),
        ", ".join("%+.2f" % np.interp(2 * np.pi * f / SR, w, e) for f in (1000, 5000, 10000, 16000))))


if __name__ == "__main__":
    main()
