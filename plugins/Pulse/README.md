# Pulse

A tremolo and trance gate for Akai MPC standalone hardware, by Peacock.

Pulse chops the track with a pattern of up to **32 steps**, locked to the MPC's tempo. Each
step has its own level, so a pattern is a rhythm and a dynamic shape at once. **Shape** takes
the step from a smooth tremolo bump to a hard gate, **Gate Len** sets how much of the step is
open, **Swing** shuffles every second step, and **Duck** turns the whole thing into a sidechain
pump with no sidechain. **Filter** swaps the volume gate for a low-pass gate, so closed steps
go dark instead of silent, and four **Stereo** modes spread the pattern across the two
channels. Thirteen pattern presets fill the steps with one tap of **Write**, 82 programs
start from **Init**, and **Dice** rolls a new patch.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Pulse` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Add Pulse as an insert effect: it is listed under External Plugins.
- **MPC Sample**: Pulse also runs there as a Knob FX (firmware **v1.4.0 or later**; MIDI Config →
  Dev Enhancements (Beta) → Custom Plug-In Support; copy the folder to `VST2 Plugins` on the
  microSD card in SD Card Access mode). It appears at the bottom of the FX Select list.

Third-party plugins can crash the MPC. Save your project before trying a new plugin.

## Signal flow

```
input ─┬─> envelope follower ───────────> Dynamics scales Depth
       │
       ├─> x g ──────────────┐
       │                     ├─ crossfade by Filter ─> Output
       └─> low-pass gate ────┘   (cutoff follows g: 80 Hz shut .. 18 kHz open)

  g comes from the step clock: one step per Rate division, step index = count mod Length,
  Swing delays every second step, the step's level L and the shape e(phi) make
  g = 1 - Depth x (1 - L x e)   (Gate)      g = 1 - Depth x L x (1 - e)   (Duck)
  and g passes a 1 ms one-pole, so nothing clicks.
```

While the MPC's transport is playing, the step position is read from the song position every
block, so the pattern is locked to the bar whatever the buffer size. Stopped, it free-runs at
the project tempo from wherever it was.

## Controls

| # | Control | Range | What it does |
|---|---|---|---|
| 0 | Output | -24..+12 dB | Master level |
| 1 | Depth | 0..100 % | How far a closed step pulls the level down. 100 % means silent |
| 2 | Rate | 1/32 .. 1/4 | Length of one step (triplets included) |
| 3 | Length | 1..32 | Steps before the pattern repeats |
| 4 | Swing | 0..100 % | Delays every second step by up to 1/3 of a step (100 % is a 2:1 shuffle) and shortens it to match |
| 5 | Shape | 0..100 % | 0: one smooth bump per step (classic tremolo). 100: a hard gate |
| 6 | Gate Len | 10..100 % | How much of the step is open (Gate) or how long the dip takes to recover (Duck) |
| 7 | Mode | Gate, Duck | Gate: the steps open the sound. Duck: every step dips and recovers |
| 8 | Stereo | Mono, Spread, Ping-Pong, Auto-Pan | How the two channels differ (below) |
| 9 | Dynamics | -100..+100 % | The input level scales the depth. + chops loud passages and lets quiet ones through; - opens the gate on loud transients |
| 10 | Filter | 0..100 % | Crossfades the volume gate into a 12 dB low-pass gate (Q 0.9) |
| 11 | Pattern | 13 presets | The table Write copies into the steps. Changing it alone does nothing |
| 12 | Write | press | Fills the 32 steps from Pattern. Springs back to Off |
| 13-44 | Step 1..32 | 0..100 % | The level of each step |
| 45 | Viz Step | | The step that plays (display only) |
| 46 | Viz Gain | | The gate's current gain (display only) |
| 47 | Viz Level | | Output peak (display only) |
| 48 | Dice | press | Rolls a random patch (below). Springs back to Off |
| 49 | Dice Mode | All, Sound, Motion, Nudge | What a press of Dice rolls |

### Stereo modes

| Mode | What it does |
|---|---|
| Mono | Both channels run the same pattern |
| Spread | The right channel's pattern runs half a step late |
| Ping-Pong | A step's level reaches one channel only: even steps left, odd steps right |
| Auto-Pan | The right channel's shape is the left one's inverted, so it opens as the left closes |

### Patterns

Trance, Offbeat, Dotted, Gallop, Stutter, Euclid 5, Euclid 7, Ramp Up, Ramp Dn, Accents,
Half Time, Full, Random. Full (every step open) is what the 32 steps hold on a fresh instance.

Pattern is a source, not a mode: it is copied into the steps only when you press **Write**, so
loading a project or changing program never overwrites steps you edited by hand. Random draws
a new pattern on every press (step 1 always opens). After a write the plugin tells the MPC
about all 33 changed values over three screen frames, so the step page redraws within about
100 ms without flooding the host with automation.

### Shape, in detail

The open window has raised-cosine edges of width `(1 - Shape) x Gate Len / 2` of the step:

- **Shape 0, Gate Len 100**: the edges meet in the middle, so the step is one smooth bump. This
  is an ordinary sine-ish tremolo.
- **Shape 100**: the edges vanish and the window is a rectangle; the 1 ms one-pole on the gain
  gives it its ramps. At Gate Len 100 the rectangle covers the whole step, so two open steps in
  a row hold a steady level with no dip between them (measured: gain exactly 1.000 across the
  boundary).
- **Duck**: Shape crossfades the recovery curve from a raised cosine (0) to `1 - e^-5t` (100),
  which is the fast first half of a compressor release.

## Knob FX (MPC Sample)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| Knobs | Depth | Rate | Shape |
| SHIFT | Gate Len | Swing | Mode |

## Programs

**Init** (program 0, what a fresh instance loads): an even 1/16 chop with every step open,
Depth 75 %, Shape 50 %, Gate Len 50 %, Gate mode, Mono, and Swing, Dynamics and Filter at 0.
Pattern is Full, so Write on Init changes nothing until you pick another pattern.

82 programs in seven categories. Every program carries its own 32 steps.

- **GATE** (14): Trance Gate, Hard 16ths, Chop 8ths, Quarter Chop, Machine Gun, Offbeat Stabs,
  Dotted Pulse, Gallop, Euclid Five, Euclid Seven, Accent Chop, Half Time Stab, Triplet Chop,
  Broken Beat
- **TREM** (12): Soft Tremolo, Gentle Quarters, Amp Tremolo, Fast Flutter, Deep Throb, Swung
  Sway, Accent Waves, Four Bar Swell, Triplet Wobble, Dotted Ripple, Level Rider, Lilting 16ths
- **PUMP** (12): Sidechain Pump, Hard Floor, Gentle Breath, Eighth Pump, Half Note, Triplet
  Pump, Swing Pump, Dark Pump, Wide Pump, Snap Duck, Accent Bounce, Offbeat Duck
- **PAN** (9): Ping-Pong Chop, Auto-Pan Waves, Slow Drift, Hard Switch, Spread Gate, Spread
  Tremolo, Ping-Pong 8ths, Triplet Bounce, Swung Ping-Pong
- **FILT** (10): Filter Gate, Wah Tremolo, Dark 16ths, Filter Offbeat, Muffled Pump, Wah
  Accents, Euclid Filter, Opening Bar, Filter Pan, Triplet Filter
- **GROOVE** (12): Swing Shuffle, Hard Shuffle, Lazy Swing, Tresillo, Son Clave, Bossa Pulse,
  Five Step Cycle, Seven Step Cycle, Swung Eighths, Ghost Notes, Funk 16ths, Nine of Sixteen
- **FX** (12): Stutter 32, Dynamic Chop, Two Bar Riser, Fade Away, Glitch Edit, Morse Code,
  Transient Gate, Loud Chop, Bar Mute, Stutter Fill, Slice Shuffle, Broken Radio

The nine programs of earlier versions keep their values under a tag (Trance Gate is now
GATE Trance Gate). On a drum loop over a sustained chord the whole bank sits between -7.2 and
-0.1 dB of the input's level.

## Dice

**Dice** rolls a patch from ranges chosen to stay musical; **Dice Mode** picks what it touches.

- **Sound** is how a step sounds: Depth (55 to 100 %), Shape, Gate Len (25 to 85 %, so a gate
  always shuts part of a step), Mode (Duck one time in four), Stereo (Mono half the time),
  Dynamics (0 to -60 %, so loud hits open the gate; off two times in three) and Filter (off
  three times in five).
- **Motion** is the rhythm: Rate (1/16 most often, 1/32 to 1/4), Length (16, 32 or 8), Swing (up
  to 60 %, off about half the time) and Pattern. A rolled Pattern is written into the steps the
  way Write does it, so the rhythm is a table pattern or a Random draw with step 1 open, never
  32 unrelated levels, and it always differs from the steps you had.
- **All** rolls both. **Nudge** moves every knob a little (a choice changes one time in five)
  and keeps your rhythm: Pattern stays, and each open step's level moves by up to 12 %.
- **Never rolled**: Output, Write, the Viz values, Dice and Dice Mode. A program change
  leaves Dice Mode alone.

A roll never leaves less than -10 dB of the dry level, worked out from the gain law before you
hear it: a sparse rhythm under a deep, short gate gets a lighter Depth, and in Motion mode
(which may not touch Depth) the rhythm is rolled again. The roll reaches the MPC's screen
through the same report queue as Write, at most 12 values per screen frame.

## CPU

Measured with the render harness on a desktop CPU, as a share of real time. The project's
budget on this harness is 0.3 % for a typical program and 0.6 % for the worst case, its
stand-in for 8 % and 15 % of an MPC Live II core:

- Init: **0.053 %**
- Heaviest of the 82 programs (FILT Filter Pan: the low-pass gate on both channels, Auto-Pan):
  **0.084 %**
- Worst single block for Init and the heaviest program at a 32-frame buffer (0.73 ms a block):
  0.4 to 5 % of that block's real-time budget. That figure moves run to run because on a
  desktop one block in a few thousand is interrupted by the OS; the check only holds it under
  25 %, so a worst block is never near a dropout.
- A Dice press does its level estimate (at most 8 draws, each 1024 gain evaluations) inside
  one block, once per press.

The step clock, the shape tables and the dynamics map are the whole cost; the low-pass gate
adds about 30 %, and it only runs while Filter is above zero.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Pulse
vendor/mpc-plugin-builder-sdk/.sdk-tools/host_sim plugins/Pulse/build/native/pulse.dylib test --block 32
.venv/bin/python -I plugins/Pulse/tests/check.py            # all checks, about 15 seconds
.venv/bin/python -I plugins/Pulse/tests/check.py --only swing,duck --keep /tmp/pulse
```

`tests/check.py` renders scenarios through `tools/render/render` and measures them;
`tests/write_probe.cpp` is a tiny host that sees what the render harness cannot - the automation
reports it ignores, and a transport it reports as stopped (compiled on demand by the `write` and
`freerun` checks). `tests/fx_host.cpp` plays a fixed input (a drum loop over a sustained Cmaj7
pad, written by check.py) and reads every parameter back, for the bank and Dice checks. The
sound checks below the bank were written against the defaults before Init (the Trance Gate
values), so they set those by name. The checks and their latest results, 38 checks, 0 failed:

| Check | Result |
|---|---|
| Trance pattern per-step RMS at 120 bpm, steady sine | every open step within **0.02 dB** of `L x sqrt(Gate Len - 1.25 w)` predicted from the contract; closed steps 225 dB below the dry signal |
| Length 4 | steps 5-8 repeat steps 1-4 to 0.00 dB |
| Swing 0 / 60 / 100 % at 1/4 | every second step starts 0 / 100 / 166.7 ms late, worst error **1.2 ms** (the gain's own 50 % crossing) |
| Clicks, Shape 100 hard gate | largest sample-to-sample jump 0.58 of the bound `max|diff(dry)| + max|dry| x Depth x (1 - e^(-1/44.1))` |
| Clicks, 13 parameter moves while playing (Gate Len, Shape, Swing, Rate, Mode, Length, Stereo, a pattern Write, Filter, Depth) | 0.51 of the same bound with the filter's share added |
| Gate Len 100 with Shape 100 | gain exactly 1.000 across step boundaries: no dip |
| Duck recovery at Shape 0 / 50 / 100, Gate Len 50 % of a 1/4 | dips to 3 / 5 / 7 % and is back to 95 % after 191 / 168 / 98 ms, all inside the 250 ms Gate Len |
| Write (Offbeat, Full) | all 32 steps exact, Write back to Off, 33 values reported over 3 screen frames, at most 12 per frame |
| Write (Random, four presses) | four different patterns, step 1 open every time, 15 to 21 steps open |
| Free-run: two seconds playing, then the transport reported stopped | the step clock keeps a **125.4 ms** period against the 125.0 ms of a 1/16 at 120 bpm (one screen tick of measuring slack), every transition advances one step, and the first step after the stop is the one the playing clock had reached |
| Stereo Mono / Spread / Ping-Pong / Auto-Pan | channels identical; right lags by 61.5 ms (half a 62.5 ms step); even and odd steps 222 dB apart; the two gains sum to 1.000 with a spread of 8e-8 |
| Filter 100 on noise | closed steps lose **67 dB** above 2 kHz but stay at -45 dB broadband (a low-pass gate, not a mute) |
| Filter 0 | closed steps fully silent |
| Recall, all 82 programs | each program dumped out of the plugin equals the same values set by name, value for value and sample for sample |
| Program 0 | named Init and equal to the defaults |
| The nine programs of earlier versions | every value as before, under the new tagged names |
| Names | Init, then seven contiguous category blocks; longest name 23 characters |
| Distinct | every pair of programs differs in at least 2 parameters (closest: Init and GATE Hard 16ths) |
| All 82 programs on the fixed input at a 128 block | finite, under 0 dBFS, no DC, not silent; levels -7.2 to -0.1 dB against the input, all within 4.0 dB of the bank median (window 9 dB) |
| Init and one program per category at blocks 32/128/512, with two Random writes | finite and under 0 dBFS |
| CPU | Init 0.053 %, heaviest program 0.084 to 0.088 %, worst single block 0.4 to 2.9 % of its budget (the higher figure beside other builds) |
| Dice All / Sound / Motion / Nudge, 8 rolls each from Init | only the mode's group moves, Output, Write and Dice Mode never, Dice back to Off, 8 distinct patches, peaks at most -1.5 dBFS, levels -3.7 to +3.1 dB against Init (Init is -3.4 dB against the input); Nudge's largest knob move 0.19 of its travel |
| Nudge from four programs outside the Dice's ranges (Depth 40, Swing 100, Dynamics +60 and -100) | largest knob move 0.19 of its travel, level -2.6 to 0 dB against the program |
| A program change | keeps Dice Mode |
| Dice level floor on the sustained pad alone | lowest roll -10.3 dB against the dry pad (Motion from a short hard gate at full depth), -9.4 dB (All from Init); with the floor disabled these were -14.9 and -11.2 |
| Dice and Write reports | every changed parameter reported with its final value, Dice and Write included, at most 12 per screen frame |

## Known limits

- Rate, Length, Swing, Shape, Gate Len, Mode and Stereo are read once per block, so a knob move
  lands at the next block boundary (up to 11.6 ms at a 512-frame buffer). The gain is smoothed
  per sample either way, so a move never clicks; it just quantises to the buffer.
- The step levels follow the parameters over 5 ms. Automating a step at audio rate is not a
  feature.
- Dynamics follows a single follower on `max(|L|, |R|)`, so it never pans the depth.
- The low-pass gate's cutoff updates every 16 samples (0.36 ms). At 1/32 with Shape 100 the
  cutoff sweep is stepped at that rate; it is inaudible on the material this is for, but it is
  not a sample-accurate filter sweep.
- Free-running (transport stopped) the phase is kept, but a tempo change while stopped moves
  the grid immediately rather than gliding.
- Viz parameters update about 30 times a second, so the on-screen playhead can lag the sound by
  up to 33 ms at fast rates. The MPC's screen cannot do better.

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PpLs`, Knob FX mapping).
- `src/Pulse.cpp`: parameters, the bank, the Dice rules, the pattern table and the per-sample
  signal flow.
- `ui.json`: the fallback on-screen controls (UI kit "violet", three pages).
- `skins/`: the generated Peacock skin (`ui/peacock_skin.py Pulse`, scene in `ui/art_pulse.py`).
- `tests/check.py`, `tests/write_probe.cpp`, `tests/fx_host.cpp`: the checks above.

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands), including its state variable
filter (Cytomic / Andy Simper topology) and its smoother and tempo helpers, plus Peacock's
shared `peacock::VizValue` and `peacock::valueWithUnit` (MIT). No third-party code beyond those.
