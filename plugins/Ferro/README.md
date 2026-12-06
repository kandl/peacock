# Ferro

A tape machine for the MPC, by Peacock. Five machines from a clean 30 IPS master deck to a
worn VHS deck. The saturation is soft and tape-like: highs saturate first, bias trades odd
for even harmonics, and the deeper you drive, the softer the top end gets. Wow, flutter,
hiss and age turn it from glue into lo-fi.

## Controls

| Control | What it does |
|---|---|
| Output | Output level, -24..+12 dB. |
| Drive | How hard the tape is hit, -12..+30 dB. With Auto Gain on, it changes the colour, not the level. |
| Mix | Dry/wet. The dry signal is delayed and phase-matched to the wet path, so 50 % does not comb. |
| Machine | 30 IPS, 15 IPS, 7.5 IPS, Cassette, VHS (table below). Switching glides, it never clicks. |
| Bias | -100 under-biased: lower knee, brighter, grittier, more even harmonics. +100 over-biased: higher knee, darker, softer. 0 is symmetric (odd harmonics only). |
| Wow | Slow pitch wobble plus random speed drift, scaled per machine. |
| Flutter | Fast pitch wobble, scaled per machine. |
| Hiss | Tape hiss, coloured per machine (VHS adds a 59.94 Hz head-switching buzz). 100 % is about -48 dBFS at Drive 0. |
| Age | Dropouts that take the highs first, extra HF loss, level wander, crinkle. |
| Tone | Tilt EQ around 900 Hz, ±5 dB at the extremes. |
| Head Bump | 0..100 %, 50 % is the machine's own bump; 100 % doubles it. |
| Auto Gain | Keeps the loudness steady while Drive moves (measured below). |
| Dice | Rolls a new patch (see Dice). Springs back by itself. |
| Dice Mode | What Dice rolls: All, Sound, Motion or Nudge. |

MPC Sample (Knob FX): knobs Drive, Wow, Age; with SHIFT Tone, Machine, Mix.

## Programs

Program 0 is **Init**, the default and the sound of a freshly loaded Ferro: 15 IPS at Drive
+9 dB (the middle of the knob), Bias 0, Head Bump 50 %, Tone 0, Auto Gain on, Mix 100 %, and
no wow, flutter, hiss or age. A plain tape machine to start from.

Then 79 programs in eight categories; the tag starts the name ("DRUM Boom Bap"):

- **BUS** (10): Studio Glue, Master 30, Half Inch, Soft Knee, Low End Lift, Bright Print, Warm Night, Parallel Glue, Hot Print, Tight Lows.
- **DRUM** (12): Hot 15, Lo-Fi Drums, Kick Thump, Snare Crack, Smash, Parallel Smash, Loop Glue, Dusty Break, Boom Bap, Crunch Hats, Room Squash, Soft Transient.
- **BASS** (8): Round Body, Sub Bloom, Growl, Warm Felt, Grit Edge, Boom Tape, Dub Tape, Tight Mid.
- **KEYS** (10, keys, synths and guitars): EP Warmth, Synth Glue, Saturated Pad, Organ Drive, Piano Bloom, Guitar Tape, Dark Felt, Bright Air, Lead Bite, Silk Strings.
- **VOX** (6): Vocal Sheen, Warm Vocal, Old Radio, Chop Grit, Tape Double, Breath Tame.
- **LOFI** (14, cassette and VHS character): Cassette Dream, VHS Ghost, Pocket Player, Mixtape, Boombox, Answer Machine, VHS Rental, Late Night TV, Chillhop Tape, Tape Sampler, Home Taper, Camcorder, Sun Faded, Clean Cassette.
- **WARP** (10, wow and flutter as the effect): Wobbly Memory, Seasick, Flutter Box, Slow Drift, Vibrato Tape, Melted, Chorus Tape, Stretched, Pitch Sway, Wonky Keys.
- **WORN** (9, old and damaged tape): Broken Deck, Attic Reel, Dropouts, Chewed Tape, Hiss Bath, Basement Find, Archive Dub, Last Copy, Crinkled.

Each program is written in `src/Ferro.cpp` as Init plus the values it changes. Loading one
leaves Dice Mode as it was.

## Dice

Dice rolls a random patch from ranges chosen for a tape machine, never the whole travel of a
knob. Dice Mode picks what a press rolls:

| Mode | What it rolls |
|---|---|
| Sound | Machine (15 IPS, 7.5 IPS and Cassette twice as likely as 30 IPS and VHS), Drive +2..+18 dB, Bias -50..+50, Tone -35..+30, Head Bump 25..75 %, Hiss 4..35 % (off 55 % of the time), Age 5..50 % (off 60 % of the time). |
| Motion | What moves the pitch: Wow 3..60 % (off 35 % of the time; it also scales the slow drift), Flutter 0..45 %. |
| All | Both. |
| Nudge | Everything above a small step from where it is: a tenth of its range either way, Machine one press in five. A variation, not a new patch. |

Never rolled: Output, Mix, Auto Gain and Dice Mode. With Auto Gain off, Drive sets the level
as much as the colour, so a roll leaves Drive where it was. Drive starts at +2 dB because
below that the tape does not round peaks off, and a dark Tone with a big Head Bump would only
add level to a kick. Over 200 rolls (`check.py dice`) the output stays within -2.0..+2.4 dB
of Init's level, and no peak rises more than 1.6 dB over the input's.

## Signal flow

Per channel:

```
in -> Drive -> record pre-emphasis (high shelf)
   -> 2x oversampled curve: halfband up -> ADAA droop fix -> + bias offset
      -> tape curve with antiderivative anti-aliasing -> level-dependent lag -> halfband down
   -> playback de-emphasis (exact inverse shelf) -> DC blocker
   -> head bump + dip an octave above -> machine HF loss (2nd-order low pass)
   -> wow and flutter (Hermite-interpolated delay)
   -> age (HF shelf, dropouts, crinkle) -> hiss -> tone tilt -> auto gain
   -> mix with the aligned dry signal -> Output
```

The tape curve is a 7th-order polynomial, `f'(x) = (1 - (x/L)^2)^3` up to `L = 35/16`, flat
(±1) beyond. Its knee is soft and its ceiling smooth, so it never sounds like a fuzz clipper.

## Machines

Every difference between machines is one row of data, `kMachines` in `src/ferro_dsp.h`.
The playback columns below are measured (`tests/measure.py response`, white noise at
-40 dBFS, Drive 0, Head Bump 50 %).

| Machine | HF loss (-3 dB) | Head bump | Dip | Record emphasis | Headroom | Wow | Flutter | Hiss |
|---|---|---|---|---|---|---|---|---|
| 30 IPS | 19.9 kHz | +1.6 dB at 46 Hz | -0.3 dB at 102 Hz | +4 dB from 9 kHz | +3 dB | 0.45 Hz | 9.5 Hz | -6 dB, airy |
| 15 IPS | 15.9 kHz | +2.2 dB at 65 Hz | -0.3 dB at 148 Hz | +6 dB from 4.5 kHz | 0 dB | 0.55 Hz | 8 Hz | -3 dB |
| 7.5 IPS | 11.0 kHz | +2.8 dB at 89 Hz | -0.3 dB at 205 Hz | +8 dB from 2.3 kHz | -1 dB | 0.6 Hz | 7 Hz | 0 dB |
| Cassette | 7.9 kHz | +2.5 dB at 105 Hz | -0.5 dB at 250 Hz | +10 dB from 1.4 kHz | -3 dB | 0.7 Hz | 6.5 Hz | +2 dB, bright |
| VHS | 5.4 kHz | +2.0 dB at 135 Hz | -0.7 dB at 312 Hz | +9 dB from 1.8 kHz | -2 dB | 0.35 Hz | 5 Hz | +1 dB, dark, buzz |

## Measurements

All numbers come from `tests/`, through the render harness (`tools/render/render`) or
`tests/fx_host.cpp`, at 44.1 kHz.

### Harmonics (1 kHz sine at -12 dBFS, 15 IPS; `measure.py thd`)

| Drive | Bias | THD | H2 | H3 |
|---|---|---|---|---|
| 0 dB | -50 | 0.82 % | -42.0 dBc | -53.7 dBc |
| 0 dB | 0 | 0.15 % | below -150 | -56.5 dBc |
| 0 dB | +50 | 0.58 % | -44.8 dBc | -59.6 dBc |
| 12 dB | -50 | 4.5 % | -30.3 dBc | -29.7 dBc |
| 12 dB | 0 | 2.4 % | below -150 | -32.6 dBc |
| 12 dB | +50 | 2.8 % | -33.0 dBc | -35.6 dBc |
| 24 dB | -50 | 25.7 % | -29.5 dBc | -12.4 dBc |
| 24 dB | 0 | 22.8 % | below -145 | -13.1 dBc |
| 24 dB | +50 | 19.9 % | -27.1 dBc | -14.4 dBc |

Bias away from 0 makes H2 dominant at low drive (+12 to +15 dB over H3 at Drive 0), as on
real tape. Under-bias (-50) distorts more than over-bias (+50) at every drive.

### Highs saturate first (`measure.py hfcomp`)

Level change from Drive -12 to Drive +12 at 1 kHz and 10 kHz (-12 dBFS sines). 10 kHz is
compressed more by 0.4 dB (30 IPS), 1.9 dB (15 IPS), 4.0 dB (7.5 IPS), 6.8 dB (Cassette),
5.4 dB (VHS). Slower machines lose highs as they are driven, which is the tape sound.

### Aliasing (5 kHz sine at -12 dBFS, Drive 30; `measure.py alias`)

Energy of everything that is not a harmonic, relative to the harmonics, 20 Hz..20 kHz:

| Machine | Bias 0 | Bias -100 |
|---|---|---|
| 30 IPS | -78.4 dB | -58.7 dB |
| 15 IPS | -54.7 dB | -46.4 dB |
| 7.5 IPS | -50.5 dB | -44.2 dB |
| Cassette | -49.1 dB | -46.1 dB |
| VHS | -50.6 dB | -49.7 dB |

Why 2x oversampling with antiderivative anti-aliasing (ADAA). `tests/sat_bench.cpp` runs the
curve alone on the same sine, without Ferro's calibration and emphasis (alias level; time
per sample on an M1 Max):

| Method | Gain 30 dB | Gain 40 dB | ns/sample |
|---|---|---|---|
| no oversampling (tanh) | -13.6 dB | -11.0 dB | 0.3 |
| 2x, plain curve | -31.3 dB | -20.0 dB | 11.4 |
| **2x + ADAA (Ferro)** | **-49.1 dB** | **-38.5 dB** | **11.5** |
| 4x, plain curve (tanh) | -62.6 dB | -31.8 dB | 13.9 |
| 4x + ADAA | -81.1 dB | -54.9 dB | 18.6 |

ADAA buys 18 dB at 2x for almost no time. Against 4x without ADAA the answer depends on how
hard the curve is hit; they cross near 37 dB. In Ferro, Drive 30 on a -12 dBFS 5 kHz tone
means 25 dB (30 IPS) to 38 dB (Cassette) at the curve, after calibration, pre-emphasis and
headroom. Real drums peak 10 dB hotter than that sine, which puts them at 35 to 48 dB: there
2x + ADAA aliases less than 4x plain (by 6.7 dB at 40 dB) and costs 17 % less. 4x + ADAA is
better at every level, but the record stage would cost about 10 ns more per channel and
sample, an estimated 0.31 % for the default program, over the 0.3 % budget.

The lag that softens saturated highs follows a 300 Hz envelope of the curve output, not the
output itself. A coefficient that moved with every half cycle measured 16 dB more aliasing.

### Wow and flutter (pitch of a 1 kHz sine, peak / RMS cents; `measure.py wow`)

| Machine | Wow 10 / Flutter 10 | Wow 100 | Flutter 100 | Both 100 |
|---|---|---|---|---|
| 30 IPS | 1.0 / 0.5 | 7.1 / 4.2 | 3.1 / 2.1 | 10.0 / 4.7 |
| 15 IPS | 1.8 / 0.8 | 13.3 / 7.2 | 5.1 / 3.5 | 17.9 / 8.1 |
| 7.5 IPS | 3.1 / 1.3 | 21.9 / 12.1 | 8.2 / 5.7 | 30.3 / 13.3 |
| Cassette | 4.4 / 2.2 | 32.7 / 19.9 | 12.3 / 8.5 | 44.7 / 21.6 |
| VHS | 6.2 / 2.9 | 52.5 / 27.8 | 10.4 / 7.1 | 62.8 / 28.7 |

Left and right differ by 0.1 to 5 cents RMS, enough to widen without smearing the image.
Jumping Wow and Flutter 0 -> 100 -> 0 changes the pitch by at most 0.39 cents per ms; the
steady Cassette wobble at 100 % alone moves 0.65 cents per ms. The delay amplitudes glide
through two cascaded smoothers (350 ms each), so the base delay never steps the pitch.

### Auto Gain (drums; `measure.py autogain`)

Output loudness minus input loudness (K-weighted, LU), Drive -12..+30 in 3 dB steps:

| Machine, bias | Worst deviation | Spread across Drive |
|---|---|---|
| 30 IPS | 0.85 LU | 0.19 LU |
| 15 IPS | 0.73 LU | 0.20 LU |
| 7.5 IPS | 0.79 LU | 0.39 LU |
| Cassette | 0.44 LU | 0.15 LU |
| VHS | 0.35 LU | 0.25 LU |
| 15 IPS, Bias -100 / +100 | 1.23 / 0.30 LU | 0.54 / 0.18 LU |
| Cassette, Bias -100 / +100 | 0.57 / 0.17 LU | 0.37 / 0.19 LU |

How: with Auto Gain off, the loudness changes by Drive plus a compression loss. Across 5
machines and 3 biases, that loss is one curve of the effective drive
`Drive - headroom - 3.01 * bias + 0.3 * (emphasis - 6)`, to within 0.39 LU
(`tests/autogain_fit.py`). The makeup is minus both. The constant offsets (+0.7 LU on
15 IPS) are the head bump: that is tone, so it stays. The table is calibrated on drums
peaking at -2 dBFS. Quieter material compresses less, so at Drive +30 a chord peaking at
-8 dBFS comes out up to 4.4 LU louder.

Crest factor of the drums falls steadily with Drive (15 IPS): 15.3 dB in, 14.0 at Drive 0,
11.2 at +12, 7.3 at +24, 6.2 at +30. The curve compresses smoothly; it does not hard-clip.

### Age (two-tone 1 kHz + 8 kHz, Cassette, 20 s; `measure.py age`)

| Age | Static loss 1k / 8k | Dips > 1 dB | Deepest dip (1k) | 8k during it | Fastest change |
|---|---|---|---|---|---|
| 30 | -0.1 / -3.2 dB | 6 | -4.8 dB | 5.6 dB deeper | 0.45 dB/ms |
| 60 | -0.3 / -6.7 dB | 12 | -6.1 dB | 9.1 dB deeper | 0.54 dB/ms |
| 100 | -1.0 / -12.0 dB | 55 | -14.5 dB | 12.6 dB deeper | 1.48 dB/ms |

Dropouts fade in over 3 to 10 ms and out over 12 to 42 ms, and take the highs first. No
gap is ever digital: the fastest level change is 1.5 dB per ms.

### Clicks (`measure.py clicks`)

HF energy above 12 kHz, loudest 1 ms within 100 ms of an abrupt jump, under a -12 dBFS
1 kHz sine. Machine 30 IPS -> VHS: -97 dBFS. Bias -100 -> +100: -114 dBFS. Mix 100 -> 0:
-120 dBFS. Tone, Output, Auto Gain, Head Bump, Wow, Age: below -100 dBFS. Drive 6 -> 30
only raises the harmonics to their new steady level. EQ coefficients ramp per sample while
anything that shapes them moves, and the dry allpass warms up on its history when Mix
leaves 100 %.

### Programs (`check.py`)

On a drum loop with a sustained chord under it (peaking at -1.6 dBFS), every program is
finite, peaks at -0.65 dBFS at most and has DC under 1.5e-4. Auto Gain keeps the bank
together: the output sits 1.5 dB over the input at the median, and the whole bank within
-2.6 (KEYS Bright Air) and +3.0 dB (BASS Dub Tape) of that. Init and five others render the
same output at blocks 32, 128 and 512. Every program set back by name sounds the same, sample
for sample, and every pair of programs differs in at least three parameters.

### CPU (`tests/cpu.py`, block 128, median of 5 interleaved runs, M1 Max)

| Program | CPU |
|---|---|
| Init (default) | 0.237 % |
| Programs at Mix 100 % | 0.234..0.295 % |
| Programs under Mix 100 % (the dry path runs: Parallel Glue, Parallel Smash, Room Squash, Grit Edge, Lead Bite, Vocal Sheen, Tape Double, Chorus Tape) | 0.311..0.321 % |
| Worst: VHS, Drive 30, Bias -100, Wow/Flutter/Hiss/Age 100, Mix 50 | 0.375 % |

Measured with other builds running on the same machine; the old default program measured
0.225 % on a quiet one. Budget (docs/DESIGN.md): 0.3 % typical, 0.6 % worst.

## Plugin-specific checks

1. `measure.py thd`: Bias 0 gives H2 below -140 dBc; Bias ±50 at Drive 0 gives H2 above H3.
2. `measure.py alias`: aliases at least 44 dB under the harmonics on every machine at Drive 30.
3. `measure.py autogain`: every case within 1.5 LU of the input across Drive -12..+30.
4. `measure.py wow`: the Wow/Flutter jump changes pitch by less than 1 cent per ms.
5. `measure.py clicks`: no jump puts more than -90 dBFS above 12 kHz beyond the new steady state.
6. `check.py`: the program bank (names, Init, recall, level, block sizes, distinctness), the
   Dice in every mode and the CPU of every program; PASS/FAIL per check, about 20 s.

## Install

- MPC (Live II and others): MPC OS 3.10.1 or later. In Preferences -> Enhancements (Beta),
  turn on Enable Enhancements and External Plugin Support. Ferro is listed under External
  Plugins.
- MPC Sample: firmware 1.4.0 or later. In MIDI Config, turn on Dev Enhancements (Beta) and
  Custom Plug-In Support. Ferro runs as a Knob FX with the six controls above.

## Build

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Ferro
python3 vendor/mpc-plugin-builder-sdk/tools/package.py plugins/Ferro
```

Measurements (from the repository root, after a build):

```
.venv/bin/python -I plugins/Ferro/tests/check.py
.venv/bin/python -I plugins/Ferro/tests/measure.py all
.venv/bin/python -I plugins/Ferro/tests/cpu.py
```

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PlnB`, Knob FX mapping).
- `src/Ferro.cpp`: parameters, programs, control rate and the audio path.
- `src/ferro_dsp.h`: the machine table and DSP blocks (tape curve with ADAA, halfband,
  ramped filters, Hermite delay, oscillators).
- `ui.json`: the SDK UI-kit fallback skin.
- `tests/`: the bank and Dice checks (`check.py`, playing through `fx_host.cpp`),
  measurement scripts (`measure.py`, `cpu.py`, `autogain_fit.py`), the anti-aliasing bench
  (`sat_bench.cpp`, `analyse_alias.py`) and the halfband design (`halfband_design.py`).

## License

MIT. The 2x halfband uses the polyphase IIR structure of Laurent de Soras' HIIR library
(public domain); the coefficients are designed in `tests/halfband_design.py`.
