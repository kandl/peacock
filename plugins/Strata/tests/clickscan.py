#!/usr/bin/env python3
"""Hunts clicks in Strata under random modulation: plays a held chord with a line overdubbed
on top (the way the player tests on the MPC), with random matrix routings on random programs,
and reports every render whose 9 kHz high pass jumps above its own neighbourhood by more than
the note there makes on its own (the same note alone over the chord, where nothing is stolen).

    .venv/bin/python -I plugins/Strata/tests/clickscan.py [--count 60] [--seed 1] [--keep DIR]
        [--case N]   re-run one case and bisect it: which slot, and does voice stealing matter

The metric is check.py's click_metric (1 ms frames of a 9 kHz high pass against the 90th
percentile within +-250 ms); a ratio above 4 is a click there. Attack is held at 8 ms or more
so a note's own onset is not counted.
"""
import argparse
import os
import random
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import check  # noqa: E402

SOURCES = ["LFO 1", "LFO 2", "Mod Env", "Velocity", "Key", "Wheel", "Pressure", "Random", "Noise", "Osc 3"]
DESTS = ["Pitch", "Pos 1", "Pos 2", "Pos 3", "Pos All", "Warp 1", "Warp 2", "Warp 3", "Level 1", "Level 2", "Level 3",
         "Noise", "Cutoff", "Reso", "FM 3>1", "Pan", "Amp", "LFO1 Rate", "LFO2 Rate"]
CHORD = [48, 55, 60, 64]
LINE = [67, 69, 71, 72, 74, 76, 79, 77, 76, 74, 72, 71, 69, 67, 72, 76, 79, 84, 79, 76, 72, 67, 64, 60]


def score(steal_heavy=True):
    ev = []
    for n in CHORD:
        ev += check.note(n, 0.0, 6.0, 100)
    step = 0.2 if steal_heavy else 0.6
    t, k = 0.5, 0
    while t < 5.6:
        ev += check.note(LINE[k % len(LINE)], t, t + 0.15, 60 + (k * 37) % 67)
        t += step
        k += 1
    return ev


def case(rng, nprog):
    prog = rng.randrange(nprog)
    a = rng.choice([8, 15, 40])
    sets = ["Mode=Poly", "Attack=%g" % a, "F Attack=%g" % a, "Mod Attack=%g" % a,
            "Release=%g" % rng.choice([200, 800, 2500])]
    slots = []
    for s in range(1, rng.randint(2, 4) + 1):
        slot = 4 + s   # slots 5..8, leaving the program's own 1..4
        src, dst = rng.choice(SOURCES), rng.choice(DESTS)
        amt = rng.choice([-1, 1]) * rng.choice([15, 40, 80, 100])
        slots.append((slot, src, dst, amt))
        sets += check.mod(slot, src, dst, amt)
    return prog, sets, slots


def measure(name, prog, sets, events, seconds=7.0):
    _, x = check.run(name, events, sets, seconds=seconds, program=prog)
    return check.click_metric(x, 0.45)


def onset_vs_alone(prog, sets, t):
    """The per-move ratio at the line note nearest before t, in the full score and with that
    note alone over the chord."""
    k = max(0, int(round((t - 0.5) / 0.2 - 0.05)))
    tn = 0.5 + 0.2 * k
    _, x = check.run("full", score(), sets, seconds=7.0, program=prog)
    ev = []
    for n in CHORD:
        ev += check.note(n, 0.0, 6.0, 100)
    ev += check.note(LINE[k % len(LINE)], tn, tn + 0.15, 60 + (k * 37) % 67)
    _, y = check.run("alone", ev, sets, seconds=7.0, program=prog)
    return check.move_clicks(x, [tn], settle=0.05)[0], check.move_clicks(y, [tn], settle=0.05)[0], tn


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--count", type=int, default=60)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--case", type=int, default=-1)
    ap.add_argument("--keep", default="")
    ap.add_argument("--set", action="append", default=[], help="Name=value added to every case")
    a = ap.parse_args()
    check.OUT_KEEP = bool(a.keep)
    check.OUT_DIR = a.keep or tempfile.mkdtemp(prefix="strata_clicks_")
    os.makedirs(check.OUT_DIR, exist_ok=True)
    check.build()
    nprog = len(check.params_meta()["programs"])
    rng = random.Random(a.seed)
    cases = [case(rng, nprog) for _ in range(a.count)]
    cases = [(p, sets + a.set, slots) for p, sets, slots in cases]
    try:
        if a.case >= 0:
            prog, sets, slots = cases[a.case]
            print("case %d: program %d, slots %s" % (a.case, prog, slots))
            r, t = measure("c", prog, sets, score())
            print("  as is              ratio %6.1f at %.3f s" % (r, t))
            r, t = measure("c", prog, sets, score(False))
            print("  sparse line        ratio %6.1f at %.3f s" % (r, t))
            for slot, src, dst, amt in slots:
                r, t = measure("c", prog, sets + ["Mod %d Src=Off" % slot], score())
                print("  without %-22s ratio %6.1f at %.3f s" % ("%s>%s %d" % (src, dst, amt), r, t))
            return 0
        bad = 0
        for i, (prog, sets, slots) in enumerate(cases):
            r, t = measure("c%d" % i, prog, sets, score())
            verdict = "ok   "
            if r > 4.0:
                # A loud frame near a line note: is it more than that note's own onset? The same
                # note alone over the chord (nothing to steal) is the reference.
                r1, r2, tn = onset_vs_alone(prog, sets, t)
                if r1 > max(4.0, 1.5 * r2):
                    verdict = "CLICK"
                    bad += 1
                else:
                    verdict = "onset"
                r = "%6.1f (note %.2f s: %.1f, alone %.1f)" % (r, tn, r1, r2)
            else:
                r = "%6.1f" % r
            print("%3d %s ratio %s at %.3f s  program %d  %s" % (
                i, verdict, r, t, prog, ", ".join("%s>%s %d" % (s_, d, m) for _, s_, d, m in slots)))
        print("\n%d of %d cases click" % (bad, len(cases)))
        return 1 if bad else 0
    finally:
        if not check.OUT_KEEP:
            shutil.rmtree(check.OUT_DIR, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
