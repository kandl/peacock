# Halo

A shimmer reverb for Akai MPC standalone hardware, by Peacock.

Halo is an 8-line feedback delay network reverb whose tail two shimmer voices pitch shift and
feed back into it, so every trip round the tank climbs (or falls) another interval until the
damping takes it away. The voices can go up, down, or both at once. Pre-delay and the time
between climbs can follow the tempo. Detune turns a voice into a chorus of the tail, and Freeze
holds whatever is ringing for as long as you like.

## Signal flow

```
in -> pre-delay -> 4 allpass diffusers per side -> 8-line tank -> width -> ducking -> mix -> out
     (ms or Sync)                                   ^         |
                                                    |         v
                         7 kHz low pass <- voice A + voice B (A/B Mix) <- tank taps
                                  each voice: 18 dB/oct input filter -> grain shifter
```

- The tank: 8 delay lines of prime lengths (65 to 157 ms at Size 100 %), mixed by an 8-point
  Walsh-Hadamard matrix every trip. Each line ends in a short allpass, has its own high
  damping and low cut, and 4 of the 8 lines are slowly modulated.
- Decay is the RT60 at 1 kHz: every line loses 60 dB in that time whatever its length.
- Each voice is a stereo grain pitch shifter (`src/halo_shift.h`): three overlapping 180 ms
  grains, each starting at a random read offset, so a held note comes out at its true pitch
  with a slow, chorus-like movement instead of a buzz beside it. Up voices are low passed
  before the shift so nothing folds back; down voices are high passed so their output stops at
  80 Hz and a falling cascade cannot pile up as sub-bass.
- Shimmer: each climb carries 0.9 x Shimmer of the energy of the one below it, budgeted on the
  tank's longest-ringing band, so even Shimmer 100 % with Decay 30 s and an up and a down voice
  dies away instead of building up.
- A/B Mix shares the shimmer between the two voices at equal power: A alone, B alone, or both,
  each climb equally loud.
- Detune does not go round the loop: a copy of the tail 8 cents sharp on the left and 8 cents
  flat on the right is added to the wet signal.
- Step delays every climb so it lands one note division after the one before (for example a
  rising octave on every beat), instead of as fast as the tank allows (about 180 ms).

## Parameters

| Name | Range | What it does |
|---|---|---|
| Output | -24..+12 dB | Output level |
| Mix | 0..100 % | Dry/wet |
| Decay | 0.3..30 s | Reverb time (RT60 at 1 kHz) |
| Size | 0..100 % | Tank size, 0.2x to 1x the line lengths. Moving it bends the tail's pitch slightly, like a tape varispeed, never clicks |
| Shimmer | 0..100 % | How much of the tail climbs each trip (Detune voices: level of the detuned copies) |
| Voice A | Oct Up, 5th Up, Oct+5 Up, 2 Oct Up, Oct Dn, Detune, 4th Up, 4th Dn, 5th Dn, Oct+5 Dn, 2 Oct Dn | Pitch of the first shimmer voice |
| Pre-Delay | 1..500 ms | Gap before the reverb starts (Sync Off) |
| Diffusion | 0..100 % | Smearing of the input and inside the tank. Lower for a grainier, more echoey onset |
| Hi Damp | 1..18 kHz | Above this the tail loses its highs faster (15 dB per second more at the set frequency) |
| Low Cut | 20..1000 Hz | Below this the tail loses its lows faster |
| Mod Depth | 0..100 % | Depth of the slow line modulation (up to 40 samples): chorus and smoothness in the tail |
| Mod Rate | 0.05..5 Hz | Speed of that modulation |
| Width | 0..100 % | Stereo width of the wet signal (0 % = mono) |
| Ducking | 0..100 % | Turns the wet down by up to 24 dB while you play, so the tail blooms in the gaps |
| Freeze | Off/On | Holds the tail: new input stops entering, the tail neither grows nor dies |
| Voice B | as Voice A | Pitch of the second shimmer voice |
| A/B Mix | 0..100 % | Share of the shimmer that goes to voice B: A, 70/30, 50/50, ..., B |
| Sync | Off/On | Pre-delay from Division at the MPC's tempo (at most 2 s) |
| Division | 1/64 .. 4/1 | Synced pre-delay |
| Step | Off, 1/16, 1/8T, 1/8, 1/4T, 1/8D, 1/4, 1/4D, 1/2 | Time between climbs at the MPC's tempo (at most 2 s). Off: as fast as the tank allows |
| Dice | Off/On | Press: a random patch (see Dice). Springs back to Off |
| Dice Mode | All, Sound, Motion, Nudge | What a press of Dice rolls |

Up and down at once: set Voice A to an up interval, Voice B to a down one and A/B Mix to 50 %.

Old projects: Voice A is the old Interval parameter (same id). Oct Up, Fifth (now 5th Up),
2 Oct (now 2 Oct Up), Oct Dn and Detune load as they were. Oct+5th was an octave on the left and
an octave and a fifth on the right; it loads as Oct+5 Up, an octave and a fifth on both sides.
The new parameters load at their defaults (A/B Mix 0 %: voice B silent; Sync and Step off), so
an old project plays the single-voice shimmer it had, through the new shifter.

Freeze notes: the level is held by a slow trim on the tank's energy, so a frozen sound stays
at the level it had when you pressed Freeze. Damping and shimmer keep working while frozen,
so with Shimmer up the held sound keeps rising toward Hi Damp (turn Shimmer down to hold a
chord as it is). While frozen, Low Cut moves to 20 Hz so the chord keeps its bass, by the
share of the shimmer that climbs: a falling voice keeps Low Cut as the floor of its cascade.

## Programs

**Init** (program 0, and what Halo loads with): a 4 s hall at Size 70 % with one Oct Up voice at
Shimmer 40 %, Mix 35 %, 20 ms pre-delay, Hi Damp 7 kHz, Low Cut 120 Hz, no line modulation, no
ducking, Sync and Step off. Voice B waits at Oct Dn: turn A/B Mix up for up and down at once.

78 more in eight categories. The ten programs of the first bank keep their sounds (Shimmer Hall
was the old default: Init with a 6 s Decay and Mod Depth 30 %).

| Tag | # | Programs |
|---|---|---|
| SHIM | 14 | Shimmer Hall, Cathedral Fifths, Short Sparkle, Bright Octaves, Soft Octave, Rising Fifths, Rising Fourths, Two Octaves Up, Twelfth Glow, Octave Stack, Suspended, Vocal Halo, Small Fifths, Grainy Octave |
| DUAL | 12 | Up and Down, Octave Mirror, Fifth Mirror, Fourth Mirror, Wide Fifths, Open Voicing, Two Way Octaves, Twelfths, Up Lean, Down Lean, Small Mirror, Vast Mirror |
| STEP | 10 | Stairway, Eighth Climb, Quarter Fifths, Dotted Octaves, Triplet Rise, Falling Steps, Up Down Steps, Half Note Halo, Sixteenth Spiral, Fourth Ladder |
| DARK | 8 | Dark Octave, Abyss, Fifth Descent, Fourth Below, Undertow, Night Hall, Low Room, Shadow Chorus |
| WASH | 10 | Infinite Bloom, Detune Space, Ambient Wash, Ducked Pad, Chorus Cloud, Detuned Octaves, Tape Haze, Endless Air, Ducked Halo, Slow Swell |
| FREEZE | 8 | Still Chord, Glass Pad, Dark Drone, Choir Hold, Rising Pad, Fifth Drone, Wide Hold, Organ Hold |
| HALL | 8 | Concert Hall, Large Hall, Cathedral, Bright Hall, Dark Hall, Arena, Canyon, Tempo Hall |
| ROOM | 8 | Small Room, Wood Room, Bright Plate, Drum Booth, Studio Live, Vocal Plate, Tiled Room, Ducked Plate |

SHIM climbs (octaves, fifths, fourths, twelfths, two octaves, stacks of two). DUAL has an up
and a down voice at once (mirrored octaves, fifths, fourths and twelfths, and leaning mixes).
STEP lands each climb on a note division of the tempo. DARK falls. WASH is detuned and ambient
beds and ducked pads. FREEZE programs are made to be frozen (press Freeze while a chord
rings). HALL and ROOM are plain spaces with Shimmer 0. Programs leave Dice Mode as it is.

## Dice

Dice rolls a random patch from ranges chosen to sound like a usable reverb; Dice Mode picks what
a press rolls:

- **Sound**: the space (Decay 0.8 to 12 s, Size 30 to 100 %, Pre-Delay 2 to 120 ms, Diffusion,
  Hi Damp 2 to 15 kHz, Low Cut 30 to 400 Hz, Width, Ducking, Sync and Division up to 1/4) and the
  shimmer (Shimmer 15 to 80 %, sometimes 0; Voice A, mostly upward; Voice B; A/B Mix, a single
  voice about half the time).
- **Motion**: what moves the tail: Mod Depth (up to 60 %), Mod Rate (0.1 to 1.5 Hz) and Step.
- **All**: both. **Nudge**: every knob a small step from where it is (a choice changes one time
  in five): a variation of the current patch, not a new one.
- **Never rolled**: Output, Mix, Freeze, the visualiser value, Dice and Dice Mode. A roll cannot
  change how loud the track is or freeze it.

After a roll, Halo keeps the patch musical: Decay at most what the Size can hold without
ringing (2.5 s at Size 30 %, 12 s at 100 %), less Shimmer the longer the Decay (80 % up to 4 s,
55 % at 12 s) so the tail never swamps the mix, and Mod Depth x Mod Rate at most 50 (about 7
cents of drift). A fix only touches a parameter the mode rolled, and on a Nudge it only stops a
knob going further past a limit than the patch already was.

## Knob FX (MPC Sample)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| Normal | Decay | Shimmer | Mix |
| SHIFT | Size | A/B Mix | Freeze |

## Checks

`tests/halo_checks.py` measures the DSP through the shared render harness
(`tools/render/render`), and the bank and the Dice through `tests/fx_host.cpp` (exact
normalized values in and out, every parameter read back after a render) on a fixed input: 5 s of
a drum loop over a held Cmaj7 pad, peaks at -6 dBFS, then 2 s of silence. Run all of them (under
a minute) with

```
.venv/bin/python -I plugins/Halo/tests/halo_checks.py
```

or name some: `calib rt60 shimmer alias bound freeze density zipper detune voices sync step sub
wake artifacts init recall programs distinct cpu dice`. The DSP checks start from the defaults
they were written against (Decay 6 s, Mod Depth 30 %, before Init). `--base <halo.dylib>` also
measures an older build in `artifacts` and `sub`. Results of the last run (native build, 44.1 kHz):

| Check | Bar | Result |
|---|---|---|
| RT60 vs Decay (500-2000 Hz) | within 15 % | 2 s -> 2.00 s, 10 s -> 9.56 s |
| Oct Up puts energy at 2x and 4x (440 Hz sine, tail 3-8 s) | 20 dB above the floor | 2x and 4x 42 to 43 dB above the floor at Shimmer 40 % and 100 % |
| Aliasing (Shimmer 100 %, Oct Up 15 and 19 kHz, 2 Oct Up 7 and 9 kHz, Oct+5 Up 9 kHz) | fold-back 40 dB down | 42 to 68 dB down |
| Shimmer 100 %, Decay 30 s, Size 100 %, every voice and 7 pairs, 60 s | no growth, finite | chord tails fall 4 to 67 dB from 20-30 s to 50-60 s; drums steady |
| Freeze holds (20 s, 2 s windows), 9 settings incl. two voices and Step | within 3 dB | spans 0.27 to 1.16 dB |
| Echo density after a click (NED, 50 ms mean) | above 0.8 from 100 ms | 0.94, 0.94, 0.93, 0.82 at Size 0, 35, 70, 100 % |
| No clicks on parameter jumps (13 cases incl. voices, A/B Mix, Sync, Division, Step) | under +6 dB above 10 kHz | +1.6 to +5.8 dB |
| Detune: copies at +8 / -8 cents, no glide | copies 3 dB up, glide under 0.3 Hz | +19.0 / +31.8 dB, glide 0.06 Hz |
| A/B Mix (Oct Up / Oct Dn, 440 Hz) | 0 %: up only, 100 %: down only, 50 %: each 3 +- 1.5 dB under solo | other side 31 and 50 dB down; -2.8 and -3.1 dB |
| Sync pre-delay (click, 90 to 140 BPM, 1/16T to 2/1) | within 1 ms | exact to the sample, 2 s cap holds |
| Step (60 ms bursts, 3 notes; mean of two climbs) | within 30 ms of the division | 1/8 at 120: 270 ms, 1/4 at 100: 620 ms, 1/4 at 120: 507 to 519 ms, 1/4D: 766 ms |
| Falling voices, Low Cut 20 Hz, Decay 30 s: 20-40 Hz share of the tail | under -20 dB, loudest octave above 80 Hz | -28 to -41 dB (the old Oct Dn: -11 dB at 6-10 s, -6 dB and the loudest at 20-30 s) |
| A voice coming back from silence | none of its old input | -150 dB |
| Shifted partials (4 notes, tail 3-8 s): share within 4 Hz of the true pitch, level modulation 15-100 Hz | above 0.2, under the tank's own + 6 dB | Oct Up first climb 0.60 and -15.5 dB (old shifter 0.004 and -5.8 dB); Oct Dn 0.80 and -18.0 dB (old 0.18 and -14.4 dB) |
| Init | program 0, equal to the defaults; the wet there; Oct Up climbs | equal; wet -9.0 dB vs the input, tail E(880)/E(440) +12.6 dB; Dice Mode kept over two program changes |
| Recall: each program over another, and its values set by name | every value, every sample equal | 79 programs, 0 mismatches, largest sample difference 0 |
| Every program on the fixed input | finite, peak under 0 dBFS, DC under -40 dBFS, wet above -30 dB | peaks -7.7 to -11.2 dBFS; wet -19.2 to -1.8 dB vs the input |
| Loudness of the bank (output, 1-5 s) | within 4 dB of the median | -1.9 to +2.5 dB around -2.7 dB vs the input |
| Init and 5 programs at blocks of 32 and 512 | as above | worst peak -7.7 dBFS |
| FREEZE programs, Freeze at 3 s | still sounding 1-2 s after the input stops | -8.0 dB vs the input at the quietest |
| Every pair of programs | at least 2 parameters differ | 3081 pairs, fewest 2 (Init / SHIM Shimmer Hall) |
| Dice, 8 rolls per mode (All, Sound, Motion, Nudge) | only the mode's group moves; Output, Mix, Freeze, Dice Mode never; springs back; finite, under 0 dBFS, sounding, distinct; output within 10 dB of Init's, wet at most 8 dB over Init's; Nudge steps at most 0.25 | all hold; output -0.5 to +0.8 dB, wet -4.9 to +1.8 dB vs Init; peaks -8.0 to -8.5 dBFS; Nudge steps up to 0.19 |
| Dice clamps, 96 All rolls | none broken, each one needed | 22, 4 and 6 rolls on the Decay/Size, Shimmer/Decay and modulation limits |
| Nudge from programs outside the Dice ranges (Decay 30 s, Pre-Delay 250 ms, Mod Depth 70 %, Size 15 %) | steps at most 0.25 | 0.18 |
| A project saved with Dice On | loads without rolling | holds |

`host_sim test` passes (20 passed, 0 warnings) at blocks of 32, 128 and 512 frames, at 48 kHz
and with the transport playing.

## CPU

Render harness, drums, desktop build (the MPC's A17 is roughly 25x slower):

- Init: 0.25 % at 128-frame blocks, 0.27 to 0.28 % at 32 (the old single shifter: 0.25 %). A
  voice at zero weight is not run, so one voice costs what the old shimmer did.
- Programs with both voices sounding: 0.28 to 0.29 % at 128-frame blocks, 0.30 to 0.32 % at 32
  (the costliest four of a scan of all 79 programs, two runs while other builds ran).

No transcendental function runs per sample. Per block, coefficients are recomputed only for
values that moved.

## Known limits

- The grains' random offsets leave a slow (under 15 Hz), random level movement on a shifted
  pure tone, a little more than the tank's own modulation gives it. It reads as chorus on
  sustained notes; it is the price of having no periodic buzz and no comb.
- On pure tones the shifted rungs are about 3 dB louder than with the old shifter (whose two
  taps partly cancelled on a held note). Shimmer is calibrated on noise, where the two agree.
- With an up and a down voice the energy stays near the played notes instead of climbing away.
  At default tone settings that is no louder than one voice, but at Shimmer 100 %, Decay 30 s,
  Low Cut 20 Hz and Mod Depth 0 a loud chord swells until the wet limiter holds it at -1 dBFS
  (without the limiter it reached +9 dBFS). The limiter acts at once on the sample that would
  pass the ceiling and recovers over 250 ms; below -1 dBFS it does nothing. The `bound` check
  holds every case under -0.9 dBFS and still requires each tail to decay.
- A climb's start is soft (the grains fade in over up to 180 ms), so Step lands climbs on the
  division within about 20 ms on average; one climb can sit up to 40 ms off.

## Build

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Halo
```

## Project layout

- `plugin.json` - manifest and Knob FX mapping. The `uid` (`Pskr`) matches the C++ `uniqueId`.
- `src/Halo.cpp` - parameters, programs, control maths and the per-block signal flow.
- `src/halo_dsp.h` - the tank, diffusers, filters and pre-delay.
- `src/halo_shift.h` - the shimmer voices' grain pitch shifter.
- `ui.json` - the fallback UI-kit skin (cyan, two pages). `skins/`, when present, is the
  generated skin and wins.
- `tests/halo_checks.py` - the measurements above; `tests/fx_host.cpp` - the host for the bank and Dice checks.

## Licence

MIT. All DSP is original; the visualiser helpers come from `shared/peacock/`.
