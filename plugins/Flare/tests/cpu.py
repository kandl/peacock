"""CPU of Flare through tools/render: every program, interleaved runs, median and range.

  .venv/bin/python -I plugins/Flare/tests/cpu.py [runs] [block]

Prints cpu_pct (process time / audio time on this computer) per program, plus the costliest
settings Flare has. The budget in docs/DESIGN.md: under 0.3 % typical (Init, the default
program), 0.6 % worst, on the desktop build. check.py cpu uses medians() on every program.
"""
import json, os, subprocess, sys, statistics

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Flare", "build", "native", "flare.dylib")
PARAMS = os.path.join(ROOT, "plugins", "Flare", "build", "params.json")

# Slew (the dearest circuit) with every stage awake: the dry path, Band, Low Cut, emphasis,
# the Tone low pass, the feedback loop and all of Motion.
WORST = ("worst: Slew, everything on", ["--set", "Circuit=Slew", "--set", "Drive=24", "--set", "Mix=50", "--set", "Band=Low",
                                        "--set", "Feedback=60", "--set", "LFO>Drive=50", "--set", "Env>Char=50", "--set", "Tone=-40",
                                        "--set", "Emphasis=30", "--set", "Low Cut=80", "--set", "Stereo=60"])
CIRCUITS = [("circuit %s, Drive 24" % c, ["--set", "Circuit=" + c, "--set", "Drive=24"])
            for c in ("Tube", "Fuzz", "Fold", "Rectify", "Shred", "Slew")]


def run(args, block, inp="drums"):
    out = subprocess.run([RENDER, LIB, "--in", inp, "--seconds", "8", "--block", str(block)] + args,
                         capture_output=True, text=True, check=True).stdout
    return json.loads(out.strip().splitlines()[-1])


def samples(cases, runs, block=128):
    res = {name: [] for name, _ in cases}
    for _ in range(runs):                 # interleave: A, B, C, ..., A, B, C, ...
        for name, args in cases:
            r = run(args, block)
            assert r["nonfinite"] == 0, (name, r)
            res[name].append(r["cpu_pct"])
    return res


def medians(cases, runs, block=128):
    return {name: statistics.median(v) for name, v in samples(cases, runs, block).items()}


def main():
    runs = int(sys.argv[1]) if len(sys.argv) > 1 else 5
    block = int(sys.argv[2]) if len(sys.argv) > 2 else 128
    with open(PARAMS) as f:
        names = json.load(f)["programs"]
    cases = [("%d %s" % (p, n), ["--program", str(p)]) for p, n in enumerate(names)] + CIRCUITS + [WORST]
    res = samples(cases, runs, block)
    print("block %d, %d runs each (cpu_pct: median [min..max])" % (block, runs))
    for name, v in res.items():
        print("  %-32s %.3f  [%.3f..%.3f]" % (name, statistics.median(v), min(v), max(v)))


if __name__ == "__main__":
    main()
