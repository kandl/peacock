#!/usr/bin/env python3
"""Desktop test of Plume's sample browser (tests/browser_check.cpp) against the native build.

    .venv/bin/python -I plugins/Plume/tests/browser_check.py [path/to/plume.dylib]

Build Plume first (vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Plume). This compiles
the harness with clang++, makes a fresh temp folder of test WAVs and runs it. Exit code 1 if
any check failed. Standard library only.
"""

import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
PLUME = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(PLUME))
FRAMEWORK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk", "framework")


def main():
    ext = ".dylib" if sys.platform == "darwin" else ".so"
    lib = sys.argv[1] if len(sys.argv) > 1 else os.path.join(PLUME, "build", "native", "plume" + ext)
    if not os.path.isfile(lib):
        sys.exit("no native build at %s: run tools/build.py on plugins/Plume first" % lib)
    with tempfile.TemporaryDirectory(prefix="plume-browser-") as tmp:
        exe = os.path.join(tmp, "browser_check")
        subprocess.run(["clang++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-I" + FRAMEWORK,
                        os.path.join(HERE, "browser_check.cpp"), "-o", exe], check=True)
        env = dict(os.environ, MPC_PLUGIN_FOLDER=PLUME)   # the factory sources in Content/
        return subprocess.run([exe, lib, tmp], env=env).returncode


if __name__ == "__main__":
    sys.exit(main())
