#!/usr/bin/env python3
"""Build the Peacock plugins as VST3 bundles for this computer (docs/VST3.md).

    python3 tools/build_vst3.py                 # every plugin in desktop/plugins.txt
    python3 tools/build_vst3.py Halo Plume      # some
    python3 tools/build_vst3.py --no-editor     # without the editor: the host shows its parameter list
    python3 tools/build_vst3.py --install       # also copy them to the VST3 folder (below)

Steps: the editor layouts and art (ui/peacock_desktop.py), CMake configure and build into
build-vst3/, Steinberg's validator on every bundle (the build runs it; a failed test fails the
plugin), an ad-hoc signature (macOS), and with --install a copy into the VST3 folder, replacing
only the Peacock bundles of the same names.

macOS: universal (Apple silicon and Intel) bundles, installed to ~/Library/Audio/Plug-Ins/VST3.

Windows (x64): needs Visual Studio 2022 or its Build Tools with "Desktop development with C++",
"C++ Clang tools for Windows" and "C++ CMake tools for Windows". The script finds them with
vswhere and builds with clang-cl and Ninja from that environment (the DSP uses Clang's vector
extensions, which MSVC's cl lacks). The editor art needs plugins/<Name>/build/params.json, which
the MPC SDK's build makes (tools/verify_all.py, or `python vendor/mpc-plugin-builder-sdk/tools/build.py
plugins/<Name> --target native --no-ui --no-validate --define NOMINMAX=1 --define _USE_MATH_DEFINES=1`).
--install copies to C:\\Program Files\\Common Files\\VST3, which needs an administrator prompt.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

WINDOWS = os.name == "nt"
MAC = sys.platform == "darwin"

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build-vst3"
OUT = BUILD / "VST3" / "Release"
UI_GEN = ROOT / "ui" / "peacock_desktop.py"
VENV_PY = ROOT / ".venv" / ("Scripts/python.exe" if WINDOWS else "bin/python")
EXE = ".exe" if WINDOWS else ""


def tool(name: str) -> Path:
    """A tool the build made: bin/Release/<name> (Makefiles, Xcode) or bin/<name> (Ninja on Windows)."""
    for p in (BUILD / "bin" / "Release" / f"{name}{EXE}", BUILD / "bin" / f"{name}{EXE}"):
        if p.exists():
            return p
    return BUILD / "bin" / "Release" / f"{name}{EXE}"


if WINDOWS:
    INSTALL_DIR = Path(os.environ.get("CommonProgramFiles", r"C:\Program Files\Common Files")) / "VST3"
else:
    INSTALL_DIR = Path.home() / "Library" / "Audio" / "Plug-Ins" / "VST3"

ENV: dict[str, str] | None = None   # the environment the tools run in (Windows: the VS x64 one)


def plugins() -> list[str]:
    """The folders under plugins/ that desktop/plugins.txt names."""
    return [l.split()[0] for l in (ROOT / "desktop" / "plugins.txt").read_text().splitlines() if l and l[0].isalpha()]


def bundle_name(folder: str) -> str:
    """The bundle's name: the plugin.json name, which may differ from the folder."""
    return json.loads((ROOT / "plugins" / folder / "plugin.json").read_text())["name"]


def run(argv, log: Path | None = None) -> int:
    if ENV is not None:
        # Windows looks a program up in this process's PATH, not in the environment handed down
        found = shutil.which(str(argv[0]), path=ENV.get("PATH") or ENV.get("Path"))
        argv = [found or argv[0]] + list(argv[1:])
    if log is None:
        return subprocess.run(argv, cwd=ROOT, env=ENV).returncode
    with open(log, "w") as f:
        return subprocess.run(argv, cwd=ROOT, env=ENV, stdout=f, stderr=subprocess.STDOUT).returncode


def windows_env() -> tuple[dict[str, str], str]:
    """The Visual Studio x64 developer environment (vcvars64.bat) and the clang-cl in it."""
    env = dict(os.environ)
    if "VCINSTALLDIR" not in env:
        vswhere = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / \
            "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
        if not vswhere.exists():
            sys.exit("build_vst3: no Visual Studio found (vswhere.exe is missing)")
        vs = subprocess.run([str(vswhere), "-latest", "-products", "*", "-requires",
                             "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
                            capture_output=True, text=True).stdout.strip().splitlines()
        if not vs:
            sys.exit("build_vst3: no Visual Studio with the C++ x64 tools found")
        vcvars = Path(vs[0]) / "VC" / "Auxiliary" / "Build" / "vcvars64.bat"
        out = subprocess.run(f'cmd /s /c ""{vcvars}" >nul && set"', capture_output=True, text=True, shell=True).stdout
        env = dict(line.split("=", 1) for line in out.splitlines() if "=" in line and not line.startswith("="))
        if "VCINSTALLDIR" not in env:
            sys.exit(f"build_vst3: {vcvars} did not set up the environment")
    clang = Path(env["VCINSTALLDIR"]) / "Tools" / "Llvm" / "x64" / "bin" / "clang-cl.exe"
    if not clang.exists():
        clang = shutil.which("clang-cl", path=env.get("PATH") or env.get("Path"))
        if not clang:
            sys.exit('build_vst3: no clang-cl: add "C++ Clang tools for Windows" in the Visual Studio Installer')
    for tool in ("cmake", "ninja"):
        if not shutil.which(tool, path=env.get("PATH") or env.get("Path")):
            sys.exit(f'build_vst3: no {tool}: add "C++ CMake tools for Windows" in the Visual Studio Installer')
    return env, str(clang)


def is_peacock_bundle(bundle: Path) -> bool:
    """A bundle this script made: on macOS its Info.plist identifier, elsewhere its module info's vendor."""
    if MAC:
        plist = bundle / "Contents" / "Info.plist"
        return plist.exists() and "audio.peacock." in plist.read_text(errors="replace")
    info = bundle / "Contents" / "Resources" / "moduleinfo.json"
    return info.exists() and '"Vendor": "Peacock"' in info.read_text(errors="replace")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("names", nargs="*")
    ap.add_argument("--no-editor", action="store_true")
    ap.add_argument("--install", action="store_true")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    a = ap.parse_args()

    names = a.names or plugins()
    unknown = sorted(set(names) - set(plugins()))
    if unknown:
        sys.exit(f"build_vst3: not in desktop/plugins.txt: {', '.join(unknown)}")
    if not (ROOT / "vendor" / "vst3sdk" / "CMakeLists.txt").exists():
        sys.exit("build_vst3: no VST3 SDK in vendor/vst3sdk: run sh tools/bootstrap.sh")

    editor = not a.no_editor
    if editor and UI_GEN.exists():
        if run([str(VENV_PY), "-I", str(UI_GEN)] + names) != 0:
            sys.exit("build_vst3: ui/peacock_desktop.py failed")

    BUILD.mkdir(exist_ok=True)
    configure = ["cmake", "-S", "desktop", "-B", str(BUILD), "-DCMAKE_BUILD_TYPE=Release",
                 f"-DPEACOCK_EDITOR={'ON' if editor else 'OFF'}"]
    if WINDOWS:
        global ENV
        ENV, clang = windows_env()
        configure += ["-G", "Ninja", f"-DCMAKE_C_COMPILER={clang}", f"-DCMAKE_CXX_COMPILER={clang}"]
    if run(configure, BUILD / "configure.log") != 0:
        sys.exit(f"build_vst3: CMake configure failed, see {BUILD / 'configure.log'}")

    failed = []
    for name in names:
        log = BUILD / f"{name}.log"
        rc = run(["cmake", "--build", str(BUILD), "--target", f"peacock_{name}", "-j", str(a.jobs)], log)
        bundle = OUT / f"{bundle_name(name)}.vst3"
        # the build validates only when it relinks; validate every time
        vlog = BUILD / f"{name}-validator.log"
        if rc == 0 and bundle.exists():
            run([str(tool("validator")), str(bundle)], vlog)
        text = log.read_text(errors="replace") + (vlog.read_text(errors="replace") if vlog.exists() else "")
        results = re.findall(r"Result: (\d+) tests passed, (\d+) tests failed", text)
        if rc != 0 or not results or results[-1][1] != "0" or not bundle.exists():
            errors = [l for l in text.splitlines() if "error:" in l or "ERROR" in l][:5]
            failed.append(name)
            print(f"FAIL  {name}  (see {log.relative_to(ROOT)})")
            for e in errors:
                print("      " + e.strip()[:200])
            continue
        if MAC:
            subprocess.run(["codesign", "--force", "--sign", "-", str(bundle)], stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL)
        print(f"OK    {name}  validator {results[-1][0]} passed  {bundle.relative_to(ROOT)}")

    if a.install and not failed:
        try:
            INSTALL_DIR.mkdir(parents=True, exist_ok=True)
            for name in names:
                dest = INSTALL_DIR / f"{bundle_name(name)}.vst3"
                if dest.exists():
                    # replace only our own bundle, never another vendor's plugin of the same name
                    if not is_peacock_bundle(dest):
                        print(f"skipped {dest}: it is not a Peacock bundle")
                        continue
                    shutil.rmtree(dest)
                shutil.copytree(OUT / dest.name, dest, symlinks=True)
                print(f"installed {dest}")
        except PermissionError as e:
            sys.exit(f"build_vst3: cannot write to {INSTALL_DIR} ({e.strerror}); on Windows run the install "
                     "from an administrator prompt, or copy the bundles from build-vst3/VST3/Release yourself")
    elif a.install:
        print("nothing installed: a build failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
