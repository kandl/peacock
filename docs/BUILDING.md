# Building and testing

How to build the plugins for the MPC and as VST3, check them, and find your way round the
repository. What the plugins do is in the [README](../README.md).

## What you need

- **MPC plugins:** macOS or Linux with Python 3.9+, `git` and a C++ compiler. The SDK
  cross-compiles for the MPC with Zig, which its build script installs on first use (see the
  SDK's `docs/building.md`).
- **VST3 on macOS:** Xcode's command line tools and CMake 3.25+.
- **VST3 on Windows:** Visual Studio 2022 (or its Build Tools) with the components "Desktop
  development with C++", "C++ Clang tools for Windows" and "C++ CMake tools for Windows",
  Python 3.9+ and Git for Windows.

## For the MPC

### Build and verify

```bash
sh tools/bootstrap.sh
```

```bash
python3 tools/verify_all.py
```

`bootstrap.sh` clones the MPC SDK and the VST3 SDK into `vendor/` at the versions these
plugins were built against, creates `.venv` (numpy, scipy, pillow, fonttools) and builds the
render harness. `verify_all.py` builds every plugin for native, arm32 and arm64, runs the SDK's
host simulator at block sizes 32, 128 and 512, checks that parameter ids are unique, renders
every program through `tools/render/`, checks for non-finite output, clipping, DC, silence and
CPU, then fills `dist/` and `dist-safe/` and writes `renders/verify/report.md`. Name plugins to
verify only those: `python3 tools/verify_all.py Halo Helix`.

Two more steps hold the set together. **Loudness** renders every program again on the signal
the whole set is measured with (an instrument plays `tools/render/phrase.txt`, a drum
instrument `tools/render/kit.txt`, an effect takes the drum loop) through the render harness's
BS.1770 meter, which it first checks against a reference sine (`render --lufs-selftest`). It
reports Init's loudness and the bank's median against the set's, and the set's peak rule: no
program over -1 dBFS. Out of the window it warns and never fails. **Dry transparency**, for
every effect: at Mix 0 (Patina: Amount 0) a 220 Hz sine at -0.2 dBFS must come out as it went
in, its peak within 0.01 dB and every sample within 1e-6 once the latency is found. That one
fails, except for the released plugins, which only warn.

`dist/`, `dist-safe/`, `renders/`, the build folders and `vendor/` are generated and not
checked in.

### Install over the network

The SDK's `tools/mpc_remote.py` installs into the `VST2 Plugins` folder of one of the MPC's
drives, using the MPC's developer mode (Preferences → Info). Turn developer mode off again
afterwards.

```bash
cd vendor/mpc-plugin-builder-sdk
python3 tools/mpc_remote.py <MPC IP> update ../../plugins/Halo --drive <n>
```

## As VST3

`tools/build_vst3.py` draws the editor art, builds the bundles into `build-vst3/VST3/Release`
and runs Steinberg's validator on each; `--install` also copies them to the system's VST3
folder, replacing only Peacock bundles of the same names. Name plugins to build only those:
`tools/build_vst3.py Halo Plume`. The first run draws the art at twice the MPC's pixel size,
one to two minutes a plugin; later runs redraw only what changed. Rescan plug-ins in the DAW
afterwards. How the VST3 version is put together is in [VST3.md](VST3.md).

### macOS

After `bootstrap.sh` and `verify_all.py` (above):

```bash
python3 tools/build_vst3.py --install
```

The editor art is drawn from each plugin's parameter dump, `plugins/<Name>/build/params.json`,
which the MPC build writes. The bundles are universal (Apple silicon and Intel) and go to
`~/Library/Audio/Plug-Ins/VST3`.

### Windows (x64)

`tools/bootstrap.sh` is a shell script; on Windows do the same steps by hand, from the
repository folder in PowerShell:

```powershell
git clone https://github.com/inmusic-software/mpc-plugin-builder-sdk.git vendor/mpc-plugin-builder-sdk
git -C vendor/mpc-plugin-builder-sdk checkout c2a720c87dd68cec2d95fe0382099f9b279c3707
git clone --depth 1 --branch v3.8.1_build_84 https://github.com/steinbergmedia/vst3sdk.git vendor/vst3sdk
git -C vendor/vst3sdk submodule update --init --depth 1 base cmake pluginterfaces public.sdk vstgui4
python -m venv .venv
.venv\Scripts\python -m pip install numpy scipy pillow fonttools
```

The editor art is drawn from each plugin's parameter dump, `plugins/<Name>/build/params.json`,
which the MPC SDK's native build writes (it fetches Zig on first use). This builds it for every
plugin in `desktop/plugins.txt`:

```powershell
$names = Get-Content desktop\plugins.txt | Where-Object { $_ -match '^[A-Za-z]' } | ForEach-Object { ($_ -split '\s+')[0] }
foreach ($p in $names) { .venv\Scripts\python -I vendor/mpc-plugin-builder-sdk/tools/build.py plugins/$p --target native --no-ui --no-validate --define NOMINMAX=1 --define _USE_MATH_DEFINES=1 }
```

The same from a Command Prompt (`cmd`), such as the x64 developer prompt:

```bat
for /f "eol=# tokens=1" %p in (desktop\plugins.txt) do .venv\Scripts\python -I vendor/mpc-plugin-builder-sdk/tools/build.py plugins/%p --target native --no-ui --no-validate --define NOMINMAX=1 --define _USE_MATH_DEFINES=1
```

Without a plugin's `params.json`, `tools/build_vst3.py --no-editor` still builds the bundles,
without the editor: the DAW shows each plugin's parameter list.

Then, from an administrator prompt for `--install` (or without it, and copy the `.vst3`
folders from `build-vst3\VST3\Release` yourself):

```powershell
.venv\Scripts\python -I tools/build_vst3.py --install
```

The script finds Visual Studio with `vswhere` and builds x64 bundles with clang-cl and Ninja.
Clang is required: the DSP uses Clang's vector extensions, which MSVC's `cl` does not have.
The C runtime is linked in, so the bundles need no Visual C++ redistributable. They go to
`C:\Program Files\Common Files\VST3`.

## Tests

Each plugin has its own suite, which measures the sound rather than the code: image
rejection, clicks on every control, bounded feedback, tempo sync, program recall sample for
sample, loudness across the bank, the Dice ranges and CPU.

```bash
.venv/bin/python -I plugins/Helix/tests/check.py               # every plugin alike, except Halo
.venv/bin/python -I plugins/Halo/tests/halo_checks.py
.venv/bin/python -I plugins/Plume/tests/bank_check.py          # also play_check.py, browser_check.py
.venv/bin/python -I desktop/tests/parity.py                    # the VST3 build against the MPC build
```

CPU checks compare against a budget for this computer (0.3 % for the default program, 0.6 %
for the worst) and can read high while the computer is busy. On Windows the Python is
`.venv\Scripts\python`; how the parity check runs there is in [VST3.md](VST3.md).

The suites and `tools/render` play the native build in `plugins/<Name>/build/native/`, which
only the SDK build writes. After changing a plugin's code, its headers or `shared/`, build the
plugin again before you measure, or the checks hear the old library. The SDK build compiles
every source on every run and follows the headers it includes, so nothing needs touching first.

### Real-time safety

`tools/rtcheck/rtcheck.py` checks that a plugin makes no call on the audio thread that can
block: no allocation or free, no lock, wait or notify, no file or log call, and no new thread.
It counts those calls inside `process()` and inside the parameter and MIDI calls the MPC makes
between blocks. It runs on macOS only, and `verify_all.py` does not run it.

```bash
python3 tools/rtcheck/rtcheck.py                   # every plugin verify_all.py lists, about 3 minutes
python3 tools/rtcheck/rtcheck.py Plume Loom --out renders/rt-plume
```

It compiles each plugin from its `src/` with the SDK's native flags plus `-g`, with the Zig the
SDK build installs, so build any plugin once first. It hooks the calls in libSystem with dyld
interposing and drives the plugin as the MPC does: every program while notes sound, Dice in
every mode, every parameter swept fast, a burst of MIDI, transport start and stop, a state
reload, blocks of 32, 128 and 512 and varying sizes below them, and suspend and resume. Plume,
Patina and Loom also load WAVs while they play. That is 2 to 4 minutes of audio a plugin.

A positive control runs first. A test plugin (`tools/rtcheck/control/`) makes each forbidden
call on purpose, and every call must be caught at its own line. The same plugin with nothing
planted must count zero. If the control fails, nothing else is measured. Each finding in
`renders/rtcheck/report.md` names the file, the line and the stack, and `results.json` beside it
holds the counts.

| Exit code | Meaning |
|---|---|
| 0 | The control passes and every plugin counts zero. |
| 1 | A plugin makes one of the calls, plays a non-finite sample, or does not build or run. |
| 2 | The control fails. |

What it cannot see:

- The MPC's own host code. The plugins' file browsers walk a test folder, not the MPC's drives.
- The MPC's C++ runtime. On the MPC the plugins link libstdc++, where a `std::string` of 16 to
  22 characters allocates. Here libc++ keeps it in place.
- Spin-waits on atomics, raw system calls, page faults on the first touch of memory from
  `prepare()`, and time itself. `verify_all.py` measures how long a block takes.
- The VST3 editor's `DesktopHooks::loadFile`. The check loads files through the MPC's Browse and
  Open parameters, not the desktop's file dialog or a drop.
- Paths the drive does not reach. It moves one parameter at a time from Init, at 44.1 kHz only.

## Repository layout

| Path | What is there |
|---|---|
| `plugins/<Name>/` | One plugin: `plugin.json`, `src/`, the generated `skins/`, the fallback `ui.json`, `tests/`, and a `README.md` with every parameter, program, measurement and known limit |
| `shared/peacock/` | Code every plugin uses: voice allocation and stealing, the Dice, grains, the pitch shifter, the visualiser values, the file calls for POSIX and Windows |
| `ui/` | The skin generator (`peacock_skin.py`), its artwork (`peacock_art.py`, `art_*.py`), the desktop editor's layout and art (`peacock_desktop.py`), fonts and page previews |
| `desktop/` | The VST3 build: one adapter for every plugin (`vst3/`), one editor (`editor/`), the plugin list (`plugins.txt`) and the parity test |
| `tools/` | `bootstrap.sh`, `verify_all.py`, `build_vst3.py`, the offline render harness, the real-time check (`rtcheck/`), and the generator of Plume's built-in sources |
| `docs/DESIGN.md` | The parameter contract shared by the DSP, the skins and the tests |
| `docs/VST3.md` | How the VST3 build maps the MPC plugin model, the editor, the Windows build, and the hosts it was checked in |
