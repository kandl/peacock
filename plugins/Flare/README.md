# Flare

A creative distortion for the MPC, by Peacock. Six circuits, each modelled on its own terms:
a sagging tube, a gated fuzz, a wavefolder, an octave rectifier, a quantiser that shreds the
signal in steps that follow its own level, and an op-amp too slow to keep up. All run 4x
oversampled with antiderivative anti-aliasing. An LFO and an envelope follower move the
circuit by themselves, and a feedback loop round it, a short delay or tuned to a note, rings,
barks and sings without ever running away.

## Controls

| Control | What it does |
|---|---|
| Output | Output level, -24..+12 dB. |
| Drive | How hard the circuit is hit, 0..40 dB. With Auto Gain on it changes the colour, not the level. |
| Mix | Dry/wet within the band the circuit takes. The dry signal is the input itself, only delayed by the latency; the wet's phase is aligned to it, so 50 % does not comb. |
| Circuit | Tube, Fuzz, Fold, Rectify, Shred, Slew (below). Switching crossfades over 40 ms. |
| Bias | Per circuit: Tube's operating point (even harmonics), Fuzz's bias, the folds' asymmetry, an offset before the rectifier, Shred's grid offset, Slew's rise against fall rate. |
| Character | Per circuit: Tube's sag, Fuzz's gate and sputter, Fold from round sine folds to sharp triangle folds, Rectify from half wave to full wave (the octave), Shred's resolution (10 to 1.5 bits), Slew's slew limit (20 kHz to 120 Hz). |
| Low Cut | High pass (12 dB/oct) before the circuit, 20..1000 Hz; off at 20 Hz. Only the circuit's input: a band left clean keeps its lows. |
| Emphasis | A tilt round 900 Hz into the circuit (up to 14 dB), undone after it: + makes the highs distort first, - the lows. |
| Tone | After the circuit: the highs above 1 kHz ±6 dB; dark also closes a low pass (19 kHz to about 4 kHz). |
| Band | Full, Low or High: which band goes through the circuit; the other stays clean. |
| Crossover | Where Band splits, 80..6000 Hz (Linkwitz-Riley, 24 dB/oct). |
| Auto Gain | Holds the loudness while Drive, Character and Feedback move (measured below). |
| Feedback | The loop round the circuit, -100..+100 %. It sings on its own above about 83 %. Negative inverts the return: a hollow, barking resonance. |
| Fb Time | The loop's length, 1..50 ms. |
| Fb Tune | On: the loop is one period of Fb Note instead, so it rings at that pitch. |
| Fb Note | The loop's note, C0..B4 (C3 = MIDI 60). |
| LFO Shape | Sine, Triangle, Saw Up, Saw Dn, Square, S&H, Drift (a smooth random wander). |
| LFO Sync | Off: LFO Rate. On: LFO Div, locked to the bar while the host plays. |
| LFO Rate | 0.02..20 Hz. |
| LFO Div | 1/64 to 2 bars, dotted and triplet. |
| LFO>Drive, LFO>Bias, LFO>Char, LFO>Tone | How far the LFO moves each, ±100 % (Drive: ±18 dB). |
| Env Time | The envelope follower's release, 10..2000 ms (attack 3 ms). |
| Env>Drive, Env>Bias, Env>Char, Env>Tone | How far the input's level moves each, ±100 %: + more as the input gets louder, - less. |
| Stereo | How differently left and right move: the right LFO up to half a cycle later (its own random stream for S&H and Drift), the follower per side. |
| Dice | Rolls a new patch (see Dice). Springs back by itself. |
| Dice Mode | What Dice rolls: All, Sound, Motion or Nudge. |

MPC Sample (Knob FX): knobs Drive, Tone, Mix; with SHIFT Circuit, Bias, Character.

## The circuits

| Circuit | Model | Character | Bias |
|---|---|---|---|
| Tube | A soft asymmetric triode curve; the supply sags under the output's level (8 ms in, 150 ms out): less gain in (bloom), the operating point toward cutoff, a lower ceiling. Voiced at 12 kHz. | sag, none to heavy | operating point |
| Fuzz | Two transistors: a dead zone (the gate) and two different knees; the input's envelope drags the bias down (2 ms in, 90 ms out), so gate and clipping move against each other as a note decays: sputter. Voiced at 6.5 kHz. | gate and drag | bias |
| Fold | A wavefolder: round sine folds at 0, sharp triangle folds at 100. Voiced at 14 kHz. | fold shape | asymmetry |
| Rectify | Half wave at 0 to full wave at 100, where the fundamental cancels and the octave above takes over. Voiced at 9 kHz. | half to full wave | offset before the rectifier |
| Shred | A quantiser whose grid follows the signal's own level, with a hysteresis dead band that grows with Character, so it sticks on small signals and steps on loud ones. Not a fixed bit crusher: it tracks the input. Voiced at 16 kHz. | 10 to 1.5 bits | grid offset |
| Slew | An op-amp: the bandwidth shrinks as the gain rises, the output can only move so fast, the input stage saturates, soft rails and a diode clip after. High Character turns everything into triangles and swallows the highs. Voiced at 18 kHz. | slew limit 20 kHz to 120 Hz | rise against fall |

Every curve is integrated (first-order ADAA) at 4x, the means within a segment without a
division. Shred's steps are averaged exactly over each 4x sample (where the step falls), and
Slew's input stage is averaged over the input's movement.

## Motion

The LFO is bipolar; the follower is unipolar (0 for an input under -48 dBFS, 1 from -6 dBFS).
Each has a depth into Drive, Bias, Character and Tone, so the distortion can swell with the bar,
step on the sixteenths, wander, or bite harder on every hit. Square and S&H keep 3 ms edges; a
new shape or a Sync switch glides over about 60 ms. Viz Motion on the skin shows where the
modulation sits.

## Feedback

The loop takes the wet signal after Tone, divides it by the circuit's small-signal gain (so a
louder circuit does not mean a louder loop), damps it at 9 kHz and soft-clips it before the
delay line; the delay is shortened by the 4x path's latency, so the whole loop is exactly Fb Time
or one period of Fb Note. The loop's length glides, never faster than 0.1 sample per sample (a
jump from 1 to 50 ms takes half a second and bends the pitch at most about 2 semitones). After a
program change a ringing loop fades out in 15 ms and starts again at its new length rather than
sweeping through every resonance in between. With Auto Gain on, the input into the loop is
turned down as Feedback rises, so the level holds.

## Programs

Program 0 is **Init**, the default and the sound of a freshly loaded Flare: Tube at Drive
+12 dB, Character 30 %, Mix 100 %, Auto Gain on, no motion, no feedback. A warm, plain
saturation to start from.

Then 68 programs in nine categories; the tag starts the name ("RING A Drone"):

- **WARM** (8): Valve Glow, Soft Saturate, Sagging Amp, Even Harmonics, Tape Lean, Dark Bloom, Low Thicken, Breathing Tube.
- **FUZZ** (8): Gated Wool, Zipper Sputter, Bright Buzz, Starved Battery, Thick Wall, Sputtering Hats, Parallel Grit, Choked Decay.
- **FOLD** (7): Glass Folds, Lobe Machine, Asymmetric, Triangle Ripples, Bell Metal, Sweeping Lobes, Bass Harmonics.
- **OCTAVE** (7, the rectifier): Full Wave Up, Half Wave Grit, Ghost Octave, Ring Shimmer, Bias Shift, Bass Doubler, Tidal Wave.
- **SHRED** (7): Crumbled, Coarse Steps, Data Hiss, Tracking Error, Broken Radio, Parallel Bits, Stutter Floor.
- **MOTION** (9, the distortion moving by itself): Drift Engine, Bar Swell, Quarter Pump, Random Steps, Envelope Bite, Wandering Bias, Stereo Wobble, Slew Breath, Dotted Dance.
- **RING** (7, the feedback loop): A Drone, Metallic Comb, Negative Bark, Singing D, Short Room, Rising Howl, Octave Bell.
- **BUS** (7, parallel and band-split colour): Glue Tube, Drum Crunch, Low End Weight, Air Excite, Parallel Fold, Snare Edge, Tape Rounding.
- **FX** (8): Radio Voice, Blown Speaker, Robot Voice, Destroyer, Underwater, Telephone Fold, Bitter Dust, Alien Swarm.

Each program is written in `src/Flare.cpp` as Init plus the values it changes. Loading one
leaves Dice Mode as it was.

## Dice

Dice rolls a random patch from ranges chosen for each part of a distortion, never a knob's
whole travel. Dice Mode picks what a press rolls:

| Mode | What it rolls |
|---|---|
| Sound | Circuit (Tube, Fuzz, Fold and Slew twice as likely as Rectify and Shred), Drive on that circuit's own useful span (Tube 6..28, Fuzz 10..32, Fold 4..26, Rectify 6..24, Shred 6..28, Slew 8..30 dB; a Fuzz with Character over 50 % gets at least 16 dB, so its gate opens), Bias -45..45 (0 a third of the time; halved on Rectify), Character 0..100 (three quarters of it on Slew), Low Cut 20..150 Hz (off half the time), Emphasis -60..60, Tone -55..35, Band (Full two times in three) and Crossover 150..2500 Hz. |
| Motion | Feedback -75..75 (off 40 % of the time), Fb Time 2..40 ms, Fb Tune (one in three) and Fb Note C1..B3; the LFO's shape (Drift three times as likely), Sync, Rate 0.05..6 Hz and Div (1/16 to 2 bars), its four depths -60..60 (each off half the time); Env Time 30..800 ms and the follower's four depths (each off 60 % of the time); Stereo 0..70 %. |
| All | Both. |
| Nudge | Everything above a small step from where it is: a tenth of its range either way. A variation, not a new patch. |

Never rolled: Output, Mix, Auto Gain and Dice Mode. With Auto Gain off, Drive sets the level as
much as the colour, so a roll leaves Drive where it was. Over 200 rolls of All (`check.py dice`)
the output stays within -6.5..+3.4 dB of Init's level (5th to 95th percentile -4.1..+1.5 dB), and
no peak rises more than 2.9 dB over the input's.

## Signal flow

Per channel:

```
in -> Band (Full, or a Linkwitz-Riley split: only the low or the high band goes on)
   -> Low Cut -> + the loop's return -> pre-emphasis
   -> 4x up (two polyphase IIR halfbands) -> the circuit (ADAA) -> 4x down
   -> the circuit's voicing low pass -> de-emphasis -> DC blocker -> Tone
   -> [loop tap: / small-signal gain, 9 kHz damping, soft clip, delay line]
   -> the alignment: an allpass that makes the wet's phase a whole-sample delay
   -> Auto Gain x Mix
   -> + what went round the circuit (the clean band and the unmixed share), only delayed,
        by the same whole samples
   -> Output
```

Latency: 11 samples at 44.1 and 48 kHz (12 at 88.2 and 96 kHz), reported to the host. The 4x
round trip's phase is not linear (its group delay rises from 3.2 samples at DC to 6.5 at
16 kHz), so the wet goes through a fixed allpass (`flare_dsp.h` WetAlign, designed by
`tests/align_design.py`) that straightens it into 10 whole samples, within 3.5 degrees from
20 Hz to 18 kHz; a first-order allpass per circuit makes the voicing low pass's fraction of a
sample up to one whole sample (two at 88.2 and 96 kHz). The dry is never filtered. The feedback loop taps the wet before the
alignment, so its length is unchanged.

Motion and every control run at a control rate of 32 samples, with per-sample ramps inside, so
nothing zippers and the sound does not depend on the host's block size.

## Measurements

All numbers come from `tests/`, through the render harness (`tools/render/render`) or
`tests/fx_host.cpp`, at 44.1 kHz.

### Aliasing (3 kHz sine at Drive 40, Auto Gain on; `measure.py alias`)

The strongest single alias component against the strongest harmonic, worst of Character 0, 30,
70 and 100 %:

| Tube | Fuzz | Fold | Rectify | Shred | Slew |
|---|---|---|---|---|---|
| -82.0 dB | -68.6 dB | -50.6 dB | -56.7 dB | -42.3 dB | -45.4 dB |

Fold and Rectify take less gain into the curve than the others for this reason (a folder at
Drive 40 makes dozens of folds per cycle). Shred's figure is the quantiser's own step pattern
(its steps follow the input, so they are not harmonics of it); Slew's worst component is a
600 Hz product of the slew turning into the soft rails at Character 30.

### Harmonics (1 kHz sine at -12 dBFS, Character 30 %, Auto Gain on; `measure.py thd`)

| Circuit | Drive 0 | Drive 12 | Drive 24 |
|---|---|---|---|
| Tube | 0.20 % (H2 -55 dBc) | 2.2 % (H2 -34 dBc) | 15 % |
| Fuzz | 8.8 % (the gate) | 3.2 % | 30 % |
| Fold | 0.03 % | 0.46 % | 21 % |
| Rectify | 79 % (H2 -2 dBc: half wave) | 79 % | 74 % |
| Shred | 0.41 % | 0.36 % | 33 % |
| Slew | 0.01 % | 1.6 % | 29 % |

At Bias 0 only Tube, Fuzz and Rectify make even harmonics; Fold, Shred and Slew stay
symmetric (H2 under -98 dBc) until Bias moves them.

### Auto Gain (`measure.py autogain`)

Output minus input loudness (K-weighted), every circuit, Drive 0..40 dB, Character 0 / 50 /
100 %: on the drum loop -2.4..+0.5 LU, on the chord -0.4..+2.2 LU (the table fits the mean of
the two; a sustained chord compresses more than drums). The exception is the gated Fuzz under
16 dB of Drive: at Character 50 % within 1.9 LU, at 100 % +3.3 / -3.1 LU at Drive 8, and at
Drive 0 the gate closes on anything quieter than it (the chord is gated to silence). That is what
a starved fuzz does; Dice gives a Fuzz with Character over 50 % at least 16 dB of Drive.

### Feedback (`measure.py feedback`, `check.py feedback`)

Every circuit at Feedback ±100 %, Fb Time 1, 12 and 50 ms, after a drum loop: the loop peaks at
-4.3 dBFS at most and settles 14 to 18 dB under full scale (Rectify dies away). At Drive 24 and 40
and ±100 % (72 renders) the loudest peak is -4.6 dBFS. Fb Tune rings at Fb Note within 5 cents from
A0 to A4 (Tube, Fuzz, Fold, Slew).

### Dry and wet line up (`measure.py align`, `check.py dry`)

At Mix 0 the output is the input 11 samples late, within 1.2e-7 (Output 0 dB's own rounding),
whatever the wet is doing: flat to 20 kHz. At Drive 0 on quiet noise the wet path's residual
delay against that dry is within 0.13 samples (Tube -0.04, Fold -0.03, Rectify -0.04, Fuzz
-0.13, Slew +0.10), so Mix 50 % does not comb: against the input it is at worst 1.4 dB down
below 16 kHz for Tube (1.0 dB with Auto Gain on), 1.2 dB for Slew, 1.9 dB for Fold, 3.4 dB for
Fuzz, all from the circuits' voicing low passes. With Band Low or High (Tube at Drive 0,
Crossover 500 Hz) the two bands sum to within 0.1 dB of flat from 100 Hz at Mix 100 % and 50 %:
with Band Low to 16 kHz, with Band High down to the circuit's voicing at the top (-3.1 dB at
16 kHz, where the highs are what the circuit takes).

### Clicks (`check.py clicks`)

HF energy above 12 kHz in 1 ms windows round an abrupt change, under a -12 dBFS 1 kHz tone.
Every control that moves the sound jumped end to end (23 jumps, among them three Circuit
changes, Band, Fb Time 1 -> 50 ms and Fb Tune): the loudest window is at most 2.3 dB over the
steady state, or under -80 dBFS. Every program to the next (69 changes): at most 6.7 dB over the
steady state (FX Blown Speaker to FX Robot Voice, a tuned loop building up), and no 1 ms
transient more than 5.7 dB over the windows round it.

### Programs (`check.py`)

On a drum loop with a sustained chord under it (peaking at -1.6 dBFS), every program is finite,
peaks at -1.5 dBFS at most and has DC under 3.2e-4. The output sits 1.0 dB under the input at the
median and the whole bank within 5.0 dB (OCTAVE Ghost Octave -3.8 to MOTION Bar Swell +1.2 from
the median). Init and the first program of every category render the same at blocks 32, 128 and
512. Every program set back by name sounds the same, sample for sample, and every pair of
programs differs in at least two parameters. LFO Sync holds the division within 0.23 %.

### CPU (`tests/cpu.py`, block 128, M1)

| Program or setting | CPU |
|---|---|
| Init (default) | 0.294 % |
| Each circuit alone at Drive 24 | Tube 0.301, Rectify 0.321, Fold 0.328, Fuzz 0.336, Shred 0.361, Slew 0.515 % |
| Costliest programs (all Slew, or a band split) | FX Underwater 0.520, WARM Tape Lean 0.497, BUS Tape Rounding 0.491, SHRED Data Hiss 0.447 % |
| Worst: Slew at Drive 24 with every stage awake (Mix 50, Band Low, Low Cut, Emphasis, the Tone low pass, Feedback 60, LFO and follower, Stereo) | 0.581 % |

Medians of 7 interleaved runs, measured with other builds running on the same machine. The wet
alignment runs at every Mix and costs about 0.014 % (Init against the same build without it,
15 interleaved runs: 0.281 -> 0.295 %).

Budget (docs/DESIGN.md): 0.3 % typical, 0.6 % worst. Slew is the dearest circuit: its slew
limiter is a recursion at 4x that cannot be vectorised.

## Plugin-specific checks

`tests/check.py` runs everything below and prints PASS/FAIL per check:

1. Names, Init equal to the defaults, recall of every program sample for sample, levels within
   6 dB of the bank median, block-size independence, every pair of programs distinct.
2. Clicks on every control jump and every program change (above).
3. Feedback bounded on every circuit at full feedback; Fb Tune within 25 cents.
4. LFO Sync within 1 % of the division.
5. Aliasing of every circuit under -40 dB at Drive 40.
6. Dice in every mode, and 200 rolls of All.
7. The dry: at Mix 0 the output is the input, late by the latency Flare reports, on Init, a
   singing loop and every stage awake; Mix 50 at Drive 0 within 1.6 dB of the input to 16 kHz.
8. CPU of Init and of the costliest program.

## Known limits

- Fuzz at Character 100 % gates quiet material to silence below about 8 dB of Drive.
- With Auto Gain off, Fold and Rectify peak up to about +6 dBFS at full Drive on a full-scale
  input; the rectifier's crest is high, so the OCTAVE programs carry an Output trim.
- Shred's alias figure (-42 dB) is its own steps; a quantiser that follows the signal has no
  band limit to hide them in.
- A ringing loop changes pitch as Fb Time moves (it glides); that is the sound of a comb being
  retuned, not a click.

## Install

- MPC (Live II and others): MPC OS 3.10.1 or later. In Preferences -> Enhancements (Beta),
  turn on Enable Enhancements and External Plugin Support. Flare is listed under External
  Plugins.
- MPC Sample: firmware 1.4.0 or later. In MIDI Config, turn on Dev Enhancements (Beta) and
  Custom Plug-In Support. Flare runs as a Knob FX with the six controls above.

## Build

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Flare
python3 vendor/mpc-plugin-builder-sdk/tools/package.py plugins/Flare
```

Measurements (from the repository root, after a build):

```
.venv/bin/python -I plugins/Flare/tests/check.py
.venv/bin/python -I plugins/Flare/tests/measure.py all
.venv/bin/python -I plugins/Flare/tests/cpu.py
```

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PfLa`, Knob FX mapping).
- `src/Flare.cpp`: parameters, programs, Dice, control rate and the audio path.
- `src/flare_dsp.h`: the circuits and their ADAA, the halfbands, filters, Hermite delay, LFO shapes.
- `src/autogain_table.h`: the Auto Gain table, generated by `tests/autogain_fit.py`.
- `ui.json`: the SDK UI-kit fallback skin. `skins/`: the generated skin (`ui/art_flare.py`).
- `tests/`: the checks (`check.py`, playing through `fx_host.cpp`), measurements (`measure.py`,
  `cpu.py`, `autogain_fit.py`, `analyse_alias.py`) and the wet alignment's design
  (`align_design.py`).

## License

MIT. The halfbands use the polyphase IIR structure of Laurent de Soras' HIIR library (public
domain).
