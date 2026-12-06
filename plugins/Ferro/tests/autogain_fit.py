"""Fits Ferro's Auto Gain table from renders of the drums input with Auto Gain off.

  .venv/bin/python -I plugins/Ferro/tests/autogain_fit.py

With Auto Gain off, the wet path's loudness change is Drive (the curve is unity gain in its
linear region) plus a compression loss C <= 0 that depends on how hard the curve is hit. The
curve sees the effective drive e = Drive - headroomDb - 3.01 * Bias/100 (Ferro.cpp:
inGain). If C collapses onto one curve of e across machines and biases, Auto Gain can be
makeup = -Drive - C(e), right for every machine and bias. This prints C per case and the
table C(e) at e = -15, -9, ... +33 (the median across cases).
"""
import os, sys
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import measure as m  # noqa: E402

HEADROOM = {"30 IPS": 3.0, "15 IPS": 0.0, "7.5 IPS": -1.0, "Cassette": -3.0, "VHS": -2.0}
EMPH = {"30 IPS": 4.0, "15 IPS": 6.0, "7.5 IPS": 8.0, "Cassette": 10.0, "VHS": 9.0}
DRIVES = list(range(-12, 31, 6))


def main():
    ref, _ = m.render(dict(m.CLEAN, Mix=0), "drums", 6.0, name="agf_ref")
    lin = m.loudness(ref)
    pts = []
    cases = [(mm, 0) for mm in m.MACHINES] + [("15 IPS", -100), ("15 IPS", 100), ("Cassette", -100), ("Cassette", 100)]
    print("compression loss C = loudness(out) - loudness(in) - Drive, Auto Gain off (LU)")
    for machine, bias in cases:
        row = []
        for d in DRIVES:
            y, _ = m.render(dict(m.CLEAN, Drive=d, Machine=machine, Bias=bias, **{"Auto Gain": 0}), "drums", 6.0, name="agf")
            c = m.loudness(y) - lin - d
            e = d - HEADROOM[machine] - 3.01 * bias / 100.0
            pts.append((e, c, machine, bias, d))
            row.append(c)
        print("  %-9s bias %+4d: %s" % (machine, bias, " ".join("%+d:%+.2f" % (d, c) for d, c in zip(DRIVES, row))))
    # Compression only: subtract each case's loudness at Drive -12 (its EQ, which is tone and
    # stays), then fit C(e) with e shifted by k * (emphDb - 6): the record pre-emphasis lets
    # the drums' highs reach the curve hotter on the slower machines.
    off = {}
    for p in pts:
        if p[4] == DRIVES[0]:
            off[(p[2], p[3])] = p[1]
    comp = np.array([p[1] - off[(p[2], p[3])] for p in pts])
    grid = np.arange(-6, 40, 3)
    best = None
    for k in np.arange(0.0, 0.81, 0.05):
        e = np.array([p[0] + k * (EMPH[p[2]] - 6.0) for p in pts])
        A = np.zeros((len(e), len(grid)))
        for i, ev in enumerate(e):
            j = int(np.clip(np.searchsorted(grid, ev) - 1, 0, len(grid) - 2))
            t = float(np.clip((ev - grid[j]) / (grid[j + 1] - grid[j]), 0, 1))
            A[i, j] += 1 - t; A[i, j + 1] += t
        used = A.sum(axis=0) > 0
        sol, *_ = np.linalg.lstsq(A[:, used], comp, rcond=None)
        res = comp - A[:, used] @ sol
        r = np.sqrt(np.mean(res ** 2))
        if best is None or r < best[0]:
            best = (r, k, used, sol, res)
    r, k, used, sol, res = best
    table = np.zeros(len(grid)); table[used] = sol
    print("best k = %.2f (emphasis shift per dB of emphDb above 6)" % k)
    print("fit C(e), e from %d step 3 (%d points):" % (grid[0], len(grid)))
    print("  " + ", ".join("%.2ff" % v for v in table) + ("   (unused: %s)" % list(grid[~used]) if not used.all() else ""))
    print("fit residual: max |%.2f| LU, rms %.2f" % (np.max(np.abs(res)), r))
    for p, rr in zip(pts, res):
        if abs(rr) > 0.5:
            print("   residual %+.2f at %s bias %+d drive %+d" % (rr, p[2], p[3], p[4]))

if __name__ == "__main__":
    main()
