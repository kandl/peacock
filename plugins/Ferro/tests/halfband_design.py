"""Design and verify the 2x polyphase IIR halfband used by Ferro's oversampler.

Design: elliptic-derived allpass pair (the method in Laurent de Soras' public-domain HIIR,
"PolyphaseIir2Designer"). Each branch is a cascade of first-order allpasses in z^-2.
Prints the coefficients and the measured up->down response and image rejection.
Run: .venv/bin/python -I plugins/Ferro/tests/halfband_design.py [nbr_coefs] [transition]
"""
import math, sys
import numpy as np

def transition_param(transition):
    k = math.tan((1 - transition * 2) * math.pi / 4) ** 2
    kksqrt = (1 - k * k) ** 0.25
    e = 0.5 * (1 - kksqrt) / (1 + kksqrt)
    e2 = e * e; e4 = e2 * e2
    q = e * (1 + e4 * (2 + e4 * (15 + 150 * e4)))
    return k, q

def acc_num(q, order, c):
    i, j, acc = 0, 1, 0.0
    while True:
        t = q ** (i * (i + 1)) * math.sin((i * 2 + 1) * c * math.pi / order) * j
        acc += t; j = -j; i += 1
        if abs(t) <= 1e-100: return acc

def acc_den(q, order, c):
    i, j, acc = 1, -1, 0.0
    while True:
        t = q ** (i * i) * math.cos(i * 2 * c * math.pi / order) * j
        acc += t; j = -j; i += 1
        if abs(t) <= 1e-100: return acc

def coefs(n, transition):
    k, q = transition_param(transition)
    order = n * 2 + 1
    out = []
    for idx in range(n):
        c = idx + 1
        ww = acc_num(q, order, c) * q ** 0.25 / (acc_den(q, order, c) + 0.5)
        x = math.sqrt((1 - ww * ww * k) * (1 - ww * ww / k)) / (1 + ww * ww)
        out.append((1 - x) / (1 + x))
    return out

def allpass_chain_resp(cs, w):
    # each stage A(z) = (c + z^-2) / (1 + c z^-2) at the oversampled rate
    z2 = np.exp(-2j * w)
    h = np.ones_like(w, dtype=complex)
    for c in cs:
        h *= (c + z2) / (1 + c * z2)
    return h

def halfband_resp(cs, w):
    # H(z) = 0.5 * (A0(z^2) + z^-1 A1(z^2)), even-index coefs in A0, odd in A1
    a0 = allpass_chain_resp(cs[0::2], w)
    a1 = allpass_chain_resp(cs[1::2], w)
    return 0.5 * (a0 + np.exp(-1j * w) * a1)

if __name__ == "__main__":
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 8
    tr = float(sys.argv[2]) if len(sys.argv) > 2 else 0.04
    cs = coefs(n, tr)
    fs2 = 88200.0
    f = np.linspace(1, fs2 / 2 - 1, 20000)
    h = halfband_resp(cs, 2 * math.pi * f / fs2)
    mag = 20 * np.log10(np.abs(h) + 1e-30)
    def at(hz): return float(np.interp(hz, f, mag))
    stop = mag[f >= fs2 / 4 + tr * fs2]
    print("coefs (%d, transition %.3f):" % (n, tr))
    print(",\n".join("    %.12ff" % c for c in cs))
    # one pass (up) and two passes (up+down) in the audio band
    for hz in (1000, 5000, 10000, 15000, 18000, 20000, 21000):
        print("  %6d Hz: one pass %+6.2f dB, up+down %+6.2f dB" % (hz, at(hz), 2 * at(hz)))
    print("  stopband (>= %.0f Hz) worst: %.1f dB" % (fs2 / 4 + tr * fs2, stop.max()))
    for hz in (24000, 26000, 30000, 40000):
        print("  image/alias rejection at %d Hz: %.1f dB" % (hz, at(hz)))
