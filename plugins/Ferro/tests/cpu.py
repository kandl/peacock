"""CPU of Ferro through tools/render: every program, interleaved runs, median and range.

  .venv/bin/python -I plugins/Ferro/tests/cpu.py [runs] [block]

Prints cpu_pct (process time / audio time on this computer) per program. The budget in
docs/DESIGN.md: under 0.3 % typical (Init, the default program), 0.6 % worst, on the desktop
build. check.py cpu uses medians() on every program.
"""
import json, os, subprocess, sys, statistics

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Ferro", "build", "native", "ferro.dylib")
PARAMS = os.path.join(ROOT, "plugins", "Ferro", "build", "params.json")

WORST = ("worst: VHS, all on, Mix 50", ["--set", "Machine=VHS", "--set", "Drive=30", "--set", "Wow=100", "--set", "Flutter=100",
                                         "--set", "Hiss=100", "--set", "Age=100", "--set", "Mix=50", "--set", "Bias=-100"])


def run(args, block):
    out = subprocess.run([RENDER, LIB, "--in", "drums", "--seconds", "8", "--block", str(block)] + args,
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
    cases = [("%d %s" % (p, n), ["--program", str(p)]) for p, n in enumerate(names)] + [WORST]
    res = samples(cases, runs, block)
    print("block %d, %d runs each (cpu_pct: median [min..max])" % (block, runs))
    for name, v in res.items():
        print("  %-28s %.3f  [%.3f..%.3f]" % (name, statistics.median(v), min(v), max(v)))


if __name__ == "__main__":
    main()
