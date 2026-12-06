#!/usr/bin/env python3
"""Levels Ember's factory bank: measures every program at Output 0 dB the way check.py's
programs_loudness does (the louder of the bass line and a held C3, K-weighted, loudest 400 ms)
and rewrites the `{kOutput, x}` that opens each row of src/ember_programs.h so every program
lands on the bank's median, in 0.5 dB steps. Init keeps the default Output (0 dB).

Run after a full build (it reads build/params.json for the program names), then rebuild:
    .venv/bin/python -I plugins/Ember/tests/level_bank.py [--dry]
"""
import argparse
import os
import re
import shutil
import sys
import tempfile

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check  # noqa: E402

PROGRAMS = os.path.join(check.ROOT, "plugins", "Ember", "src", "ember_programs.h")


def raw_loudness(i):
    _, a = check.run("lvl_line_%d" % i, check.line_score(2.6), ["Output=0"], program=i, seconds=2.6)
    _, b = check.run("lvl_held_%d" % i, check.note(48, 0, 3.0), ["Output=0"], program=i, seconds=3.5)
    return max(check.loudness(a), check.loudness(b))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dry", action="store_true", help="print the new values, change nothing")
    a = ap.parse_args()
    check.OUT_DIR = tempfile.mkdtemp(prefix="ember_level_")
    try:
        check.build()
        loud = check.each_program(lambda i, name: (name, raw_loudness(i)))
    finally:
        shutil.rmtree(check.OUT_DIR, ignore_errors=True)
    target = float(np.median([l for _, l in loud[1:]]))
    src = open(PROGRAMS).read()
    for i, (name, l) in enumerate(loud):
        if i == 0:
            continue
        out = float(np.clip(np.round(2.0 * (target - l)) / 2.0, -24.0, 12.0)) + 0.0
        pat = re.compile(r'(program\("%s", \{\{kOutput, )(-?[0-9.]+f?)(\})' % re.escape(name))
        src, n = pat.subn(lambda m: "%s%s%s" % (m.group(1), ("%g" % out) + ("f" if out != int(out) else ""), m.group(3)), src)
        if n != 1:
            sys.exit("no {kOutput, x} row for %r" % name)
        print("%-24s raw %6.1f dB  Output %+5.1f" % (name, l, out))
    print("median %.1f dB, Init %.1f dB" % (target, loud[0][1]))
    if not a.dry:
        open(PROGRAMS, "w").write(src)
    return 0


if __name__ == "__main__":
    sys.exit(main())
