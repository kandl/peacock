# Peacock as VST3

Every Peacock plugin builds for two targets from the same source: the MPC (VST2 ABI, touch skin)
and the desktop (VST3, mouse editor). This file is the contract between the parts.

## Layers

```
plugins/<Name>/src/        the plugin: DSP plus an mpc::Plugin subclass. Shared, target-neutral.
shared/peacock/            code every plugin uses (voices, Dice, grains, viz values)
        |
        +-- MPC target     vendor SDK: MPC_PLUGIN_ENTRY -> VSTPluginMain, Plugin Skins/ (ui/peacock_skin.py)
        |
        +-- VST3 target    desktop/vst3/    one generic adapter, any mpc::Plugin -> VST3
                           desktop/editor/  one generic VSTGUI editor, driven by a generated layout
                           ui/peacock_desktop.py  layout and art from the same page model as the MPC skin
```

`mpc::Plugin` is the plugin model for both targets: parameters (`Param`), programs, the state
chunk, `process(ProcessContext&)`, MIDI events and the transport. A plugin's code does not know
which target runs it. The few things only the desktop offers (Plume loads a file by path) are
an optional interface in `shared/peacock/desktop.h` that a plugin implements and the editor
looks up.

Adding a plugin means adding its folder under `plugins/` and a line for it to `desktop/plugins.txt`:
the folder, then the VST3 sub-categories, which run up to `hide=` or the end of the line, so one may
hold a space (`Fx|Pitch Shift`). Use the SDK's `PlugType` strings (`kFx...` and `kInstrument...` in
`vendor/vst3sdk/pluginterfaces/vst/ivstaudioprocessor.h`). The SDK has no spectral type. Prism is
`Fx|Pitch Shift`, because its Pitch, Shift, Stretch and Drift all move the partials. Felt is
`Instrument|Piano`, Aura `Instrument|Synth`, and Moire `Fx|Modulation`, the SDK's type for phasers
and flangers. Ripple, the spectral delay, is `Fx|Delay`, because each of its 24 bands is an echo.

Folder and name: a line of `plugins.txt` starts with the plugin's folder under `plugins/`. The
names a host, a user and the SDK see come from the `name` in its `plugin.json`, which may differ
from the folder: the bundle (`<name>.vst3`), the class id, the editor's header and the SDK's
build folder (`plugins/<Folder>/build/Peacock - VST - <name>`, where `ui/peacock_skin.py
--validate` looks). The CMake target and the bundle identifier keep the folder name
(`peacock_<Folder>`, `audio.peacock.<folder>` in lower case). `tools/build_vst3.py` and
`desktop/tests/parity.py` find a bundle through `plugin.json` the same way. Today every plugin's
name is its folder's.

## The adapter (desktop/vst3)

One `SingleComponentEffect` per plugin: processor and controller in one object, as the plugin
model is one object. The adapter gets its plugin instance through the plugin's own
`VSTPluginMain`, renamed at compile time so the `.vst3` exports only the VST3 entry points, and
hands it a host callback of its own. Through that callback the plugin's existing calls keep
working: `audioMasterAutomate` (Dice, browser and viz reports) and `audioMasterGetTime` (tempo
and position). Neither the plugins nor the SDK header change.

| mpc::Plugin | VST3 |
|---|---|
| parameter `i` | `ParamID` `i`. Order is permanent (the identity rule), so the index is a stable id |
| `Param` kind, range, skew, choices | normalised value through `Param::toPlain`/`toNormalised`; Int, Bool and Choice get a step count; Choice is a list |
| display text, `formatValue` | `getParamStringByValue`, and `getParamValueByString` for typed values (below) |
| `automatable = false` (viz, Plume's rows, file, status, wave) | read-only and hidden; never reported to the host |
| MPC-only controls (`desktop/plugins.txt` names them: Plume's Browse, Open, Back) | hidden |
| programs | a program list named `Factory` on the root unit, and its list parameter (`kIsProgramChange`), titled `Factory` as well |
| state chunk `MPCP` v2 | `getState`/`setState`, byte for byte |
| note on/off | `IEventList` note events, velocity scaled to 1..127 |
| CC, pitch bend, channel pressure | `IMidiMapping` onto hidden proxy parameters, turned back into `MidiEvent`s at their sample offset |
| `Transport` | `ProcessContext`, advanced per sub-block |
| `notifyHostParameterChanged` from the audio thread | output parameter changes of that block |
| `info.numOutputs` above 2 (Flint's 8) | 1-2 the main bus; each further pair an auxiliary bus (`Out 3-4`, ...), off until the host turns it on; a pair whose bus is off adds into 1-2 (below) |
| `info.latencySamples`, `tailSamples` | `getLatencySamples`; tail 0 ("unknown") becomes infinite, as a held freeze can ring forever |
| `setLatency` in `prepare()` (a latency that depends on the rate) | the new value once active, and `restartComponent(kLatencyChanged)` when activation changed it |
| - | a `Bypass` list parameter, Off and On (`kIsBypass`): a 10 ms crossfade to the dry input (effects) or to silence (instruments) |

Typed values: a host's value field, and the editor's, hand text to `Core::parse`. A number may
carry a unit: `ms`, `s`, `k` or `kHz`; a bare number is in the unit the parameter shows now, so
`250` on a knob that reads `120 ms` means 250 ms. The parameter's plain value may be stored in
another unit (seconds, a fraction for a percentage), so the parse tries the number at 1, 1000,
1/1000, 100 and 1/100 times, clamped to the range, and keeps the one whose own text reads closest
to what was typed. A list or stepped parameter takes the text of one of its values. A host that
types a value back from its own display (Live does) lands on the same value; `render3
--round-trip` checks that for every parameter.

Blocks: a DAW sends anything from 1 to several thousand frames. The adapter splits each block
into sub-blocks of at most 512 frames, the MPC's contract, and also ends a sub-block at a
parameter change once it is at least 32 frames long, so automation lands within 32 samples.
MIDI events move into their sub-block with their offset.

Outputs: a plugin with more than two outputs gets all of them in every `process` call, as the SDK
tells it `ctx.numOutputs = info.numOutputs` whatever the host plays. The adapter gives the plugin
the host's buffers for each pair the host plays (its bus on, its buffers given) and a scratch
buffer for each other pair, and after the plugin's `process` adds every scratch pair into 1-2. So a
voice the plugin sends to an output nobody listens to is still heard. Flint's Split, with the
auxiliary buses off, plays every voice on 1-2. It matches All Main to 3e-7 while Drive is 0 and no
sum passes 0.8, the knee of Flint's safety clip, which each pair has on its own. Past that the two
differ: all eight voices struck on one sample at Init peak at 1.21 folded against 0.99 in All Main,
and a program with Drive saturates each pair apart. With the buses on, 1-2 carries Kick, Snare and
Clap and each pair is the MPC build's same pair, sample for sample. The fold comes before the
bypass, so a folded pair fades with 1-2. `setBusArrangements` takes stereo on every bus and nothing
else.

Latency: `info.latencySamples` is the MPC's value, at 44.1 kHz. A plugin whose latency depends on
the rate states the count again in `prepare()` with `setLatency` when it differs. Comet's head
delay is a time: 16 samples at 44.1 kHz, 17 at 48, 29 at 96. Flare delays its dry by the wet path's
delay made up to whole samples: 11 samples at 44.1 and 48 kHz, 12 at 88.2 and 96. The SDK
prepares in `resume()`, so the adapter learns the new value in `setActive(true)` and then tells the
host with `kLatencyChanged`; a host that asked after `setupProcessing` asks again. On the MPC the
rate is always 44.1 kHz and nothing changes. Ripple reports 0: its STFT's 1280 samples sit inside
the base delay (the shortest Time is 30 ms), and an echo's zero-phase skirts start up to one frame
(1024 samples) before it, far down (-59 to -68 dB under the echo with Spread 0). `parity.py`'s
impulse probe runs only for an effect that reports latency, so it does not cover Ripple.

State across versions: the chunk names every value by its id, so a parameter appended later (Orbit's
and Plume's Drift, after 1.0.0) keeps its default when an older project loads, and that default must
be the old sound (Drift 0 runs none of it). Checked with states the previous bundles saved: every
parameter, the plugin's extra bytes and the bypass come back, and the new bundle
plays them sample for sample as the old one did. The chunk holds no program number: a project opens
with its sound but the program box reads Init, as it always has.

Class ids: the VST2-compatible scheme (`VST` + `T` + the four-char uid + the lower-case name),
so a project saved with the desktop VST2 build opens with the VST3 and the id needs no table.
The uid and name are permanent already.

Threads: the host calls `setParamNormalized` (UI thread) and delivers the same change in
`process` (audio thread). Both write the plugin's atomics, so the second write is a no-op. A
program change is applied by whichever side sees it first and skipped by the other.

## The editor (desktop/editor)

A VSTGUI editor built from `Resources/UI/layout.json`, which `ui/peacock_desktop.py` writes from
the page model and `plan()` in `ui/peacock_skin.py`. The pages, slots, scenes, art and text styles
are the MPC's, in the MPC's page coordinates (1280 x 628), so a patch looks and reads the same on
both. `layout.cpp` parses and checks the file once; a missing or broken layout shows a message
instead of the editor, and the plugin still plays.

The window is the page under two bars of its own, all in page units and scaled by the zoom:

- The header (76 units): the name, the program box (previous, next, and a menu with one submenu
  per category, the `TAG` of `TAG Name`), Dice and the Dice Mode menu, and the zoom menu
  (50 to 150 %, default 75 %, remembered in `~/Library/Application Support/Peacock`).
- The tabs (52 units): one per MPC page, in the MPC's order.

Controls (`controls.cpp`) answer the mouse. Knobs: drag up and down (Shift for fine), the wheel,
double-click or Option-click for the default, right-click for a menu with the default, a typed
value and, for stepped parameters, every value. The typed value opens a field over the value text
with the text selected; Return sets it, Escape or a click elsewhere leaves it. The field opens
only once the menu has closed: VSTGUI hands the focus back to the view that had it before the
menu, which would take it from a field opened by the menu item. The field also makes the editor's
window key and its view the first responder. A right-click does neither, and without them VSTGUI
keeps the frame inactive and the host gets the keys (Live plays them as notes). Menu slots open their list on a click. Toggles
flip, press buttons (Dice) send On and the plugin sets them back. Radio segments pick their
choice. A slot whose condition is off shows its dormant seat and note, as on the MPC.

A 30 ms timer pulls the values the plugin changed itself (`Adapter::pullReportedValues`: Dice,
programs, the viz values) and lets every view redraw only what changed. Edits go through the
controller (`editBegin`, `editPerform`, `editEnd`), so the host records automation and undo.

Text: VSTGUI on macOS finds a font by family name alone, which reaches only a family's Regular
face. The generator writes every face the editor uses as a family of its own
(`Peacock Titillium Web SemiBold`, ...) into `Resources/Fonts`, and gives each MPC text style its
em size and ascent (the MPC's height is JUCE's ascent + descent), so text sits where the MPC
draws it.

### Samples on the desktop

On the MPC, Plume walks the drives with three parameters (Browse, Open, Back) and its skin shows
the rows. Patina (a texture) and Loom (a sample) copy Plume's browser. The desktop hides those
three (`hide=` in `desktop/plugins.txt`) and the editor uses the file system directly (`files.cpp`):

- Where the MPC shows the rows, a folder list: the folder of the file playing (else `~/Music`),
  its sub-folders and WAVs. A click on a WAV loads it, on a folder opens it.
- Where the three browser controls sit, Load (a file dialog) and Prev and Next (the WAV before or
  after the one playing, in its folder).
- A WAV dropped anywhere on the editor loads, and the page with the folder list comes to the front.

The Load button and the drop hint name what the plugin loads: `DesktopHooks::fileNoun`, "sample"
unless the plugin says otherwise, so Plume shows LOAD SAMPLE and Patina LOAD TEXTURE.

Every way ends in `DesktopHooks::loadFile` (`shared/peacock/desktop.h`), which hands the path to
the plugin's own loader thread (Plume's `Browser::open`). The loader lists the file's folder with
the cursor on it and loads it as if it had been opened on the MPC, so the same code decodes and
plays it and the project saves its path as before. The File and Status readouts, the waveform and
the region knobs are the MPC's.

The art is rendered at twice the MPC's pixel size for Retina screens (`peacock_skin.render_strip`
at scale 2) and scaled by the zoom. The generator draws the plugins in parallel and skips a
plugin whose inputs (the art code, fonts, parameters and scale) have not changed; a full redraw
takes one to two minutes a plugin. An open editor holds about 100 to 160 MB of decoded art.
Generated files go to `build-desktop-ui/`, not into git.

## Build and checks

`python3 tools/build_vst3.py [names]` configures CMake (`desktop/CMakeLists.txt`), builds
universal `build-vst3/VST3/<Name>.vst3` bundles, runs Steinberg's validator on each, and with
`--install` copies them to `~/Library/Audio/Plug-Ins/VST3`. Each bundle's Info.plist comes from
`desktop/Info.plist.in` (identifier `audio.peacock.<name>`, package type `BNDL`), as the SDK's
`smtg_target_set_bundle` fills one only for Xcode builds; `--install` replaces a bundle only if
it carries that identifier. The VST3 SDK sits in
`vendor/vst3sdk` at tag `v3.8.1_build_84` (MIT; VSTGUI is BSD-3), fetched by
`tools/bootstrap.sh`.

### Windows

The same script builds x64 bundles on Windows (`Name.vst3/Contents/x86_64-win/Name.vst3`) with
clang-cl and Ninja from the Visual Studio x64 environment; MSVC's own `cl` cannot compile the
DSP's vector code (`__builtin_shufflevector`, `vector_size`). What differs:

- Compiler flags: the SDK sets `/fp:fast`; the Peacock targets put `/fp:precise` back, so the
  arithmetic is the one the macOS and MPC builds do. `_USE_MATH_DEFINES` and `NOMINMAX` for
  `<cmath>` and `<windows.h>`. The C runtime is linked in (`/MT`).
- Files: the editor's art, layout and fonts sit in `Contents/Resources` (`Core::resourceFolder`).
  Plume's built-in sources sit in `Contents/x86_64-win/Content`, next to the binary, which is
  where the SDK's `mpc::contentPath` looks outside a macOS bundle.
- Paths are UTF-8 with `/` throughout and are widened for the system calls
  (`shared/peacock/fs.h`), so names in any language load. Plume's folder list and its Back go up
  to the drives (`C:`, `D:`) instead of `/`; a path from a dialog or a drop is normalised first.
- Fonts: VSTGUI loads `Resources\Fonts` through DirectWrite, but `Win32Factory` hands the font
  loader the base path without its trailing backslash; the editor sets the path again before it
  draws (`createEditor`).
- The zoom is remembered in `%APPDATA%\Peacock\editor-zoom.txt`.
- `<windows.h>` defines `far` and `near`, so plugin code must not use them as names.
- Denormals: the adapter calls each block through the SDK's `internalProcess`, which sets
  flush-to-zero and denormals-are-zero around the plugin's `process()` and restores the host's
  flags afterwards (`ScopedDenormalsOff` in `mpc_plugin.h`: MXCSR on x64, FPCR on arm64). An
  x86-64 build of the guard under Rosetta reads MXCSR 0x1f80 before, 0x9fc0 inside and 0x1f80
  after. So if a plugin's CPU reads far over budget on Windows, suspect the 256-bit vectors
  (Orbit's, Mirage's) before denormals: clang-cl without `/arch:AVX` lowers them to pairs of
  SSE2 operations. Not measured here (no x64 Windows machine).
- `tools/verify_all.py` looks for the native build as `.so` (`.dylib` on macOS), but on Windows
  the SDK's native build is a `.dll`, so it does not run there yet. `desktop/tests/parity.py`
  finds all three.

- Direct2D draws no bitmap past 16384 px a side, and the knob strips are 22800 px tall at 2x, so
  on Windows `layout.cpp` holds a strip taller than 8192 px as tiles of whole frames.

The parity check runs there too. From the x64 developer prompt, `cmake --build build-vst3 --target
render3`, and `clang-cl /std:c++17 /O2 /EHsc /MT -I vendor/mpc-plugin-builder-sdk/framework
tools/render/render.cpp /Fe:tools/render/render.exe` (`render.cpp` loads the native build with
`LoadLibrary`). The SDK's native build is made with Zig and MinGW's maths, and the VST3 with
clang-cl and the Windows C runtime, so against it the outputs differ by up to about 1e-4 (the
DAW checks and typed values still pass). Against a native build made with the VST3's compiler
and flags (`clang-cl /LD /O2 /DNDEBUG /MT /EHa /fp:precise /std:c++17 -D_USE_MATH_DEFINES -DNOMINMAX
-I vendor/mpc-plugin-builder-sdk/framework -I plugins/<Name>/src plugins/<Name>/src/*.cpp`) every
plugin matches sample for sample, which is the check that the adapter adds nothing.

`desktop/tests/parity.py` hosts each `.vst3` offline with `render3` (`desktop/tests/render3.cpp`)
and plays the native VST2 build with `tools/render`, with the same notes or input, program and
transport. It checks:

1. Programs 0 and four more spread over the bank, at 44.1 kHz: the outputs match sample for sample,
   which proves the adapter adds nothing. `ALSO` repeats this with a setting typed into both builds
   (Flint's `Routing=Split`), and `NOTES` gives an instrument other notes (Flint's eight voices).
2. A plugin with more outputs: with only the main bus on, 1-2 is the sum of the VST2 build's pairs,
   added in float in the adapter's order. With every bus on, each pair matches the VST2 build's same
   pair (`tools/render --pair k`). For a setting in `ALSO` it prints how far the folded 1-2 is from
   the default.
3. The latency the VST3 reports at 44.1 kHz is the plugin's `info.latencySamples`; for an effect with
   latency, an impulse at 44.1, 48 and 96 kHz comes out exactly as late as the VST3 reports at that
   rate, and a change on activation reaches the host. `LATENCY_PROBE` gives the settings in which the
   impulse peaks at the latency. Comet plays its wet straight ahead, held still, with no room. Tide
   and Flare play their dry alone, at Mix 0. Tide's wet is a filter whose impulse peaks at its group
   delay. Flare's wet ends in a one-pole voicing whose impulse peaks a sample early at 96 kHz (11
   samples against the 12 reported).
4. 48 and 96 kHz with blocks of 1 to 4096 frames and one parameter automated inside them: no
   non-finite output, no clipping, and within 1.5 dB RMS of fixed blocks.
5. Every parameter's text reads back through `render3 --round-trip`.

`render3 <Name.vst3>` takes `--phrase f` (a score in `tools/render`'s format, one
`t note velocity duration` line per note, played instead of the held notes, each event at its own
frame), `--set "Name=typed"` (a value typed into the host's field after the program, before
rendering), `--at "1.5:Tone=-50"` (the same typed value delivered as a point in that block's
`inputParameterChanges` at its own frame offset, so the adapter splits the block there; repeat it
for a knob turn, and `tools/render --at` takes the same words; the program parameter's title is
`Factory`, so `--at "t:Factory=<name>"` changes the program at t seconds as a host does, and with
`--phrase` a chord struck again after each change is a host browsing programs), `--pair k` (write
pair k with every output bus on; without it only the main bus is on, as a DAW starts), `--latency`
(print the latency at `--sr` once active, and whether a change reached the host; render nothing),
`--text "Decay=8.5 s"` (show what a typed value turns into), `--round-trip`, `--state-out f` and
`--state-in f` (save the state after the render, or at once without `--out`; load one after the
program and `--set`), `--params` (every parameter's id, name, value and text), `--programs` (print
the program list a host's menu reads through `IUnitInfo`, the count and then each number and name;
render nothing) and `--resr 96000,44100,...` (after the render, change the sample rate in the same
instance as a DAW does, print the heap in use after each change, and render again at the last
rate). For all 28 plugins the `--programs` names match the `programs` list in
`plugins/<Name>/build/params.json`, in order. Relic, whose tape is reallocated in `prepare()` (16
MiB at 44.1 kHz, 32 MiB from 48 kHz), holds its heap at 38.6 MB over eleven changes, and after them
plays as a fresh instance does up to where its random hiss and dropouts, which run on across any
restart, take other turns. `tools/render <lib> --pair k` writes the native build's pair k instead of
1-2.

When a plugin differs by about 1e-7, suspect the native build's maths first. The SDK builds it with
Zig. Arithmetic on `std::complex<double>` (`*` and `/`) calls `__muldc3` and `__divdc3`, and Zig
links its own compiler-rt for them, which brings Zig's `sinf`, `expf`, `logf` and the rest into the
library in place of the system's. The VST3 uses the system's, which differ in the last bit. Write
complex arithmetic with plain doubles (Patina's `src/Match.h` does). `parity.py` names the maths
functions a native build carries itself when a plugin fails (`own_maths`).

`desktop/tests/shot3.mm` (target `shot3`, macOS) draws an editor without a DAW:
`build-vst3/bin/Release/shot3 <Name.vst3> <out-dir> [--program n]` (it creates `<out-dir>`) opens the
editor offscreen as a host does, clicks along the tab bar and saves each page as `page-<i>.png`, with the share of
pixels drawn. The drop hint shows only while a file hovers, so no page shows it. With `--drop
file.wav [--notes a,b,c]` it first plays the plugin in real time with the editor open, drops the
WAV on the editor through AppKit's drag calls, prints the Status text as it changes with the time
since the drop, and compares 2 s of held notes before and after. A 10 s WAV dropped on Loom (SMEAR
Frozen Choir) reads `loaded 10.0 s` 0.37 s after the drop on an M1 Max, about 30 ms of it the Smear
bank; on a Tape program it loads in 0.34 s.

## Hosts

Checked by hand in Ableton Live 12.4 on macOS: loading from Live's browser, programs, Dice,
automation, the zoom, typed values (from Live's own field and the editor's), state saved and
restored with the set, a WAV dragged from Live's browser onto Plume, and the viz.

- Live hides plug-in windows while Live is not the active app, so a WAV cannot be dragged in from
  the Finder. Drag it from Live's browser, or use Load.
- Live logs "couldn't initialize controller with processor state: not implemented" and, on a
  program change, "couldn't find a mapping for associated unit IDs". Both are harmless. The
  first because processor and controller are one object with one state. The second because the
  adapter does not answer `IUnitInfo::getUnitByBus`, so a MIDI program change from Live does not
  pick a program; the `Factory` parameter and the editor do.
