# Peacock plugin set: design contract

Twenty-eight plugins for the Akai MPC Live II (and every other MPC the SDK supports), built with
the inMusic MPC Plugin SDK in `vendor/mpc-plugin-builder-sdk`. Manufacturer string: `Peacock`.

| Plugin | Kind | uid | What it is |
|---|---|---|---|
| Plume | instrument | `PGFZ` | Polyphonic granular synth playing bundled source samples (and user WAVs) |
| Iris | effect | `Pgqe` | Live granular effect: a grain cloud made from the track's own audio, with freeze and tempo grid |
| Halo | effect | `Pskr` | Shimmer reverb: FDN tank with a pitch shifter in the feedback loop |
| Ferro | effect | `PlnB` | Tape machine: hysteresis-style saturation, head bump, wow/flutter, hiss, age |
| Cryo | effect | `PBEE` | Freeze delay: tempo delay that can freeze its buffer into a loop, slice it and re-pitch it |
| Pulse | effect | `PpLs` | Tremolo and trance gate: a 32-step pattern that shapes volume or a low-pass, with swing and duck |
| Dust | effect | `PdSt` | Lo-fi sampler: bit and rate reduction with aliasing, jitter, an output filter and vinyl wear |
| Helix | effect | `PhLx` | Spiral shifter: a frequency shifter in a feedback loop, from barber-pole sweeps to climbing echoes |
| Veil | effect | `PvEl` | Ensemble chorus: up to six modulated voices in three modes, with BBD character |
| Prism | effect | `PpRs` | Spectral freeze: a phase vocoder that freezes, blurs, drifts, shifts, stretches and thins the partials |
| Flare | effect | `PfLa` | Creative distortion: six oversampled circuits moved by an LFO and a follower, with a ringing feedback loop |
| Tide | effect | `PtDe` | Moving filter: two analog-core filters and a comb, moved by a bar-locked LFO, a follower and drift |
| Patina | effect | `PpTn` | Input-reactive texture layer: the input's dynamics play a grain cloud of a texture (or a user WAV) |
| Shard | effect | `PZ5h` | Tempo-locked break edits: ratchets, reversed and scattered slices, tape stops, smears and freezes |
| Swarm | effect | `PsWm` | Detune cloud: up to sixteen truly pitch-shifted copies that beat and drift, an interval cloud and a detuning feedback loop |
| Relic | effect | `PrLc` | Disintegrating tape loop: records the input onto a loop that dulls, flakes, saturates, hisses and wavers more on every pass |
| Comet | effect | `PcMt` | Spatial mover: flies the input round a computed head on six paths, binaural or panned, with distance, Doppler and a room |
| Moire | effect | `PmOi` | Phaser and flanger: 1 to 8 allpass notches, a flanger, a through-zero tape flange and an endless barber-pole climb, swept by an LFO, a follower and drift |
| Ripple | effect | `PrPp` | Spectral delay: 24 bands that each echo at their own time (a tilt, a seeded scatter or steps), drifting, and on every pass climbing in pitch, damped and smeared, with a freeze |
| Orbit | instrument | `PoRb` | FM synth: four operators in eight algorithms, operator modes, matrix modulation |
| Strata | instrument | `PsTr` | Wavetable synth: three wavetable oscillators with warp, sub, noise, drive filter, matrix |
| Mirage | instrument | `PmRg` | Analog polysynth: eight voices on drifting voice cards, unison, tape wobble, BBD ensemble, matrix |
| Flint | instrument | `PfLn` | Drum synth: eight voices of four models each, per-strike variation, drift, eight outputs |
| Loom | instrument | `PlOm` | Creative sampler: one sample through phasing tape loops, a spectral smear or a mosaic of its own fragments |
| Ember | instrument | `PeMb` | Mono analog synth: three morphing oscillators with sync, FM and feedback into a Ladder, SVF or Scream filter |
| Glass | instrument | `PgLs` | Physical-modelling synth: sixteen-partial bodies of six materials, struck, plucked, bowed or blown, with drifting, beating partials and a tube |
| Felt | instrument | `PfEt` | Synthesised piano: sixteen voices of sixteen modal partials struck by a felt hammer (felt upright, tine, reed, toy), with per-key detune, drift, tape wow, flutter and age |
| Aura | instrument | `PaUr` | Additive synth: eight voices of twenty-four sine partials from two morphing spectra, each partial with its own drift, shimmer, bloom, damping and detuned twin |

This file is the contract between the DSP code, the skin generator and the tests. Parameter
order, ids, names, kinds, ranges and choice lists below are exact. Change them here first.

## Hardware facts that shape everything

- MPC Live II is 32-bit ARM, Cortex-A17 class. 44.1 kHz fixed, blocks of 32 to 512 frames.
- CPU budget per instance on the A17: aim for under 8 % of one core with the default program,
  never above 15 % at the worst settings. The desktop build is roughly 25x faster, so the
  native render harness must show under 0.3 % real-time load typical, 0.6 % worst.
- Effects receive no MIDI. Instruments get 0 inputs.
- The UI is data: JSON skins plus PNGs, drawn by the MPC. No plugin-drawn graphics.
- The Live II has 4 Q-Link knobs. Every page is designed in Q-Link groups of four controls
  (columns), so touching a control puts its group of four under the knobs.

## Conventions every plugin follows

- Parameter 0 is `Output` (id `out`), -24..+12 dB, default 0, decimals 1, smoothed. The host
  nudges parameter 0 on every load; output gain is harmless.
- Names are at most 12 characters. Ids never change once this ships.
- Visualiser parameters (`peacock/viz.h`) come last, are not automatable, carry 0..1, and are
  written by the plugin from `process()` through `peacock::VizValue` (about 30 updates per second).
- Every audible parameter is smoothed or ramped. No clicks on knob moves, program changes
  or freeze toggles.
- No allocation, locks, logging or file I/O in `process()`. Everything allocates in `prepare()`
  (or the constructor for file loading).
- Feedback paths contain a soft clipper (`fastTanh` or `softClip`) so no setting can explode.
- The set's peak rule: every program peaks at or under -1 dBFS (sample peak) on the set's
  signals, the shared phrase `tools/render/phrase.txt` for an instrument (`tools/render/kit.txt`
  for a drum instrument) and the drum loop and the pad for an effect. Each bank also sits near
  the set's loudness on them. `tools/verify_all.py` measures both on the phrase, the kit or the
  drum loop (BS.1770) and warns.
  Where a plugin needs a ceiling for the rule, it is the shape of a clip and not a limiter:
  unity to a knee, then a tanh shoulder that cannot pass -1.0 dBFS (0.891), so it holds at any
  velocity and polyphony (Glass, Flint, Felt).
- An effect never touches the dry signal. At Mix 0 (Patina: Amount 0) the output is the input
  x Output, sample for sample, as late as the plugin's reported latency. A ceiling on an effect
  sits on the wet alone, before the sum, and the peak rule for the sum is met by the programs'
  levels (Swarm, Comet, Patina).
- Programs: program 0 is `Init`, equal to the parameter defaults and the sound the plugin
  makes when first loaded: the plainest useful start (an instrument: one oscillator or operator
  path, filter open, nothing modulated; an effect: its core at moderate settings, every extra
  off). After it a factory bank in category blocks: 128 programs for a synth, 64 or more for
  an effect or a drum kit. A name is a short caps category tag and a name, at most 24 characters (the VST2
  limit), no brand, product or artist names. Every program is a finished, distinct sound.
- Dice: every plugin ends its parameter list with `Dice` (momentary) and `Dice Mode` (`All`,
  `Sound`, `Motion`, `Nudge`), through `shared/peacock/dice.h`. A press rolls a random patch
  from ranges a sound designer chose (never a knob's whole range where its ends are
  unmusical), then the plugin clamps combinations that would be harmful (pitch modulation of
  a few semitones at most, feedback below runaway). Rules are `Sound` (what the patch is) or
  `Motion` (what moves it: LFOs, modulation envelopes, the matrix, drift, wow and flutter,
  spray, step patterns). `Nudge` moves every rule a small step from where it is. A roll never
  touches Output or any trim, Mix, Freeze or hold toggles, the voice mode, Steal, sample or
  browser parameters, a sample region, the Viz parameters or the dice's own two. The plugin
  sets the values on the audio thread and reports them to the host 12 at a time every 1/30 s.
  Each plugin's `tests/` rolls 8 times per mode and checks that only the mode's group moved,
  nothing excluded moved, and every roll sounds, finite and under 0 dBFS.
- `addProgram` does not check its vector. `setProgram` applies value k to parameter k for
  every k the vector has, so one value missing mid-row lands every later value on the
  parameter before its own, and the last parameter keeps what the previous program left.
  build.py, the validator and host_sim all pass. Build programs either from keyed overrides of
  the defaults (Plume, Iris) or through a variadic `program()` helper whose `static_assert`
  makes a row of the wrong length a compile error. With a bank of a hundred programs, keyed
  overrides are the rule: a row names only what differs from Init. Each plugin's
  `tests/check.py` traces parameters per program back out of the plugin and compares them with
  the same values set by name.
- Source layout: `plugins/<Name>/src/<Name>.cpp`, plus DSP headers in `src/` when the file
  passes ~800 lines. Shared code lives in `shared/peacock/` and is included with a relative
  path: `#include "../../../shared/peacock/viz.h"`.
- Shared header ownership: `viz.h` and `pitch_shifter.h` belong to the lead (read-only for
  workers). `grain.h` belongs to the granular worker. Nobody edits a shared header they do
  not own; if one needs a change, put a local variant in your `src/` and report it.
- Each plugin keeps a simple `ui.json` (SDK UI kit) as the fallback skin. The futuristic
  skin is generated into `plugins/<Name>/skins/` by `ui/` tools and wins when present.

## Plume (instrument, granular synth)

Grains read from a mono source sample. Each held note is a voice with its own grain
scheduler, playhead, amp envelope and filter.

Signal flow per voice: scheduler (density, jitter) -> spawn grain at playhead + spray (+ the
voice's drift) inside the region (Start..End), with
pitch = note + transpose + random detune (+ the voice's drift) + optional shift interval, direction reversed by
chance, panned by spread -> sum of active grains -> SVF (LP/BP/HP, cutoff modulated by
envelope, LFO) -> amp ADSR x velocity -> voice sum -> output gain.

- Sources: 8 factory WAVs in `Content/Sources/` (mono, 44.1 kHz, 16-bit, 6 to 12 s,
  pitched at 130.81 Hz = MIDI 48 (the MPC names MIDI 60 "C3", but MIDI 60 is 261.63 Hz),
  so factory sources use root MIDI 48 and a File root MIDI 60; peak -1 dBFS), loaded once in
  the constructor and stored as int16, plus the File source: any WAV on the MPC's drives,
  picked with the sample browser (`src/Browser.h`, read and decoded on a loader thread, at most
  60 s, mixed to mono). A missing factory file gives a generated fallback (a soft saw chord)
  so the plugin always makes sound.
- Region: Start and End bound what grains read (End below Start swaps them; at least 256
  samples wide), Loop Start..Loop End is clamped into it (a loop outside the region shrinks to
  its nearer end, a loop of zero length holds the playhead). The four glide 30 ms to their
  knobs. With the region on the whole source, grains wrap round it as they always did;
  otherwise each grain is placed so all it reads lies inside (playhead clamped into the room
  the grain needs, Spray mirrored back from its ends, a grain longer than the region
  shortened), so nothing crosses an edge. The full rules are in `src/Plume.cpp`'s header.
- Playhead: starts at Position between Start and End on note on, moves at Scan x real time
  (negative = backwards), runs into the loop at Loop End (Loop Start backwards) and stays in
  it. Scan 0 freezes it. Turning Position moves held playheads.
- Polyphony 8 through `peacock::Voices<8>` (`shared/peacock/voices.h`, Poly 2 off, limit 8)
  with the Steal parameter; Released, the default, never cuts a held key (a note that finds
  all eight held does not sound). A stolen voice keeps its grains and retriggers its envelope
  from its current level; a cut voice fades out in 8 ms. Pitch bend +-2 st. Grain pool: at
  most 16 grains per voice and at most 64 active in total (oldest-first refusal when full).
- Level normalisation by expected overlap (density x size) so the loudness stays even
  across grain settings.
- Window shapes from 512-point tables: Smooth (Hann), Soft (Tukey 50 %), Perc (fast attack,
  exponential tail), Gate (trapezoid with 5 % ramps).
- Drift (appended after 1.0.0): two `peacock::analog::Drift<f8>` (`shared/peacock/analog.h`),
  a lane per voice on its own seed, stepped every 64 samples. At 100 % each voice's pitch
  wanders up to 25 ct (0.35 Hz, about 10 ct RMS, the set's Drift) and its grains' place up to
  150 ms of source round the playhead (0.2 Hz, about 60 ms RMS, at most a quarter of the
  region); the amount glides 20 ms. Grains take both at spawn, so Drift moves no sounding grain.
  At 0 the spawn runs 1.0.0's arithmetic: every program renders sample for sample as 1.0.0
  (`tests/check.py`).

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB |
| 1 | src | Source | choice | Aurora, Glass, Strings, Mallets, Breath, Drone, Pulse, Metal, File | Aurora | |
| 2 | pos | Position | float | 0..100 | 0 | % |
| 3 | scan | Scan | float | -200..200 | 100 | % |
| 4 | size | Size | log | 10..1000 | 100 | ms |
| 5 | dens | Density | log | 1..120 | 30 | Hz |
| 6 | spray | Spray | float skew 0.4 | 0..2000 | 10 | ms |
| 7 | jit | Pitch Rnd | float skew 0.35 | 0..1200 | 0 | ct |
| 8 | shint | Shift Int | choice | +12, +7, -12, +24, +19, +5 | +12 | |
| 9 | shamt | Shift Amt | float | 0..100 | 0 | % |
| 10 | rev | Reverse | float | 0..100 | 0 | % |
| 11 | win | Window | choice | Smooth, Soft, Perc, Gate | Smooth | |
| 12 | spread | Spread | float | 0..100 | 0 | % |
| 13 | atk | Attack | log | 1..10000 | 5 | ms |
| 14 | dec | Decay | log | 5..10000 | 1000 | ms |
| 15 | sus | Sustain | float | 0..100 | 100 | % |
| 16 | rel | Release | log | 5..20000 | 200 | ms |
| 17 | cut | Cutoff | log | 40..18000 | 18000 | Hz |
| 18 | res | Resonance | float | 0..100 | 0 | % |
| 19 | fmode | Filter | choice | LP, BP, HP | LP | |
| 20 | fenv | Env Amt | float | -100..100 | 0 | % (+-4 octaves) |
| 21 | vel | Vel Sens | float | 0..100 | 60 | % |
| 22 | trans | Transpose | int | -24..24 | 0 | st |
| 23 | ktrk | Key Track | bool | | On | |
| 24 | lsync | LFO Sync | bool | | Off | |
| 25 | lrate | LFO Rate | log | 0.02..20 | 1 | Hz |
| 26 | ldiv | LFO Div | choice | `divisionNames()` | 1/4 | |
| 27 | lshape | LFO Shape | choice | `LFO::shapeNames()` | Sine | |
| 28 | l2pos | LFO>Pos | float | -100..100 | 0 | % (+-50 % of the source) |
| 29 | l2cut | LFO>Cutoff | float | -100..100 | 0 | % (+-3 octaves) |
| 30 | l2size | LFO>Size | float | -100..100 | 0 | % (x0.25..x4) |
| 31 | vgrain | Viz Grains | viz | 0..1 | | active grains / 32, fall 200 ms |
| 32 | vpos | Viz Pos | viz | 0..1 | | playhead of the newest voice, direct |
| 33 | vlvl | Viz Level | viz | 0..1 | | output peak, `levelToUnit`, fall 300 ms |
| 34 | brws | Browse | float | 0..1 | 0 | browser cursor across the folder; text = entry |
| 35 | open | Open | bool | | Off | momentary: enter folder or load WAV |
| 36 | back | Back | bool | | Off | momentary: folder up |
| 37-43 | row1..row7 | Row 1..7 | viz | | | text: entries at cursor -3..+3 |
| 44 | file | File | viz | | | text: loaded file or `none` |
| 45 | stat | Status | viz | | | text: loader status |
| 46-77 | wav1..wav32 | Wave 1..32 | viz | 0..1 | | peaks of the playing source |
| 78 | fold | Folder | viz | | | text: folder path below `/media` |
| 79 | start | Start | float | 0..100 | 0 | % of the source |
| 80 | end | End | float | 0..100 | 100 | % of the source |
| 81 | lstart | Loop Start | float | 0..100 | 0 | % of the source |
| 82 | lend | Loop End | float | 0..100 | 100 | % of the source |
| 83 | steal | Steal | choice | `peacock::stealLabels()` | Released | |
| 84 | dice | Dice | bool | | Off | momentary |
| 85 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |
| 86 | drift | Drift | float | 0..100 | 0 | % (25 ct and 150 ms peak per voice) |

`Shift Int` display text: `+12 st`, `+7 st`, `-12 st`, `+24 st`, `+19 st`, `+5 st`. Each grain
takes the shift interval with probability `Shift Amt`. `Key Track` Off plays every note at the
source pitch (notes still trigger voices). Source File with no file loaded plays Aurora. The
browser parameters are described in `plugins/Plume/README.md`. Programs set parameters 0..33
only (the SDK sets a prefix of the list and the browser comes next), so they leave the
browser, the region, Steal, Dice, Dice Mode and Drift alone.

Programs: Init (the defaults: Aurora played as recorded from Position 0 at Scan 100 %, 100 ms
Smooth grains at 30 Hz, Spray 10 ms, the low pass open at 18 kHz, nothing modulated, Attack
5 ms, Sustain 100 %, Release 200 ms), then 127 in eight blocks: PAD 20, CLOUD 19, VOX 12, KEYS
15, BASS 12, DRONE 14, PULSE 16, FX 19. The nine earlier programs keep their values under a
tag (PAD Aurora Pad, Frozen Strings and Octave Bloom; CLOUD Glass Cloud, Mallet Rain and Breath
Texture; DRONE Drone Engine; PULSE Pulse Scatter; FX Reverse Tide). Keyed overrides of the
defaults; each program reads its source where a pitch and level analysis put a usable note,
and Output trims level the bank to -4.8..+4.1 dB around its median.

Dice: Sound rolls Position, Size 30..600 ms, Density 6..60 Hz, Shift Int, Shift Amt (0 or
10..50 %), Reverse (0 or 10..60 %), Window, Spread, the amp envelope, Cutoff, Resonance under
50 %, Filter (LP four times in six), Env Amt (0 or -20..+50 %), Vel Sens 20..80 % and Transpose
(0 six times in eight, else +-12). Motion rolls Scan -40..120 % (0 one roll in five), Spray
5..600 ms, Pitch Rnd (0 or 3..40 ct), the LFO and its three depths (0 or up to +-40 %) and
Drift (0 four rolls in ten, else up to 60 %). Never
rolled: Output, Source (it may be the loaded file), Key Track, the browser, the region, Steal.
After a roll the filter's whole sweep (Cutoff with Env Amt's +-4 and LFO>Cutoff's +-3 octaves)
stays in a band per type, LP never under 1200 Hz, BP within 400..1200 Hz, HP within 40..300 Hz
(Env Amt shrinks first, then the LFO depth, then the filter falls back to LP), and the grains
overlap at least 1.5 times per voice (3 with Perc) and at most 10 times. 8 rolls per mode
land -2.4..+1.6 dB from Init. Two DSP changes came with it: Sustain glides per voice (20 ms per
100 %; the SDK's ADSR jumped and a roll under a held chord clicked), and reset() snaps the
output gain and the filter-type crossfade when nothing sounds, so a program selected plays
sample for sample what the same values set by name play. Tests: `tests/bank_check.py`;
`tests/check.py` runs every Plume check and the Drift and 1.0.0 ones.

## Iris (effect, live granular)

Signal flow: input (stereo) -> capture buffer (8 s stereo, written unless Freeze) -> grain
cloud reading behind the write head at Delay +- Spray -> pitch (Pitch + random + shift) ->
tone tilt -> feedback back into the capture buffer (soft clipped) -> dry/wet mix -> output.

- Grain pool of 32 stereo grains, window tables shared with Plume through `shared/peacock/grain.h`.
- A grain whose read head would overtake the write head (pitch up, short delay) is clamped
  so it never reads unwritten samples. With Freeze on the buffer is a loop and grains may
  read anywhere in it.
- Sync not Free: one grain per grid division from `ctx.transport` (ppq-locked when playing,
  free-running at host tempo when stopped). Density is ignored then.
- Freeze toggles crossfade over 20 ms (writing fades out, feedback stays as set).
- Level normalisation by expected overlap, as in Plume.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB |
| 1 | mix | Mix | float | 0..100 | 50 | % |
| 2 | delay | Delay | log | 10..4000 | 250 | ms |
| 3 | size | Size | log | 10..1000 | 90 | ms |
| 4 | dens | Density | log | 1..120 | 18 | Hz |
| 5 | spray | Spray | float skew 0.4 | 0..2000 | 120 | ms |
| 6 | pitch | Pitch | int | -24..24 | 0 | st |
| 7 | jit | Pitch Rnd | float skew 0.35 | 0..1200 | 0 | ct |
| 8 | shint | Shift Int | choice | +12, +7, -12, +24, +19, +5 | +12 | |
| 9 | shamt | Shift Amt | float | 0..100 | 0 | % |
| 10 | rev | Reverse | float | 0..100 | 0 | % |
| 11 | spread | Spread | float | 0..100 | 50 | % |
| 12 | fb | Feedback | float | 0..100 | 0 | % |
| 13 | freeze | Freeze | bool | | Off | |
| 14 | sync | Sync | choice | Free, 1/32, 1/16, 1/8T, 1/8, 1/4 | Free | |
| 15 | tone | Tone | float | -100..100 | 0 | % (tilt: - darker, + thinner) |
| 16 | win | Window | choice | Smooth, Soft, Perc, Gate | Smooth | |
| 17 | vgrain | Viz Grains | viz | 0..1 | | active grains / 24, fall 200 ms |
| 18 | vlvl | Viz Level | viz | 0..1 | | wet peak, fall 300 ms |
| 19 | dice | Dice | bool | | Off | momentary |
| 20 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Knob FX (MPC Sample): knobs Size (3), Pitch (6), Mix (1); SHIFT Spray (5), Feedback (12),
Freeze (13). shortName `Iris`.

Programs: Init (the defaults: a plain cloud, no pitch, no feedback, Sync Free), then 81 in
eight blocks: CLOUD 10, ECHO 10, PITCH 10, SYNC 10, REVERSE 10, GLITCH 11, WASH 10, FREEZE 10.
The seven earlier programs keep their values under a tag (CLOUD Cloud, PITCH Octave Haze, SYNC
Stutter 1/16, REVERSE Reverse Swarm, GLITCH Pitch Dust, GLITCH Glitch Rain, FREEZE Frozen
Bloom). No program loads frozen. Keyed overrides of the defaults; programs stop before Dice.

Dice: Sound rolls Delay 40..1500 ms, Size 25..500 ms, Density 4..60 Hz (all log), Pitch (0 six
times in fourteen, else +-12, +-7, +-5), Shift Int, Feedback 5..60 % (0 a third of the time),
Sync (Free half the time, else 1/32..1/4), Tone -50..+30 % (flat a third of the time) and
Window; Motion rolls Spray 10..900 ms (never 0: unscattered grains repeat in phase through
Feedback and come out up to 9 dB louder), Pitch Rnd 3..80 ct, Shift Amt 10..60 %, Reverse
10..100 % and Spread 20..100 %. After a roll at least half a grain sounds at any moment (Size
raised to 500 / Density ms, at most 1000 ms) and the re-pitched share of Feedback stays at 45
or less. Nudge redraws (at most four times) when nothing moved or when a fix would move a knob
by more than 0.2 of its travel. Rolls land -2.2..+0.6 dB against the input.

## Halo (effect, shimmer reverb)

Signal flow: input -> pre-delay (ms, or a note division with Sync) -> 4 series allpass
diffusers per channel (amount = Diffusion) -> 8-line FDN (Hadamard mix, line lengths mutually
prime and scaled by Size, per-line one-pole high damping, low cut on the feedback sum, 4 lines
modulated by slow LFOs) -> wet -> width (mid/side) -> ducking -> wet limiter (-1 dBFS,
instant attack, 250 ms release) -> mix -> output.

Shimmer: two voices, A and B, each a stereo grain shifter of Halo's own (`src/halo_shift.h`: 3
overlapping 180 ms Hann grains at random read offsets of 0..20 ms; not `peacock::PitchShifter`,
whose two fixed taps put a held note into a pair of lines beside its pitch and buzz at 2 /
period). Each voice has a third-order Butterworth on its input: up voices low pass at
min(0.42 fs, 9.1 kHz) / ratio (no fold-back), down voices high pass at 80 Hz / ratio, so a
falling cascade stops at 80 Hz instead of piling up as sub-bass. Climbing voices go back into
the tank input after a 7 kHz low pass; Detune voices (+8 cents L, -8 cents R) are copies added
to the wet, never fed back. A/B Mix shares the energy between the voices at equal power, so up,
down or both at once are equally loud per climb. Shimmer sets the energy per climb (rho =
0.9 x Shimmer, budgeted on the tank's slowest decay, so the loop is bounded for any Decay and
any pair; up + down keeps energy near the played notes, and at Shimmer 100 %, Decay 30 s, Low
Cut 20 Hz it swells up to about 9 dB over one voice before it dies). A voice at zero weight is
not run; it wakes without replaying its old ring.

Tempo: Sync takes Pre-Delay from Division at the host tempo (at most 2 s). Step adds a read
offset to every grain so each climb lands one division after the last (the offset is the
division less the grains' mean delay, the 64-frame shimmer FIFO and the tank's mean line
length). Measured: climbs 505 to 520 ms apart at Step 1/4, 120 BPM. A new pre-delay crossfades
between two taps over 30 ms; a new interval or Step reaches the next grains (each grain keeps
the settings it started with), so it crossfades over one grain.

Voice choices (A and B): Oct Up (+12), 5th Up (+7), Oct+5 Up (+19), 2 Oct Up (+24), Oct Dn
(-12), Detune, 4th Up (+5), 4th Dn (-5), 5th Dn (-7), Oct+5 Dn (-19), 2 Oct Dn (-24). Step: Off,
1/16, 1/8T, 1/8, 1/4T, 1/8D, 1/4, 1/4D, 1/2. Parameter 5 (id `intv`) was Interval; the first six
choices keep their index and meaning, except Oct+5th (+12 L, +19 R), now +19 on both sides.

Decay sets each line's gain from its length for the RT60. Freeze: input to the tank fades out
over 50 ms, line gains go to 1, damping and shimmer stay, so a held chord rings forever.
Ducking: an envelope follower on the dry input reduces the wet signal by up to 24 dB.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB |
| 1 | mix | Mix | float | 0..100 | 35 | % |
| 2 | decay | Decay | log | 0.3..30 | 4 | s (decimals 1) |
| 3 | size | Size | float | 0..100 | 70 | % |
| 4 | shim | Shimmer | float | 0..100 | 40 | % |
| 5 | intv | Voice A | choice | the 11 voices above | Oct Up | |
| 6 | pre | Pre-Delay | log | 1..500 | 20 | ms |
| 7 | diff | Diffusion | float | 0..100 | 75 | % |
| 8 | damp | Hi Damp | log | 1000..18000 | 7000 | Hz |
| 9 | lowcut | Low Cut | log | 20..1000 | 120 | Hz |
| 10 | mdep | Mod Depth | float | 0..100 | 0 | % |
| 11 | mrate | Mod Rate | log | 0.05..5 | 0.4 | Hz |
| 12 | width | Width | float | 0..100 | 100 | % |
| 13 | duck | Ducking | float | 0..100 | 0 | % |
| 14 | freeze | Freeze | bool | | Off | |
| 15 | venergy | Viz Energy | viz | 0..1 | | wet peak, `levelToUnit`, fall 400 ms |
| 16 | vb | Voice B | choice | the 11 voices above | Oct Dn | |
| 17 | vmix | A/B Mix | float | 0..100 | 0 | % of the energy to B (shows A, 70/30, B) |
| 18 | psync | Sync | bool | | Off | |
| 19 | pdiv | Division | choice | SDK `divisionNames()` | 1/16 | |
| 20 | step | Step | choice | Off .. 1/2 | Off | |
| 21 | dice | Dice | bool | | Off | momentary |
| 22 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Knob FX: knobs Decay (2), Shimmer (4), Mix (1); SHIFT Size (3), A/B Mix (17), Freeze (14).
shortName `Halo`.

Programs: Init (the defaults: a 4 s hall, Size 70 %, one Oct Up voice at Shimmer 40 %, Mix 35 %,
Mod Depth 0, Sync and Step off), then 78 in eight blocks: SHIM 14 (climbing shimmers), DUAL 12
(an up and a down voice at once), STEP 10 (climbs on a tempo division), DARK 8 (falling voices),
WASH 10 (detuned and ambient washes, ducked pads), FREEZE 8, HALL 8 and ROOM 8 (Shimmer 0). The
ten earlier programs keep their values under a tag (SHIM Shimmer Hall, DUAL Up and Down, STEP
Stairway, ...). Keyed overrides of the defaults; programs stop before Dice.

Dice: Sound rolls Decay 0.8..12 s (log), Size 30..100 %, Shimmer 15..80 % (0 in 12 %), Voice A
(weighted upward), Voice B, A/B Mix 15..85 % (0 in 45 %), Pre-Delay 2..120 ms, Diffusion
45..100 %, Hi Damp 2..15 kHz, Low Cut 30..400 Hz, Width 50..100 %, Ducking 15..70 % (0 in 70 %),
Sync (on one time in four) and Division (1/32..1/4); Motion rolls Mod Depth 5..60 % (0 in 25 %),
Mod Rate 0.1..1.5 Hz and Step (Off 5 times in 13, else 1/16..1/4D). After a roll Decay stays
under 1.5 + 10.5 x (Size / 100)^2 s, Shimmer under 80 % up to Decay 4 s falling to 55 % at 12 s,
and Mod Depth x Mod Rate under 50 (about 7 cents of drift); in Nudge a clamp only stops a knob
going further past a limit than it already was. Tests: `tests/halo_checks.py` with
`tests/fx_host.cpp`.

## Ferro (effect, tape)

Signal flow per channel: input drive -> record pre-emphasis (high shelf +) -> 2x oversampled
saturation (smooth asymmetric curve, bias sets the asymmetry and the knee, a small
signal-dependent lag gives hysteresis-like softening of highs) -> de-emphasis (matching high
shelf -) -> head bump (peak EQ at the machine's bump frequency, plus a dip an octave above)
-> machine HF loss (low pass) -> wow and flutter (modulated short delay, two sine LFOs plus a
slow random drift, L/R slightly decorrelated) -> age (random dropouts, extra HF loss,
crinkle noise) -> hiss (pink noise) -> tone tilt -> auto gain -> mix -> output.

Machine sets: HF loss frequency, head bump frequency and amount, base wow/flutter rates,
hiss colour. 30 IPS: 20 kHz, bump 45 Hz, very clean. 15 IPS: 16 kHz, bump 65 Hz. 7.5 IPS:
11 kHz, bump 90 Hz. Cassette: 8 kHz, bump 110 Hz, more flutter. VHS: 5.5 kHz, bump 140 Hz,
strong wow, chroma-like noise.

Auto Gain On keeps the output loudness close to the input across Drive (about -0.6 dB per dB
of drive above 0, measured by the render harness, not guessed).

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB |
| 1 | drive | Drive | float | -12..30 | 9 | dB (decimals 1) |
| 2 | mix | Mix | float | 0..100 | 100 | % |
| 3 | machine | Machine | choice | 30 IPS, 15 IPS, 7.5 IPS, Cassette, VHS | 15 IPS | |
| 4 | bias | Bias | float | -100..100 | 0 | % (- under-biased: grittier, brighter; + over-biased: softer, darker) |
| 5 | wow | Wow | float | 0..100 | 0 | % |
| 6 | flutter | Flutter | float | 0..100 | 0 | % |
| 7 | hiss | Hiss | float | 0..100 | 0 | % (100 % is about -48 dBFS at Drive 0; Auto Gain lowers it as Drive rises) |
| 8 | age | Age | float | 0..100 | 0 | % |
| 9 | tone | Tone | float | -100..100 | 0 | % |
| 10 | bump | Head Bump | float | 0..100 | 50 | % |
| 11 | autog | Auto Gain | bool | | On | |
| 12 | vvu | Viz VU | viz | 0..1 | | output RMS on a VU scale (-20..+3 VU over 0..1, 0 VU = -12 dBFS RMS, 300 ms ballistics) |
| 13 | vsat | Viz Sat | viz | 0..1 | | saturation depth (how far into the curve), fall 250 ms |
| 14 | dice | Dice | bool | | Off | momentary |
| 15 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Knob FX: knobs Drive (1), Wow (5), Age (8); SHIFT Tone (9), Machine (3), Mix (2).
shortName `Ferro`.

Programs: Init (the defaults: 15 IPS, Drive +9 dB, Auto Gain on, every wear control at 0), then
79 in eight blocks: BUS 10, DRUM 12, BASS 8, KEYS 10, VOX 6, LOFI 14, WARP 10, WORN 9. The
seven earlier programs keep their values under a tag (BUS Studio Glue, DRUM Hot 15, LOFI
Cassette Dream, WARP Wobbly Memory, LOFI VHS Ghost, WORN Broken Deck, DRUM Lo-Fi Drums).
Keyed overrides of the defaults; programs stop before Dice.

Dice: Sound rolls Machine (30 IPS 1/8, 15 IPS 1/4, 7.5 IPS 1/4, Cassette 1/4, VHS 1/8),
Drive 2..18 dB, Bias -50..50, Tone -35..30, Head Bump 25..75, Hiss 4..35 % (off 55 %), Age
5..50 % (off 60 %); Motion rolls Wow 3..60 % (off 35 %) and Flutter 0..45 %. With Auto Gain
off, Drive is put back after the roll (it would move the level dB for dB). 200 rolls of All
land -2.0..+2.4 dB from Init on the test input. Tests: `tests/check.py` with `tests/fx_host.cpp`.

## Cryo (effect, freeze delay)

Signal flow: input -> delay buffer (stereo, 8 s) with feedback through: pitch shifter
(`peacock::PitchShifter`, 40 ms window, bypassed at 0 st), character stage (Clean: nothing;
Tape: soft saturation + 6 kHz roll-off + gentle wow; Lo-Fi: 12-bit/22 kHz-ish crush +
band-limit 300 Hz..4 kHz), diffusion (2 allpasses per channel, amount = Diffuse), tone tilt,
soft clip -> ping-pong routing -> mix -> output.

Reverse Off: normal delay. Reverse On: each delay period is read backwards (reverse delay
with 5 ms crossfades at chunk edges).

Freeze On: the last delay period (the loop length = current delay time) is captured. Input
stops being written (dry still passes), the loop plays forever at Speed, sliced to the Slice
fraction (1/2 plays the first half of the loop repeatedly, and so on), with 8 ms crossfades
at every loop boundary and a 20 ms crossfade into and out of freeze. Pitch and Character do
not apply to the frozen loop (Speed does the re-pitching there).

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB |
| 1 | mix | Mix | float | 0..100 | 40 | % |
| 2 | sync | Sync | bool | | On | |
| 3 | time | Time | log | 10..2000 | 375 | ms |
| 4 | div | Division | choice | `divisionNames()` | 1/8D (index 9) | |
| 5 | fb | Feedback | float | 0..100 | 45 | % |
| 6 | freeze | Freeze | bool | | Off | |
| 7 | slice | Slice | choice | 1/1, 1/2, 1/4, 1/8, 1/16 | 1/1 | |
| 8 | speed | Speed | choice | Rev 2x, Rev 1x, Rev 1/2, 1/2x, 1x, 2x | 1x | |
| 9 | pitch | Pitch | int | -12..12 | 0 | st |
| 10 | rev | Reverse | bool | | Off | |
| 11 | tone | Tone | float | -100..100 | 0 | % |
| 12 | char | Character | choice | Clean, Tape, Lo-Fi | Clean | |
| 13 | pp | Ping Pong | bool | | Off | |
| 14 | diff | Diffuse | float | 0..100 | 0 | % |
| 15 | vpos | Viz Pos | viz | 0..1 | | loop playhead while frozen, delay phase otherwise, direct |
| 16 | vlvl | Viz Level | viz | 0..1 | | wet peak, fall 300 ms |
| 17 | dice | Dice | bool | | Off | momentary |
| 18 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Knob FX: knobs Division (4), Feedback (5), Freeze (6); SHIFT Slice (7), Pitch (9), Mix (1).
shortName `Cryo`.

Programs: Init (the defaults: a clean 1/8 dotted synced echo, Feedback 45 %, Mix 40 %, Ping Pong
off), then 82 in nine blocks: ECHO 10, SLAP 8, PING 9, PITCH 10, REVERSE 9, LOFI 8, DUB 9, WASH
9, FREEZE 10. The seven earlier programs keep their values under a tag (ECHO Dotted Echo, PING
Ping Pong Ice, PITCH Rising Repeats, PITCH Falling Snow, REVERSE Reverse Glide, FREEZE Stutter
Freeze, WASH Ambient Smear). No program loads frozen. Keyed overrides of the defaults; programs
stop before Dice.

Dice: Sound rolls Sync (On four times in five), Division (1/16..1/2), Time 90..900 ms (log),
Feedback 15..70 %, Tone -50..+30 % (flat a third of the time), Character (Tape half the time)
and Diffuse 0..60 % (0 half the time); Motion rolls Pitch (0 seven times in thirteen, else +-12,
+-7, +-5), Reverse (one in four), Ping Pong (two in three), Slice and Speed (never Rev 2x).
After a roll Feedback stays at 55 % or less while Pitch is not 0 (a Motion roll sets Pitch to 0
instead), and a Motion roll that only moved Slice or Speed while unfrozen, which is silent, is
drawn again. Rolls land -4.4..+0.5 dB against the input.

## Pulse (effect, tremolo and trance gate)

Signal flow per channel: input -> envelope follower (for Dynamics) -> step gain `g` from the
pattern -> blend of a VCA and a low-pass gate (Filter) -> output gain.

Timing: a step lasts one Rate division. With the transport playing the position comes from
`ctx.transport` ppq, so the pattern is locked to the bar; stopped, it free-runs at host tempo
from where it was (as Iris does). Pattern step = step count mod Length. Swing delays every
second step by Swing x 1/3 of a step (100 % is a 2:1 triplet shuffle) and shortens it to match.

Step shape, with `phi` the phase inside the step (0..1), `G` = Gate Len, `L` = Step k / 100:

- Gate: an open window `e(phi)` from 0 to `G` with raised-cosine edges of width
  `w = (1 - Shape) x G / 2` of the step. Shape 0 with Gate Len 100 gives `w = 0.5`, so the
  window is one smooth bump per step (a classic tremolo); Shape 100 gives `w = 0`, so the
  window is a rectangle and the 1 ms one-pole on `g` below shapes its ramps. At Gate Len 100
  that rectangle covers the whole step, so two open steps join with no dip at all.
  `g = 1 - Depth x (1 - L x e)`.
- Duck: every step starts with a dip of `L x Depth` that recovers over `G`; Shape crossfades
  the recovery from a raised cosine (0) to the exponential `(1 - e^-5t) / (1 - e^-5)`, a fast
  pump (100). Duck at 1/4 with every step at 100 is a sidechain pump without a sidechain.
  `g = 1 - Depth x L x (1 - e)`.
- `g` passes a 1 ms one-pole; step levels moved by hand are smoothed over 5 ms. No clicks.

Dynamics: a follower on the input (5 ms attack, 120 ms release) maps -48..-6 dBFS to `u` 0..1.
Positive values scale the depth by `lerp(1, u, Dynamics)` (quiet passages pass, loud ones are
chopped); negative values by `lerp(1, 1 - u, |Dynamics|)` (loud transients open the gate).

Filter: 0 % gates volume only. 100 % replaces the VCA with a 12 dB low-pass (Q 0.9) whose
cutoff follows `g` exponentially from 80 Hz (closed) to 18 kHz (open); between, the two are
crossfaded. Cutoff may update every 16 samples.

Stereo: Mono (both channels the same), Spread (the right channel's pattern runs half a step
late), Ping-Pong (even steps open the left channel only, odd steps the right), Auto-Pan (the
right channel opens as the left closes: `e_R = 1 - e_L`).

Pattern and Write: Write is momentary (the plugin sets it back to Off, as Plume's Open). On
Write the plugin writes the 32 Step values from the Pattern table and reports each one with
`notifyHostParameterChanged`, so the screen and the host follow. Changing Pattern alone does
nothing, so a state load or a program change never overwrites edited steps. Random writes a new
random pattern on every Write (step 1 always 100). Programs carry all 32 steps.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB |
| 1 | depth | Depth | float | 0..100 | 75 | % |
| 2 | rate | Rate | choice | 1/32, 1/16T, 1/16, 1/8T, 1/8, 1/4T, 1/4 | 1/16 | |
| 3 | len | Length | int | 1..32 | 16 | steps |
| 4 | swing | Swing | float | 0..100 | 0 | % |
| 5 | shape | Shape | float | 0..100 | 50 | % (0 smooth tremolo, 100 hard gate) |
| 6 | gate | Gate Len | float | 10..100 | 50 | % of the step |
| 7 | mode | Mode | choice | Gate, Duck | Gate | |
| 8 | stereo | Stereo | choice | Mono, Spread, Ping-Pong, Auto-Pan | Mono | |
| 9 | dyn | Dynamics | float | -100..100 | 0 | % |
| 10 | filt | Filter | float | 0..100 | 0 | % |
| 11 | pat | Pattern | choice | Trance, Offbeat, Dotted, Gallop, Stutter, Euclid 5, Euclid 7, Ramp Up, Ramp Dn, Accents, Half Time, Full, Random | Full | |
| 12 | write | Write | bool | | Off | momentary: fill the steps from Pattern |
| 13-44 | st1..st32 | Step 1..Step 32 | float | 0..100 | Full (100) | % |
| 45 | vstep | Viz Step | viz | 0..1 | | (pattern step + 0.5) / 32, direct |
| 46 | vgain | Viz Gain | viz | 0..1 | | left channel gain `g`, direct |
| 47 | vlvl | Viz Level | viz | 0..1 | | output peak, `levelToUnit`, fall 300 ms |
| 48 | dice | Dice | bool | | Off | momentary |
| 49 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

`Length` is an int, so its text is a bare number. Step defaults are the Full pattern (every
step open), so a fresh instance and Init agree: an even 1/16 chop at Depth 75 %, Shape 50 %,
Gate Len 50 %, with swing, dynamics, filter and stereo off.

Two changes to the first draft of this section, both measured:

- The edge width lost its `max(1 ms, ...)` floor. With the floor, Shape 100 and Gate Len 100
  still closed the window for 1 ms at every step boundary, which is a 2 ms notch between two
  open steps: the "no dip" line above and the floor cannot both hold. Without it the hard gate
  is a plain rectangle and the 1 ms one-pole on `g` is what limits the slope, which is what the
  1 ms in the draft was really for. Measured: with Gate Len 100 and Shape 100 the gain is
  exactly 1 across step boundaries, and the largest sample-to-sample jump a hard gate makes is
  0.58 of the bound `max|diff(dry)| + max|dry| x Depth x (1 - e^(-1/44.1))`.
- The Pattern choice `Ramp Down` is `Ramp Dn`: the MPC's value box is 122 px and `Ramp Down`
  needs 141 px in the skin's 42 px Light face. Every other choice in this section fits
  (`Ping-Pong`, the widest, needs 122 px).

Knob FX (MPC Sample): knobs Depth (1), Rate (2), Shape (5); SHIFT Gate Len (6), Swing (4),
Mode (7). shortName `Pulse`.

Programs: Init, then 81 in seven blocks: GATE 14, TREM 12, PUMP 12, PAN 9, FILT 10, GROOVE
12, FX 12. The nine earlier programs keep their values under a tag (GATE Trance Gate, TREM Soft
Tremolo, PUMP Sidechain Pump, PAN Ping-Pong Chop, FILT Filter Gate, FX Stutter 32, GROOVE Swing
Shuffle, PAN Auto-Pan Waves, FX Dynamic Chop). Keyed overrides of the defaults plus a rhythm
string, one character a step ('.' shut, '1'..'9' 10..90 %, 'x' 100 %) repeated to fill 32;
programs stop before Viz and Dice.

Dice: Sound rolls Depth 55..100 %, Shape, Gate Len 25..85 %, Mode (Duck one time in four),
Stereo (Mono half the time), Dynamics 0..-60 % (off 65 %) and Filter 10..100 % (off 60 %).
Motion rolls Rate (1/16 most often, 1/32 to 1/4), Length (16, 32 or 8), Swing 0..60 % (off
55 %) and Pattern; a rolled Pattern is written into the steps through the Write path, so a
rolled rhythm is a table pattern or a Random draw with step 1 open, and it always differs from
the steps it found. Nudge keeps the rhythm and moves each open step's level by up to 12 %.
After a roll the level against the dry input, worked out from the gain law, is held at -10 dB
or more: a sparse rhythm under a deep gate gets a lighter Depth, and in Motion mode (which may
not touch Depth) the rhythm is rolled again. Write and Dice share dice.h's report queue. 8
rolls per mode land -3.7..+3.1 dB from Init on the test input. Tests: `tests/check.py` with
`tests/fx_host.cpp`.

## Dust (effect, lo-fi sampler)

Signal flow per channel: input -> Drive (pre-gain) -> anti-alias low-pass at 0.45 x Rate
(8th order; Alias crossfades it out: 0 % filtered, 100 % raw) -> sample and hold at Rate
(fractional phase accumulator; Jitter randomises each hold period by up to +-50 %) ->
converter clip (soft knee from 0.9 to full scale) -> quantiser at Bits (fractional bits allowed:
the step is `2 / 2^Bits`; Mu-Law compands with mu 255 around the quantiser) -> reconstruction
low-pass (Lowpass, 4-pole) -> Wobble (modulated delay at 0.55 Hz, +-2 ms swing plus 0.6 ms of
slow drift: a warped record) -> Crackle (sparse filtered clicks and pops, decorrelated L/R) and
Noise (vinyl hiss, pink, band-limited) -> Width (mid/side, 0 % mono) -> mix -> output.

Drive lowers the output by **0.60 dB per dB of Drive**, the measured ratio: raw wet level on
drums rises only 14.9 dB over the 24 dB of the knob, because the converter clip takes the rest.
0.60 is the single ratio that minimises the spread, and it holds whatever the converter is set
to: the level stays inside 3.1 dB across Drive 0..24 at the default, at 8 bit / 8 kHz and at
16 bit / 44.1 kHz alike (check `drive`). Halving the drive, as a first draft of this section
said, would leave a 4.2 dB climb.

The anti-alias filter is a Butterworth cascade, so at 0.45 x Rate it is only about 8 dB down at
Rate / 2: the aliasing it holds back is the deep stuff. A 5 kHz tone sampled at Rate 6000 has
its image 45 dB down at Alias 0 and in plain sight at Alias 100 (check `alias`).

At Bits 1 the converter's output is a full-scale square wave and the reconstruction filter rings
about 1 dB past it; with Crackle and Noise at 100 on top, peaks reach +1.7 dBFS. That is honest
and nothing downstream of the quantiser is allowed to clip it, so there is no output limiter.
Every program stays under 0 dBFS (worst -1.1).

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB |
| 1 | mix | Mix | float | 0..100 | 100 | % |
| 2 | bits | Bits | float | 1..16 | 10 | bit (decimals 1) |
| 3 | rate | Rate | log | 500..44100 | 22050 | Hz (decimals 0) |
| 4 | curve | Curve | choice | Linear, Mu-Law | Linear | |
| 5 | drive | Drive | float | 0..24 | 0 | dB (decimals 1) |
| 6 | alias | Alias | float | 0..100 | 30 | % |
| 7 | jitter | Jitter | float | 0..100 | 0 | % |
| 8 | lp | Lowpass | log | 500..20000 | 10000 | Hz (decimals 0) |
| 9 | crackle | Crackle | float | 0..100 | 0 | % |
| 10 | noise | Noise | float | 0..100 | 0 | % |
| 11 | wobble | Wobble | float | 0..100 | 0 | % |
| 12 | width | Width | float | 0..100 | 100 | % |
| 13 | vlvl | Viz Level | viz | 0..1 | | output peak, `levelToUnit`, fall 300 ms |
| 14 | vcrush | Viz Crush | viz | 0..1 | | RMS of what the converter changed relative to its input, -60..0 dB over 0..1, both sides averaged over 150 ms, 0 below -70 dBFS in |
| 15 | vspin | Viz Spin | viz | 0..1 | | record rotation at 33 1/3 rpm (Wobble bends it), direct |
| 16 | dice | Dice | bool | | Off | momentary |
| 17 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Viz Crush is a ratio of two averages, not an averaged ratio, and that is deliberate: the
quantiser's error is a fixed absolute size, so a per-block error-over-input ratio spikes in the
gaps between drum hits and the meter sits lit while the converter is doing nothing audible. Both
the error and the input are smoothed over 150 ms first, and the meter reads 0 while the input is
under -70 dBFS. It then reads exactly 0 at 16 bit / 44.1 kHz and 0.89 at 4 bit / 8 kHz on the
same drums (check `viz`). A plain fall time would not have fixed this, so there is none.

Knob FX: knobs Bits (2), Rate (3), Mix (1); SHIFT Crackle (9), Wobble (11), Drive (5).
shortName `Dust`.

Programs are keyed overrides of the defaults in `addPrograms()` (`src/Dust.cpp`), which logs any
out-of-range index; programs stop before Dice. `tests/check.py` check `recall` reads every
program back out of the plugin and compares its sound, sample for sample, with the same values
set by name.

Programs: Init (the defaults: 10 bits, 22.05 kHz, Linear, Drive 0, Alias 30 %, Lowpass 10 kHz,
no wear), then 79 in eight blocks: SAMP 12, DRUM 10, LOFI 12, VINYL 10, RADIO 9, GAME 8, CRUSH
10, ALIAS 8. The eight earlier programs keep their values under a tag (SAMP Dusty 12, SAMP
Crunch 8, SAMP Warm 40k, RADIO Phone Line, RADIO Broken Radio, GAME Game Console, VINYL Vinyl
Sampler, ALIAS Aliased Air). Program DC stays under 3e-3 (Drive 18..24 clips an asymmetric kick
and leaves a mean of -59 dBFS). The Crackle -40 dBFS and Noise -42 dBFS laws are measured at
Drive 3.

Dice: Sound rolls Bits 6..14, Rate 6.5..40 kHz (even in octaves), Curve (Mu-Law one in four),
Drive 0..12 dB, Alias 0..80 %, Lowpass 3..18 kHz (even in octaves), Width 50..100 %, Crackle
5..40 % and Noise 5..35 % (each off 60 %); Motion rolls Wobble 5..70 % (off half the time) and
Jitter 0..30 %. A roll that leaves Bits under 7 and Rate under 11.025 kHz together has its Rate
lifted to 11.025 kHz (a patch already that crushed before the roll is kept). 200 rolls of All
land -0.3..+3.1 dB from Init on the test input.

## Helix (effect, spiral shifter)

Signal flow per channel: `s = shift(x + Feedback x d)`, `d = delay(tone(softClip(s)))`,
wet = `softClip(hp20(s))`, out = mix(dry, wet) x Output.

- `shift` is a single-sideband frequency shifter: an IIR Hilbert pair (two allpass chains of
  seven first-order sections each, fitted for this plugin) and a quadrature oscillator.
  Direction Up adds the shift, Down subtracts it. Rejection is set by the chains' phase error
  alone, since their magnitudes match exactly: 20 log10 |tan(error / 2)|.
  **Measured** with the render harness, Feedback 0, Mix 100, Shift 100 Hz, image sideband
  below the wanted one:

  | tone | 100 Hz | 150 Hz | 220 Hz | 440 Hz | 1 kHz | 2.2 kHz | 5 kHz | 10 kHz | 15 kHz |
  |---|---|---|---|---|---|---|---|---|---|
  | Up | -68.5 | -64.0 | -67.0 | -73.1 | -65.1 | -61.5 | -67.0 | -69.2 | -66.9 |
  | Down | - | - | -66.2 | -73.1 | -65.7 | -61.6 | -66.9 | -70.5 | - |

  Worst over 40 Hz to 15 kHz: **-61.5 dB**, against the 40 dB the contract asks for. At 40 Hz
  a 100 Hz shift puts the image at -60 Hz, where it folds to +60 Hz and measures -73.9 dB; a
  1 kHz tone shifted up 1500 Hz folds its image to 500 Hz at -65.2 dB. Frequency placement is
  within 0.16 Hz everywhere.
- The loop is band limited at both ends, because a shifter marches content out of both of
  them and whatever passes Nyquist folds back and piles up. A 2 Hz DC blocker at the bottom;
  a fixed 4th-order Chebyshev II low pass at the top (stopband from 0.907 of Nyquist, 25 dB,
  0.003 dB of passband cost to 16 kHz). Without the top stop, Direction Up at Feedback 95 %
  builds up near-Nyquist hash: measured at -32 dBFS before it was added, -110 dB after.
- The comb spacing is 1 / (Delay + the allpass chains' group delay), not 1 / Delay: the
  chains add 0.40 ms averaged over 300 Hz to 6 kHz (1.2 ms at 300 Hz, 0.05 ms at 15 kHz). At
  Delay 6 ms the loop measures 6.21 ms. The invariant the tests assert is the one that is
  actually promised: drift divided by the measured comb spacing equals Shift.
- With a short Delay and high Feedback the loop's comb peaks move one comb spacing every
  1 / Shift seconds, forever, in one direction: a barber-pole sweep. Long delays give echoes
  that climb or fall by Shift on every repeat. Large shifts give metallic, inharmonic tones.
- Sync On sets Shift to 1 / (Division in seconds at host tempo), so the sweep turns once per
  division.
- Stereo offsets the right channel's oscillator phase by Stereo x 180 degrees: the two sides
  sweep at the same speed with their combs apart.
- Feedback maps to at most 0.97 inside the loop; the soft clip bounds it.
- The wet output has its own 20 Hz Butterworth high pass, then its own copy of the knee. The
  loop's 2 Hz blocker does not reach the output, and a downward shift moves whatever sat just
  above Shift Hz to just above 0 Hz: before the high pass a 105 Hz tone shifted down 100 Hz
  came out at 5 Hz as loud as a 300 Hz tone landing on 200 Hz (+0.4 dB). With it, -23.8 dB,
  and 40 Hz loses 0.2 dB. Measured. The high pass sits before the knee because after it it
  overshot the knee's ceiling to +0.3 dBFS at Feedback 100 %.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB |
| 1 | mix | Mix | float | 0..100 | 50 | % |
| 2 | sync | Sync | bool | | Off | |
| 3 | shift | Shift | log | 0.01..2000 | 0.2 | Hz (decimals 2) |
| 4 | div | Division | choice | `divisionNames()` | 1/1 (index 15) | |
| 5 | dir | Direction | choice | Up, Down | Up | |
| 6 | fb | Feedback | float | 0..100 | 60 | % |
| 7 | delay | Delay | log | 0.5..1000 | 6 | ms |
| 8 | tone | Tone | float | -100..100 | 0 | % (tilt in the loop: - darker, + thinner) |
| 9 | stereo | Stereo | float | 0..100 | 0 | % |
| 10 | vphase | Viz Phase | viz | 0..1 | | sweep phase; above 1 turn per second it shows a slowed spin in the same direction |
| 11 | vlvl | Viz Level | viz | 0..1 | | wet peak, fall 300 ms |
| 12 | dice | Dice | bool | | Off | momentary |
| 13 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Knob FX: knobs Shift (3), Feedback (6), Mix (1); SHIFT Delay (7), Direction (5), Tone (8).
shortName `Helix`.

Programs: Init (Mix 50, Shift 0.2 Hz Up, Feedback 60, Delay 6 ms, Tone 0, Stereo 0, Sync Off),
then 79 in seven blocks: SWEEP 16, SYNC 11, ECHO 13, METAL 12, DETUNE 10, JET 8, FX 9. The
eight earlier programs keep their values under a tag (SWEEP Endless Rise, SWEEP Endless Fall,
SYNC Slow Barber, ECHO Spiral Echoes, METAL Metal Ring, DETUNE Wide Detune, JET Jet Stream,
SWEEP Down the Drain). Endless Rise and Endless Fall differ only in Direction, the one pair in
the bank under two parameters apart; they are the plugin's signature in both directions. Keyed
overrides of the defaults; programs stop before Dice.

Dice: Sound rolls Feedback 30..85 % (an audible loop well under the knee), Delay 1.5..40 ms
(jet to short comb; the long echoes stay in the programs), Tone -50..40 % and Stereo 0..80 %
(0 a quarter of the time, never the antiphase end). Motion rolls Shift 0.05..4 Hz, Direction,
Sync (On one time in three) and Division (1/8 to 2/1). 8 rolls of All land -1.1..+1.8 dB from
Init on the test input; 40 rolls at Mix 100 +2.0..+6.3 dB, peaks at most -0.3 dBFS. Tests:
`tests/check.py` with `tests/fx_host.cpp`.

## Veil (effect, ensemble chorus)

Signal flow: input -> voices read a stereo ring (cubic interpolation) at
`Delay + span x (1 + m_v(t)) / 2` -> each voice panned across +-Width -> Character -> Low Cut
and Tone on the wet -> Feedback from the voice sum into the ring (soft clipped, at most 0.75)
-> mix -> output.

The modulation is one-sided: `m_v` runs over -1..1 and `span` is `Depth x` the mode's span, so
the read sweeps from `Delay` up to `Delay + span` and never gets shorter than Delay. (The first
draft of this section said `Delay + depth x m_v`, which would have read ahead of the write
pointer at short Delay settings.)

Voice gain: each voice gets `equalPowerPan(pan_v x Width) x kVoiceNorm[voices]`. 1 / sqrt(N) is
only right for uncorrelated voices; the voices read one ring a few milliseconds apart, so below
a few hundred hertz they sum coherently and 1 / sqrt(N) left six voices up to 3 dB louder than
two. `kVoiceNorm = {0.782, 0.577, 0.447, 0.318}` is 1 / sqrt(N) with the measured excess taken
out, referred to three voices (the default before Init) so the programs of that time kept
their level. Measured spread across
2..6 voices: 1.2 dB or less in every mode, at Width 0 and 100.

Feedback is scaled by `1 / max(1, sum of the voices' coherent gains)` before the 0.75 cap, so
the loop gain cannot exceed 0.75 at any voice count or Width (worst case is Width 0, where all
the voices pan to the same place).

LFO phases sit on a fixed six-slot wheel (0, 60, 120, 180, 240, 300 degrees). A voice count
takes slots `{0,3}`, `{0,2,4}`, `{0,1,3,4}` and `{0..5}`. The four-voice set is the exception:
even spacing would be 0/90/180/270, which the wheel cannot offer, and 0/60/180/240 keeps the
two antiphase pairs Dimension needs. Fixed phases are what makes a Voices change a crossfade
rather than a re-trigger: a voice that comes back arrives where it would have been.

Modes:

- Chorus: sine LFOs at Rate, phases from the wheel, span up to 6 ms.
- Ensemble: each voice is a slow LFO at Rate plus a fast one at Rate x 7.3 with a quarter of
  the span, phases from the wheel (the string-machine shimmer), span up to 4 ms.
- Dimension: triangle LFOs, span up to 2 ms, base delay halved: wide and still. The pairing is
  by slot, voice at slot `v` against slot `v + 3`, so a pair is always 180 degrees apart; with
  four and six voices the pairs hard-pan left and right instead of spreading.

Peak pitch deviation at Depth 100 % and Rate 0.5 Hz follows from the span and the LFO slope:
16.3 cents in Chorus, 24.5 in Ensemble (the fast LFO dominates), 3.5 in Dimension. Measured
16.24 / 24.46 / 3.48. The sine is the refined parabola `0.775 y + 0.225 y |y|`; the plain
parabola `4x(1-|x|)` crosses zero 27 % steeper than a sine and overshot all three figures by
that much.

Drift adds a slow random walk to every voice (smoothed noise near 0.1 to 0.4 Hz, up to
+-1.5 ms at 100 %) and jitters each voice's rate by a few percent. Character: Clean (nothing),
Warm (gentle saturation and a 9 kHz low-pass on the wet), BBD (5.5 kHz 2-pole low-pass
before and after the voices, compander-like soft saturation and bucket hiss near -78 dBFS;
measured -78.35 dBFS with no input).

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB |
| 1 | mix | Mix | float | 0..100 | 50 | % |
| 2 | mode | Mode | choice | Chorus, Ensemble, Dimension | Chorus | |
| 3 | voices | Voices | choice | 2 Voices, 3 Voices, 4 Voices, 6 Voices | 2 Voices | |
| 4 | rate | Rate | log | 0.05..10 | 0.5 | Hz |
| 5 | depth | Depth | float | 0..100 | 50 | % |
| 6 | delay | Delay | log | 2..30 | 9 | ms |
| 7 | drift | Drift | float | 0..100 | 0 | % |
| 8 | width | Width | float | 0..100 | 100 | % |
| 9 | char | Character | choice | Clean, Warm, BBD | Clean | |
| 10 | tone | Tone | float | -100..100 | 0 | % |
| 11 | lowcut | Low Cut | log | 20..800 | 150 | Hz |
| 12 | fb | Feedback | float | 0..100 | 0 | % |
| 13 | vphase | Viz Phase | viz | 0..1 | | LFO phase of voice 1, direct |
| 14 | vlvl | Viz Level | viz | 0..1 | | wet peak, fall 300 ms |
| 15 | dice | Dice | bool | | Off | momentary |
| 16 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

The Voices labels carry the word so the SDK tools never read them as numbers.

Knob FX: knobs Depth (5), Rate (4), Mix (1); SHIFT Mode (2), Voices (3), Width (8).
shortName `Veil`.

Programs: Init (a plain two-voice stereo chorus: Chorus, Rate 0.5 Hz, Depth 50 %, Delay 9 ms,
Drift 0, Width 100 %, Clean, Low Cut 150 Hz, Mix 50), then 80 in eight blocks: CHORUS 14,
ENSEMBLE 12, DIM 10, DOUBLE 9, FLANGE 10, VIBRATO 8, VINTAGE 9, FX 8. The eight earlier
programs keep their values under a tag (ENSEMBLE Silk Ensemble, CHORUS Wide Chorus, DIM
Dimension Air, ENSEMBLE String Machine, FX Deep Swirl, FLANGE Flange Veil, DIM Subtle Width,
VINTAGE Vintage BBD). Keyed overrides of the defaults; programs stop before Dice. `check_recall`
in `tests/check.py` traces every audible parameter of every program back out and compares it
with the same values set by name.

Dice: Sound rolls Mode (Chorus and Ensemble two times in five each, Dimension one), Voices (3
most often), Delay 5..22 ms (chorus to doubling; flanging stays in the programs), Width
50..100 %, Character (BBD one time in five), Tone -50..30 % (0 half the time), Low Cut
60..300 Hz and Feedback 0..35 % (0 60 % of the time). Motion rolls Rate 0.1..2.5 Hz, Depth
20..90 % and Drift 0..60 % (0 40 % of the time). After an All or Motion roll Depth is lowered
where Rate x Depth would bend the pitch past a chorus into vibrato (about 29 cents at most in
Ensemble, 19 in Chorus, 4 in Dimension). 8 rolls per mode land within 1 dB of Init on the test
input; 40 rolls at Mix 100 -5.7..+4.0 dB. Tests: `tests/check.py` with `tests/fx_host.cpp`.

Skin: Mode is a three-button radio, not a menu knob. "Dimension" sets 122 px wide in Titillium
Light 42 and the slot's value box is 122 px, so the lint rejected the knob's value text.

Stereo width is measured above 300 Hz. Broadband L/R correlation is dominated by the bass that
sits below Low Cut and is common to every voice, which a chorus neither can nor should
decorrelate; six evenly spread equal-power pans have a geometric correlation floor of 0.513, so
a broadband figure says nothing about the width. See `check.py`, check "width".

## Prism (effect, spectral freeze)

Prism takes the sound apart into its partials and puts it back together changed: Freeze holds a
moment as a living chord, Blur smears it in time from a softened echo to a 30 second haze, Drift
sends every partial out of tune on its own slow path, Pitch, Shift and Stretch move the
partials (harmonic, inharmonic, spread), Thin keeps only the strongest, Tilt colours them.

Signal flow per channel: `in + Feedback x knee(wet)` -> STFT (2048 points, Hann, hop 512) ->
per bin: magnitude and phase advance -> Blur (quick rise, Blur-time fall, Swell slows the rise)
-> Freeze (crossfade to a captured spectrum, recaptured on Retrig's division) -> per partial:
`g = drift(f x (f / root)^e x 2^(Pitch / 12) + Shift)`, the partial's whole region moved to g
-> Thin -> Tilt (loudness kept) -> inverse STFT -> wet. out = `(dry delayed 2560 samples + (wet -
dry) x Mix) x Output`.

- The engine is a phase-locked phase vocoder. Peaks are bins louder than the two on either
  side (and above -134 dBFS); each owns the bins half way to its neighbours. Only peaks get a
  frequency (from the smoothed phase advance) and a phase, so the transcendental work is per
  partial. Where the input is live the bins keep their phase relative to the peak (identity
  locking), so with nothing turned the wet equals the dry: measured -51 to -66 dB of error on
  five inputs. In a blur tail or a freeze each bin turns rigidly with its peak; bins whose phase
  advance is unlike their neighbours' (noise, not a partial) take a random phase each frame and
  a power correction, so a held noise stays a noise instead of buzzing at the hop rate (hop-rate
  modulation of a held noise -52 dB; of a held drum loop -28 dB).
- Latency: 2048 + 512 = 2560 samples (58 ms), reported through `info.latencySamples`. The
  twelve slices of each hop's work (analyse, two bin halves, peaks, synthesis, inverse, per
  channel) are spread across the next hop, one every 43 samples, so a 32-frame block carries at
  most one slice; that costs the extra hop. The dry path is delayed by the same amount.
- Blur is a per-bin rise/fall smoother on magnitude and on the phase advance: the fall takes
  Blur to drop 60 dB (measured RT60 / Blur 1.0 to 1.1 from 400 ms to 15 s); the rise is Swell x
  Blur, at least 12 ms (or Blur itself when shorter). At 10 ms Blur is off exactly. A long Blur
  piles up energy (drums +9 dB at 30 s), so the wet comes down 3 dB per decade above 300 ms;
  turning Blur keeps the level within -3.6 / +2.9 dB of the dry. Blur glides in log time over
  150 ms. Blur Sync On sets Blur to Blur Div at the host tempo (10 ms..30 s).
- Freeze crossfades to a captured spectrum (in 80 ms, out over 300 ms). Pressed while sound is
  playing it captures the frame at hand; pressed in silence it waits and captures three frames
  after sound arrives, when the sound fills the frame. Retrig captures again on every division
  boundary while Freeze is on, 1536 samples (three quarters of a frame) after it, so the frame
  holds the new chord; two capture slots crossfade in four hops. Locked to the host's bar
  position while the transport plays, counted from the tempo while it is stopped. Freeze off
  hands the held spectrum to Blur, so it falls away in Blur's time rather than stopping.
- Pitch (semitones) and Shift (Hz) both exist on purpose: Pitch keeps harmonics harmonic,
  Shift moves every partial by the same Hz and turns them to metal. Stretch is an exponent e =
  0.5 x S x |S| about the lowest strong partial (the root, followed over about 7 frames): +100
  puts harmonic 4 at 8x the root, -100 at 2x. Partials moved below 16 Hz (0.75 bin) or above
  22 kHz are dropped. Pitch, Shift, Stretch, Thin, Tilt, Drift and Spread glide over 60 ms.
- Drift: one smooth random path every 4 bins (86 Hz), each wandering at 0.6 to 1.4 x Drift
  Rate; a partial follows the path at its frequency, scaled to Drift cents (measured std 21 ct,
  max 37 ct at Drift 50; 64 / 147 ct at 200). Spread gives the right channel its own paths and
  its own random phases (Spread 0: a mono input stays exactly mono; 100: L/R correlation 0.06).
- Thin fades every region whose peak is more than `3 + 60 (1 - Thin)^2` dB under the frame's
  loudest peak; 0 is off.
- Tilt is +-6 dB per octave about 1 kHz at +-100 %, held within +-18 dB, with a gain (the wet's
  power with and without Tilt, each averaged over 250 ms, clamped to +-18 dB) that keeps the
  loudness: measured within 0.5 dB on six inputs.
- Feedback sends the wet back into the input through `knee` (a tanh-like soft clip bounded to
  +-1), at most 0.85 of loop gain, divided by whatever Tilt and its loudness gain boost at the
  top bin. That scale moves once a hop and goes through Feedback's per-sample glide, because a
  step in what goes round is a step in the input the frames reproduce as a click.
- Mix, Output and Feedback glide per sample (two 10 ms one-poles in series). A program change,
  resume or state load fades the wet out over 10 ms, empties every spectrum and the output at
  the next hop boundary (a frame half made before the clear would click), and fades it back
  in; the input history and the dry path play on.
- Viz: 24 bands, log spaced from bin 2 to bin 930 (43 Hz to 20 kHz), each the loudest bin within
  it on -72..0 dBFS, rise at once and fall over about 250 ms, at most 8 band reports per 1/30 s
  (most changed first); Viz Freeze is the freeze crossfade; Viz Level the wet peak.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB |
| 1 | mix | Mix | float | 0..100 | 50 | % |
| 2 | blur | Blur | log | 10..30000 | 800 | ms (decimals 0) |
| 3 | freeze | Freeze | bool | | Off | |
| 4 | drift | Drift | float (skew 0.5) | 0..200 | 6 | ct (decimals 1) |
| 5 | drate | Drift Rate | log | 0.02..8 | 0.25 | Hz (decimals 2) |
| 6 | pitch | Pitch | float | -24..24 | 0 | st (decimals 2) |
| 7 | shift | Shift | float | -999..999 | 0 | Hz (decimals 1) |
| 8 | stretch | Stretch | float | -100..100 | 0 | % |
| 9 | thin | Thin | float | 0..100 | 0 | % |
| 10 | tilt | Tilt | float | -100..100 | 0 | % (- darker, + brighter, loudness kept) |
| 11 | swell | Swell | float | 0..100 | 0 | % (Blur's rise as a share of its fall) |
| 12 | fb | Feedback | float | 0..100 | 0 | % (100 = loop gain 0.85) |
| 13 | spread | Spread | float | 0..100 | 50 | % |
| 14 | bsync | Blur Sync | bool | | Off | |
| 15 | bdiv | Blur Div | choice | `divisionNames()` | 1/4 (index 10) | |
| 16 | retrig | Retrig | choice | Off, 1/16, 1/8, 1/4, 1/2, 1/1, 2/1, 4/1 | Off | |
| 17 | vfrz | Viz Freeze | viz | 0..1 | | freeze crossfade |
| 18 | vlvl | Viz Level | viz | 0..1 | | wet peak, fall 300 ms |
| 19..42 | vb1..vb24 | Viz Band 1..Viz Band 24 | viz | 0..1 | | band k's loudest bin, -72..0 dBFS |
| 43 | dice | Dice | bool | | Off | momentary |
| 44 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Knob FX: knobs Blur (2), Drift (4), Mix (1); SHIFT Freeze (3), Pitch (6), Stretch (8). Mix is a
lone group shown on every page, so it comes last and the two knobs a page carries come first.
Pitch takes the SHIFT slot the brief offered Shift: on a Knob FX the plainest transposition is
the one a player reaches for, and Shift's metal is one program away. shortName `Prism`.

Programs: Init (Mix 50, Blur 800 ms, Drift 6 ct at 0.25 Hz, Spread 50, everything else off),
then 64 in seven blocks: BLUR 10 (echoes to hazes, two synced), FREEZE 9 (Retrig chords on
tempo divisions, drones, one that waits for a press), DRIFT 9 (partial chorus to seasick),
GLASS 9 (Thin and Stretch: skeletal, bell-like), SHIFT 9 (octaves, metal, inharmonic), GHOST
9 (dark, distant, Tilt down), FX 9 (the far corners). Keyed overrides of the defaults, each
with an Output trim so the bank sits within -0.3 / +0.5 dB of its median on the fixed drum and
chord input (median 1.8 dB under the input); programs stop before the Viz parameters, so a
program change keeps Dice Mode.

Dice: Sound rolls Blur 150 ms..12 s (log), Swell 0..45 % (0 half the time), Pitch from {0 x5,
+12 x2, -12, +7, -5, +19}, Shift -180..180 Hz (0 two times in three), Stretch -35..60 % (0
half the time), Thin 0..85 % (0 two times in five), Tilt -60..10 % (0 three times in ten; brighter, with a wide Drift, sharpened the
drums of one roll in a hundred to +4.6 dBFS at the same loudness),
Feedback 0..55 % (0 half the time), Blur Sync (On one time in four) and Blur Div (1/8 to 2/1).
Motion rolls Drift 3..90 ct (log), Drift Rate 0.05..2 Hz (log), Spread 20..100 % and Retrig
(Off three times in nine, else 1/16 to 1/1). Never rolled: Output, Mix, Freeze, the Viz
parameters, Dice, Dice Mode. Fix-up: after a roll that touches Sound, a negative Pitch with a
negative Shift has Shift turned upwards (both down push the bass below 0 Hz: one such roll came
out 11 dB quieter). 8 rolls per mode land -1.9..+0.2 dB from Init on the fixed input; 40 All
rolls at Mix 100 -3.9..+2.2 dB, peaks at most -1.59 dBFS (300 rolls: at most -1.36 dBFS).
Tests: `tests/check.py` with `tests/fx_host.cpp`.

## Flare (effect, creative distortion)

Six distortion circuits, each modelled on its own terms and run 4x oversampled with
antiderivative anti-aliasing, crossfaded when the Circuit changes. Motion (an LFO and an
envelope follower, each with its own depth into Drive, Bias, Character and Tone) makes the
distortion move by itself; a feedback loop round the circuit, 1..50 ms or tuned to a note,
rings, barks and sings, bounded by a soft clipper.

Signal flow per channel: Band (Full, or a Linkwitz-Riley 24 dB/oct split at Crossover where
only the low or the high band goes on) -> Low Cut (2nd-order high pass on what goes to the
circuit, off at 20 Hz) -> + the loop's return -> pre-emphasis (first-order tilt round 900 Hz,
up to 14 dB) -> 4x up (two polyphase IIR halfbands, 6 + 3 coefficients) -> the circuit (Drive,
Bias, Character, each moved by Motion) -> 4x down -> the circuit's voicing low pass -> de-emphasis
(exact inverse) -> DC blocker -> Tone -> [loop tap] -> the alignment -> Auto Gain x Mix -> + what
went round the circuit (the band left clean and the unmixed share of the band it took, only
delayed, by the latency in whole samples: at Mix 0 the output is the input) -> Output.

- Latency 11 samples at 44.1 and 48 kHz, 12 at 88.2 and 96 (`kAlignDelay` 10 + the voicing's
  whole samples), reported (`latencySamples`, set again in prepare()). The alignment is on the
  wet, after the loop's tap: a fixed allpass (one first-order, two second-order sections,
  `tests/align_design.py`) straightens the 4x round trip's phase (group delay 3.2 samples at
  DC, 6.5 at 16 kHz) into 10 samples within 3.5 degrees from 20 Hz to 18 kHz at any rate, and a
  first-order Thiran allpass, its delay crossfaded with the circuits, makes the voicing low
  pass's fraction of a sample up to the next whole sample over the longest circuit's.

- Circuits (`src/flare_dsp.h`; every curve ADAA1 with division-free in-segment means):
  **Tube** a soft asymmetric triode curve (polynomial knee to a soft ceiling) with supply sag:
  the output level (8 ms in, 150 ms out) pulls the gain down by up to 1 / (1 + 2.5 load), slides
  the operating point toward cutoff and lowers the ceiling; Character is the sag. **Fuzz** two
  transistors: a dead zone (the gate, half-width 0.30 c^2 at the curve) and two different knees,
  with the input envelope dragging the bias down (2 ms in, 90 ms out) so gate and clipping move
  against each other: sputter; Character is the gate and the drag. **Fold** a wavefolder from
  round sine folds (Character 0) to sharp triangle folds (100); Bias makes the folds asymmetric.
  **Rectify** half wave (Character 0) to full wave (100, the octave up) by S(v) + c S(-v); Bias
  shifts the input before it. **Shred** a quantiser whose step follows the signal: resolution
  10 bits (Character 0) to 1.5 bits (100) of an auto-ranging grid with a hysteresis dead band
  (0.15 + 0.55 c steps), so it sticks on small signals and steps on loud ones; Bias offsets the
  grid; each step's output is the exact mean over the oversampled sample (crossing fraction).
  **Slew** an op-amp that cannot keep up: closed-loop bandwidth shrinking with gain (30 kHz /
  g^0.45, 1.5..40 kHz), slew limit 20 kHz (Character 0) to 120 Hz (100), a saturating input
  stage averaged over the input's movement, soft rails at 1.45 and a diode clip on the output;
  Bias makes the rise and fall rates differ by up to 70 %.
  Per circuit (input calibration, knee, bias scale, voicing low pass): Tube 0.70, 0.45, 0.45,
  12 kHz; Fuzz 0.80, 0.60, 0.40, 6.5 kHz; Fold 0.40, 1.00, 1.00, 14 kHz; Rectify 0.25, 0.60,
  0.50, 9 kHz; Shred 0.90, 0.50, 1.00, 16 kHz; Slew 0.80, 0.60, 0.80, 18 kHz.
- Circuit changes crossfade over 40 ms (a circuit fading in starts cold, with its controls
  snapped). Band changes fade over 30 ms. Mix blends within the circuit's band, so at any Mix a
  clean circuit sums the two bands flat.
- Tone: the band above 1 kHz +-6 dB; bright also trims the lows 2 dB, so the loudness hardly
  moves; below 0 a low pass closes from 19 kHz to about 4 kHz at -100 (blended in over the first
  quarter; it sleeps at 0 and above).
- Auto Gain: a table per circuit (Character 0 / 50 / 100 %, Drive 0..40 dB in 4 dB steps) of the
  makeup that holds the loudness (K-weighted) of tools/render's drums and chord, fitted by
  `tests/autogain_fit.py`, interpolated bilinearly. Off, the small-signal gain is unity at Drive 0
  (Fold and Rectify, which take less into the curve, peak up to about +6 dBFS at full drive).
- Motion: the LFO (Sine, Triangle, Saw Up, Saw Dn, Square, S&H a new random value each cycle,
  Drift a smooth glide between random values each cycle; bipolar, 3 ms edges) runs free at LFO
  Rate or, with LFO Sync, locked to the host's bar position at LFO Div. A new shape or a Sync
  switch glides over about 60 ms. The follower takes each 32-sample block's input peak, attack
  3 ms, release Env Time, and maps -48..-6 dBFS onto 0..1 (unipolar). Depth 100 % moves Drive
  +-18 dB and Bias, Character and Tone across their whole range (+-100 points); sums are clamped
  to the ranges. Stereo offsets the right LFO by up to half a cycle, gives S&H and Drift their
  own random stream for the right side and unlinks the follower (linked: the louder side).
- Feedback: the wet signal after Tone, divided by the wet path's small-signal gain, through a
  9 kHz one-pole and a soft clip (ceiling 0.35 of a full-scale input at the circuit), into a
  Hermite delay line read so the whole loop (with the 4x path's latency) is Fb Time long or one
  period of Fb Note (C0..B4). Loop gain 1.2 x Feedback: it sings on its own above about 83 %.
  Negative Feedback inverts the return (odd harmonics of the loop: a hollow bark). With Auto
  Gain on, the input into the loop's circuit is scaled by (1 - a^2)^(1/4) (a = loop gain, held
  under 0.9). The loop's length glides through two 20 ms smoothers, never faster than 0.1 sample
  per sample (a jump from 1 to 50 ms takes half a second and bends the pitch at most about
  2 semitones). After a program change the loop fades out (15 ms), restarts silent at the new
  length and fades back in instead of sweeping through every resonance in between. When the loop
  switches on, its first 10 ms of writes fade in.
- Every audible setting glides: Drive, Bias, Character, Tone, Emphasis, Mix, Output, Feedback,
  Stereo, Auto Gain and the eight depths over 30 ms; Low Cut and Crossover over 40 ms on the
  knob (logarithmic); filter and curve coefficients ramp per sample across each 32-sample control
  block. The sound does not depend on the host block size.
- Visualiser: Viz In and Viz Out (peaks, levelToUnit, fall 300 ms), Viz Heat (how hard the
  circuit is hit: the peak at the curve against its knee, -12..+30 dB onto 0..1, fall 250 ms),
  Viz Motion (0.5 at rest; the LFO and the follower, weighted by their depths, either side).

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB (decimals 1) |
| 1 | drive | Drive | float | 0..40 | 12 | dB (decimals 1) |
| 2 | mix | Mix | float | 0..100 | 100 | % (within the circuit's band) |
| 3 | circuit | Circuit | choice | Tube, Fuzz, Fold, Rectify, Shred, Slew | Tube | |
| 4 | bias | Bias | float | -100..100 | 0 | % (per circuit: operating point, fold or slew asymmetry, grid offset) |
| 5 | char | Character | float | 0..100 | 30 | % (per circuit: sag, gate, fold shape, half to full wave, resolution, slew limit) |
| 6 | lowcut | Low Cut | log | 20..1000 | 20 | Hz (12 dB/oct before the circuit; off at 20) |
| 7 | emph | Emphasis | float | -100..100 | 0 | % (tilt into the circuit, undone after it: - lows, + highs, up to 14 dB) |
| 8 | tone | Tone | float | -100..100 | 0 | % (- dark: highs -6 dB and a low pass; + bright: highs +6 dB) |
| 9 | band | Band | choice | Full, Low, High | Full | (the band that goes through the circuit) |
| 10 | xover | Crossover | log | 80..6000 | 300 | Hz (Linkwitz-Riley 24 dB/oct) |
| 11 | autog | Auto Gain | bool | | On | |
| 12 | fb | Feedback | float | -100..100 | 0 | % (loop gain 1.2 x; sings above about 83 %) |
| 13 | fbtime | Fb Time | log | 1..50 | 12 | ms (decimals 1) |
| 14 | fbtune | Fb Tune | bool | | Off | (On: the loop is one period of Fb Note) |
| 15 | fbnote | Fb Note | choice | C0..B4 (C3 = MIDI 60) | A1 | (110 Hz) |
| 16 | lfoshape | LFO Shape | choice | Sine, Triangle, Saw Up, Saw Dn, Square, S&H, Drift | Sine | |
| 17 | lfosync | LFO Sync | bool | | Off | |
| 18 | lforate | LFO Rate | log | 0.02..20 | 0.5 | Hz (decimals 2) |
| 19 | lfodiv | LFO Div | choice | 1/64 .. 2/1 (the SDK's divisions) | 1/1 | |
| 20 | lfodrive | LFO>Drive | float | -100..100 | 0 | % (100 % = +-18 dB) |
| 21 | lfobias | LFO>Bias | float | -100..100 | 0 | % |
| 22 | lfochar | LFO>Char | float | -100..100 | 0 | % |
| 23 | lfotone | LFO>Tone | float | -100..100 | 0 | % |
| 24 | envtime | Env Time | log | 10..2000 | 150 | ms (the follower's release) |
| 25 | envdrive | Env>Drive | float | -100..100 | 0 | % (100 % = +18 dB at full level) |
| 26 | envbias | Env>Bias | float | -100..100 | 0 | % |
| 27 | envchar | Env>Char | float | -100..100 | 0 | % |
| 28 | envtone | Env>Tone | float | -100..100 | 0 | % |
| 29 | stereo | Stereo | float | 0..100 | 0 | % (how differently left and right move) |
| 30 | vin | Viz In | viz | 0..1 | | input peak, levelToUnit, fall 300 ms |
| 31 | vheat | Viz Heat | viz | 0..1 | | peak at the curve vs its knee, -12..+30 dB, fall 250 ms |
| 32 | vout | Viz Out | viz | 0..1 | | output peak, levelToUnit, fall 300 ms |
| 33 | vmotion | Viz Motion | viz | 0..1 | | 0.5 + the depth-weighted LFO and follower, either side |
| 34 | dice | Dice | bool | | Off | momentary |
| 35 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Knob FX (MPC Sample): knobs Drive (1), Tone (8), Mix (2); SHIFT Circuit (3), Bias (4),
Character (5). Mix is a lone group shown on every page, so it comes last. shortName `Flare`.

Programs: Init (the defaults: Tube at Drive +12 dB, Character 30 %, Mix 100 %, Auto Gain on, no
motion, no feedback), then 68 in nine blocks: WARM 8 (Tube and Slew, gently), FUZZ 8, FOLD 7,
OCTAVE 7 (Rectify), SHRED 7, MOTION 9 (LFO, tempo and envelope), RING 7 (the loop, short delays
and tuned notes), BUS 7 (parallel and band-split colour), FX 8. Keyed overrides of the defaults;
programs stop before the Viz parameters, so they keep Dice Mode. Levelled on the check input (a
drum loop over a held chord, -1.6 dBFS peak): Auto Gain holds the bank together, the output 1.0
dB under the input at the median, every program within -3.8..+1.2 dB of it, peaks at -1.5 dBFS
at most; programs on the rectifier carry an Output trim of -1..-3.5 dB (its crest is high), the
band-limited ones (Telephone Fold, Radio Voice, Broken Radio, Thick Wall, Bitter Dust) +2..+10
dB (what their filters take, Auto Gain does not give back).

Dice: Sound rolls Circuit (Tube, Fuzz, Fold and Slew twice as likely as Rectify and Shred),
Drive on that circuit's own useful span (Tube 6..28, Fuzz 10..32, Fold 4..26, Rectify 6..24,
Shred 6..28, Slew 8..30 dB; Fuzz at Character over 50 % at least 16 dB, so its gate opens), Bias
-45..45 (0 35 % of the time; halved on Rectify), Character 0..100 (three quarters of it on
Slew), Low Cut 20..150 Hz log (off half the time), Emphasis -60..60 (0 35 %), Tone -55..35, Band
(Full four times in six, Low, High) and Crossover 150..2500 Hz log. Motion rolls Feedback
-75..75 (0 40 %), Fb Time 2..40 ms log, Fb Tune (On one in three), Fb Note C1..B3, the LFO
(shape, Drift three times as likely as each other; Sync; Rate 0.05..6 Hz log; Div 1/16, 1/8,
1/8D, 1/4, 1/2, 1/1 twice, 2/1), its four depths -60..60 (0 half the time), Env Time 30..800 ms
log, the follower's four depths -60..60 (0 60 %) and Stereo 0..70 (0 40 %). Never rolled:
Output, Mix, Auto Gain, the Viz parameters, Dice and Dice Mode. With Auto Gain off, Drive is put
back after a roll. 200 rolls of All land -6.5..+3.4 dB from Init (5th to 95th percentile
-4.1..+1.5) on the test input, no peak more than 2.9 dB over the input's. Tests:
`tests/check.py` with `tests/fx_host.cpp`, `tests/measure.py`, `tests/cpu.py`.

## Tide (effect, moving filter)

Two resonant filters from the shared analog core (`shared/peacock/analog.h`: the synths' own
Ladder, SVF and Scream) plus a tuned comb, routed in series, in parallel or one per side, and
moved by three sources: an LFO locked to the bar, an envelope follower and a slow random drift,
each with a depth into Cutoff A, Cutoff B and Resonance, spread across the stereo field.

Signal flow per sample, on one f4 whose lanes are [A left, A right, B left, B right]: A's lanes
take the input; B's take the input one sample ago (Parallel, Stereo) or A's output one sample
ago (Serial), so both filters on both sides are one call to each core model. Each lane: input
x Drive gain (x1..x16, the core's `driveGain`) -> the filter type (a weighted sum of models,
crossfaded over 20 ms on a type change) -> the end gain of its morph walk at that resonance
(below) x the model's Drive trim -> 2 Hz high-pass on the models' sum (Off's share of the input
goes round it, so an Off filter is an exact wire). Wet: Serial B; Parallel (A + B) x 0.707;
Stereo A on the left, B on the right; routing changes crossfade over 30 ms -> soft clip
(identity to 0.8, tanh knee under 0.98) -> dry + (wet - dry) x Mix, the dry one sample late ->
Output. Latency 1 sample, reported (`latencySamples = 1`).

- Types and Morph (`src/tide_dsp.h`). Morph walks every type from its low-pass end to its high
  side, each leg a smoothstep, so the knob rests on the pure taps and a glide across the middle
  has no corner. **LP 24** and **LP 12** the ladder's taps: low-pass (0) -> band-pass (50) ->
  high-pass 24 (100), with the core's bass compensation (0.75) fading out over the first half.
  **SVF** the core's morph: low-pass -> notch -> high-pass. **Scream** low-pass (0) -> band-pass
  (100): the low-pass through a one-pole high-pass at the cutoff. **Comb** a feedback comb tuned
  to Cutoff (16 Hz..0.45 fs): w = hp10(lp(y[n - D])), y = in + fb x knee(w), out = (y + w) / 2,
  fb = 0.985 r (2 - r); Morph is the colour, the loop low-pass's corner falling from 256 x to
  2 x the pitch; D is corrected for both loop filters' phase so it rings in tune. A model runs
  only while some lane weighs it; a woken model starts from silence with its input faded in over
  128 samples.
- Level against resonance: every end of every walk carries a gain of its resonance alone,
  2^(base + a r + b r^2 + c smoothstep(lo, hi, r)), fitted (minimax) on a drum loop and on drums
  over a saw pad at 250 Hz..3.5 kHz; base +6 dB on the band-pass and high-pass ends, +4 dB on
  SVF's high-pass. Below the howl (ladder 87 %, Scream 91 %) a type stays within 6 dB of itself
  from resonance 0; singing, within 11 dB. Drive: each model's level rise with Drive d is a
  cubic in dB (up to +4.4..+8.9 dB at 100 %) and is taken back off, ramped per sample, so Drive
  changes the colour and not the loudness.
- Modulation at control rate (16 samples), every value ramped in a straight line across the
  next 16 samples. log2 cutoff = log2(Cutoff) -/+ Spread x 0.5 octave (left -, right +) + LFO x
  LFO>Cut + follower x Env>Cut + drift x Drift>Cut, clamped to 16 Hz..19.8 kHz (0.45 fs);
  resonance = Resonance + the three Res depths, clamped to 0..100 %.
- LFO: one phase in cycles. B reads it LFO Phase later, the right side Spread x 180 degrees
  later than the left. Sync on and the transport playing: the phase is the song position over
  the division, locked to the bar whatever the block size; stopped, it free-runs at the host
  tempo. Any jump (relocation, Sync, Div, Shape) glides away over 30 ms; the output passes two
  3 ms poles, which round Square and S&H steps into short sweeps. S&H and Drift draw from a hash
  of the cycle number, so a synced LFO plays the same random line at the same bar.
- Follower: peak of max(|L|, |R|) with Attack and Release; its level in dB onto 0..1 over a
  36 dB window whose top sits at -48 x Sensitivity dBFS (50 %: -24 dBFS opens it fully).
  Positive Env depths open, negative close (a ducking filter).
- Drift: the core's `Drift` on four lanes, one seed each, at Drift Rate; Spread sets how far the
  left and right lanes of a filter wander apart (0: as one).
- Smoothing: every control through two one-poles in a row at control rate, cutoffs (in octaves)
  25 ms, resonance, morph, drive and the nine depths 20 ms, Spread, LFO Phase and Sensitivity
  50 ms; Mix and Output 20 ms per sample. The filters keep their state across a program change.
- Visualiser: Viz Cut A and Viz Cut B (the filter's mean log cutoff over 20 Hz..20 kHz, 0 when
  the filter is Off), Viz Follow (the follower's 0..1, fall 300 ms), Viz LFO (the phase).

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB (decimals 1) |
| 1 | mix | Mix | float | 0..100 | 100 | % |
| 2 | route | Routing | choice | Serial, Parallel, Stereo | Serial | (Stereo: A left, B right) |
| 3 | drive | Drive | float | 0..100 | 0 | % (x1..x16 into both filters, level held) |
| 4 | spread | Spread | float | 0..100 | 0 | % (100: sides 1 octave and 180 degrees of LFO apart) |
| 5 | typea | Type A | choice | Off, LP 24, LP 12, SVF, Scream, Comb | LP 24 | |
| 6 | cuta | Cutoff A | log | 20..20000 | 1200 | Hz (the comb's pitch) |
| 7 | resa | Resonance A | float | 0..100 | 25 | % |
| 8 | morpha | Morph A | float | 0..100 | 0 | % (low-pass end to high side; the comb's colour) |
| 9 | typeb | Type B | choice | Off, LP 24, LP 12, SVF, Scream, Comb | Off | |
| 10 | cutb | Cutoff B | log | 20..20000 | 2400 | Hz |
| 11 | resb | Resonance B | float | 0..100 | 25 | % |
| 12 | morphb | Morph B | float | 0..100 | 0 | % |
| 13 | lsync | LFO Sync | bool | | Off | |
| 14 | lrate | LFO Rate | log | 0.01..20 | 0.15 | Hz (decimals 2) |
| 15 | ldiv | LFO Div | choice | 1/16, 1/8T, 1/8, 1/4T, 1/8D, 1/4, 1/2T, 1/4D, 1/2, 1/2D, 1/1, 2/1, 4/1, 8/1, 16/1 | 1/1 | |
| 16 | lshape | LFO Shape | choice | Sine, Triangle, Saw Up, Saw Dn, Square, S&H, Drift | Sine | |
| 17 | lphase | LFO Phase | float | 0..180 | 90 | deg (B behind A) |
| 18 | lcuta | LFO>Cut A | float | -6..6 | 1 | oct (decimals 1) |
| 19 | lcutb | LFO>Cut B | float | -6..6 | 1 | oct (decimals 1) |
| 20 | lres | LFO>Res | float | -100..100 | 0 | % |
| 21 | fatk | Attack | log | 0.5..200 | 10 | ms (decimals 1) |
| 22 | frel | Release | log | 10..3000 | 300 | ms |
| 23 | fsens | Sensitivity | float | 0..100 | 50 | % |
| 24 | fcuta | Env>Cut A | float | -6..6 | 0 | oct (decimals 1) |
| 25 | fcutb | Env>Cut B | float | -6..6 | 0 | oct (decimals 1) |
| 26 | fres | Env>Res | float | -100..100 | 0 | % |
| 27 | drate | Drift Rate | log | 0.02..5 | 0.2 | Hz (decimals 2) |
| 28 | dcuta | Drift>Cut A | float | -6..6 | 0 | oct (decimals 1) |
| 29 | dcutb | Drift>Cut B | float | -6..6 | 0 | oct (decimals 1) |
| 30 | dres | Drift>Res | float | -100..100 | 0 | % |
| 31 | vcuta | Viz Cut A | viz | 0..1 | | A's cutoff, log 20 Hz..20 kHz; 0 when Off |
| 32 | vcutb | Viz Cut B | viz | 0..1 | | B's cutoff, likewise |
| 33 | vfol | Viz Follow | viz | 0..1 | | the follower's level, fall 300 ms |
| 34 | vlfo | Viz LFO | viz | 0..1 | | the LFO's phase |
| 35 | dice | Dice | bool | | Off | momentary |
| 36 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Knob FX (MPC Sample): knobs Cutoff A (6), Resonance A (7), Mix (1); SHIFT LFO>Cut A (18),
Env>Cut A (24), Type A (5). shortName `Tide`.

Programs: Init (the defaults: LP 24 on A at 1200 Hz, resonance 25 %, B Off, Serial, a 0.15 Hz
sine one octave into the cutoff, Mix 100 %), then 72 in eight blocks of nine: SWEEP (the LFO
moving one filter, free and on the bar), PING (resonance struck by the follower, combs that
ring), BREATH (the follower opening slowly), DUCK (the follower closing the filter), STEREO (A
and B on the two sides, or one filter spread), DRIFT (the wander, S&H and the Drift shape),
SCREAM (the diode filter driven, swept and struck), FX (telephone, jet comb, formants, notch
phaser and the like). Keyed overrides of the defaults; programs stop before the Viz parameters,
so they keep Dice Mode. Levelled on the check input (a drum loop over a held Cmaj7 saw pad):
the bank's median sits 2.7 dB under the input and every program within -6.8..+2.4 dB of it;
band-limited programs carry an Output trim of +4..+8 dB, five that open wide or stack two filters
-2..-7.5 dB; every peak at -1.7 dBFS at most.

Dice: Sound rolls Routing (Serial and Stereo twice as likely as Parallel), Drive 0..45 (0 40 %
of the time), Spread 0..80 (0 30 %), Type A (LP 24 three in nine, LP 12 and SVF two each,
Scream, Comb), Type B (Off three in nine, LP 24, LP 12, SVF twice, Scream, Comb), Cutoff A
180..4000 Hz and Cutoff B 250..6000 Hz log, both Resonances 5..72, both Morphs 0..100 (0 half the
time). Motion rolls LFO Sync (on two in three), Rate 0.03..3 Hz log, Div 1/8..8/1, Shape (Sine
three in ten, Drift two), Phase (0, 45, 90 twice, 120, 180), LFO>Cut A and B -2.5..2.5 oct,
LFO>Res -25..25 (0 60 %), Attack 2..60 ms and Release 60..1500 ms log, Sensitivity 30..80,
Env>Cut A and B -3..4 oct (0 half the time), Env>Res -30..30 (0 70 %), Drift Rate 0.05..1 Hz log,
Drift>Cut A and B -1.5..1.5 oct (0 40 %), Drift>Res -20..20 (0 70 %). Never rolled: Output, Mix,
the Viz parameters, Dice and Dice Mode. After a roll, and only within what that mode rolled: a
high-pass end stays under 600 Hz and under 1.5 kHz at the top of its modulation, a band stays
within 150..2500 Hz, a Serial pair keeps an octave of passband in common (B's cutoff moves), and
resonance plus its three depths stays at or under 92 % (Motion scales the depths, Sound lowers
the resonance). Tests: `tests/check.py` with `tests/fx_host.cpp`.

## Patina (effect, input-reactive texture layer)

The input's dynamics play a layer of texture (rain, crackle, foley, machines, a tonal bed, or a
WAV of the user's) under or over it. The texture is read by overlapping grains from moving
random positions, so it never loops audibly; Match lays the input's spectral shape onto it;
Drift makes it wander.

Signal flow: texture (factory or File, mono, three band-limited levels) -> grain cloud (four
overlapping Hann grains of Grain ms, +-30 % random spacing, each read at the playhead + Scatter x
a random fraction of the texture + Drift's position wander, pitched by Pitch + Fine + Drift,
panned alternately left and right by Width) -> Match (crossfade by Match to the 16-band
transfer of the input's spectral shape) -> Low Cut then High Cut (4-pole Butterworth each,
Drift wanders both) -> texture gain = Amount x follower x duck, -2 dB (the texture only) -> soft
clip on the texture alone (unity to -1.94 dBFS, never past -1.0 dBFS) -> + input x (1 - Input
Mute) -> x Output. Nothing touches the input on its way through: at Amount 0 the output is the
input x Output, sample for sample. The -2 dB is the set's: on the set's drum loop and pad Patina
came out about 2 LU over the other effects, so the texture plays 2 dB under what Amount says in
every program.

- Follower, by Mode (the three are crossfaded over 30 ms): **Follow** an RMS detector (5 ms)
  through a Rise / Fall envelope, tanh(env x Sensitivity), opened by a 6 dB soft gate above
  Threshold; **Hit** a transient (the fast peak, 15 ms release, jumps past twice the slow one,
  60 ms, above Threshold, at most one per 40 ms) starts a burst that rises to tanh(peak x
  Sensitivity) with Rise and falls with Fall; **Free** 1, a steady bed. **Duck**: an
  instant-attack peak follower (150 ms fall) pulls the texture down by up to Duck x 30 dB,
  from none at -40 dBFS input to all of it at -6 dBFS.
- Grains: `shared/peacock/grain.h` (Grain, GrainPool of 16, Scheduler, window tables, hermite
  int16 reads, overlap and coherent gain). The playhead moves through the texture at real
  time; a grain fixes its read position, step, level, pan and gain at spawn, so no setting moves
  a sounding grain. Level normalisation blends coherent and incoherent overlap by how far apart
  successive grains read (Scatter, Pitch, Drift). Grains pitched up read a half- or
  quarter-rate copy of the texture.
- Textures: 20 factory WAVs in `Content/Textures/` (mono, 44.1 kHz, 16-bit, 4.5 to 6 s,
  seamless loops, weighted loudness -20 dB, peaks under -1 dBFS; 9.2 MB), synthesised by
  `plugins/Patina/tools/make_textures.py` with fixed seeds: organic Rain, Drips, Stream, Wind,
  Fire; foley Paper, Sand, Gravel, Glass; noise Vinyl, Tape, Radio, Crackle; machine Hum,
  Motor, Clock, Data; tonal (on C) Drone, Shimmer, Bowl. A missing file plays a generated soft noise.
  **File**: any WAV on the MPC's drives through Plume's browser (`src/Browser.h`, a copy of
  Plume's: a loader thread, at most 60 s, mixed to mono, made circular with a crossfade and
  levelled to -20 dBFS RMS, from -24 to +24 dB of trim). Texture = File with nothing loaded
  plays Rain. The loaded file is saved with the project (`saveExtraState`).
- Match (`src/Match.h`): 16 RBJ band passes, 80 Hz to 12 kHz log spaced, Q 2.2, run on the input
  (mono, 25 ms power envelopes) and the texture (stereo, 200 ms). Each 32-sample chunk the band
  gains become sqrt of the input's share of the energy over the texture's share, clamped to
  -30..+18 dB, normalised so the texture's power stays where it was, ramped over the chunk;
  under -75 dBFS of input they hold. The texture crossfades to the band sum by Match.
- Drift: three smooth random walks (0.31, 0.17 and 0.11 Hz) move the pitch +-0.4 st (and each
  grain +-12 ct more), Low Cut and High Cut +-1 octave and the playhead +-1/4 of the texture,
  all by Drift.
- Every audible setting glides: Amount, Sensitivity, Threshold, Duck, Match, Input Mute and
  Output over 20 ms, Low Cut and High Cut over 30 ms in octaves, Mode over 30 ms; the texture
  gain is ramped per sample. Texture, Pitch, Fine, Scatter, Grain and Width act on the next
  grain.
- Rendering in chunks of 32 samples; no transcendental call per sample. No feedback path.
- Visualiser: Viz Input (the follower's envelope), Viz Texture (texture peak), Viz Patina (a
  slow average of follower x duck x Amount: 1.5 s up, 5 s down; the skin's surface oxidises
  with it), Viz Grain 1..4 (where the newest grain of each of four slots reads, 0..1 of the
  texture, 15 updates a second), Wave 1..32 (the playing texture's waveform).

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB |
| 1 | tex | Texture | choice | Rain, Drips, Stream, Wind, Fire, Paper, Sand, Gravel, Glass, Vinyl, Tape, Radio, Crackle, Hum, Motor, Clock, Data, Drone, Shimmer, Bowl, File | Rain | |
| 2 | mode | Mode | choice | Follow, Hit, Free | Follow | |
| 3 | amt | Amount | float | 0..100 | 50 | % (texture gain 4 x (a/100)^2: 50 % = 0 dB, 100 % = +12 dB) |
| 4 | rise | Rise | log | 1..2000 | 15 | ms |
| 5 | fall | Fall | log | 10..8000 | 350 | ms |
| 6 | sens | Sensitivity | float | -12..36 | 12 | dB |
| 7 | thr | Threshold | float | -80..0 | -50 | dB |
| 8 | pitch | Pitch | int | -24..24 | 0 | st |
| 9 | fine | Fine | float | -100..100 | 0 | ct |
| 10 | scat | Scatter | float | 0..100 | 50 | % of the texture |
| 11 | grain | Grain | log | 20..1000 | 250 | ms |
| 12 | width | Width | float | 0..100 | 70 | % |
| 13 | hp | Low Cut | log | 20..5000 | 20 | Hz (24 dB/oct) |
| 14 | lp | High Cut | log | 200..20000 | 20000 | Hz (24 dB/oct) |
| 15 | match | Match | float | 0..100 | 0 | % |
| 16 | drift | Drift | float | 0..100 | 0 | % |
| 17 | duck | Duck | float | 0..100 | 0 | % |
| 18 | imute | Input Mute | bool | | Off | |
| 19 | vin | Viz Input | viz | 0..1 | | follower envelope, levelToUnit, fall 250 ms |
| 20 | vtex | Viz Texture | viz | 0..1 | | texture peak, levelToUnit, fall 300 ms |
| 21 | vpat | Viz Patina | viz | 0..1 | | slow follower average (1.5 s up, 5 s down) |
| 22..25 | vg1..vg4 | Viz Grain 1..4 | viz | 0..1 | | grain read position, 15 Hz |
| 26 | brws | Browse | float | 0..1 | 0 | (Plume's browser from here on) |
| 27 | open | Open | bool | | Off | momentary |
| 28 | back | Back | bool | | Off | momentary |
| 29..35 | row1..row7 | Row 1..Row 7 | viz | | | text: the folder round the cursor |
| 36 | file | File | viz | | | text: the loaded file |
| 37 | stat | Status | viz | | | text: the loader's status |
| 38..69 | wav1..wav32 | Wave 1..Wave 32 | viz | 0..1 | | the playing texture's waveform |
| 70 | fold | Folder | viz | | | text: the folder shown |
| 71 | dice | Dice | bool | | Off | momentary |
| 72 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Knob FX (MPC Sample): knobs Amount (3), Fall (5), Texture (1); SHIFT Pitch (8), High Cut (14),
Match (15). shortName `Patina`. Fall over Rise on the knobs: Fall is how long the texture hangs
on after the input, the one most worth turning by ear; Rise mostly wants to stay fast.

Programs: Init (the defaults: soft Rain in Follow, Amount 50 %, Rise 15 ms, Fall 350 ms,
Sensitivity +12 dB, Threshold -50 dB, Scatter 50 %, Grain 250 ms, Width 70 %, the filters open,
no Match, Drift, Duck or Input Mute), then 64 in eight blocks of 8: DRUM (Hit splashes), KEYS
(Follow beds), VOX (Match), PAD (slow or Free, tonal textures, Drift), LOFI, FOLEY, MACHINE,
FX (Input Mute vocoders, far pitch, gates). Keyed overrides of the defaults; programs stop
before the browser, so they keep the loaded file, the browser, Dice and Dice Mode. Levelled
on the check input (a drum loop over a pad, -6 dBFS peak): the texture sits -12.2..-7.4 dB
under the input, the two Input Mute programs at -3 dB. Fifteen programs whose texture lands on
the hits carry a 0.5 to 2 dB Output cut, so none passes -1 dBFS on the set's drum loop and pad
(the hottest -1.13 dBFS on the drum loop, -1.48 on the pad); every output within 3.6 dB of the
bank median.

Dice: Sound rolls Texture (a factory texture; a loaded File stays), Pitch (0 six times in
fourteen, else +12, -12 twice, +-7, +-5 or -24), Fine -30..30 ct (0 half the time), Low Cut
40..800 Hz log (20 Hz 40 %), High Cut 1.5..16 kHz log (20 kHz 30 %), Match 10..100 % (0 45 %)
and Width 35..100 %; Motion rolls Drift 10..70 % (0 30 %), Scatter 15..100 %, Grain 60..700 ms
log, Rise 2..150 ms log and Fall 80..2500 ms log. A Sound or All roll that kept the texture
(unless it is a File) or left Pitch, Fine, Low Cut, High Cut and Match all as they were is
drawn again, at most three times. After a roll High Cut stays at least two octaves above Low
Cut (Low Cut moves down).
Never rolled: Output, Amount, Input Mute, Mode, Sensitivity, Threshold, Duck (how the texture
follows and how loud it is), the browser and File, the Viz values, Dice and Dice Mode. Rolls
land -3.4..+5.6 dB (texture against Init's, on the check input).

## Shard (effect, tempo-locked break edits)

0.1.1 was the owner's prototype, under another name. 1.0 keeps its uid `PZ5h`, parameters 0..10
with their ids, order, kinds, ranges, defaults and choice lists, and its six programs at numbers
0..5 with their values. The manifest name, the repository folder and the skin key are all
`Shard`.

On every grid step of the host's beat position the plugin may replace the step with an edit of
the audio that just played: a ratchet of the step's own hit, the slice before played again or
backwards, a slice from up to four beats back, a tape stop or spin-up, a slice dissolving into
grains, or (Freeze) a slice held as a loop. The same Seed at the same song position always
makes the same edit.

Signal flow: input -> history (11 s ring, a power of two of frames, plus half- and quarter-rate
copies through Iris's 47-tap half-band, for repeats pitched up past about 4.5 st; written
unless a frozen loop holds) -> one Edge before each grid line, the step's Plan: edit or not,
kind, slice, repeats -> edit voice (repeats read with hermite interpolation, Pitch and Drift
rates, Gate, Decay, Filter sweep, Tone one-pole) + smear cloud (Tone one-pole) -> crossfade
from the previous voice over Edge (smoothstep, equal-gain) -> out = (dry + (wet - dry) x Mix)
x Output. Between edits wet = dry. Stopped (or tempo outside 30..300 bpm, or no valid
position), the output is the input.

- Timing is 0.1.1's: the grid comes from the host's ppq; the plugin carries its own
  sample-accurate clock through jitter up to 1/960 beat plus two samples and re-anchors on a
  larger jump (seek, loop wrap), which starts a new take: 64 silent frames are written and
  nothing before them is read. Play, Stop, a seek, a loop wrap, a reset other than a program
  change, and Freeze turning off all start a new take. A program change keeps the history
  and the voice playing (soft reset: `reset()` sees `currentProgram()` change).
- The step's random draws: hash(step, Seed) seeds an Xorshift32; draws are Mutation, Scatter,
  Reverse (0.1.1's three, in its order, so saved projects edit and reverse the same steps),
  then Stop, Spin, Smear. Drift's jitter draws from a second generator, so turning Drift up
  reshuffles nothing else.
- Kinds. **Repeat**: Repeats copies of a slice Grid / Repeats long. Forward with 2 or more
  repeats the slice is the step's own start, read live (the first repeat is the input itself,
  the rest repeat it); with 1 repeat, reversed or smeared it is the slice before the grid
  line. Scatter moves the slice back by up to 4 beats x Scatter, in whole slices. Repeat k
  plays at k x Pitch st (Step) or glides Pitch st per slice length (Glide), clamped to
  -36..+24 st, times Drift's detune (k >= 1: up to +-0.4 x Drift st) and starts up to Drift x
  min(slice / 4, 15 ms) off its slot. Gate sounds the first Gate % of each slot; Decay fades
  -30 dB x Decay across the step; Filter sweeps across the step a low-pass from 18 kHz down
  6 x |Filter| octaves (negative) or a high-pass from 20 Hz up 7 x Filter octaves (positive):
  TPT SVF, Q 1 (k = 1), the low-pass state primed with the first input so it starts without a step.
  **Stop** (chance Stop of an edit): the step's own audio slowing from rate 1 to 0 linearly
  over the step (times 1 - 0.3 x Drift x a draw); a quarter of them are **Spin**s, rising from
  rest (1 - (1 - u)^2). **Smear** (chance Smear of the remaining edits): a Repeat whose repeats
  fade as 1 - c^2 while a cloud of grains rises as c, c = smoothstep over the first half of the
  step; grains 0.6 x slice (30..100 ms), Hann, hop half a grain +-5 %, read from 1.5 slices
  around the slice, +-(15 + 45 x Drift) cents, pan +-0.4, a quarter reversed (all when the edit
  is reversed), 16 at most (`shared/peacock/grain.h`). The cloud is released at the next
  transition. **Frozen** (Freeze on): from the next grid line the slice playing (Repeat, Smear
  or Frozen) or else the slice before the line (Reverse and Scatter chances) loops, Gate read
  live; history writes stop once the crossfade into it is done; Freeze off returns at a grid
  line with a new take.
- Crossfades: an edit is decided Edge frames before its grid line. A forward plan starts
  reading Edge early ("pre-roll"), so the slice's first frame lands on the line at full level;
  a reversed plan or a Spin waits for the line and fades in over Edge. Seams between repeats
  overlap two read heads by fade = min(Edge, slice / 4); each later repeat also pre-rolls by
  fade. A plan whose reads would reach before the take's start or past the ring's oldest kept
  frame, or ahead of the writer (moved back by 8 frames or whole slices first), is dropped and
  the step plays dry: the first step after Play is always dry.
- Every audible setting is read at the next decision, except Output, Mix and Tone (10 ms
  smoothers) and Gate on a frozen loop. Rendering is per sample; no transcendental call per
  sample (the filter coefficient's tan every 16 samples, interpolated between).
- Visualiser: Viz Grid (the cell of the bar playing at the current Grid: frame offset 0, 4, 12,
  28 for 1/4..1/32, 60 frames), Viz Slice (0 none, else 1 + eighths of a beat back to the
  slice start, 34 frames), Viz Event (0 dry, 1..8 repeat x N, 9..16 reversed x N, 17 stop, 18
  spin, 19 smear, 20 frozen; 21 frames), Viz Level (output peak, levelToUnit, fall 300 ms).
  Each is written as (frame + 0.5) / frames.
- The program-recall screen update that 0.1.1 had as a local SDK patch is done in the plugin:
  when `currentProgram()` changes, process() queues every non-Viz parameter for the host's
  parameter-changed report through the Dice's 12-per-1/30 s queue.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | output | Output | float | -24..0 | 0 | dB (1 decimal) |
| 1 | mutation | Mutation | float | 0..100 | 35 | % chance a step is edited |
| 2 | repeats | Repeats | int | 1..8 | 2 | |
| 3 | reverse | Reverse | float | 0..100 | 20 | % chance an edit is reversed |
| 4 | mix | Mix | float | 0..100 | 100 | % |
| 5 | grid | Grid | choice | 1/4, 1/8, 1/16, 1/32 | 1/8 | |
| 6 | scatter | Scatter | float | 0..100 | 0 | % of 4 beats back, in whole slices |
| 7 | freeze | Freeze | bool | | Off | |
| 8 | tone | Tone | log | 500..18000 | 18000 | Hz (one-pole on the edits) |
| 9 | edge | Edge | float | 0.5..10 | 2 | ms (1 decimal) |
| 10 | seed | Seed | int | 1..9999 | 42 | |
| 11 | pitch | Pitch | float | -12..12 | 0 | st per repeat (1 decimal) |
| 12 | pmode | Pitch Mode | choice | Step, Glide | Step | |
| 13 | decay | Decay | float | 0..100 | 0 | % (-30 dB over the step at 100) |
| 14 | gate | Gate | float | 10..100 | 100 | % of a repeat's slot |
| 15 | stop | Stop | float | 0..100 | 0 | % chance an edit is a stop (a quarter spin up) |
| 16 | filter | Filter | float | -100..100 | 0 | % (LP closing - / HP opening +) |
| 17 | drift | Drift | float | 0..100 | 0 | % |
| 18 | smear | Smear | float | 0..100 | 0 | % chance an edit smears |
| 19 | vgrid | Viz Grid | viz | 0..1 | | cell of the bar, 60 frames |
| 20 | vslice | Viz Slice | viz | 0..1 | | slice start, 34 frames |
| 21 | vevent | Viz Event | viz | 0..1 | | edit kind, 21 frames |
| 22 | vlvl | Viz Level | viz | 0..1 | | output peak, levelToUnit, fall 300 ms |
| 23 | dice | Dice | bool | | Off | momentary |
| 24 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Knob FX (MPC Sample): knobs Mutation (1), Mix (4), Repeats (2); SHIFT Grid (5), Reverse (3),
Pitch (11). shortName `Shard`.

Skin: scene `shard` (`ui/art_shard.py`), key `ffffe14a`, ramp `ff7dff6a ffd4ff3a ffffe14a
ffff9f3a ffff4f8f`. Pages MUTATE [Mutation, Repeats, Grid, Freeze] [Reverse, Stop, Smear,
Scatter], SHAPE [Pitch, Pitch Mode, Drift, Filter] [Decay, Gate, Edge], OUTPUT [Tone, Seed,
Output], DICE; Mix in the panel on every page. The panel: the bar's grid cells (Viz Grid), four
beats of history with a marker where the slice was cut (Viz Slice), the edit lens (Viz Event),
the output meter.

Programs: Init (the defaults and 0.1.1's Init: Mutation 35 %, Repeats 2, Reverse 20 %, Grid
1/8, everything new off), then 0.1.1's five at numbers 1..5 with their values under a tag
(FILLS Ghost Fills, ROLL Ratchet, REVERSE Reverse Cut, SCATTER Shuffle, GLITCH Broken Radio),
then 72 in nine blocks of 8: FILLS, ROLL, REVERSE, PITCH, TAPE, SCATTER, SMEAR, GLITCH, FREEZE.
78 in all. No program loads frozen (the FREEZE block sets the loop for a press of Freeze) and
none uses an Edge under 1 ms. Keyed overrides of the defaults; programs stop before the Viz
values, so they keep Dice and Dice Mode. Levelled with Output on the check input (a drum loop
over a pad, 16 s): median -0.03 dB re the input, every program within 1.8 dB of it except ROLL
Ratchet (0.1.1's values, +3.2 dB: four hits a beat).

Dice: Sound rolls the edits' character: Repeats (1, 2, 2, 2, 3, 4, 4, 6, 8), Grid (1/4, 1/8,
1/8, 1/16, 1/16, 1/32), Pitch (0 five times in seventeen, else +-0.3, +-1, +-2, +3, +-5, +7,
+-12), Pitch Mode (Glide one in three), Decay 10..70 % (0 45 %), Gate 35..95 % (100 45 %),
Filter -80..+60 % (0 half), Drift 5..60 % (0 40 %), Tone 2.5..18 kHz log (18 kHz half), Edge
1..5 ms. Motion rolls the chances: Mutation 20..85 %, Reverse 5..60 % (0 30 %), Stop 5..35 %
(0 55 %), Smear 5..45 % (0 55 %), Scatter 10..80 % (0 40 %), and Seed 1..9999 (the pattern of
which steps are edited: motion, not sound). Nudge keeps the Seed. A draw that changed nothing,
or a Nudge that moved a knob more than 0.2 of its travel, is drawn again (at most three
times). Never rolled: Output, Mix, Freeze, the Viz values, Dice and Dice Mode. Rolls land
-4.4..+0.4 dB against Init on the check input.

## Swarm (effect, detune cloud)

Up to sixteen copies of the input, each truly pitch-shifted to its own constant offset (a
shifter, not a modulated delay), so they beat like detuned oscillators, each drifting on its own
slow random path; a smaller interval cloud an octave, fifth or fourth away; a feedback loop that
detunes again on every pass. Where Veil's copies vibrate around the original pitch, Swarm's sit
off it for good.

Signal flow per sample: input -> a 371 ms stereo ring (and a mono analysis copy averaged over
four samples). 24 voices as six f4 vectors (`src/swarm_dsp.h`, Bank): 16 cloud slots, 4 interval
slots, 4 loop slots. Each sounding voice is a read tap whose delay moves by 1 - 2^(cents/1200)
per sample (integrated in double, so a tap's pitch holds to a hundredth of a cent) plus its
Smear offset, read cubic (Hermite, two vector loads per lane), times its equal-power pan at
Spread. cloud = sum of the 16 x the level correction; wet = cloud + interval cloud + Feedback /
2 x the loop's four voices -> Low Cut (2-pole high pass) -> Tone -> knee (identity to 0.7, tanh
to 0.97, the wet alone) -> dry x cos(Mix x 90 deg) + wet x sin(Mix x 90 deg) (equal power, the
two gains smoothed over 20 ms) -> Output, nothing after the sum. No latency.

- The Mix law: the wet is decorrelated from the dry, so the two add as power. A linear
  crossfade lost 4.4 LU at Mix 50; the equal-power one loses 0.86 dB on drums and 0.02 dB on a
  chord, Mix 0 and 100 unchanged. Nothing limits the sum, so Mix 0 is the input x Output,
  sample for sample. A full-scale input can leave hotter than it came: a steady sine at
  -0.2 dBFS peaks at +2.74 dBFS at Mix 50, where the copies line up with the dry; the drum
  loop at -0.1 dBFS peaks at -0.66 dBFS.

- Pitches, every 32 samples (control period), ramped per sample: cloud voice k of N at Detune x
  shape(N, k) + Drift x 50 ct x drift_k + Wobble x 30 ct x wow. shape: symmetric pairs at ±a,
  the outer pair at ±Detune/2, inner pairs jittered by up to 10 % so their beats never align,
  an odd count's last voice at 0. drift_k: `peacock::analog::Drift` per lane at Drift Rate
  (the set's drift). wow: one sine at Wobble Rate plus a little Drift of its own, shared by every
  voice. The interval voices add the Interval (±12, ±7, ±5 semitones) and sit 7 ms behind.
- Fixed per slot: a pan (pairs mirrored) and a Smear position 0..1 (pairs mirrored), so Voices
  only fades voices (25 ms) and re-spreads the detunes (60 ms). Smear glides through two 60 ms
  poles with the delay's slope capped at 0.06 per sample (a semitone of bend at most). A vector
  that stops keeps its taps; restarting, its pitch and offset jump to now while it is silent.
- The splice (Bank::splice). A tap whose remaining life in its range (8 samples to 8 samples
  + W, W = 16 + 24 x Grain ms) is under its crossfade starts one: the new tap lands at the far
  end, at the delay whose last 128 samples best match the sounding tap's (normalised
  correlation: coarse on the decimated analysis ring over a span of up to 20 ms, 10 for the
  interval and loop voices, then ±4 samples at full rate, then a parabola through the peak for
  the fraction). Crossfade smoothstep, (12 - 9.5 x Grain) ms, at most 0.4 x range / |rate|, at
  least 32 samples, lifted where the taps correlate by rho < 1 by (1/sqrt(0.5 + 0.5 rho) - 1)
  x 4w(1 - w). Grain also caps a tap's life at 1500 x (25/1500)^Grain ms (x 0.7..1.3 at
  random) and sends Grain^2 of splices to a random unaligned delay with scatter 0.8 x W x Grain.
- Level (controlImpl). Each voice's gain is sqrt(2) / sqrt(sum of fade gains^2) x its pan: the
  wet equals the input when the voices add as power. Each control period sums each voice's own
  power and the wet's; rho = (wet - sum) / (M x sum), M the in-phase excess of the gains
  ((sum of gains)^2 / sum of squares - 1, per channel), smoothed by two 1 s poles, clamped to
  -1..1; correction 1 / sqrt(max(1 + rho M, 0.7)), ramped per sample: at most +1.5 dB.
- Feedback: the rotation loop. Four voices, each on its own ring (LoopRings, with its own
  analysis ring for alignment), offsets 31, 37, 43, 53 ms, pitched at Detune x shape(4, j) plus
  zero-mean drift; voice j hears voice j + 1. Per lane: 60 Hz one-pole high pass, Damping low
  pass (18 kHz down to 1.2 kHz along a log scale), knee; ring input sqrt(1 - g^2) x cloud + g x
  that, g = 0.992^(110^(1 - Feedback)). A rotation is unitary, so every pass is exactly g.
  Measured on a chord after it stops (Damping 40): 16, 7 and 4 dB a second at Feedback 50, 75
  and 100. The loop's rings always take the cloud, so it starts from the present; at Feedback 0
  its vector is skipped.
- Tone: a one-pole low pass (20 kHz x 0.06^dark) and a one-pole high pass (1000 x thin^2 Hz,
  10 Hz floor), both always running, each blended in over the first 10 % of its side, blends
  and coefficients ramped per sample. Low Cut glides in the log domain (30 ms) every control period.
- Program change and resume: the wet fades out over 10 ms (smoothstep), the loop rings, filter
  states and taps reset, the wet fades back in over 10 ms; the input ring is kept, so the new
  taps read real audio at once. The loop's input fades with the wet.
- Visualiser: Viz Pitch k = frame / 41, frame 0 for a silent voice, else 1 + round(40 u),
  u = 0.5 ± 0.5 sqrt(min(|cents|, 60) / 60) (21 the horizon, no offset); Viz Amp k its peak level
  in 16 steps over 48 dB; Viz Level the wet peak.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB (decimals 1) |
| 1 | mix | Mix | float | 0..100 | 50 | % |
| 2 | voices | Voices | choice | 2 Voices .. 16 Voices (15 choices) | 8 Voices | |
| 3 | detune | Detune | float | 0..100 | 15 | ct (decimals 1, skew 0.5: 45 % of the travel below 20) |
| 4 | smear | Smear | float | 0..80 | 4 | ms (decimals 1, skew 0.5) |
| 5 | spread | Spread | float | 0..100 | 80 | % |
| 6 | grain | Grain | float | 0..100 | 0 | % |
| 7 | drift | Drift | float | 0..100 | 20 | % (100: peaks near ±50 ct) |
| 8 | drate | Drift Rate | log | 0.02..2 | 0.2 | Hz (decimals 2) |
| 9 | wobble | Wobble | float | 0..100 | 0 | % (100: ±30 ct) |
| 10 | wrate | Wobble Rate | log | 0.05..8 | 0.5 | Hz (decimals 2) |
| 11 | intvl | Interval | choice | Oct Down, 5th Down, 4th Down, 4th Up, 5th Up, Oct Up | Oct Down | |
| 12 | intlvl | Int Level | float | 0..100 | 0 | % |
| 13 | fb | Feedback | float | 0..100 | 0 | % |
| 14 | damp | Damping | float | 0..100 | 40 | % |
| 15 | tone | Tone | float | -100..100 | 0 | % |
| 16 | lowcut | Low Cut | log | 20..800 | 60 | Hz |
| 17..32 | vp1..vp16 | Viz Pitch 1..16 | viz | 0..1 | | voice k's pitch, frame / 41 (above) |
| 33..48 | va1..va16 | Viz Amp 1..16 | viz | 0..1 | | voice k's level, 16 steps |
| 49 | vlvl | Viz Level | viz | 0..1 | | the wet's peak |
| 50 | dice | Dice | bool | | Off | momentary |
| 51 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Knob FX (MPC Sample): knobs Detune (3), Drift (7), Mix (1); SHIFT Voices (2), Smear (4),
Feedback (13). shortName `Swarm`. Skin pages SWARM, TEXTURE, OUTPUT and DICE, with Mix alone in
its MIX group on every page, as on the other effects.

Programs: Init (the defaults: 8 voices, 15 ct, Drift 20 % at 0.2 Hz, Smear 4 ms, Spread 80 %,
Mix 50 %), then 72 in nine blocks of eight: THICKEN (a few cents and milliseconds under a vocal,
pad, keys, bass or bus), SUPERSAW (the unison stack, wet and wide), WIDEN (little detune, copies
spread in time and space), SEASICK (Drift and Wobble up, tape and records out of tune), CHOIR
(many voices and the interval cloud), WASH (the loop: tails into a beating haze), CROWD (long
Smear, every copy its own take), BROKEN (Grain up: grains and stutters), FX (past where the
knobs usually stop). Keyed overrides of the defaults; programs stop before the Viz parameters,
so they keep Dice Mode. Levelled on the check input (a drum loop over a sustained chord): the
bank's median 1.3 dB under the input, every program within -2.3..+1.4 dB of it; trims +8 dB (FX
Radio Ghosts, Low Cut 600 Hz) down to -5 dB (FX Octave Ghost, fully wet with the octave at
100 %), and six of the loudest a further 0.5 to 1.5 dB so the law's extra 3 dB in the middle
stays under the set's -1 dBFS rule (the hottest program peaks at -1.11 dBFS on the set's drum
loop, -4.22 on its pad).

Dice: Sound rolls Voices (3, 4, 5, 6 twice, 8 three times, 10, 12 twice, 16), Detune 4..60 ct
log, Smear 1..40 ms log, Spread 40..100, Grain 0..70 (0 half the time), Interval (Oct Down and
Oct Up twice, 5th Down, 4th Up, 5th Up), Int Level 15..70 (0 60 %), Tone -50..30 (0 half),
Feedback 0..60 (0 60 %), Damping 20..70, Low Cut 30..250 Hz log. Motion rolls Drift 0..70 (0
15 %), Drift Rate 0.05..1.2 Hz log, Wobble 0..50 (0 half), Wobble Rate 0.1..3 Hz log. Never
rolled: Output, Mix, the Viz parameters, Dice and Dice Mode. Tests: `tests/check.py` with
`tests/fx_host.cpp`.

## Relic (effect, disintegrating tape loop)

A loop of tape that records the input and wears a little more on every pass: the highs dull
pass by pass, dropouts flake off at fixed places on the tape and deepen until they are gone,
saturation compounds, hiss rises as the tape ages, and wow and flutter move the transport.
Where Cryo freezes a delay period exactly and Ferro colours a signal passing once through a
tape machine, Relic is about time: a loop that remembers and forgets. It is the live-input twin
of Loom's Tape engine.

Model (`src/relic_dsp.h`): a tape (stereo float cells at absolute positions, a power of two up
to 2^22 cells holding 45 s; 2^21 = 16 MiB at 44.1 kHz) moving under a record head and a play
head. The tape position phi (double, cells) advances by v = Speed x (1 + wobble) per sample;
the record head writes every whole cell it crosses (0, 1 or 2 a sample), its input read Hermite
from the last four input samples at the crossing time. The play head reads Hermite at
phi - L + 1 (the record head writes one sample late), L the loop length in cells.

Signal flow per sample:

- Input: x Level (20 ms) -> after a clear, a 10 ms smoothstep fade-in -> DC block (5 Hz) ->
  below unit speed (v < 0.98) two 12 dB/oct SVF low passes at 0.42 x v x fs, faded in and out
  over 5 ms (started from rest) -> the four-sample history the record head reads.
- Each written cell c: s = the loop's own read at c - (L - D), D = 61 ms while Smear's allpasses
  run, else 0: one cell exactly when the length is a whole number and still, otherwise Hermite
  at a length interpolated between the last sample's and this one's by the crossing time, so a
  gliding length under a wavering speed reads smoothly. While the length jumps, the old and new
  reads crossfade (equal power, 30 ms) -> Smear: two Schroeder allpasses per channel (19.3 +
  41.7 ms left, 23.9 + 37.1 ms right) at gain 0.7 x Smear -> w = keep x s + record x input ->
  Saturation: w + a (tapeSat(w d) / d - w), a = Wear x Saturation (40 ms), d = 1 + 1.5 a, tapeSat
  Loom's cubic (small-signal gain 1) -> makeup: sqrt of the 30 ms energy before over after the
  curve, both channels, at most x2 -> Darken: one-pole low pass at 20 kHz x 2^(-3.5 Wear x
  Darken), blended into a wire below an amount of 1/8, coefficient ramped per sample -> DC
  block (1 Hz) -> x the dropout spots' gain at the cell's loop phase -> soft clip (identity to
  0.7, tanh knee to 0.97) -> the tape.
- Wet: the play head (or the reverse heads) -> Tone (Cryo's: one-pole low pass 20 kHz down to
  1.2 kHz below 0, one-pole high pass up to 1 kHz above; a wire at 0; coefficients ramped per
  sample) -> + hiss -> during a clear, a 10 ms smoothstep duck -> dry + (wet - dry) x Mix (20
  ms) -> x Output (20 ms). No latency.

- Record gains (30 ms): Always keep = Feedback x fade, record = 1; Capture and Hold keep = fade,
  record = 0; fade = -3 dB x Fade per pass. A capture (`relic::Capture`): Armed waits for an
  input peak above -50 dBFS, Recording blends keep to 0 and record to 1 over h = 10 ms
  (smoothstep) and records L + 2h cells, then blends back: the seam is baked into the tape.
  Pressing Capture arms it in any mode; choosing Capture mode or loading a program in it arms
  it; leaving Capture mode cancels an armed capture.
- Loop length (`relic::LoopLength`, Cryo's DelayTime): target from Length and the host tempo
  and time signature (Sync On) or Time (Off), in whole cells, clamped to 62.4 ms (the allpass
  compensation plus 64 cells) .. 45 s. Changes up to 15 % glide through two 120 ms poles and
  land exactly on the target; larger ones jump with the 30 ms crossfade.
- Speed: two 90 ms poles per sample. Pitch follows the speed difference between recording and
  playback, as on tape: a held loop plays an octave down at 50 %.
- Wobble (`relic::Wobble`), a fraction of the speed, computed every 16 samples and ramped: wow
  = Wow x 0.025 x (0.85 x `peacock::analog::Drift` at Wow Rate + 0.3 x a sine at Wow Rate);
  flutter = Flutter x 0.004 x ((0.8 + 0.2 fd) x a sine at Flutter Rate, its rate pulled by
  +-15 % fd, + 0.25 fd), fd a Drift at a quarter of Flutter Rate. Wow and Flutter amounts glide
  over 200 ms.
- Per pass (each time the record head's loop phase wraps): age += (1 - age) x 0.04 x Wear; with
  probability Wear x Dropouts x (0.3 + 0.7 age), a new spot (`relic::Spots`, at most 6) at a
  random phase, 12..62 ms of tape wide (at most a fifth of the loop), depth 0.15 + 0.55 x
  random x sqrt(Wear x Dropouts) (at most 0.85): the fraction its centre loses on every pass, a
  smoothstep bump to its edges. Spots fade in over 30 ms. Restore: age 0, the spots fade out
  over 30 ms, and no new spot is added while they fade.
- Hiss: white noise (one xorshift per sample, two int16 halves), one-pole at 7 kHz, x Wear x
  Hiss x (0.0035 + 0.014 age) / 0.32 (60 ms), x the spots' gain under the play head: -49 dBFS
  RMS on fresh tape to -35 dBFS at full age, both at 100 %.
- Reverse (`relic::ReverseHeads`): playback only. A chunk starts 4 cells behind the newest
  cell and reads backwards one loop length at the tape speed; the next starts at the newest
  cell again; chunk edges crossfade over 5 ms (at most half the loop), Reverse on and off over
  20 ms (equal power, smoothstepped).
- Smear's allpasses run only while Smear is above 0 or gliding. Switched on, their lines are
  filled from the tape as if they had run at gain 0 all along. Switched off once their gain has
  been exactly 0 for longer than they are long, when they are a pure delay the read takes back.
  So the loop never moves when they switch.
- Program change and state load (`reset()`): the wet ducks over 10 ms, then the tape clears
  (free: positions before the record head read as silence), with the allpasses, filters,
  spots, age and capture; the input fades in over 10 ms.
- Visualiser (30 Hz): Viz Pos the play head's loop phase (the reverse head's while Reverse
  plays), direct; Viz Wear the age, direct; Viz Drop n spot n's place, (1 + 31 x place) / 32
  while it is more than 30 % faded in, else 0; Viz Input the input's peak onto the tape (dB
  unit, fall 300 ms).

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB (decimals 1) |
| 1 | mix | Mix | float | 0..100 | 50 | % |
| 2 | level | Level | float | -24..12 | 0 | dB (decimals 1) |
| 3 | rec | Record | choice | Always, Capture, Hold | Always | |
| 4 | capt | Capture | bool | | Off | momentary |
| 5 | sync | Sync | bool | | On | |
| 6 | len | Length | choice | 1/16, 1/8, 1/4, 1/2, 1/1, 2/1, 3/1, 4/1, 6/1, 8/1, 12/1, 16/1 | 1/1 | N/1 is N bars of the host's time signature |
| 7 | time | Time | log | 0.05..45 | 2.0 | s (decimals 2) |
| 8 | fb | Feedback | float | 0..100 | 60 | % |
| 9 | fade | Fade | float | 0..100 | 0 | % |
| 10 | wear | Wear | float | 0..100 | 25 | % |
| 11 | dark | Darken | float | 0..100 | 50 | % |
| 12 | drops | Dropouts | float | 0..100 | 30 | % |
| 13 | sat | Saturation | float | 0..100 | 40 | % |
| 14 | hiss | Hiss | float | 0..100 | 0 | % |
| 15 | rest | Restore | bool | | Off | momentary |
| 16 | speed | Speed | log | 25..200 | 100 | % |
| 17 | rev | Reverse | bool | | Off | |
| 18 | smear | Smear | float | 0..100 | 0 | % |
| 19 | wow | Wow | float | 0..100 | 10 | % |
| 20 | wowr | Wow Rate | log | 0.05..5 | 0.6 | Hz (decimals 2) |
| 21 | flut | Flutter | float | 0..100 | 5 | % |
| 22 | flutr | Flutter Rate | log | 2..25 | 7 | Hz (decimals 1) |
| 23 | tone | Tone | float | -100..100 | 0 | % |
| 24 | vpos | Viz Pos | viz | 0..1 | | the play head's loop phase, direct |
| 25 | vwear | Viz Wear | viz | 0..1 | | the tape's age, direct |
| 26..31 | vdrop1..vdrop6 | Viz Drop 1..6 | viz | 0..1 | | spot n's place, (1 + 31 x place) / 32; 0 none |
| 32 | vin | Viz Input | viz | 0..1 | | input peak (dB unit), fall 300 ms |
| 33 | dice | Dice | bool | | Off | momentary |
| 34 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Capture, Restore and Dice are presses: the plugin sets them back to Off and tells the host; a
recalled On is not a press. Knob FX: knobs Wear (10), Feedback (8), Mix (1); SHIFT Length (6),
Speed (16), Wow (19). shortName `Relic`. Memory: the tape, 16 MiB at 44.1 kHz (32 MiB at 48 kHz
and up), allocated in `prepare()`.

Programs: Init (the defaults: Always, one bar on the host tempo, Feedback 60 %, Mix 50 %, Wear
25 % with Darken 50, Dropouts 30, Saturation 40, Hiss 0; Wow 10 % at 0.6 Hz, Flutter 5 % at
7 Hz), then 64 in eight blocks of eight: ECHO, LOOP, DECAY, GHOST, CASSETTE, DYING, REVERSE, FX.
Eight load in Capture mode (they keep the first loop played into them and let it age); none
loads in Hold (it would hold silence). Levelled with Output to within 2.5 dB of the bank median
on the fixed input. Keyed overrides of the defaults; programs stop before the Viz parameters,
so browsing keeps the Dice Mode.

Dice: Sound rolls Sync (On four times in five), Length (1/4, 1/2, 1/1, 2/1, weighted
1:2:3:2), Time 0.5..4 s (log), Feedback 35..85 %, Fade 0..30 % (0 seven times in ten), Wear
15..80 %, Darken 15..85 %, Dropouts 0..75 % (0 a quarter of the time), Saturation 0..75 %, Hiss
0..60 % (0 a quarter of the time), Speed (100 % six times in ten, else 50 % twice as often as
75 % or 200 %), Smear 0..60 % (0 55 % of the time) and Tone -50..+20 % (flat 35 % of the time);
Motion rolls Wow 0..60 %, Wow Rate 0.1..2 Hz (log), Flutter 0..50 %, Flutter Rate 3..14 Hz (log)
and Reverse (one in five). Never rolled: Output, Mix, Level, Record, Capture, Restore, the Viz
values, Dice, Dice Mode. The longest roll is 2 bars at half speed (8 s at 120 bpm), so a roll
on fresh tape is heard within 8 s. Rolls land -6.0..+2.8 dB against Init on the fixed input.

## Comet (effect, spatial mover)

A sound that moves around the listener. The stereo input becomes one or two sources on a path
round a computed spherical head (no measured HRTF): binaural on headphones (interaural delay,
head shadow, a pinna notch for height, a darker colour behind), an equal-power pan on speakers,
and in both modes distance as level, air and room, and movement towards or away from the
listener as an exact Doppler shift through a variable delay. Six paths (Circle, Figure 8,
Swing, Fly-by, Wander, Manual), free in Hz or one cycle per division locked to the bar.

Signal flow per sample, per source s (s = the input's left and right channel, placed Spread
apart on the path; at Spread 0 they are one source): x_s x g(Spread) -> air (one-pole low-pass,
24 kHz / (1 + (d / 8 m)^1.6): 21.6 kHz at 2 m, 2.6 kHz at 30 m) -> pinna notch (TPT SVF bell,
Q 1.6, 7.5 kHz x 2^(elevation / 90 degrees): 5.3 kHz at -45 to 10.6 kHz at +45, clamped
4..15 kHz, 10 dB deep up to 60 degrees and gone by 86; Headphones only) -> back shelf (one-pole high shelf at 3 kHz, 0 dB in front to -7 dB
behind) -> the source's delay ring. Each ear reads the ring through an 8-tap Kaiser-windowed
sinc (256 phases, linear between them) at tau_s + ear delay, then the head-shadow shelf
1 + (alpha - 1) HP(1.25 kHz) (a fixed one-pole high-pass, alpha ramped), x the ear's gain.
direct = the sum over sources and ears; room = Room(the sources' summed ear signals x send) x
0.9 Room^1.5; wet = Tone(direct + room); out = dry' + (knee(wet x Output) - dry') x Mix, dry' =
the input late by the latency x Output. knee: identity to 0.8, bends to +-0.891 (-1.0 dBFS),
on the wet alone: the dry is never bent, so Mix 0 is the input x Output sample for sample, and
the set's peak rule for the sum is met by the programs' levels. Latency
ceil(4 + a / c x rate), the sinc's reach plus the near ear's head start: 16 samples at 44.1 kHz,
17 at 48 kHz, 29 at 96 kHz (measured with an impulse). `latencySamples = 16` is the MPC's
44.1 kHz; `prepare()` states the count again at any other rate and the VST3 reports each. The
dry path is matched to it.

- Head (Brown and Duda's structural model, a = 8.75 cm, c = 343 m/s). Per ear, from
  c_e = cos(angle to the ear's axis): extra path (a / c)(1 - c_e) on the lit side and
  (a / c)(1 + theta - pi / 2) round the shadow, so the interaural difference is Woodworth's
  (a / c)(theta + sin theta), 0.656 ms at 90 degrees; shadow alpha(theta) = (1.05 + 0.95
  cos(1.2 theta)) / 0.756 (flat straight ahead, +8.4 dB of highs on the ear's axis, -17.6 dB at
  150 degrees from it); proximity d / r_e, clamped 0.5..2. Binaural gains are
  power-normalised: g_e = prox_e x sqrt(2 / (sum prox^2 P(alpha_e) x P_back x P_notch)), P the
  shelf's or cut's power over 40 Hz..20 kHz pink with a BS.1770-like shelf, the air at 2 m and
  the sinc's rolloff (exact digital one-pole responses, tabulated in prepare()), so a circling
  source keeps one loudness.
- Speakers: equal-power pan on the lateral component x / d, centred = 1 per channel, every ear
  delayed by the straight-ahead ear delay (no ITD), no shadow, no notch; the back shelf, air,
  distance, Doppler and room stay. Mode crossfades every per-ear value over 150 ms.
- Distance and Doppler, per 32-sample control tick: each source's position is evaluated at
  its emission time (clock - tau x rate, one fixed-point step), so the delay tau = base +
  Doppler x (d - d_ref) x fs / c gives f c / (c + v_r) exactly; d_ref is the path's nearest
  distance (Distance x 0.45 for Figure 8, 2^(-1.1(0.2 + 0.8 Width)) for Wander, x 2^(-0.55
  Drift)), so the closest moment is on time and only movement costs delay. |d tau / dt| <=
  0.25 (+4.98 / -3.86 semitones at most), tau within base..base + 2 x 80 m / c. Level:
  sqrt(2^2 + 0.5^2) / sqrt(d^2 + 0.5^2), unity at 2 m, a 0.5 m near-field limit; distance
  clamped 0.3..80 m. Every per-ear value ramps in a straight line across the tick.
- Paths (x right, y front, z up; D = Distance, w = Width): Circle radius D in the horizontal
  plane; Figure 8 a lemniscate left to right, front-back extent 0.6 + 1.4 w, crossing over the
  head 0.45 D up; Swing a pendulum in front, arc +-(20 + 100 w) degrees, rising 30 w degrees and
  receding to (1 + 0.6 w) D at its ends; Fly-by a straight line at closest approach D, from
  -X to +X with X = D (1.5 + 8.5 w), capped so the speed 2X / cycle stays under 0.2 c / Doppler
  and X under 60 m, silent for the first and last 2 % of each cycle and faded over 10 %
  (5 ms lag), so the jump back is never heard; Wander smooth (C1 Catmull-Rom) value noise in
  azimuth (+-(0.6 + 0.8 w) pi), elevation (+-(10 + 35 w) degrees) and log distance
  (+-(0.2 + 0.8 w) octaves); Manual a point straight ahead at D. Then Tilt rotates the path's
  plane about the left-right axis (front up), Azimuth turns it, Elevation lifts it (x cos(el),
  so a lift fades at the pole), Spread places the sources +-Spread / 2 apart in azimuth, and
  Drift adds noise at 0.13 Hz: +-60 degrees azimuth, +-20 degrees elevation, +-0.5 octave
  distance at 100 %.
- Clock: Sync on and the transport playing, the phase is ppqPos / (the division in beats; a
  bar from the time signature); stopped or free, it runs on (Rate, or the division at the host
  tempo). A path switch or any jump of the clock (relocation, Sync, Division) glides each source
  from where it was to its new place over 350 ms in azimuth (the short way round), elevation
  and log distance, so it swings round the head, never through it. Nothing is cleared on a
  program change: the sources glide and the delays slew.
- Room: a 60 Hz one-pole high-pass on the send; eight early taps 1.5..54 ms after the direct
  sound (by Size), each favouring one ear, signs keeping the ears uncorrelated; a four-line
  Hadamard tail (23..42 ms lines, damped above 5 kHz, decay 0.25 s at Size 0 to 2 s at Size
  100) fed by the reflections, a knee clipper in every line. Send = 0.5 g(Spread) x gd^0.35, so
  the direct-to-room ratio falls with distance (+14 dB at 1 m, -3.6 dB at 30 m, Room 50). Off
  (exactly) at Room 0.
- Spread gain g = 0.5 x 2^(0.25 smoothstep(Spread / 50 degrees)): the two half-level copies add
  in amplitude at 0, in power once apart, so the level moves under 1.5 dB as Spread opens.
- Tone: a tilt round 900 Hz (one-pole split), lows x 2^(-Tone / 2), highs x 2^(Tone / 2).
- Smoothing (one-poles per control tick): Distance and Width 120 ms (Distance in octaves),
  Tilt, Azimuth, Elevation and Spread 80 ms, Drift, Doppler and Size 300 ms, Room and Tone 50 ms,
  Phase 60 ms, Mode 150 ms; Mix and Output two 10 ms one-poles in a row, per sample.
- Visualiser: each source's place now on a radar of four quadrants (clockwise from front
  right) x six 15-degree angles x four log-distance rings (0.25-1, 1-4, 4-16, 16-64 m) x three
  colours (white, blue approaching, red receding: on at 10 cents of shift, off under 5);
  frame = 1 + angle + 6 (ring + 4 colour), value frame / 72 in the quadrant's parameter, 0 in
  the other three; source B dark at Spread under 2 degrees. Viz Doppler 0.5 + cents / 400 (the
  larger shift of the two, smoothed 80 ms), Viz Elev 0.5 + elevation / pi.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB (decimals 1) |
| 1 | mix | Mix | float | 0..100 | 100 | % |
| 2 | mode | Mode | choice | Headphones, Speakers | Headphones | |
| 3 | path | Path | choice | Circle, Figure 8, Swing, Fly-by, Wander, Manual | Circle | |
| 4 | sync | Sync | bool | | On | (one cycle per Division, locked to the bar) |
| 5 | rate | Rate | log | 0.02..8 | 0.25 | Hz (decimals 2; Sync Off) |
| 6 | div | Division | choice | 1/16, 1/8T, 1/8, 1/4T, 1/8D, 1/4, 1/2T, 1/4D, 1/2, 1/2D, 1/1, 2/1, 4/1, 8/1, 16/1 | 1/1 | (1/1 is one bar) |
| 7 | phase | Phase | float | 0..360 | 0 | deg |
| 8 | dist | Distance | log | 0.5..30 | 2 | m (decimals 1; radius, closest approach) |
| 9 | width | Width | float | 0..100 | 50 | % (the path's extent) |
| 10 | tilt | Tilt | float | -90..90 | 0 | deg (front up) |
| 11 | azim | Azimuth | float | -180..180 | 0 | deg (positive right) |
| 12 | elev | Elevation | float | -90..90 | 0 | deg |
| 13 | spread | Spread | float | 0..180 | 0 | deg (input L and R apart) |
| 14 | drift | Drift | float | 0..100 | 0 | % |
| 15 | doppler | Doppler | float | 0..200 | 100 | % (100: physics) |
| 16 | room | Room | float | 0..100 | 20 | % (off at 0) |
| 17 | size | Size | float | 0..100 | 40 | % |
| 18 | tone | Tone | float | -100..100 | 0 | % (tilt round 900 Hz) |
| 19 | vafr | Viz A FR | viz | 0..1 | | source A (input L) in the front-right quadrant: frame / 72, 0 elsewhere |
| 20 | vabr | Viz A BR | viz | 0..1 | | back right, likewise |
| 21 | vabl | Viz A BL | viz | 0..1 | | back left |
| 22 | vafl | Viz A FL | viz | 0..1 | | front left |
| 23 | vbfr | Viz B FR | viz | 0..1 | | source B (input R), likewise; 0 at Spread under 2 deg |
| 24 | vbbr | Viz B BR | viz | 0..1 | | |
| 25 | vbbl | Viz B BL | viz | 0..1 | | |
| 26 | vbfl | Viz B FL | viz | 0..1 | | |
| 27 | vdop | Viz Doppler | viz | 0..1 | | 0.5 + cents / 400 |
| 28 | velev | Viz Elev | viz | 0..1 | | 0.5 + elevation / pi |
| 29 | dice | Dice | bool | | Off | momentary |
| 30 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Knob FX (MPC Sample): knobs Path (3), Division (6, labelled Rate: with Sync on by default it
is the control that sets the speed), Mix (1); SHIFT Distance (8), Room (16), Spread (13).
shortName `Comet`. uid `PcMt`.

Programs: Init (the defaults: Headphones, Circle, 1 bar synced, 2 m, Width 50, Room 20 %,
Size 40, Doppler 100 %, Mix 100 %), then 64 in eight blocks of eight: ORBIT (circles at every
height, size and speed), FLYBY (far one side to far the other, the pitch bending as it passes),
SWING (pendulums in front, behind, at the side), WANDER (slow random flight in 3D), NEAR (inside
arm's reach, the head's shadow strongest), FAR (8 to 10 m, in the air and the room), ROOM (the
same flights from a dead booth to a cathedral) and FX (pitch wobbles, a siren, a rotary,
unsteady flight). Keyed overrides of the defaults; programs stop before the Viz parameters, so
they keep Dice Mode. Levelled on the check input (a drum loop over a held chord) with an
Output trim (NEAR -6.5..-9.5 dB, FAR +7.5..+12 dB): median 1.0 dB under the input, every
program within -4.4..+0.5 dB of the median (fly-bys sit lowest, since they spend most of their
cycle far away). No program passes -1 dBFS on the check input: the Mix 100 programs reach the
wet's knee at -1.00 dBFS, FX Haunted Half (Mix 50) peaks at -1.32.

Dice: Sound rolls Path (Circle three in eleven, Figure 8, Swing, Fly-by and Wander two each,
never Manual), Distance 1..6 m log, Width 20..90, Tilt -35..35 (0 40 %), Elevation -10..35
(0 half the time), Azimuth (0 four in nine, +-45, +-90, 180), Spread 20..120 (0 35 %), Room
5..60, Size 10..90, Tone -40..20 (0 40 %), Doppler 60..160 (100 half the time). Motion rolls
Sync (on two in three), Division (1/4, 1/2, 1/1 three in eleven, 2/1 three, 4/1 two, 8/1),
Rate 0.05..1.2 Hz log, Phase (0 twice, 90, 180, 270), Drift 0..60 (0 40 %). Never
rolled: Output, Mix, Mode, the Viz parameters, Dice and Dice Mode. After a Sound or All roll a
Fly-by farther than 3 m is brought into 1..3 m (it spends most of its cycle far away). Tests:
`tests/check.py` with `tests/fx_host.cpp`.

## Moire (effect, phaser and flanger)

Four kinds of self-interference on one set of knobs: a **Phaser** of 1..8 notches from a chain of
first-order allpasses, a **Flanger** whose comb comes from one moving delay head (0.1..20 ms), a
through-zero **Tape** flange (a fixed head at a whole number of samples against a moving one, the
wet their half-difference, so the comb falls out of the band at the pass), and **Barber**, three
phaser voices a third of a cycle apart on one endless log climb (Shepard's trick on a phaser).
One sweep, in octaves, moves whichever mode is sounding, and three sources add into it: an LFO
free or locked to the bar, an envelope follower, and a slow random drift with a wobble on top.

Signal flow per sample, per channel. The loop node is `u = (dry + Feedback x knee(hp25(wet[n-1])))
x inRamp`, so no setting can run away: the feedback reads the wet *after* the soft clipper, and
the loop reaches 0.85 at the knob's end. `u` then goes to every sounding mode, and the modes are
summed by one-hot weights that crossfade over 30 ms:

- Phaser and Barber are **one f4** of up to 16 allpasses: lane 0 is the Phaser's chain, lanes 1..3
  the Barber's three voices. Stage k is `y = a_k (x + y1_k) - x1_k` with `a_k = 1 - 2 g(f_k/sr)`
  (`peacock::analog::onePoleG`). The output is a crossfade between the tap after `2(lo+1)` stages
  and the tap two stages later, `lo` and the fraction read **per sample** from the notch-count
  ramp (see below). Barber's three lanes are weighted `sin^2(pi p_v) / 1.5`, which sums to 1 at
  every point of the climb.
- Flanger reads the ring at one moving head; Tape reads `0.5 x (fixed - moving)`. Both with
  4-point Hermite interpolation; the heads are read only while their mode's weight is above 0.
- Wet: `knee(tilt(sum))`. Tone is a one-pole tilt (negative dulls, positive thins) inside the
  loop, and the knee is identity below 0.7, so a notch's depth and Tape's null are untouched.
- Out: `(dry + (wet - dry) x Mix) x Output`. **No latency** (the delay is inside the wet, so Mix
  never combs the dry against itself); `tailSamples` 0.

Notch placement. With 2N allpasses tuned to `fc`, the notches are where the chain's total phase
reaches an odd multiple of pi: `f_k = (sr/pi) atan( tan(pi fc/sr) tan((2k+1) pi / 2N) )`,
k = 0..N-1, bunched below the corner with one thrown far above it (8 notches at 400 Hz: 39, 121,
214, 328, 487, 748, 1315, 3954 Hz, measured within 0.2 %). The chain shares its phase out, so one
notch reaches -47..-65 dB and eight -22..-38 dB. **Spread** offsets pair j by
`Spread x 1.5 oct x (2j/(N-1) - 1)`, fanning the pattern from 4.63 to 5.38 octaves of span; the
fan scales in with the second notch, since one notch has nothing to fan. Stages are clamped to
20 Hz..11.6 kHz and `f/sr <= 0.45`.

- **Notches is a knob, not a switch**, and this is the one subtle thing in the plugin. A fade of 1
  at one pair is the very same filter as a fade of 0 at the next, so the crossing is continuous
  if and only if it lands on the sample where the fade reaches its end. Choosing the pair once
  per control tick misses that sample by up to a tick's travel, and the remainder is a step: 8
  notches down to 1 fires seven of them, 26 dB under a 220 Hz sine. The count's ramp therefore
  rides the tick's S-curve and `lo`/`frac` are derived from it per sample (-25 dB to -69 dB). Its
  glide is 80 ms, twice anything else: the residue scales with how fast the count moves (40 ms
  measures -56 dB, 80 ms under -64 dB). The pair past the tap runs **only while the count is
  moving**. Standing still, nothing is about to come into use, and leaving it out is a quarter of
  the chain's cost.
- **Heads have mass.** A head may move at most **0.3 of a sample per sample** of tape. The fastest
  sweep the knobs allow (20 Hz at Depth 100) wants 0.22 and passes untouched; a square LFO's edge
  wants 0.93 and becomes a ~20 ms glide. Without it, Depth 60 on a 3 ms delay asks for 86 samples
  of travel in the LFO's 6 ms slew, which is a splice and measured 37 dB above the same depth and
  rate on a sine. Tape's *fixed* head has the same limit (the Delay knob steps it a whole sample
  at a time, and that was the loudest thing a Tape sweep put above 9 kHz); since the limit does
  nothing once the knob stops, it still comes to rest exactly on its integer and the null is
  unchanged at -55.9 dB, 45 dB below the input's own quietest moment.
- Modulation at control rate (**32 samples**), with every ramp riding **one shared S-curve**
  (`Glide`, `3u^2 - 2u^3`) across the tick: that is what makes the sweep C1 at a tick boundary
  rather than merely continuous (halving the tick used to take 7 dB off the residue above 9 kHz;
  with the shared curve there is nothing left to take). `sweep = Depth x LFO + Env>Sweep x
  follower + 0.6 x Drift x wander`, plus `Wobble x 0.12 oct x wow`. Phaser corner =
  `log2(Centre) + 1.25 x sweep`; Flanger head = `Delay x 2^(1.2 x sweep) x (1 + 0.25 Wobble wow)`;
  Tape moving head = `fixed x (1 + sweep) x wobble`; Barber corner = `log2(Centre) + 0.5 x
  (env + drift)` plus the voice's climb, `2 + 3 x Depth` octaves per cycle. Spread puts the two
  sides' delays +/-25 % apart. Delay heads clamp to 4 samples and the line's length.
- LFO: one phase in cycles, 7 shapes, the right side offset by `Stereo x 0.5` cycle. Sync on with
  the transport playing: the phase is the song position over the division, locked to the bar at
  any block size (measured within 0.012..0.14 % at blocks 32/128/512). Any jump (relocation,
  Sync, Division, Shape) is detected against where the phase would have been and glided away over
  30 ms; the output passes two 3 ms poles, which round Square and S&H. Barber climbs on the
  *phase*, so Rate, Division and Sync set its speed and Saw Dn reverses it, but the shape itself
  does not change the climb.
- Follower: peak of max(|L|, |R|) with Attack and Release, its level in dB onto 0..1 over a 36 dB
  window whose top sits at `-48 x Sensitivity` dBFS (Tide's law; 50 %: -24 dBFS fills it).
  Env>Sweep +/-100 % moves the sweep 1.125 octaves either way.
- Drift: the core's `Drift` on two lanes (one per channel) at Drift Rate; the wobble is a sine at
  Wobble Rate with 0.2 of a third drift lane mixed in. At Drift 0 two passes a cycle apart land
  within 0.015 octave; at 70 %, 0.40 octave.
- Smoothing: every control through two one-poles in series at control rate: the notch count
  80 ms, Stereo and Sensitivity 50, Spread 40, Feedback 30, the rest 20..25 ms; Mix and Output per
  sample. A program change ducks the wet over 10 ms, clears every delay and filter memory, and
  **snaps** every control to the new patch behind the duck, so a recall is a fresh start rather
  than a slide out of the program before it (the click ratio across program changes is 1.46 where
  the limit is 4).
- Visualiser: Viz Sweep L and Viz Sweep R (the sounding mode's own frequency on a log ruler: the
  Phaser's corner, the Flanger's `1/2d`, Tape's `sr/2|moving - fixed|`, Barber's middle voice),
  Viz LFO (the phase), Viz Env (the follower, fall 300 ms), Viz Fringe (how much
  Feedback, either sign), Viz Level (the wet's peak).

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB (decimals 1) |
| 1 | mix | Mix | float | 0..100 | 50 | % (50: the classic full-depth notch) |
| 2 | mode | Mode | choice | Phaser, Flanger, Tape, Barber | Phaser | 30 ms crossfade |
| 3 | notch | Notches | int | 1..8 | 4 | allpass pairs (Phaser, Barber); crossfaded per sample |
| 4 | centre | Centre | log | 60..6000 | 400 | Hz (Phaser, Barber) |
| 5 | delay | Delay | log | 0.1..20 | 3 | ms (Flanger, Tape; decimals 2) |
| 6 | fb | Feedback | float | -100..100 | 40 | % (signed, up to 0.85 of the loop) |
| 7 | spread | Spread | float | 0..100 | 25 | % (pairs +/-1.5 oct; delays +/-25 %) |
| 8 | depth | Depth | float | 0..100 | 60 | % (1.25 oct, 1.2 oct of delay, 2..5 oct of climb) |
| 9 | sync | Sync | bool | | Off | On: Division at the host tempo, locked to the bar |
| 10 | rate | Rate | log | 0.01..20 | 0.15 | Hz (decimals 2) |
| 11 | div | Division | choice | 1/64..2/1 | 1/1 | the set's 17 steps |
| 12 | shape | Shape | choice | Sine, Triangle, Saw Up, Saw Dn, Square, S&H, Drift | Sine | Saw Dn reverses Barber |
| 13 | stereo | Stereo | float | 0..100 | 35 | % (right LFO up to half a cycle later) |
| 14 | atk | Attack | log | 0.5..200 | 10 | ms (decimals 1) |
| 15 | rel | Release | log | 10..3000 | 300 | ms |
| 16 | sens | Sensitivity | float | 0..100 | 50 | % (window top at -48 x Sens dBFS) |
| 17 | env | Env>Sweep | float | -100..100 | 0 | % (negative ducks the sweep) |
| 18 | drift | Drift | float | 0..100 | 15 | % |
| 19 | drate | Drift Rate | log | 0.02..5 | 0.2 | Hz (decimals 2) |
| 20 | wobble | Wobble | float | 0..100 | 0 | % (0.12 oct of notches, +/-25 % of delay) |
| 21 | wrate | Wobble Rate | log | 0.05..8 | 0.5 | Hz (decimals 2) |
| 22 | tone | Tone | float | -100..100 | 0 | % (tilts the wet, inside the loop) |
| 23 | vswl | Viz Sweep L | viz | 0..1 |  | the left sweep on a log ruler, 20 Hz..20 kHz |
| 24 | vswr | Viz Sweep R | viz | 0..1 |  | the right sweep, likewise |
| 25 | vlfo | Viz LFO | viz | 0..1 |  | the LFO's phase |
| 26 | venv | Viz Env | viz | 0..1 |  | the follower, fall 300 ms |
| 27 | vfrng | Viz Fringe | viz | 0..1 |  | how much Feedback, either sign |
| 28 | vlvl | Viz Level | viz | 0..1 |  | the wet's peak, levelToUnit, fall 300 ms |
| 29 | dice | Dice | bool | | Off | momentary |
| 30 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Knob FX (MPC Sample): knobs Depth (8), Rate (10), Mix (1); SHIFT Feedback (6), Mode (2),
Centre (4). shortName `Moire`, uid `PmOi`.

Programs: Init (the defaults: a 4-notch Phaser at 400 Hz, Mix 50 %, Feedback 40 %, a 0.15 Hz sine
at Depth 60, Spread 25 %, Stereo 35 %, Drift 15 %), then 72 in nine blocks of eight: PHASE (slow
phasers for an electric piano, a pad or a mix), FLANGE (the comb from soft doubling to metal),
TAPE (the
two heads and the hole where they pass), JET (the shortest combs at the highest feedback), BARBER
(the climb that never comes back), ENV (the playing moving the sweep), DRIFT (no LFO worth the
name, only the wander), LOFI (worn, narrow, dulled), FX (the far ends of the knobs). Keyed
overrides of the defaults; programs stop before the Viz parameters, so they keep Dice Mode.
Levelled on the check input (a drum loop over a held chord): the bank's median sits 3.4 dB under
the input and every program within -4.3..+5.4 dB of it; the narrow combs and deep nulls carry an
Output lift (Radio Comb +1, Zero Hole +1.5) and the loud short-delay jets a trim (Sync Whip -3,
Jet Stream -2.5, Underwater and Phase Siren -2, Metal Comb and Snare Zip -1.5); every peak at
-1 dBFS at most.

Dice: Sound rolls Mode (Phaser three in eight, Flanger and Tape two each, Barber one), Notches
2..8, Centre 120..2200 Hz log, Delay 0.3..12 ms log, Feedback -80..80 (0 15 % of the time),
Spread 0..80 (0 25 %), Tone -55..40 (0 30 %). Motion rolls Sync (on one in three), Rate
0.03..3 Hz log, Division (1/8, 1/4, 1/2, 1/1 twice, 2/1 twice), Shape (Sine three in eleven,
Triangle and Drift two each), Depth 25..100, Stereo 0..90 (0 20 %), Attack 2..80 ms and Release
60..1200 ms log, Sensitivity 30..80, Env>Sweep -70..70 (0 45 %), Drift 0..70 (0 15 %), Drift Rate
0.05..1.2 Hz log, Wobble 0..60 (0 40 %), Wobble Rate 0.1..3 Hz log. Never rolled: Output, Mix, the
Viz parameters, Dice and Dice Mode. After a roll, and only within what that mode rolled: a rolled
Tape keeps Delay under 8 ms (a long fixed head under a deep sweep reaches delays where the comb is
an echo) and a rolled Barber keeps Centre under 600 Hz (so the climb has somewhere to climb);
everything else is bounded by the knee. Measured from Init: Sound -1.7..+0.4 dB, Motion
-0.3..+0.2, Nudge -2.0..+0.3, All -1.8..+0.6, peaks at most -3.1 dBFS.

CPU on the render harness: Init 0.237 %, heaviest program (JET Ring Phase) 0.367 %, worst settings
found (Barber, 8 notches, everything at 100, Tone -80) 0.387 %; budgets 0.30 and 0.60.
Tests: `tests/check.py` (96 checks) with `tests/fx_host.cpp`.

## Ripple (effect, spectral delay)

A delay whose 24 bands each echo at their own time, so one hit falls apart into a falling or
rising streak of pitches (**Tilt**), a seeded spray of sparks (**Scatter**) or an arpeggio of its
own partials on the grid (**Steps**). **Drift** sends every band's delay wandering on its own
path. Every pass can **Climb** in pitch with its partials kept harmonic, lose its highs or its
lows (**Damping**) and **Smear** into a wash. **Freeze** holds the pattern going round, every band
at its own period.

Signal flow per channel. The loop node is `u = in x inRamp + Feedback x loopClip(w)`, written
into a delay line of up to 8 s. The line is read at `T - L` to the sample, where T is the base
delay and `L = 1024 + 256` the STFT's latency. The spectral part turns that into w, so band b's
n-th repeat lands at `n (T + o_b)` after the input. Out: `(dry + (wet - dry) x Mix) x Output`,
with `wet = wetCeiling(High Cut(Low Cut(w)))`. **No latency** is reported and the dry is never
delayed: the STFT's 29 ms come out of T instead, which is why Time starts at 30 ms.
`tailSamples` 0.

- **STFT.** Every hop of 256 samples, the last 1024 samples of the read are Hann windowed,
  rotated half a frame (zero phase) and transformed (`ripple_fft.h`, Prism's four-lane real FFT).
  The spectra go into a ring of 512 frames. Band edges in bins (43.07 Hz each) are about two bins
  wide up to 500 Hz, then about 0.27 octave per band: band 0 is 0..129 Hz, band 23 is above
  14.9 kHz.
- **Band reads.** Band b's offset `o_b = D hops + d samples` is read as two frames. `X_{m-D}` is
  shifted later by d and `X_{m-D-1}` earlier by `256 - d`, both by a linear phase (a circular
  shift of the windowed grain). They are crossfaded by `d / 256`, each divided by what the shift
  does to the overlap-add. The offset is therefore sample-accurate and moves smoothly, so Drift
  glides instead of stepping a frame at a time. The reads run four bins at a time from phasors
  started with a four-lane `sincos`.
- **Offsets.** `o_b = |Spread| x T x f_b + wander_b`, with b from 0 to 23. Tilt: `f_b = 1 - b/23`
  for Spread above 0 (the lows later, a falling streak), `b/23` below. Scatter: a seeded hash per
  band in 0..1, `1 - hash` below 0. Steps: stripe `j = floor(b S / 24)`,
  `f_b = (S - 1 - j) / S` above 0 and `j / S` below. Drift: one smoothstep random path per band
  and channel at 0.6..1.4 x Drift Rate, up to `Drift x (8 ms + 0.1 T)`. Width lerps the right
  channel's f_b to an alternate pattern (the tilt mirrored, the stripes reversed, the hash of
  Seed + 7919), its own drift paths and its own smear turns. At Width 0 the two channels are
  identical and a mono input stays mono.
- **Changes.** A new pattern (Shape, Steps, Seed) crossfades two sets of offsets over 8 hops
  (46 ms). Smaller moves (Spread, Drift, Width) glide over 60 ms, and the offsets follow over
  50 ms at most 0.3 hop per hop. A Time jump of more than 15 % crossfades two taps of the line
  over 30 ms; less glides over 80 ms like tape.
- **Climb.** A phase-locked vocoder moves every partial by `2^(st/12)`. Each peak's true
  frequency comes from its phase advance, its region of bins moves whole, and the bins keep their
  phase relative to the peak. It fades in and out over 4 hops and is out while frozen. Measured
  within 0.0001 cents, anything else at most -46 dB.
- **Damping.** A per-bin gain per pass. At +100 % the highs lose 4 dB per octave above 800 Hz.
  At -100 % the lows lose 4 dB per octave below 400 Hz. Out while frozen. Bipolar, unlike the
  set's other 0..100 % Damping knobs.
- **Smear.** Every bin turned by a random angle up to `Smear x pi` each frame, read from a shared
  table of turns at a random start per hop. The power random frames lose (3.1 dB at full Smear)
  is given back as `1 / sqrt(0.486 + 0.514 sinc^2)`. Out while frozen.
- **Freeze.** Closes the input, takes Feedback to a loop gain of 1 and takes Damping, Smear and
  Climb out. Pressed on an empty loop it waits for the first echo. The DC bin is kept only while
  frozen. A per-band hold gain makes up what each pass loses where bands split a partial: the
  band's energy is captured after 3 frozen passes as the target, then
  `gain = 2^(0.15 gap + 0.5 integral)`, with `integral += 0.05 (frame / pass) gap` clamped to
  +/-2 and the gain to 0.5..2, glided over 100 ms. Held 20 s: within 0.44..0.89 dB.
- **Bounds.** `loopClip` is the set's shoulder, exactly linear below 0.6 and bending to 1.0.
  `wetCeiling` is the shoulder from 0.7 to 0.891 (-1 dBFS) on the wet only, after the cuts. At
  Feedback 100 % (loop gain 0.95), nine extreme cases on noise peak at -1.00 dBFS at most and
  grow at most 0.28 dB.
- **Cuts.** TPT state-variable high and low passes on the wet, Q 0.707, coefficients once per
  call, the cut-offs gliding over 60 ms in log frequency (a High Cut opening at once measured a
  click ratio of 3.8 before the glide, 2.1 after).
- **Work spread.** The analyse, band, colour and inverse steps of both channels run as eight
  slices over the next hop, one every 32 samples. That is the extra hop in L, and it keeps a
  32-sample block to one slice.
- **Program change.** The wet ducks over 10 ms. At the hop the loop clears and every loop control
  snaps behind the duck (`snapLoop`). Mix and Output glide, so the dry never steps (a snapped Mix
  measured a click ratio of 154). The input fades back in over 10 ms.
- **Output.** Within 0.01 dB of 0 the gain is exactly 1.0, so Mix 0 is the input bit for bit.
- **Visualiser.** Viz Echo 1..24 carry band k's frame as `place x 4 + step` over 63: the place
  (16 along the line) is the band's offset as a share of T, the step (4) how much of that band is
  going round now. At most 8 bands report per 1/30 s tick, the most changed first. Viz Freeze is
  how frozen the loop is and Viz Level the wet's peak.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB (decimals 1; within 0.01 dB of 0 exactly unity) |
| 1 | mix | Mix | float | 0..100 | 35 | % |
| 2 | sync | Sync | bool | | On | Time from Division at the host tempo |
| 3 | time | Time | log | 30..2000 | 250 | ms (free) |
| 4 | div | Division | choice | 1/64..2/1 | 1/8 | the set's 17 steps |
| 5 | shape | Shape | choice | Tilt, Scatter, Steps | Tilt | crossfaded over 8 hops |
| 6 | spread | Spread | float | -100..100 | 40 | % of T (+ the lows later) |
| 7 | steps | Steps | int | 2..16 | 4 | stripes (Steps) |
| 8 | seed | Seed | int | 1..99 | 1 | Scatter's pattern |
| 9 | fb | Feedback | float | 0..100 | 45 | % (100: loop gain 0.95) |
| 10 | damp | Damping | float | -100..100 | 20 | % (+ highs, - lows; 4 dB/oct per pass at 100) |
| 11 | freeze | Freeze | bool | | Off | waits for an echo |
| 12 | climb | Climb | float | -12..12 | 0 | st (decimals 2) |
| 13 | smear | Smear | float | 0..100 | 0 | % (random turn up to Smear x 180 degrees) |
| 14 | drift | Drift | float | 0..100 | 0 | % (up to 8 ms + 10 % of T) |
| 15 | drate | Drift Rate | log | 0.02..5 | 0.2 | Hz (decimals 2; each band 0.6..1.4 x) |
| 16 | width | Width | float | 0..100 | 30 | % (right pattern, drift and smear its own) |
| 17 | lowcut | Low Cut | log | 20..1000 | 40 | Hz (wet) |
| 18 | hicut | High Cut | log | 500..20000 | 20000 | Hz (wet) |
| 19 | vlvl | Viz Level | viz | 0..1 |  | the wet's peak, levelToUnit, fall 300 ms |
| 20 | vfrz | Viz Freeze | viz | 0..1 |  | how frozen the loop is |
| 21..44 | ve1..ve24 | Viz Echo 1..Viz Echo 24 | viz | 0..1 |  | band k's frame, place x 4 + step, over 63 |
| 45 | dice | Dice | bool | | Off | momentary |
| 46 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Knob FX (MPC Sample): knobs Time (Division, 4), Spread (6), Mix (1); SHIFT Feedback (9),
Shape (5), Climb (12). Knob 1 is Division under the label Time, because Init is synced and the
MPC Sample has no knob for Sync. shortName `Ripple`, uid `PrPp`.

Programs: Init (the defaults: a falling Tilt at Spread 40 %, synced 1/8, Feedback 45 %, Damping
20 %, Width 30 %, Mix 35 %), then 72 in nine blocks of eight: CHIRP (Tilt streaks, falling and
rising), SCATTER (seeded sparks), STEPS (arpeggios of the sound's own partials on the grid),
CLIMB (octave and fifth shimmers, sinking stairs, detuned spirals), SMEAR (washes), FREEZE
("Ready" programs set up to be frozen, "Waiting" ones that load frozen and catch the first
echo), DRUM (short, synced, the low end kept out of the loop), DRIFT (every band wandering), FX
(the far ends). Keyed overrides of the defaults; programs stop before the Viz parameters, so they
keep Dice Mode. On the check input (a drum loop over a held chord) the bank's median sits 3.0 dB
under the input and every program within -1.4..+1.5 dB of it with no Output trims; every peak at
-1 dBFS at most.

Dice: Sound rolls Shape (one in three each), Spread -90..90, Steps (2, 3, 4 twice, 6, 8 twice,
12, 16), Seed 1..99, Feedback 20..70, Damping -40..70 (0 20 % of the time), Climb (0 seven in
fifteen, +12 twice, -12, +7, -5, +5, +/-0.25), Smear 0..70 (0 half the time). Motion rolls Sync
(on three in four), Division (1/16, 1/8T, 1/8 twice, 1/8D, 1/4 twice, 1/4D, 1/2), Time
120..900 ms log, Drift 0..70 (0 20 %), Drift Rate 0.05..2 Hz log, Width 0..100. Never rolled:
Output, Mix, Freeze, Low Cut, High Cut, the Viz parameters, Dice and Dice Mode. After an All or
Sound roll that climbs, Feedback is kept at 60 % or under (a climbing loop with more going round
piles up into a howl). Measured from Init: All -0.5..+0.5 dB, Sound -0.5..+0.8, Motion
-0.4..+0.5, Nudge -0.5..+0.9; 40 All rolls at Mix 100 -3.2..+2.4 dB, peaks at most -1.38 dBFS.

CPU on the render harness (M1 Max, load average 6.5..8 from other builds, medians of three):
Init 0.19 %, heaviest program (DRIFT Detuned Haze) 0.37 %, worst settings found (Climb +12, Smear
100, Feedback 100, Drift 100 at 5 Hz, Width 100, Scatter at Spread 100, both cuts in) 0.38 %, the
same with a pattern crossfade never ending 0.40 %; budgets 0.30 and 0.60. Climb's vocoder is
about 0.17 % of it. Memory about 8.5 MB per instance.
Tests: `tests/check.py` (73 checks) with `tests/fx_host.cpp`.

## Shared by the synths (Orbit, Strata)

Orbit and Strata are instruments with the same voice, modulation and page model, so a sound
designer who knows one knows the other.

- **Voices.** 8 voices through `peacock::Voices<N>` (`shared/peacock/voices.h`). Mode `Poly`,
  `Mono` (last note priority, every new note retriggers the envelopes), `Legato` (envelopes keep
  running while a key is held, pitch glides) or `Poly 2` (as Poly, but a repeated key retriggers
  its own voice instead of stacking a second). With every voice busy, a new note takes the
  quietest released voice, then the quietest one the pedal holds, then the held key `Steal`
  names: `Released` (the default: none, the new note does not sound, so a recorded chord is
  never cut by a line overdubbed over it), `Oldest`, `Newest`, `Quietest`, `Lowest` or
  `Highest`. A voice that gives way fades in 40 ms. Strata keeps 12 voice slots for 8 notes, so
  the fading voice and the new note sound side by side rather than one in place of the other.
  Glide is a constant-time exponential glide in pitch (semitones), applied in Mono and Legato
  always and in Poly from the pitch of the voice that gave way (0 ms is off). `Bend` sets the
  pitch-bend range in semitones. Sustain pedal (CC 64) and All Notes Off (CC 120, 123) as Plume.
- **MIDI controllers.** Mod Wheel is CC 1. Pressure is channel pressure (`0xD0`) or poly
  pressure (`0xA0`, per note when it arrives); the most recent of the two wins per voice. All
  three are smoothed (10 ms) before they modulate anything.
- **LFOs.** LFO 1 runs per voice and restarts at phase 0 on every note on (key sync). LFO 2 is
  one free-running LFO shared by all voices. Each has Sync (Off: Rate in Hz; On: Div, a
  `divisionNames()` division at the host tempo), and Shape `Sine`, `Triangle`, `Saw`, `Square`,
  `S&H`, `Drift` (smoothly interpolated random, cubic between random points at the rate).
- **Mod envelope.** One ADSR per voice that only modulates (filter Env Amt, and the matrix).
- **Matrix.** 8 slots, each `Source` -> `Dest` x `Amount` (-100..100 %). Slots add. Sources:
  `Off`, `LFO 1`, `LFO 2`, `Mod Env`, `Velocity`, `Key`, `Wheel` (the mod wheel; `Mod Wheel` is
  130 px, over the 122 px value box), `Pressure`, `Random`, `Noise` (Strata adds `Osc 3`,
  `Wander`, `Jitter`, `Grit`). LFOs, Noise, Osc 3, Wander, Jitter and Grit are bipolar -1..1;
  Key is bipolar, `(note - 60) / 48` clipped to -1..1; the others are unipolar 0..1. Random is
  a new uniform value per voice at each note on. Noise is white noise per voice. Wander and
  Jitter glide between random targets (0.5-1.5 s through 250 ms poles; 40-120 ms through 20 ms
  poles), Grit is noise band passed 60-400 Hz at the control rate. White noise into a filter
  averages away within milliseconds; Jitter is the "random cutoff" a player expects.
- **Audio rate.** `Noise` (and Strata's `Osc 3`) are audio-rate sources: into Pitch, Cutoff
  and the level / index / position destinations they are applied per sample, so noise really
  roughens a pitch or a filter instead of stepping it. Every other source updates the matrix
  every 16 samples, interpolated linearly across the 16. This is the rule that keeps the CPU
  budget; if a destination is too expensive per sample, document what it does instead.
- **Destination scaling.** At Amount 100 %: Pitch +-24 st; Cutoff +-5 octaves; Resonance +-100
  points; levels +-100 points; Pan +-100 points; Amp: gain `1 + m`, clipped 0..2; LFO rates x8
  or /8. Amount -100 % inverts.
- **Filter.** Per voice, a TPT state-variable filter (`LP 24` is two cascaded 12 dB sections,
  the second's resonance held low so it does not double-peak). Cutoff and Resonance are smoothed;
  resonance 100 % approaches self-oscillation but a soft clipper inside the loop bounds it.
- **Pages.** Function keys hold pages; a page marked `sub=True` in `ui/peacock_skin.py` is a
  sub-tab of the previous page's key (pressing the key again cycles). The SDK documents up to
  8 sub-tabs per key; it is not yet verified on hardware, so each synth keeps its sub-tabs on
  one key (LFO, MOD 1-4, MOD 5-8, and Orbit's PLAY) and every other page on a key of its own.
- **Programs.** 128 each, Init first, built from keyed overrides of the defaults. The matrix
  slots are part of every program.

## Shared analog core

`shared/peacock/analog.h` (namespace `peacock::analog`, header only) is the oscillator and
filter core that Mirage, Tide and Ember build on, so a Ladder sounds the same in all three:

- `Osc`: saw, pulse, triangle, sine and a sub square from one phase, with hard sync and linear
  FM, corrected with a 4-point polyBLEP and polyBLAMP. Output is 2 samples late.
- `Ladder` (lp24, lp12, bp, hp; self-oscillates from res 0.87), `Svf` (two-pole state-variable,
  morph LP, notch, HP; never self-oscillates), `Scream` (two one-poles with diode-clipped
  feedback; howls past res 0.91), and the non-resonant one-pole `HighPass`. The three resonant
  models take the same call, `process(x, cutoffHz, res, drive)`, with cutoff per sample.
- `Oversampler2x`, `Drift` (slow aperiodic wander per lane), `Env` (RC ADSR) and the shared
  approximations (`fastTanh`, `fastExp2`, `rcp`, `sinTurns`, `knee`, `onePoleG`).

Every piece is a template on `float`, `f4` or `f8` (one voice per lane) and gives the same
samples on all three. Glass, Swarm, Felt, Aura and Moire take its vector types, approximations
and `Drift`, not its oscillators or filters. Felt and Aura also take its seed hash, and Aura its
`Env`. Orbit and Plume take `Drift` for their Drift control, Relic for its wow and flutter.
Per-sample maths is polynomial or rational. The header's opening comment is the API reference
and lists the cost of each piece. `shared/tests/analog/README.md` holds the measurements
(aliasing, hard sync, cutoff accuracy, self-oscillation, cost), and `shared/tests/analog/run.py`
builds `probe.cpp`, compiles it for arm32 and arm64 as well, measures and exits non-zero when a
check fails.

## Orbit (instrument, FM synth)

Four operators (A, B, C, D) in one of eight algorithms. Each operator is a phase-modulated
oscillator with its own ratio, wave, envelope and mode. The algorithm's carriers sum, panned,
into the voice filter. Their envelopes are the amp envelope, so there is no separate one.

Signal flow per voice: operators in algorithm order (D first; D carries self-feedback) ->
carriers x Pan -> SVF -> Spread pan and detune -> voice sum -> Output.

Algorithms (`X->Y`: X modulates Y; carriers in the last column):

| # | Name | Graph | Carriers |
|---|---|---|---|
| 1 | Stack | D->C->B->A | A |
| 2 | Pair | C->B, D->B, B->A | A |
| 3 | Fork | D->C->A, B->A | A |
| 4 | Twins | D->C, B->A | A, C |
| 5 | Crown | D->A, D->B, D->C | A, B, C |
| 6 | Trio | D->C | A, B, C |
| 7 | Tower | D->C->B | A, B |
| 8 | Organ | none | A, B, C, D |

Operators:

- Frequency: note frequency x Ratio x 2^(Fine / 1200). Ratio choices: 0.25, 0.5, 0.75, 1, 1.5,
  2, 2.5, 3, 3.5, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16.
- Modulation depth: a modulator at Level 100 % and Index 100 % is a peak phase deviation of 2 pi
  rad. Index scales every modulator (not carriers), 0..200 %. Feedback is D's self-modulation,
  100 % = 1.5 rad peak, averaged over the last two samples so it cannot hunt.
- Wave: `Sine`, `Tri`, `Saw`, `Square`, `Half` (half-wave rectified sine), `Noise` (white noise
  sample-and-held at the operator's frequency: low ratios crunch, high ratios hiss). Tri, Saw,
  Square and Half read band-limited (per octave) tables so carriers do not alias at rest.
- Mode: `FM` (the input phase-modulates the operator), `Ring` (the operator's wave times its
  input, where the input is the modulators' audio), `Fold` (the operator's wave plus its input,
  through a sine wavefolder). With no input, every mode is the plain wave.
- Envelope: ADSR per operator, Attack and Decay and Release exponential-ish (one-pole
  segments with a fixed overshoot target), Sustain a level.
- Vel Sens: level x (1 - VelSens x (1 - velocity)). Key Scale: +-100 % = +-6 dB per octave
  away from MIDI 60 (positive: brighter / louder upwards).
- Pan: used when the operator is a carrier, ignored when it modulates.
- Spread: voice `v` detunes by +-15 ct x Spread and pans by +-60 % x Spread, alternating sign by
  voice index, so a chord widens. 0 % is mono and in tune.
- Drift (appended after 1.0.0): one `peacock::analog::Drift<fv>` (`shared/peacock/analog.h`)
  per operator, a lane per voice, each lane on its own seed, stepped at the control rate
  (every 16 samples). At 100 % each operator's frequency wanders up to 25 ct (about 10 ct RMS,
  the set's Drift; 0.35 Hz, the four operators at x1, x1.13, x0.89 and x1.27 of it), so the
  ratios between operators move a little; the amount glides like the other knobs. At 0 the
  engine runs 1.0.0's arithmetic: every program renders sample for sample as 1.0.0
  (`tests/check.py`).

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB |
| 1 | algo | Algorithm | choice | Stack, Pair, Fork, Twins, Crown, Trio, Tower, Organ | Stack | |
| 2 | fb | Feedback | float | 0..100 | 0 | % |
| 3 | index | Index | float | 0..200 | 100 | % |
| 4 | spread | Spread | float | 0..100 | 0 | % |
| 5 | cut | Cutoff | log | 20..20000 | 20000 | Hz |
| 6 | res | Resonance | float | 0..100 | 0 | % |
| 7 | ftype | Filter | choice | LP 24, LP 12, BP, HP | LP 24 | |
| 8 | fenv | Env Amt | float | -100..100 | 0 | % (Mod Env, +-5 octaves) |
| 9 | vmode | Mode | choice | Poly, Mono, Legato, Poly 2 | Poly | |
| 10 | glide | Glide | float skew 0.4 | 0..2000 | 0 | ms |
| 11 | trans | Transpose | int | -24..24 | 0 | st |
| 12 | bend | Bend | int | 0..12 | 2 | st |
| 13-24 | a* | Op A block | | | | see below |
| 25-36 | b* | Op B block | | | | |
| 37-48 | c* | Op C block | | | | |
| 49-60 | d* | Op D block | | | | |
| 61 | l1sync | LFO1 Sync | bool | | Off | |
| 62 | l1rate | LFO1 Rate | log | 0.02..40 | 4 | Hz |
| 63 | l1div | LFO1 Div | choice | `divisionNames()` | 1/8 | |
| 64 | l1shape | LFO1 Shape | choice | Sine, Triangle, Saw, Square, S&H, Drift | Sine | |
| 65-68 | l2* | LFO2 Sync, LFO2 Rate, LFO2 Div, LFO2 Shape | | as LFO 1 | Off, 0.3 Hz, 1/1, Triangle | |
| 69 | matk | Mod Attack | log | 0.5..10000 | 5 | ms |
| 70 | mdec | Mod Decay | log | 5..10000 | 600 | ms |
| 71 | msus | Mod Sustain | float | 0..100 | 0 | % |
| 72 | mrel | Mod Release | log | 5..20000 | 400 | ms |
| 73-96 | m1src.. | Mod 1 Src, Mod 1 Dst, Mod 1 Amt, ... Mod 8 Amt | | see below | Off, Pitch, 0 | |
| 97-100 | venva..venvd | Viz Env A..Viz Env D | viz | 0..1 | | each operator's envelope, newest voice, direct |
| 101 | vlvl | Viz Level | viz | 0..1 | | output peak, `levelToUnit`, fall 300 ms |
| 102 | vvoice | Viz Voices | viz | 0..1 | | sounding voices / 8, fall 200 ms |
| 103 | steal | Steal | choice | `peacock::stealLabels()` | Released | |
| 104 | dice | Dice | bool | | Off | momentary |
| 105 | dicemode | Dice Mode | choice | All, Sound, Motion, Nudge | All | id `dicemode`: `dmode` is Mode D |
| 106 | drift | Drift | float | 0..100 | 0 | % (25 ct peak per operator and voice) |

Operator block, offset `o` = 13, 25, 37, 49 for A, B, C, D (ids prefixed `a`, `b`, `c`, `d`;
names end in the operator letter, e.g. `Ratio A`):

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| o+0 | ratio | Ratio X | choice | the 22 ratios above | A 1, B 1, C 1, D 1 | |
| o+1 | fine | Fine X | float | -1200..1200 | 0 | ct |
| o+2 | lvl | Level X | float | 0..100 | A 100, B 0, C 0, D 0 | % |
| o+3 | wave | Wave X | choice | Sine, Tri, Saw, Square, Half, Noise | Sine | |
| o+4 | atk | Attack X | log | 0.5..10000 | 2 | ms |
| o+5 | dec | Decay X | log | 5..10000 | 1000 | ms |
| o+6 | sus | Sustain X | float | 0..100 | 100 | % |
| o+7 | rel | Release X | log | 5..20000 | 200 | ms |
| o+8 | mode | Mode X | choice | FM, Ring, Fold | FM | |
| o+9 | vel | Vel Sens X | float | 0..100 | 0 | % |
| o+10 | key | Key Scale X | float | -100..100 | 0 | % |
| o+11 | pan | Pan X | float | -100..100 | 0 | % |

Matrix slot `k` = 1..8 sits at `73 + 3 (k - 1)`: `Mod k Src` (choice, the sources above),
`Mod k Dst` (choice: `Pitch`, `Index`, `Feedback`, `Level A`, `Level B`, `Level C`, `Level D`,
`Cutoff`, `Reso`, `Pan`, `Amp`, `LFO1 Rate`, `LFO2 Rate`), `Mod k Amt` (float -100..100 %).
A choice label that does not fit the 122 px value box gets a shorter label here first:
`Resonance` is 126 px, so the destination is `Reso`; the source `Mod Wheel` is 130 px, so
Orbit's source list says `Wheel`.

Pages (function keys left to right; `[...]` is one Q-Link column):

- ORBIT: ALGO [Algorithm, Feedback, Index, Spread], FILTER [Cutoff, Resonance, Filter, Env
  Amt], VOICE [Mode, Glide, Drift, Output].
- OP A, OP B, OP C, OP D: TUNE [Ratio, Fine, Level, Wave], ENVELOPE [Attack, Decay, Sustain,
  Release], RESPONSE [Mode, Vel Sens, Key Scale, Pan].
- LFO: LFO 1 [Sync, Rate (Sync Off) / Div (Sync On), Shape], LFO 2 [same], MOD ENV [Attack,
  Decay, Sustain, Release]; then sub-tabs MOD 1-4 and MOD 5-8: SOURCE [Src x4], DEST [Dst x4],
  AMOUNT [Amt x4], so the four Q-Links of the AMOUNT column are four modulation depths; then
  PLAY: PLAY [Transpose, Bend, Steal]; and DICE: DICE [Dice, Dice Mode].

The visualisation draws the current algorithm as an orbital diagram: carriers on the inner ring,
modulators orbiting them, lines for every modulation path, each operator's node lit by its
Viz Env. It is bound to Algorithm (8 frames) and the four envelopes.

Programs: Init (the defaults: one sine on A in Stack, B, C and D at Level 0, the filter open,
Poly, no glide, every envelope 2 ms / 1 s / 100 % / 200 ms, the matrix empty), then 127 in nine
blocks: KEYS 18, BELL 16, PLUCK 13, BASS 18, LEAD 15, BRASS 11, PAD 16, PERC 12, FX 8. The nine
earlier programs keep their values under a tag (KEYS Tine Keys, the old default; BELL Glass
Bell, BELL Mallet Drop, BASS Rubber Bass, BRASS Brass Rise, PAD Nebula Pad, PERC Static Kit,
KEYS Drawbars, LEAD Solar Lead). They live in `src/orbit_programs.h` as keyed overrides of
Init plus matrix rows and set parameters 0..96 only, so Viz, Steal, Dice, Dice Mode and Drift
keep their values. Levels are matched on the K-weighted loudest 100 ms of a 4-note chord: every
program within 6 dB of the median, 121 within 3.

Dice: Sound rolls Algorithm, Feedback (0..80 %, rest 0), Index 40..130 %, Spread, Cutoff,
Resonance under 55 %, Filter (LP 24, LP 12 or HP, never BP), Glide (rest 0) and per operator
Ratio, Fine (rest 0), Level, Wave (Noise only on D), the envelope, Mode (FM eight times in ten),
Vel Sens, Key Scale and Pan. Motion rolls both LFOs, the mod envelope, Env Amt, the eight
matrix slots and Drift (0 about one roll in three, else up to 45 %). Never rolled: Output, Mode, Transpose (a bass keeps its octave), Bend, Steal.
After a roll: All and Sound draw the levels again by role (A 60..100, another carrier 40..85
with a ratio from x0.5 to x4, a modulator 8..65 or off), carriers are scaled so their summed
power is at most one carrier at 100 %, no carrier is left in Ring, an operator in Ring with
nothing audible feeding it plays FM, an HP gets a Cutoff under 250 Hz, and Env Amt never pulls
an LP or BP under 400 Hz nor pushes an HP or BP over 8 kHz. Matrix depth is capped per route
and shared per destination: into Pitch 12 % from the mod envelope, 8 % from the wheel or
pressure, 2 % from an LFO, 1 % from anything else; from Noise 15 %; into Amp and the levels
50 %; into Cutoff and Reso 40 %. Nudge keeps the algorithm, the filter type, every operator's
Mode and the carriers' Ratio. 8 rolls per mode land -3.6..+4.2 dB from Init; a soak of 2,160
rolls peaked at -0.4 dBFS. A roll from a short hit (Shaker, Closed Hat) gives it longer
envelopes at the hit's Output and can come out 14 to 15 dB louder.

Notes from the build (where Orbit differs from the draft above, and why):

- **Pages.** The draft placed 96 of the 97 parameters: Output had no slot, and every column
  holds four. Output takes VOICE's last slot (it matters on every patch) and Bend, set once,
  moves to the PLAY sub-tab. A touch control may not reach past x 1025, so a three-column
  page has no room for a lone slot in the panel. Drift, appended after 1.0.0, took Transpose's
  slot beside Glide, and Transpose, set once per patch, joined Bend and Steal on PLAY.
- **Ratio labels** read `x0.25` .. `x16`: an all-number choice list is read as a float by the
  SDK's parameter dump.
- **Fold** goes through a triangle folder, not a sine folder. A triangle folder is the identity
  inside +-1, so with no input every wave passes unchanged; a sine folder would bend Saw,
  Square and the rest even with nothing routed in.
- **Ring** is the wave times its input, clamped to +-4. "No input" means nothing routed into the
  operator by the algorithm, and then every mode is the plain wave. With a modulator routed but
  turned down, Ring is the product of a wave and nothing: silence, as a ring modulator is.
- **Feedback** feeds back D's own wave, whatever it is (not a sine underneath it).
- **Tables** are band-limited per half octave, finer than the per-octave draft.
- **Key Scale** is capped at +12 dB of boost (two octaves at 100 %), so a high note cannot
  overload a patch that is balanced in the middle of the keyboard. Cuts are not capped.
- **Envelope times** are full-scale: Attack is 0 to full, Decay and Release are full to
  silence (-60 dB) in the stated time. A release from a lower sustain level arrives sooner.
- **Audio-rate Noise.** Per sample into Pitch, Index, Feedback, the four Levels, Cutoff, Reso,
  Pan and Amp. Into the two LFO rates it updates every 16 samples, as the LFOs themselves do.
- **LFO 2 Rate** as a destination takes the newest voice's matrix value, because LFO 2 is one
  LFO for all voices.
- **Matrix smoothing.** Each slot's amount moves in 10 ms; a slot whose source or destination
  changes fades its old route out before the new one fades in. Then each destination has a
  2 ms smoother per voice, which is what turns a Square LFO into a fast soft step.
- **Structure and filter type changes** crossfade over 10 ms on an S-curve (a linear crossfade
  has corners that the click check heard, at 3.3x its neighbourhood; the S-curve measures
  0.5x).
- **Program change.** Sounding voices fade out over 8 ms on the old program's settings and
  Output; the new program starts with the next note (or at once if a note arrives first).
- **Filter ring-down.** Under a held note whose only carrier turns to Level 0, the filter rang
  down through denormal values (1e-38 to 1e-30), which host_sim reported once Init had a
  single carrier. Filter states under 1e-15 (300 dB down) are set to zero at each chunk end.
- **Filter coefficients.** Each sample refines the coefficient 1 / (1 + g (g + k)) by two
  Newton steps from the previous sample's value, which diverge once that value is over twice
  the new one. So the second `LP 24` section is refined every sample whatever the filter type,
  and a voice lane that is not playing gets exact coefficients each chunk. 1.0.0 refined the
  second section only under `LP 24`. Browsing from PERC Static Kit (LP 12) to PERC FM Kick
  brought `LP 24` back on a stale section, and the output went NaN for good. Every path that
  stayed finite in 1.0.0 is bit-identical (`tests/check.py` browse, seeds, v100).
- **Output stage.** Each voice is scaled by 0.12 (-18.4 dB), so KEYS Tine Keys' 4-note chord
  peaks near -6 dBFS, and a safety soft clip after Output (transparent below 0.8, a
  tanh knee to 1.0 above) keeps eight voices at full velocity and full Output under 0 dBFS.
- **Spread** detunes and pans voice 0 in Mono and Legato too (Spread 0 is still mono and in
  tune).

## Strata (instrument, wavetable synth)

Three wavetable oscillators, a sub oscillator and a noise source per voice, through a per-voice
filter with drive and its own envelope, into an amp envelope. Two LFOs, a mod envelope and the
same eight-slot matrix as Orbit.

Signal flow per voice: Osc 1, Osc 2, Osc 3 (each with unison copies), Sub, Noise -> mixer
(Level, Pan) -> Drive -> SVF -> Amp Env x velocity -> Spread -> voice sum -> Output.

Wavetables:

- 16 built-in tables of 64 frames, generated in the constructor from formulas written for this
  plugin, stored band-limited per octave (mipmaps from the frame's harmonics). Position is
  continuous: reading interpolates inside a frame and crossfades between the two frames around
  the position. Construction must stay under 50 ms on the desktop (about 1.2 s on the MPC) and
  the tables under 16 MB in all; trade frame length or octave count to get there and document it.
- The worker chooses and names the 16 (at most 8 characters each), covering at least: a basic
  morph (sine, triangle, saw, square), pulse width, formants / vowels, additive harmonics
  entering one by one, a sync sweep, bell-like high partials, a wavefolder sweep, phase
  distortion, and something digital. Table 0 is the default.
- Warp, per oscillator, reshapes the phase before the table read. Modes: `Bend` (phase bent
  towards the start or end of the cycle), `Sync` (the frame read at up to 8x speed, restarting
  every cycle), `Mirror` (the second half of the cycle plays the first backwards, the fold point
  moving with Warp), `Crush` (the phase stepped to fewer points). Warp 0 is the plain table in
  every mode. Warp raises the effective harmonic content, so the mipmap choice must follow the
  warped phase's speed.

Oscillator extras: Unison 1..4 copies of each oscillator, detuned symmetrically by Detune and
spread across Width, with Drift adding slow random pitch wander per copy (0..10 ct at 100 %).
Sub is a sine or square one octave below Osc 1. Noise has Color: -100 dark (one-pole low-pass
at 500 Hz) through 0 (white) to +100 bright (high-passed at 2 kHz). FM 3>1 and FM 3>2 let Osc 3
phase-modulate Osc 1 and Osc 2 (linear, through zero; 100 % = 2 pi rad peak). Ring 1x3
crossfades Osc 1 towards Osc 1 x Osc 3. `Osc3 Key` Off fixes Osc 3 at C1 (32.7 Hz) shifted by its
Coarse and Fine, so it can be a low drone or an audio-rate modulator that ignores the keys.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB |
| 1-8 | o1* | Osc 1 block | | | | see below |
| 9-16 | o2* | Osc 2 block | | | | |
| 17-24 | o3* | Osc 3 block | | | | |
| 25 | uni | Unison | int | 1..4 | 1 | |
| 26 | udet | Detune | float | 0..100 | 16 | ct |
| 27 | uwide | Width | float | 0..100 | 70 | % |
| 28 | drift | Drift | float | 0..100 | 0 | % |
| 29 | noise | Noise | float | 0..100 | 0 | % |
| 30 | ncol | Noise Color | float | -100..100 | 0 | % |
| 31 | sub | Sub Level | float | 0..100 | 0 | % |
| 32 | subw | Sub Wave | choice | Sine, Square | Sine | |
| 33 | fm31 | FM 3>1 | float | 0..100 | 0 | % |
| 34 | fm32 | FM 3>2 | float | 0..100 | 0 | % |
| 35 | ring | Ring 1x3 | float | 0..100 | 0 | % |
| 36 | o3key | Osc3 Key | bool | | On | |
| 37 | cut | Cutoff | log | 20..20000 | 20000 | Hz |
| 38 | res | Resonance | float | 0..100 | 0 | % |
| 39 | ftype | Filter | choice | LP 24, LP 12, BP, HP, Notch | LP 24 | |
| 40 | drive | Drive | float | 0..100 | 0 | % |
| 41 | fenv | Env Amt | float | -100..100 | 0 | % (Filter Env, +-5 octaves) |
| 42 | ktrk | Key Track | float | 0..100 | 0 | % (100 % = 1 octave per octave from MIDI 60) |
| 43 | fvel | Vel>Filter | float | 0..100 | 0 | % (scales Env Amt by velocity) |
| 44 | fatk | F Attack | log | 0.5..10000 | 1 | ms |
| 45 | fdec | F Decay | log | 5..10000 | 600 | ms |
| 46 | fsus | F Sustain | float | 0..100 | 0 | % |
| 47 | frel | F Release | log | 5..20000 | 250 | ms |
| 48 | aatk | Attack | log | 0.5..10000 | 2 | ms |
| 49 | adec | Decay | log | 5..10000 | 1000 | ms |
| 50 | asus | Sustain | float | 0..100 | 100 | % |
| 51 | arel | Release | log | 5..20000 | 250 | ms |
| 52 | vmode | Mode | choice | Poly, Mono, Legato, Poly 2 | Poly | |
| 53 | glide | Glide | float skew 0.4 | 0..2000 | 0 | ms |
| 54 | bend | Bend | int | 0..12 | 2 | st |
| 55 | vel | Vel Sens | float | 0..100 | 40 | % (amp) |
| 56-59 | l1* | LFO1 Sync, LFO1 Rate, LFO1 Div, LFO1 Shape | | as Orbit | Off, 5 Hz, 1/8, Sine | |
| 60-63 | l2* | LFO2 Sync, LFO2 Rate, LFO2 Div, LFO2 Shape | | as Orbit | Off, 0.15 Hz, 2/1, Triangle | |
| 64-67 | m* | Mod Attack, Mod Decay, Mod Sustain, Mod Release | | as Orbit | 5, 1200, 0, 600 | ms, % |
| 68-91 | m1src.. | Mod 1 Src .. Mod 8 Amt | | as Orbit | 1-8: Off, Pitch, 0 | |
| 92-94 | vpos1..3 | Viz Pos 1..Viz Pos 3 | viz | 0..1 | | each oscillator's modulated position, newest voice, direct |
| 95 | vlvl | Viz Level | viz | 0..1 | | output peak, `levelToUnit`, fall 300 ms |
| 96 | venv | Viz Env | viz | 0..1 | | amp envelope, newest voice, direct |
| 97 | steal | Steal | choice | Released, Oldest, Newest, Quietest, Lowest, Highest | Released | |
| 98 | dice | Dice | bool | | Off | momentary |
| 99 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

Oscillator block, offset `o` = 1, 9, 17 for Osc 1, 2, 3 (names end in the number, e.g.
`Table 1`):

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| o+0 | tbl | Table n | choice | the 16 tables | Basic (0) | |
| o+1 | pos | Position n | float | 0..100 | 1: 60, 2: 60, 3: 0 | % |
| o+2 | warp | Warp n | float | 0..100 | 0 | % |
| o+3 | wmode | Warp Mode n | choice | Bend, Sync, Mirror, Crush | Bend | |
| o+4 | crs | Coarse n | int | -24..24 | 0 | st |
| o+5 | fine | Fine n | float | -100..100 | 0 | ct |
| o+6 | lvl | Level n | float | 0..100 | 1: 80, 2: 0, 3: 0 | % |
| o+7 | pan | Pan n | float | -100..100 | 0 | % |

Matrix as Orbit, sources plus `Osc 3`, `Wander`, `Jitter` and `Grit`, destinations `Pitch`, `Pos 1`, `Pos 2`, `Pos 3`,
`Pos All`, `Warp 1`, `Warp 2`, `Warp 3`, `Level 1`, `Level 2`, `Level 3`, `Noise`, `Cutoff`,
`Reso`, `FM 3>1`, `Pan`, `Amp`, `LFO1 Rate`, `LFO2 Rate`.

Pages:

- OSC 1: WAVE [Table 1, Position 1, Warp 1, Warp Mode 1], TUNE [Coarse 1, Fine 1, Level 1,
  Pan 1], UNISON [Unison, Detune, Width, Drift].
- OSC 2: WAVE, TUNE, NOISE [Noise, Noise Color, Sub Level, Sub Wave].
- OSC 3: WAVE, TUNE, CROSS [FM 3>1, FM 3>2, Ring 1x3, Osc3 Key].
- FILTER: FILTER [Cutoff, Resonance, Filter, Drive], SHAPE [Env Amt, Key Track, Vel>Filter],
  FILTER ENV [F Attack, F Decay, F Sustain, F Release].
- AMP: AMP ENV [Attack, Decay, Sustain, Release], VOICE [Mode, Steal, Glide, Bend],
  LEVEL [Vel Sens, Output].
- LFO, with sub-tabs MOD 1-4, MOD 5-8 and DICE [Dice, Dice Mode].

The visualisation is the wavetable as strata: the current table's frames stacked in depth, with
the frame each oscillator is playing lit by its Viz Pos. It must stay inside the 40 MiB skin
budget with 16 tables, so it cannot be one picture per table and position; draw the table
stack per table (bound to Table 1) and the position as a separate light, or find a better way.

Programs: Init (program 0, the defaults above: one Basic saw at Position 60 and Level 80, LP 24
open at 20 kHz, nothing modulated, 2 ms / 1 s / 100 % / 250 ms), then 127 in eight blocks:
BASS 20, LEAD 18, PAD 20, KEYS 14, PLK 14, BELL 11, SEQ 12, FX 18. The nine earlier programs
keep their values under a tag (the old default is PAD Strata Pad). Keyed overrides of the
defaults; programs set parameters 0..91 only (the SDK sets a prefix), so they leave the Viz
values, Steal, Dice and Dice Mode alone. Levels are matched on the K-weighted loudest 100 ms of
the chord 48-55-60-64 at velocity 100: every program within 6 dB of the median (the bank spans
-2.2..+1.7 dB). At eight notes the CPU guard thins LEAD Hyper Stack (4 copies to 3) and PAD
Digital Dusk (2 to 1).

Notes (changes from the text above, each for a measured or concrete reason; details and numbers
in `plugins/Strata/README.md`):

- PAD Strata Pad (the default before Init) was tuned by ear and measurement. It plays one
  oscillator in two-copy unison through LP 12: three copies and LP 24 measured 0.36 % CPU for
  an eight-note chord, over the 0.3 % budget; two copies and LP 12 measure 0.29 %.
- Labels. The matrix source is `Wheel` (Shared section) and the destination `Reso`:
  `Resonance` is 126 px, over the 122 px value box. As Orbit.
- Tables. Level k of a table keeps 256 >> k harmonics (nine levels). Each level's frame length
  is the shortest power of two (at least 4 H and 64, at most 2048) whose linear-interpolation
  images stay 50 dB under the frame's strongest harmonic, chosen per table from its own
  spectrum: 14.75 MB in all with the sub's table (the budget is 16 MB), built in 30 ms on the
  desktop. HardSync sweeps 1x to 7.5x,
  not 8x: at exactly 8x the frame has no fundamental and the top keys played silence.
- Warp limits. Bend's knee and Sync's slave never read faster than 0.45 x the sample rate, and
  Crush's treads are never closer than two samples; the steps and corners a warp makes get a
  polyBLEP / polyBLAMP. Above that a warp would only add aliasing.
- Audio rate. Osc 3 modulating itself (its own Pitch, Pos 3, Level 3) uses its value at the
  chunk start: a per-sample loop through itself has no order to run in. The matrix's `Noise`
  source is its own noise stream, not the noise heard: Noise into Cutoff of that same noise
  multiplied a signal by itself, which is DC (-26 dBFS on Wind Tunnel).
- Output stage. A 5 Hz DC blocker before Output: a warped cycle can carry DC, which the low
  passes keep (Sync Lead stepped it at every note, -43 dBFS). Drive has a make-up gain that
  keeps a mix of peak 0.6 (one oscillator at Level 80) at its level, so Drive changes the tone
  more than the level (Drive 100 was +10 dB; now +3.3 dB RMS, the wave squaring off). Then
  the same safety clip as Orbit (transparent below 0.8).
- Sustain. A Sustain change glides over 10 ms on held notes (the clicks check found it
  stepping).
- CPU guard. A cost model (fitted to measurements, in README) caps the unison count when the
  sounding voices would pass 0.55 % on the render harness, and when one copy each is still too
  much for eight voices, a new note takes the oldest voice above the number that fits (8 ms
  fade). The worst case of the brief (Unison 4 on three Sync oscillators, Noise and Osc 3 into
  Pitch and Cutoff, eight notes) plays six voices of one copy: 0.53 %. Which voice gives way
  above the cap follows Steal; with Released the newest note waits silent and the held ones
  keep sounding.
- Filter on a jump. A modulation that moves the cutoff several octaves inside one 16-sample
  chunk (Random, Velocity or Key into Cutoff on a voice that gave way) ran the ramped TPT
  coefficients into a loop gain above 1, and the output pinned at full scale. A lane whose
  g or k changes by more than 25 % in a chunk now computes c1 and c2 exactly per sample.
- Voices that give way. 12 slots for 8 notes: a voice that gives way fades in 40 ms beside
  the new note instead of being cut in place, and for its first 8 chunks a voice that took
  over another's slot glides its modulation from where the old voice was.
- Output limiter. Before the safety clip, a peak limiter holds the output at 0.75 (-2.5 dBFS)
  with a gain that falls in 0.2 ms and recovers over 150 ms. It catches the overload a dense
  chord with hot modulation can reach, the crackle heard at peaks of 0.999 (clickscan cases 26
  and 28: ratios 75 and 54 before, at the note-onset level after).
- Pages. Output sits on AMP in a LEVEL column beside Vel Sens. Filter is a menu (five
  choices; a radio holds four). OSC 2 and OSC 3 show their own oscillator's table stack
  (scenes `strata2`, `strata3`: two more backgrounds, 6.4 MB of the 40 MiB).

## Mirage (instrument, analog polysynth)

An eight-voice virtual-analog polysynth on the shared analog core (`shared/peacock/analog.h`)
whose soul is instability: every voice card has its own character, every oscillator wanders,
one tape wobbles them all, and a BBD ensemble widens the sum. Two oscillators per card with
sync and Poly Mod, a sub and noise, a one-pole high pass, a Ladder (LP 24 / LP 12) or SVF
filter, two RC envelopes, two LFOs and an eight-slot matrix.

Signal flow per card: Osc 1 (saw + pulse, mixable), Osc 2 (the same, hard-synced to Osc 1 if
Sync), Sub (square or sine an octave under Osc 1), Noise -> mixer (Level 1, Level 2) -> Low Cut
(one-pole, 20 Hz is off) -> Ladder or SVF (Drive, Resonance, Morph) -> Amp Env x velocity x
the voice's gain -> pan (unison place x Spread, plus the matrix) -> card sum -> Ensemble ->
DC blocker (5 Hz) -> Output (20 ms glide) -> limiter (0.75) -> safety clip (above 0.8).

Voices and cards (`src/mirage_engine.h`):

- A note is a voice (8, `peacock::Voices<8>` with Steal). A voice plays on 1 to 4 voice cards
  (Unison). A card is one SIMD lane; 32 lanes in four banks of eight, a bank running (one f8
  vector) while any of its lanes sounds, so the cost is the number of busy banks. New cards fill
  the lowest bank with a free lane, round-robin inside it, so successive notes land on different
  cards and meet different Vintage characters.
- Unison copies sit at fixed offsets x Detune (cents between the outer copies) and at fixed
  places x Spread; a voice's cards are scaled by 1 / sqrt(cards), gliding over 40 ms when the
  count changes, so its loudness holds. A Unison change grows or shrinks the held voices (a
  grown card copies card 0's envelopes; a dropped one fades in 40 ms).
- A voice that is restarted while it sounds (a steal, Mono, Poly 2's repeated key) restarts in
  place: its envelopes start from their current level, as on the hardware.
- Rates: control every 16 samples (envelopes, LFOs, glide, drift, wobble, the matrix, every
  target), ramped linearly across the chunk; audio per sample (oscillators, Poly Mod's Osc 2,
  the matrix's Noise into Pitch and Cutoff, high pass, filter, VCA).

Instability:

- **Drift**: each oscillator of each card wanders on its own (the core's `Drift<T>`, 0.35 Hz
  corner, seeded per lane): up to 25 ct peak, 10 ct RMS at 100 %; the cutoff wanders with the
  difference of a card's two oscillator wanders, 0.075 octave at 100 %.
- **Vintage**: each card's character, drawn once from its lane number: a tuning offset (up to
  15 ct), a cutoff offset (0.35 octave), an envelope speed (x0.73..x1.37) and a pulse width
  offset (5 points), all scaled by Vintage.
- **Wobble**: one tape for every card. Wow, a sine with a little second harmonic whose depth
  wanders (+-30 %), 0.6 semitone peak at 100 %, free at Wob Rate or locked to the song position
  at Wob Div when Wob Sync is on and the transport plays. **Flutter**: a faster irregular wander
  (the core's Drift at 1.8 Hz), 0.3 semitone x its 0.4 RMS at 100 %.

Poly Mod: the filter envelope (PM Env, +-36 semitones at 100 %) and Osc 2 (PM Osc 2, linear FM
of index 1.5 at 100 %, per sample) modulate Osc 1's pitch (PM>Pitch), its pulse width (0.45 at
100 %) and the cutoff (5 octaves from the envelope, 3 from Osc 2), each target a switch.

Filter: the core's Ladder (lp24, lp12 tap; bass compensation 0.35) or SVF (Morph: LP, notch at
50 %, HP). Cutoff in octaves = knob + Env Amt x 5 x F Env x (1 - Vel>Filter x (1 - velocity))
+ Key Track x (note - 60) / 12 + Vintage + Drift + Cutoff matrix x 5 (+ Poly Mod). A Filter
change crossfades the two models over 10 ms (S-curve); Drive is ramped per sample; the Low Cut is
glided in log frequency. Envelopes are the core's RC ADSR with a time per lane (`LaneEnv`), so
Vintage can give each card its own speed.

Modulation: LFO 1 per voice (restarts on the note, a smoothstep fade-in over LFO1 Delay),
LFO 2 global (synced and playing, locked to the song position); shapes Sine, Triangle, Saw,
Square, S&H, Drift. Matrix sources Off, LFO 1, LFO 2, F Env, Amp Env, Velocity, Key ((note -
60) / 48), Wheel, Pressure (channel or poly, the latest wins), Random (per note), Noise (per
sample), Wander, Jitter; destinations Pitch and Pitch 2 (24 st at 100 %), PW 1 and PW 2 (0.5),
Sub, Noise, Cutoff (5 octaves), Reso, Morph, PolyMod (x(1 + m)), Drift, Pan, Amp (x(1 + m)),
LFO1 Rate and LFO2 Rate (x8). Each used destination is smoothed over 2 ms.

Ensemble (`src/mirage_dsp.h`): I and II, two lines swept in antiphase by a triangle, 1.66 to
5.35 ms, at 0.513 and 0.863 Hz; I+II the same lines fast and shallow (9.75 Hz, 3.3 +-0.15 ms);
Drift three lines, 8 to 14 ms, each a slow sine (0.11, 0.17, 0.23 Hz) plus its own wander. The
wet is darkened by two one-poles (7.5 kHz, 6 kHz in Drift) and softly saturated where it is
written; Ens Mix scales the wet and takes a little dry back. A mode change runs both modes for
60 ms and crossfades.

Voicing: Poly, Mono (last-note priority, retriggers), Legato (one envelope, glides), Poly 2 (a
repeated key restarts its own voice). In Poly only a stolen voice glides. Sustain (CC 64), All
Notes Off (123), All Sound Off (120, an 8 ms fade), pitch bend +-Bend. A Mode change releases
every voice. A program change keeps the old sound until its voices have faded (8 ms) or a new
note arrives.

CPU guard (`Mirage::bankCap()`): a busy bank costs `Engine::bankCost()` ns per sample on the
render harness (40 for Init, +12 for a sounding Osc 2, +14.5 with Sync, +2.5 / +5 for Poly Mod
into pitch or PW / the filter, +5 for the sine sub, +2.5 noise, +1 Low Cut, +1 SVF, +2.5 Drift or
Vintage, +2 any matrix slot, +8 / +9 for Noise into Pitch / Cutoff), fitted to Unison 2 minus
Unison 1 at eight notes. The cap is floor((131 - 9 - 17 if the ensemble runs) / bankCost),
1 to 4 banks; 131 ns is 0.58 % of real time at 44.1 kHz. A new note gets min(Unison, 8 x banks
/ notes) cards; past the cap the voices with the most cards give up their card in the highest
bank (a 40 ms fade): copies go before voices.

Visualiser: Viz Voice 1..8, one per voice: 0 idle, else (1 + 30 s) / 31 with s = 0.5 + 0.5
tanh(cents / 35), where cents is Osc 1 of the voice's first card against its note (drift,
vintage, wobble, glide, bend, the matrix); Viz Level the output peak (300 ms fall). The scene
(`ui/art_mirage.py`) is a desert horizon at dusk with the eight voices as shimmering bands above
it, each with a glint at its pitch offset (left flat, right sharp).

Pages: MIRAGE [DRIFT: Drift, Vintage, Wobble, Flutter | WOBBLE: Wob Sync, Wob Rate, Wob Div |
ENSEMBLE: Ensemble, Ens Mix, Output]; OSC 1 [OSC 1: Saw 1, Pulse 1, PW 1, Level 1 | TUNE 1 |
UNISON: Unison, Detune, Spread] with sub-tabs OSC 2 [OSC 2 | TUNE 2 + Osc2 Key | MIXER: Sub,
Sub Wave, Noise] and POLY MOD [PM Env, PM Osc 2, Level 2, Sync | TARGETS | TUNE 2]; FILTER
[Filter, Cutoff, Resonance, Morph | Env Amt, Drive, Low Cut, Key Track | FILTER ENV]; AMP [AMP ENV |
VOICE: Mode, Steal, Glide, Bend | LEVEL: Vel Sens, Vel>Filter, Output]; LFO [LFO 1 | LFO 2 |
DELAY: LFO1 Delay] with MOD 1-4, MOD 5-8; DICE. Ensemble is a menu (five choices).

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB (decimals 1) |
| 1 | saw1 | Saw 1 | float | 0..100 | 100 | % |
| 2 | pul1 | Pulse 1 | float | 0..100 | 0 | % |
| 3 | pw1 | PW 1 | float | 5..95 | 50 | % |
| 4 | lvl1 | Level 1 | float | 0..100 | 100 | % |
| 5 | oct1 | Octave 1 | int | -2..2 | 0 |  |
| 6 | semi1 | Semi 1 | int | -12..12 | 0 | st |
| 7 | fine1 | Fine 1 | float | -50..50 | 0 | ct |
| 8 | saw2 | Saw 2 | float | 0..100 | 100 | % |
| 9 | pul2 | Pulse 2 | float | 0..100 | 0 | % |
| 10 | pw2 | PW 2 | float | 5..95 | 50 | % |
| 11 | lvl2 | Level 2 | float | 0..100 | 0 | % |
| 12 | oct2 | Octave 2 | int | -2..2 | 0 |  |
| 13 | semi2 | Semi 2 | int | -12..12 | 0 | st |
| 14 | fine2 | Fine 2 | float | -50..50 | 0 | ct |
| 15 | sync | Sync | bool |  | Off |  |
| 16 | o2key | Osc2 Key | bool |  | On |  |
| 17 | sub | Sub | float | 0..100 | 0 | % |
| 18 | subwave | Sub Wave | choice | Square, Sine | Square |  |
| 19 | noise | Noise | float | 0..100 | 0 | % |
| 20 | pmenv | PM Env | float | -100..100 | 0 | % |
| 21 | pmosc | PM Osc 2 | float | 0..100 | 0 | % |
| 22 | pmpitch | PM>Pitch | bool |  | On |  |
| 23 | pmpw | PM>PW | bool |  | Off |  |
| 24 | pmfilt | PM>Filter | bool |  | Off |  |
| 25 | unison | Unison | int | 1..4 | 1 |  |
| 26 | detune | Detune | float | 0..100 | 16 | ct |
| 27 | spread | Spread | float | 0..100 | 60 | % |
| 28 | drift | Drift | float | 0..100 | 0 | % |
| 29 | vintage | Vintage | float | 0..100 | 0 | % |
| 30 | wobble | Wobble | float | 0..100 | 0 | % |
| 31 | wobsync | Wob Sync | bool |  | Off |  |
| 32 | wobrate | Wob Rate | log | 0.05..10 | 0.6 | Hz (decimals 2) |
| 33 | wobdiv | Wob Div | choice | 1/64 .. 2/1 (17) | 1/1 |  |
| 34 | flutter | Flutter | float | 0..100 | 0 | % |
| 35 | ftype | Filter | choice | LP 24, LP 12, SVF | LP 24 |  |
| 36 | morph | Morph | float | 0..100 | 0 | % |
| 37 | cut | Cutoff | log | 20..20000 | 20000 | Hz |
| 38 | res | Resonance | float | 0..100 | 0 | % |
| 39 | drive | Drive | float | 0..100 | 0 | % |
| 40 | hpf | Low Cut | log | 20..2000 | 20 | Hz |
| 41 | fenv | Env Amt | float | -100..100 | 0 | % |
| 42 | ktrack | Key Track | float | 0..100 | 0 | % |
| 43 | velfilt | Vel>Filter | float | 0..100 | 0 | % |
| 44 | fatk | F Attack | log | 0.5..10000 | 1 | ms (decimals 1) |
| 45 | fdec | F Decay | log | 5..10000 | 600 | ms |
| 46 | fsus | F Sustain | float | 0..100 | 0 | % |
| 47 | frel | F Release | log | 5..20000 | 250 | ms |
| 48 | atk | Attack | log | 0.5..10000 | 2 | ms (decimals 1) |
| 49 | dec | Decay | log | 5..10000 | 1000 | ms |
| 50 | sus | Sustain | float | 0..100 | 100 | % |
| 51 | rel | Release | log | 5..20000 | 250 | ms |
| 52 | velsens | Vel Sens | float | 0..100 | 40 | % |
| 53 | vmode | Mode | choice | Poly, Mono, Legato, Poly 2 | Poly |  |
| 54 | glide | Glide | float | 0..2000 (skew 0.4) | 0 | ms |
| 55 | bend | Bend | int | 0..12 | 2 | st |
| 56 | l1sync | LFO1 Sync | bool |  | Off |  |
| 57 | l1rate | LFO1 Rate | log | 0.02..40 | 5 | Hz (decimals 2) |
| 58 | l1div | LFO1 Div | choice | 1/64 .. 2/1 (17) | 1/8 |  |
| 59 | l1shape | LFO1 Shape | choice | Sine, Triangle, Saw, Square, S&H, Drift | Sine |  |
| 60 | l1delay | LFO1 Delay | float | 0..5000 (skew 0.4) | 0 | ms |
| 61 | l2sync | LFO2 Sync | bool |  | Off |  |
| 62 | l2rate | LFO2 Rate | log | 0.02..40 | 0.15 | Hz (decimals 2) |
| 63 | l2div | LFO2 Div | choice | 1/64 .. 2/1 (17) | 2/1 |  |
| 64 | l2shape | LFO2 Shape | choice | as LFO 1 | Triangle |  |
| 65 | m1src | Mod 1 Src | choice | Off, LFO 1, LFO 2, F Env, Amp Env, Velocity, Key, Wheel, Pressure, Random, Noise, Wander, Jitter | Off |  |
| 66 | m1dst | Mod 1 Dst | choice | Pitch, Pitch 2, PW 1, PW 2, Sub, Noise, Cutoff, Reso, Morph, PolyMod, Drift, Pan, Amp, LFO1 Rate, LFO2 Rate | Pitch |  |
| 67 | m1amt | Mod 1 Amt | float | -100..100 | 0 | % |
| 68 | m2src | Mod 2 Src | choice | as Mod 1 | Off |  |
| 69 | m2dst | Mod 2 Dst | choice | as Mod 1 | Pitch |  |
| 70 | m2amt | Mod 2 Amt | float | -100..100 | 0 | % |
| 71 | m3src | Mod 3 Src | choice | as Mod 1 | Off |  |
| 72 | m3dst | Mod 3 Dst | choice | as Mod 1 | Pitch |  |
| 73 | m3amt | Mod 3 Amt | float | -100..100 | 0 | % |
| 74 | m4src | Mod 4 Src | choice | as Mod 1 | Off |  |
| 75 | m4dst | Mod 4 Dst | choice | as Mod 1 | Pitch |  |
| 76 | m4amt | Mod 4 Amt | float | -100..100 | 0 | % |
| 77 | m5src | Mod 5 Src | choice | as Mod 1 | Off |  |
| 78 | m5dst | Mod 5 Dst | choice | as Mod 1 | Pitch |  |
| 79 | m5amt | Mod 5 Amt | float | -100..100 | 0 | % |
| 80 | m6src | Mod 6 Src | choice | as Mod 1 | Off |  |
| 81 | m6dst | Mod 6 Dst | choice | as Mod 1 | Pitch |  |
| 82 | m6amt | Mod 6 Amt | float | -100..100 | 0 | % |
| 83 | m7src | Mod 7 Src | choice | as Mod 1 | Off |  |
| 84 | m7dst | Mod 7 Dst | choice | as Mod 1 | Pitch |  |
| 85 | m7amt | Mod 7 Amt | float | -100..100 | 0 | % |
| 86 | m8src | Mod 8 Src | choice | as Mod 1 | Off |  |
| 87 | m8dst | Mod 8 Dst | choice | as Mod 1 | Pitch |  |
| 88 | m8amt | Mod 8 Amt | float | -100..100 | 0 | % |
| 89 | ens | Ensemble | choice | Off, I, II, I+II, Drift | Off |  |
| 90 | ensmix | Ens Mix | float | 0..100 | 70 | % |
| 91 | vvoice1 | Viz Voice 1 | viz | 0..1 |  | pitch offset of the voice's first card, 0 idle |
| 92 | vvoice2 | Viz Voice 2 | viz | 0..1 |  | pitch offset of the voice's first card, 0 idle |
| 93 | vvoice3 | Viz Voice 3 | viz | 0..1 |  | pitch offset of the voice's first card, 0 idle |
| 94 | vvoice4 | Viz Voice 4 | viz | 0..1 |  | pitch offset of the voice's first card, 0 idle |
| 95 | vvoice5 | Viz Voice 5 | viz | 0..1 |  | pitch offset of the voice's first card, 0 idle |
| 96 | vvoice6 | Viz Voice 6 | viz | 0..1 |  | pitch offset of the voice's first card, 0 idle |
| 97 | vvoice7 | Viz Voice 7 | viz | 0..1 |  | pitch offset of the voice's first card, 0 idle |
| 98 | vvoice8 | Viz Voice 8 | viz | 0..1 |  | pitch offset of the voice's first card, 0 idle |
| 99 | vlvl | Viz Level | viz | 0..1 |  | output peak, fall 300 ms |
| 100 | steal | Steal | choice | Released, Oldest, Newest, Quietest, Lowest, Highest | Released |  |
| 101 | dice | Dice | bool |  | Off | momentary |
| 102 | dicemode | Dice Mode | choice | All, Sound, Motion, Nudge | All |  |

Programs: Init (program 0, the defaults: Osc 1's saw alone through the open LP 24, nothing
drifting, the ensemble off, 2 ms / 1 s / 100 % / 250 ms), then 127 in eleven blocks: PAD 16,
DRIFT 12, KEYS 12, POLY 12, BRASS 10, STRING 10, BASS 14, LEAD 12, PLUCK 11, TAPE 10, FX 8. Keyed
overrides of the defaults plus matrix slots from Mod 1 (`src/mirage_programs.h`); programs set
parameters 0..90 only, so the Viz values, Steal, Dice and Dice Mode stay. Levels are matched on
the K-weighted loudest 100 ms of chord 48-55-60-64 at velocity 100 (a Mono or Legato program
plays one note of it): the bank spans -1.3 to +0.2 dB around its median, Init +2.7.

Dice: Sound rolls the oscillators (waves, PW, levels, octave, semitones in musical intervals,
fine, Sync, Osc2 Key), sub, noise, Poly Mod, Unison, Detune, Spread, the filter (type, Morph,
cutoff, resonance, drive, Low Cut, Env Amt, Key Track, Vel>Filter), both envelopes, Vel Sens,
Glide, Ensemble, Ens Mix and Vintage (what a voice card is, not what moves it). Motion rolls
Drift, Wobble, Wob Sync / Rate / Div, Flutter, both LFOs and LFO1 Delay, and the eight matrix
slots. Never rolled: Output, Mode, Bend,
Steal, the Viz values, Dice and Dice Mode. After a roll: Saw 1 + Pulse 1 at least 60 (else Saw
1 is 100); Sync off unless Level 2 is 40 or more and Osc 2 tuned above Osc 1; Env Amt never
pulls the cutoff below 400 Hz; each matrix amount capped by route (into Pitch: 8 % from an
envelope, 4 % from Wheel or Pressure, 1 % from an LFO, 0.6 % from Wander or Jitter, 0.3 %
otherwise, Noise included; from Noise elsewhere 10 %; Amp, Sub and Noise 50 %; Cutoff and Reso
40 %; PW 60 %) and the routes into one destination together held to that destination's widest
cap. Nudge keeps the filter type.

Notes (choices made against measurements; numbers in `plugins/Mirage/README.md`):

- Cards, not voices, are the SIMD lanes, and banks of eight run only while busy: eight notes
  of Init are one bank (0.22 %).
- Packed allocation. Cards scattered over the four banks kept every bank busy, so the guard
  could not hold: a new card now takes the lowest bank within the cap, and a dropped copy is
  the one in the highest bank.
- Audio passes. One loop over a bank kept 40 vectors live and spilled; the audio runs in
  passes over a 16-sample buffer (oscillators, high pass, filter, VCA), each a template on what
  is switched on, with the oscillator and filter state in locals.
- Drive is ramped per sample and the Low Cut glided: stepping them per chunk clicked (ratio 6.8).
- Output limiter at 0.75 with a 0.2 ms / 150 ms gain, before the safety clip, as Strata.
- The Ensemble is written for Mirage (not Veil's): two-line BBD sweeps with the 80s polys'
  rates plus a three-line Drift mode.

## Flint (instrument, drum synthesizer)

Eight synthesised drum voices for sound design: Kick, Snare, Clap, Closed Hat, Open Hat, Low
Tom, High Tom and Perc, each a small synth that plays one of four models (analog, FM, physical:
a struck membrane, a bar, a plate, glass; noise sculpting). Vary makes every strike a little
different and Drift lets the whole kit wander out of tune. Nothing is sampled. Eight outputs:
Routing sends every voice to 1-2 or splits them over four stereo pairs.

Signal flow:

```
note on -> voice (note - 36) mod 8 -> its knobs, read at the strike: Model, Tune, Decay, Tone, Shape
  + Drift (each voice's slow random walk) + Vary (a fresh draw per strike) + velocity (level, a little Tone)
  -> the model writes a strike recipe (Hit) -> a fresh slot plays it; the voice's last strike fades in 4 ms
strike: body (Sine with pitch sweep | FM | Modal: up to 8 resonators | Squares: up to 6 band-limited)
  + noise (two-pole filtered; Plain, Bursts or Crackle envelope) + click
  -> post filter (off, LP, HP, BP) -> soft clipper with make-up -> gain
each voice: its two slots -> Level, Pan (equal power, 12 ms glide) -> its output pair (Routing, 20 ms crossfade)
each output pair: DC blocker (5 Hz) -> Tone (tilt) -> Drive (tanh) -> Output -> ceiling (-1 dBFS)
```

- Notes 36..43 play the voices in order; every other note wraps onto the same eight. Drums are
  one-shots: note offs are ignored. A new strike starts in a fresh slot while the voice's last
  one fades out over 4 ms, so a retrigger never clicks. Closed Hat fades the Open Hat out over
  8 ms while Hat Choke is On. Program change, state load, reset and All Notes Off fade every
  strike out over 8 ms. Every fade is heard through a smoothstep (no corner at either end).
- Model, Tune, Decay, Tone and the shape control are latched at the strike: a sounding strike
  never changes, so turning them cannot click. Level and Pan glide over 12 ms; Drive, Tone and
  Output over 20 ms; a Routing change crossfades each voice between pairs over 20 ms.
- Every knob means the same in every model of a voice: Tune is semitones from the voice's base
  pitch (Kick 50 Hz, Snare 180, Clap 1150 (its band), hats 300, Low Tom 98, High Tom 147, Perc
  520); Decay the body's time to -60 dB; Tone dark to bright (a filter, drive, a mallet's
  hardness or an FM index); the shape control is the voice's own character:

| Voice | Shape | Models (0..3) |
|---|---|---|
| Kick | Punch | Analog (a sine falling from (1 + sweep) x f0; Punch is how far and how fast), Hard (a held, driven sine, fast sweep, noisy tick), FM (Tone moves the modulator ratio 0.5..3, Punch the index and sweep), Skin (a struck membrane; Tone the beater, Punch the head's settling drop) |
| Snare | Snap | Analog (two sines and noise wires; Snap is the wires), FM (an inharmonic, clanging body), Skin (a struck head with rattling wires), Crack (a rim's high short modes and a sharp band of noise) |
| Clap | Spread | Analog (four band-passed bursts then a tail; Spread spaces them), Crowd (eight hands, each its own pitch and moment), Foley (a slap into a small woody body; Spread its resonance), Crackle (sparse impulses whose rate falls with the decay) |
| C.Hat, O.Hat | Metal | Analog (six squares at inharmonic ratios and noise through one band; Metal is the squares' share), Noise (a band of noise; Metal its resonance, up to a whistle), FM (a bright inharmonic pair), Plate (a struck plate's modes; Metal spreads them) |
| L.Tom, H.Tom | Bend | Analog (a falling sine and a soft thump), Skin (a membrane), FM (a synth tom, a "pew" at full Bend), Log (a slit drum's tongue, a fifth up) |
| Perc | Ring | Wood (a struck bar; Ring is how long its upper modes last), Cowbell (two squares a near fifth apart through a band), Glass (four beating mode pairs), Zap (a sine diving from far above) |

- Each model's level is trimmed (`modelTrim` in `src/flint_models.h`) so every model of a voice
  is as loud as the voice's target at the defaults (K-weighted, loudest 100 ms of one strike at
  velocity 100): Kick -20, Snare -23, Clap -25, C.Hat -30, O.Hat -27, toms -23, Perc -26 dB.
- **Vary** (per voice), a fresh draw at each strike, at 100 %: +-60 cents, decay x/ 2^0.4,
  Tone +-12 and shape +-10 points, level +-3 dB. **Drift** (global): each voice follows a slow
  random walk (a new target every 0.6 to 1.8 s through two 0.3 s one-poles), at 100 % +-50
  cents, decay x/ 2^0.25 and Tone +-8 points.
- Velocity: gain 1 - Vel Sens x (1 - velocity); Tone + Vel Sens x 0.25 x (velocity - 100/127),
  so a hard hit is a little brighter and velocity 100 is neutral. Level: gain 0.4 l^2 + 0.6 l of
  l = Level / 100; a strike peaks near 0.5 at Level 100 %.
- Routing **All Main** puts every voice on 1-2. **Split**: Kick, Snare, Clap on 1-2; the hats on
  3-4; the toms on 5-6; Perc on 7-8 (the most-played voices stay on the main pair and the
  hats and toms each get a pair for their own mixer channel). numOutputs is 8; a pair the host
  does not give (ctx.numOutputs < 8) falls back to 1-2.
- Output pair stage: Tone tilts around 650 Hz (lows x 2^-t, highs x 2^t, t = Tone / 100: +-6 dB
  at the ends); Drive is tanh(pre x y) with pre = 1 + 8 d^2 and a make-up of
  0.25 / tanh(0.25 pre), crossfaded in over its first 10 %; Output; the ceiling, the set's peak
  rule held by the shape of the clip and not by each kit's level: unity to -1.94 dBFS (0.8), then
  a tanh shoulder that cannot pass -1.0 dBFS (0.891). It costs the bank nothing (median and
  spread the same to 0.1 dB) and holds the sharpest kits at velocity 127, where MICRO Pin Drop
  read -0.02 dBFS before it.
- Visualiser: Viz <voice> is each voice's peak on a -48..0 dB scale, rising at once and falling
  over 250 ms, published at 30 Hz. The skin's scene shows one spark per voice.
- Rendering in runs of up to 64 samples; the modal pitch drop updates every 16. Layers more
  than 100 dB down retire; a strike ends when its fade or all its layers are done.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0.0 | dB |
| 1 | bd_model | Kick Model | choice | Analog, Hard, FM, Skin | Analog |  |
| 2 | bd_tune | Kick Tune | float | -24..24 | 0.0 | st |
| 3 | bd_decay | Kick Decay | log | 10..5000 | 450 | ms |
| 4 | bd_tone | Kick Tone | float | 0..100 | 30 | % |
| 5 | bd_shape | Kick Punch | float | 0..100 | 50 | % |
| 6 | bd_vary | Kick Vary | float | 0..100 | 0 | % |
| 7 | bd_level | Kick Level | float | 0..100 | 80 | % |
| 8 | bd_pan | Kick Pan | float | -100..100 | 0 | % |
| 9 | sd_model | Snare Model | choice | Analog, FM, Skin, Crack | Analog |  |
| 10 | sd_tune | Snare Tune | float | -24..24 | 0.0 | st |
| 11 | sd_decay | Snare Decay | log | 10..5000 | 220 | ms |
| 12 | sd_tone | Snare Tone | float | 0..100 | 50 | % |
| 13 | sd_shape | Snare Snap | float | 0..100 | 55 | % |
| 14 | sd_vary | Snare Vary | float | 0..100 | 0 | % |
| 15 | sd_level | Snare Level | float | 0..100 | 72 | % |
| 16 | sd_pan | Snare Pan | float | -100..100 | 0 | % |
| 17 | cp_model | Clap Model | choice | Analog, Crowd, Foley, Crackle | Analog |  |
| 18 | cp_tune | Clap Tune | float | -24..24 | 0.0 | st |
| 19 | cp_decay | Clap Decay | log | 10..5000 | 280 | ms |
| 20 | cp_tone | Clap Tone | float | 0..100 | 50 | % |
| 21 | cp_shape | Clap Spread | float | 0..100 | 45 | % |
| 22 | cp_vary | Clap Vary | float | 0..100 | 0 | % |
| 23 | cp_level | Clap Level | float | 0..100 | 65 | % |
| 24 | cp_pan | Clap Pan | float | -100..100 | +8 | % |
| 25 | ch_model | C.Hat Model | choice | Analog, Noise, FM, Plate | Analog |  |
| 26 | ch_tune | C.Hat Tune | float | -24..24 | 0.0 | st |
| 27 | ch_decay | C.Hat Decay | log | 10..5000 | 55 | ms |
| 28 | ch_tone | C.Hat Tone | float | 0..100 | 55 | % |
| 29 | ch_shape | C.Hat Metal | float | 0..100 | 60 | % |
| 30 | ch_vary | C.Hat Vary | float | 0..100 | 0 | % |
| 31 | ch_level | C.Hat Level | float | 0..100 | 55 | % |
| 32 | ch_pan | C.Hat Pan | float | -100..100 | -18 | % |
| 33 | oh_model | O.Hat Model | choice | Analog, Noise, FM, Plate | Analog |  |
| 34 | oh_tune | O.Hat Tune | float | -24..24 | 0.0 | st |
| 35 | oh_decay | O.Hat Decay | log | 10..5000 | 420 | ms |
| 36 | oh_tone | O.Hat Tone | float | 0..100 | 55 | % |
| 37 | oh_shape | O.Hat Metal | float | 0..100 | 60 | % |
| 38 | oh_vary | O.Hat Vary | float | 0..100 | 0 | % |
| 39 | oh_level | O.Hat Level | float | 0..100 | 50 | % |
| 40 | oh_pan | O.Hat Pan | float | -100..100 | -18 | % |
| 41 | lt_model | L.Tom Model | choice | Analog, Skin, FM, Log | Analog |  |
| 42 | lt_tune | L.Tom Tune | float | -24..24 | 0.0 | st |
| 43 | lt_decay | L.Tom Decay | log | 10..5000 | 480 | ms |
| 44 | lt_tone | L.Tom Tone | float | 0..100 | 30 | % |
| 45 | lt_shape | L.Tom Bend | float | 0..100 | 35 | % |
| 46 | lt_vary | L.Tom Vary | float | 0..100 | 0 | % |
| 47 | lt_level | L.Tom Level | float | 0..100 | 68 | % |
| 48 | lt_pan | L.Tom Pan | float | -100..100 | -28 | % |
| 49 | ht_model | H.Tom Model | choice | Analog, Skin, FM, Log | Analog |  |
| 50 | ht_tune | H.Tom Tune | float | -24..24 | 0.0 | st |
| 51 | ht_decay | H.Tom Decay | log | 10..5000 | 400 | ms |
| 52 | ht_tone | H.Tom Tone | float | 0..100 | 30 | % |
| 53 | ht_shape | H.Tom Bend | float | 0..100 | 35 | % |
| 54 | ht_vary | H.Tom Vary | float | 0..100 | 0 | % |
| 55 | ht_level | H.Tom Level | float | 0..100 | 68 | % |
| 56 | ht_pan | H.Tom Pan | float | -100..100 | +22 | % |
| 57 | pc_model | Perc Model | choice | Wood, Cowbell, Glass, Zap | Wood |  |
| 58 | pc_tune | Perc Tune | float | -24..24 | 0.0 | st |
| 59 | pc_decay | Perc Decay | log | 10..5000 | 200 | ms |
| 60 | pc_tone | Perc Tone | float | 0..100 | 55 | % |
| 61 | pc_shape | Perc Ring | float | 0..100 | 35 | % |
| 62 | pc_vary | Perc Vary | float | 0..100 | 0 | % |
| 63 | pc_level | Perc Level | float | 0..100 | 60 | % |
| 64 | pc_pan | Perc Pan | float | -100..100 | +35 | % |
| 65 | drift | Drift | float | 0..100 | 0 | % |
| 66 | drive | Drive | float | 0..100 | 0 | % |
| 67 | tone | Tone | float | -100..100 | 0 | % |
| 68 | vel | Vel Sens | float | 0..100 | 50 | % |
| 69 | choke | Hat Choke | bool |  | On |  |
| 70 | vbd | Viz Kick | viz | 0..1 |  | voice peak, -48..0 dB, fall 250 ms |
| 71 | vsd | Viz Snare | viz | 0..1 |  | voice peak, -48..0 dB, fall 250 ms |
| 72 | vcp | Viz Clap | viz | 0..1 |  | voice peak, -48..0 dB, fall 250 ms |
| 73 | vch | Viz C.Hat | viz | 0..1 |  | voice peak, -48..0 dB, fall 250 ms |
| 74 | voh | Viz O.Hat | viz | 0..1 |  | voice peak, -48..0 dB, fall 250 ms |
| 75 | vlt | Viz L.Tom | viz | 0..1 |  | voice peak, -48..0 dB, fall 250 ms |
| 76 | vht | Viz H.Tom | viz | 0..1 |  | voice peak, -48..0 dB, fall 250 ms |
| 77 | vpc | Viz Perc | viz | 0..1 |  | voice peak, -48..0 dB, fall 250 ms |
| 78 | routing | Routing | choice | All Main, Split | All Main |  |
| 79 | dice | Dice | bool |  | Off | momentary |
| 80 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All |  |

**Programs.** Program 0 is Init and equals the defaults (an analog kit, Vary 0, Drift 0). Then
64 kits in eight blocks of eight, `TAG Name`, written in `src/flint_kits.h` as complete rows
(each voice's eight values in a struct, then Output, Drift, Drive, Tone, and Vel Sens and Hat
Choke where they differ): ANALOG (warm analog voices), IDM (crisp FM and physical voices,
detailed and unstable), GLITCH (zaps, crackle, broken FM), EARTH (skins, logs, wood, hands),
METAL (plates, bells, driven FM), DUB (deep, dark, long), MICRO (tiny clicks, ticks and glass),
CINEMA (long, heavy impacts). A program sets parameters 0..69 only, so Routing, the Viz values,
Dice and Dice Mode keep what they were across a program change. Output levels every kit to
Init's loudness over a two-bar groove of every voice (K-weighted power over the loop at
accents 127): the bank spans -0.8 to +0.1 dB around its median, peaks -1.3 dBFS at most (MICRO
Glass Dust).

**Dice.** Sound rolls each voice's Model (any of four), Tune and Decay inside that voice's
territory (Tune: Kick -7..7, Snare -7..9, Clap -9..9, hats -12..12, toms -9..9, Perc -12..12
st; Decay, log: Kick 150-1400, Snare 90-500, Clap 120-900, C.Hat 25-160, O.Hat 220-1400, L.Tom
180-1200, H.Tom 150-900, Perc 50-900 ms), Tone 15-85, the shape control 10-90, Pan (Clap +-25,
C.Hat +-35, toms +-40, Perc +-50; Kick, Snare and O.Hat are not rolled), Drive 5-50 (0 two
times in five) and Tone -40..40 (0 three times in ten). After a Sound roll the kit stays a kit:
O.Hat Decay at least twice C.Hat Decay, O.Hat Pan equal to C.Hat Pan, and the low tom at least
three semitones under the high tom whatever their models (Log sounds a fifth up). Motion rolls
each voice's Vary 5-60 (0 three times in twenty) and Drift 5-60 (0 one time in five). All rolls
both; Nudge moves every Sound and Motion value at most a tenth of its range and changes a
Model one time in five. Never rolled: Output, the eight Levels (trims), Vel Sens, Hat Choke,
Routing, the Viz values, Dice and Dice Mode.

## Loom (instrument, creative sampler)

One sample (a factory source or any WAV on the MPC's drives) woven into playable sound by three
engines, chosen per program. **Tape** plays it as tape: varispeed, one loop per held note,
each loop a little longer or shorter than the last so a chord drifts in and out of phase, worn
pass by pass and fed back into itself. **Smear** freezes it into a spectral pad, rendered on
the loader thread and played back x2..x100 slower. **Mosaic** rebuilds it from its own
fragments, chosen by likeness. The shell (voices, browser, region, filter, amp, LFO, Dice)
follows Plume and Strata.

Signal flow per voice (8 voices, one per held note): the engine reads the source at the
voice's speed (note - root + Transpose + Tune + Bend + Glide + Drift + LFO>Pitch, as source
samples per output sample) -> on an engine change the old engine fades out while the new one
fades in (40 ms, constant power) -> stereo SVF, LP / BP / HP crossfaded, cutoff + Env Amt x
envelope + LFO>Cutoff x LFO -> amp ADSR x velocity -> voices summed -> Output -> safety soft
clip (only in a block whose peak passes 0.8). Rendering runs in chunks of at most 32 samples
(also split at MIDI events); the LFO and each voice's speed step once per chunk, the filter's
coefficients every 16 samples, the envelope per sample. No transcendental call runs per sample.

- Sources: Plume's 8 factory WAVs (`Content/Sources/`, the same files, pitched at 130.81 Hz =
  MIDI 48, so factory sources use root 48 and a File root 60) and File (any WAV picked with the
  browser, `src/Browser.h`, read on the loader thread, at most 60 s and 2.88 M frames, mixed to
  mono, stored int16 at full, half and quarter rate for pitched-up reads). File with nothing
  loaded plays Aurora. A file swapped under held notes drains: the voices finish on it, then
  the loader frees it. Each source also carries Mosaic's analysis (below), made when it loads.
- Region: Start, End, Loop Start, Loop End as Plume (fractions of the source, End below Start
  swaps them, the region at least 256 samples, the loop clamped into it and at least 512
  samples), each gliding 30 ms to its knob.
- Tape (`src/Engines.h`): a read head from Start (End with Reverse) into the voice's own loop,
  Loop Start..Loop End stretched by 1 + Phase x 25 % x d, where d (-1..1) comes from a
  low-discrepancy sequence per note, so no two loops of a chord match; LFO>Pos slides the loop
  by up to half the region, latched at each pass. Every jump (the loop's seam, a source or
  rate-level change, a retrigger) is a crossfade: the head playing goes on as a ghost and fades
  while the new one fades in, up to three ghosts at once. Reverse turns the head round through a
  stop over 160 ms. Wow (+-1.2 % speed at 0.35..0.8 Hz) and Flutter (+-0.25 % at 5.5..9 Hz with noise),
  each voice its own rates and phases. After the heads, per sample: Overdub, a per-voice int16
  delay line one loop long (2^19 samples, 11.9 s at 44.1 kHz) whose output is mixed back into
  its input at Overdub x 0.97 through a soft clipper; when the loop's length jumps by more than
  3 % (a new note's pitch, a region move) the overdub fades out, the delay moves while it is
  silent and fades back in after one fresh pass, so it never sweeps. Wear: each pass multiplies
  (1 - generation) by (1 - 0.3 x Wear); the wear chain plays 1 - (1 - 0.4 x Age)(1 -
  generation), gliding 300 ms: a 12 dB/oct low pass from 18 kHz (new) to 560 Hz (worn out),
  drive 1 + 3 x wear into a soft saturator, hiss 0.0012 x Age + 0.004 x wear x Age. Age leaves
  dropouts in tape time: each pass may add one (probability Age x (0.25 + 0.75 x wear), at most
  6) of 8..38 ms at depth 0.3..0.8, and deepens the others by 0.08 x Age (at most 0.95). Then
  Width's equal-power pan (per note from a golden-ratio sequence, x Width).
- Smear (`src/Smear.h`): Paulstretch keeps a windowed frame's magnitudes and scatters its
  phases. Loom renders one frozen loop per frame instead of the stretched audio: one frame per
  4096 samples of the region (at most 96, 5.5 MB), each a 16384-point Hann magnitude spectrum
  with random phases turned back into a 16384-sample loop that is seamless (an inverse FFT is
  periodic), plus its lower half and quarter as 8192- and 4096-sample loops for pitched-up
  grains; int16 with a gain per frame. Blur averages each frame's power spectrum with its
  neighbours' within Blur x 1.5 s of source either side (Hann weights). The bank depends on the
  source, the region and Blur (in 5 % steps), never on Stretch: the loader thread renders a new
  bank in the background (Status `Weaving N %`) while the old one plays, and the grains move to
  the new one as they end, so a change is a crossfade. Playback: two overlapping grains per
  voice (186 ms sine windows, constant power) read the frame nearest the voice's position,
  which moves through the region at 1/Stretch of real time from Start + Scan x the region;
  Shimmer is the chance a grain plays an octave up; the right channel reads its own offset.
  With no bank yet the grains read the source itself round the position.
- Mosaic: each source is analysed once (512-point Hann spectra per hop: energy, brightness as
  the spectral centroid in octaves from 1 kHz, tonality as 1 - spectral flatness over 86 Hz..5
  kHz, and onsets from the spectral flux; prefix sums, so any fragment's means cost O(1)). The
  region is cut into slots of Fragment (Slice Grid) or snapped to the nearest onsets (Slice
  Onset). A guide steps through the slots at the voice's speed; each slot plays the fragment
  chosen among the slot itself and 12 random others by the distance of their (loudness,
  brightness, tonality), each feature over its spread in the source: the one nearest Match x
  the largest distance, so Match 0 plays the source as it is and 100 the most different
  fragment. Wander moves that aim +-50 % on a slow random curve (a new point every 1.5..3.5 s),
  folded back at 0 and 100; Shuffle is the chance a slot takes a random candidate; Drift adds
  up to +-12 ms of timing slop. Fragments crossfade over up to 12 ms, in gain when one follows on
  from the last (the same audio), in power otherwise; a note's first fragment starts on its slot
  with no pre-roll.
- Engine change: every sounding voice starts the new engine where it is and crossfades over 40
  ms. Source change: Tape heads crossfade, Smear grains move as they end, Mosaic cuts to the new
  source with a fragment crossfade (up to 12 ms).
- Polyphony 8 through `peacock::Voices<8>` with Steal (default Released: a held key is never
  cut). A stolen voice crossfades its engine to the new note and its envelope retriggers from
  where it is. A cut voice fades out over 8 ms on a smoothstep (its slope starts and ends at 0).
  Mode Poly, Poly 2, Mono, Legato: Mono and Legato play voice 0 from a stack of held keys
  (last-note priority), Poly 2 steals the voice a note already sounds on when that note is
  struck again, so a repeat takes over instead of stacking. Glide 0..2 s, Bend 0..12 st.
- Filter: TPT SVF, cutoff 40 Hz..18 kHz from a table, Env Amt +-4 octaves, LFO>Cutoff +-3
  octaves, Resonance to k = 0.2 (Q about 5); Cutoff, Resonance, Env Amt and the three LFO depths glide 20
  ms, a filter type change crossfades over about 9 ms (per sample). Sustain glides (20 ms per
  100 %) so a jump in it does not click.
- LFO (Strata's): Sine, Triangle, Saw, Square, S&H, Drift (a cubic through a new random point
  every cycle), free at LFO Rate or at LFO Div of the host tempo, locked to the song position
  while the transport plays (about 7 ms behind it, one chunk and the 1.5 ms smoothing); a 1.5
  ms one-pole on its output so an edge never steps a pitch or a filter. LFO>Pitch +-12 st,
  LFO>Cutoff +-3 octaves, LFO>Pos +-50 % of the region.
- Drift: each voice's pitch wanders +-35 cents at 100 % on a slow random curve (1.5..3.5 s per
  point); in Mosaic also the timing slop above.
- Program change or state load: held notes fade out over 8 ms on the old sound (the settings
  and MIDI are held back until the fade ends, at most 8 ms and the rest of that block), then the
  new program starts as it is: the glides, the region and the LFO snap, so a program selected
  plays sample for sample what the same values set by name play.
- Visualiser: Viz Pos, the newest voice's play position (0..1 of the source; the region's start
  with no voice); Viz Level, the output peak; Viz Engine, the engine / 2 (0, 0.5, 1); Viz Voice
  1..8, (1 + 31 x position) / 32 while the voice sounds and is not being cut, else 0 (so a
  sounding voice is never 0 and the skin's 33-frame strip shows it in frames 1..32).

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB (decimals 1) |
| 1 | eng | Engine | choice | Tape, Smear, Mosaic | Tape | |
| 2 | src | Source | choice | Aurora, Glass, Strings, Mallets, Breath, Drone, Pulse, Metal, File | Aurora | |
| 3 | phase | Phase | float | 0..100 | 0 | % (each note's loop up to 25 % longer or shorter) |
| 4 | wear | Wear | float | 0..100 | 0 | % (generation loss per pass) |
| 5 | age | Age | float | 0..100 | 0 | % (dropouts, hiss, a worn start) |
| 6 | odub | Overdub | float | 0..100 | 0 | % (feedback x 0.97, soft clipped) |
| 7 | wow | Wow | float | 0..100 | 0 | % (100 % = +-1.2 % speed) |
| 8 | flut | Flutter | float | 0..100 | 0 | % (100 % = +-0.25 % speed) |
| 9 | rev | Reverse | bool | | Off | |
| 10 | strch | Stretch | log | 2..100 | 10 | x (decimals 1; playback, not rendered) |
| 11 | scan | Scan | float | 0..100 | 0 | % of the region where Smear starts |
| 12 | blur | Blur | float | 0..100 | 20 | % (spectra averaged over Blur x 1.5 s either side; re-renders) |
| 13 | shim | Shimmer | float | 0..100 | 0 | % (chance a grain plays an octave up) |
| 14 | match | Match | float | 0..100 | 25 | % (0 the slot itself, 100 the most different fragment) |
| 15 | frag | Fragment | log | 20..1000 | 120 | ms |
| 16 | slice | Slice | choice | Grid, Onset | Onset | |
| 17 | shuf | Shuffle | float | 0..100 | 0 | % (chance of a random candidate) |
| 18 | wandr | Wander | float | 0..100 | 0 | % (Match's aim moves +-50 % at 100 %) |
| 19 | trans | Transpose | int | -24..24 | 0 | st |
| 20 | tune | Tune | float | -100..100 | 0 | ct |
| 21 | ktrk | Key Track | bool | | On | |
| 22 | drift | Drift | float | 0..100 | 0 | % (+-35 ct per voice; Mosaic +-12 ms slop) |
| 23 | width | Width | float | 0..100 | 50 | % |
| 24 | cut | Cutoff | log | 40..18000 | 18000 | Hz |
| 25 | res | Resonance | float | 0..100 | 0 | % |
| 26 | fmode | Filter | choice | LP, BP, HP | LP | |
| 27 | fenv | Env Amt | float | -100..100 | 0 | % (+-4 octaves) |
| 28 | atk | Attack | log | 1..10000 | 5 | ms |
| 29 | dec | Decay | log | 5..10000 | 1000 | ms |
| 30 | sus | Sustain | float | 0..100 | 100 | % |
| 31 | rel | Release | log | 5..20000 | 300 | ms |
| 32 | vel | Vel Sens | float | 0..100 | 60 | % |
| 33 | vmode | Mode | choice | Poly, Mono, Legato, Poly 2 | Poly | |
| 34 | glide | Glide | float skew 0.4 | 0..2000 | 0 | ms |
| 35 | bend | Bend | int | 0..12 | 2 | st |
| 36 | lsync | LFO Sync | bool | | Off | |
| 37 | lrate | LFO Rate | log | 0.02..20 | 1 | Hz (decimals 2) |
| 38 | ldiv | LFO Div | choice | `divisionNames()` | 1/4 | |
| 39 | lshape | LFO Shape | choice | Sine, Triangle, Saw, Square, S&H, Drift | Sine | |
| 40 | l2pit | LFO>Pitch | float | -12..12 | 0 | st (decimals 2) |
| 41 | l2cut | LFO>Cutoff | float | -100..100 | 0 | % (+-3 octaves) |
| 42 | l2pos | LFO>Pos | float | -100..100 | 0 | % (+-50 % of the region) |
| 43 | start | Start | float | 0..100 | 0 | % of the source (decimals 1) |
| 44 | end | End | float | 0..100 | 100 | % of the source (decimals 1) |
| 45 | lstart | Loop Start | float | 0..100 | 0 | % of the source (decimals 1) |
| 46 | lend | Loop End | float | 0..100 | 100 | % of the source (decimals 1) |
| 47 | vpos | Viz Pos | viz | 0..1 | | newest voice's position in the source, direct |
| 48 | vlvl | Viz Level | viz | 0..1 | | output peak, `levelToUnit`, fall 300 ms |
| 49 | veng | Viz Engine | viz | 0..1 | | engine / 2, direct |
| 50-57 | vv1..vv8 | Viz Voice 1..8 | viz | 0..1 | | (1 + 31 x position) / 32 while sounding, else 0 |
| 58 | brws | Browse | float | 0..1 | 0 | browser cursor across the folder; text = entry |
| 59 | open | Open | bool | | Off | momentary: enter folder or load WAV |
| 60 | back | Back | bool | | Off | momentary: folder up |
| 61-67 | row1..row7 | Row 1..7 | viz | | | text: entries at cursor -3..+3 |
| 68 | file | File | viz | | | text: loaded file or `none` |
| 69 | stat | Status | viz | | | text: loader status, or `Weaving N %` while Smear renders |
| 70-101 | wav1..wav32 | Wave 1..32 | viz | 0..1 | | peaks of the playing source |
| 102 | fold | Folder | viz | | | text: folder path below `/media` |
| 103 | steal | Steal | choice | `peacock::stealLabels()` | Released | |
| 104 | dice | Dice | bool | | Off | momentary |
| 105 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

The region sits with the sound parameters (before the Viz parameters), unlike Plume, so a
program sets its engine, source and region together; programs set parameters 0..46 and leave
the browser, Steal, Dice and Dice Mode alone (the SDK sets a prefix of the list). The browser
parameters are described in `plugins/Plume/README.md` and work the same. The Engine control on
the TAPE, SMEAR and MOSAIC pages is the same parameter.

Programs: Init (the defaults: Tape, Aurora as recorded, the whole source as one plain loop,
nothing worn, the low pass open at 18 kHz, Attack 5 ms, Sustain 100 %, Release 300 ms), then 80
in eight blocks of 10: TAPE (phasing loops), HAZE (Tape with overdub, wear and age), SMEAR
(still spectra), PAD (held chords on any engine), MOSAIC (re-weaves), TEXTURE (beds and
grains), KEYS (played, velocity on), FX (reverse, far transposes, scanned and gated). Keyed
overrides of the defaults; each program sets the source and the region it needs. Output levels
the bank on the loudest 100 ms of a K-weighted 4-note chord: every program within 1 dB of Init
unless 8 notes at velocity 127 would then come within 1 dB of full scale, so the bank spans
-3.3..+0.3 dB around its median (the plucks lowest), and the loudest peak of any program with
8 notes at velocity 127 is -1.0 dBFS.

Dice: Sound rolls Phase 0..70 (0 a quarter of the time), Wear 0..70 (0 35 %), Age 0..60 (0
half), Overdub 20..85 (0 half), Reverse (one in five), Stretch x3..x60 log, Scan, Blur 0..80,
Shimmer 10..45 (0 60 %), Match 0..90, Fragment 40..400 ms log, Slice (Onset two in three),
Width 20..100, Cutoff 400 Hz..18 kHz log, Resonance 0..50, Filter (LP four in six), Env Amt
-20..50 (0 half), Attack 2 ms..1.5 s, Decay 0.2..5 s, Sustain 50..100, Release 0.15..6 s, Vel
Sens 20..80, Glide 10..250 ms (0 80 %). Motion rolls Wow
5..50 (0 40 %), Flutter 5..40 (0 half), Shuffle 5..60 (0 half), Wander 10..70 (0 40 %), Drift
5..50 (0 40 %), the LFO (Sync one in three, Rate 0.05..6 Hz log, Div 1/16..2/1, Shape, Drift
twice as likely) and its depths (Pitch +-0.5 st, 0 70 %; Cutoff +-40, 0 half; Pos +-30, 0 60 %).
A roll moves the shared parameters and only the block of the engine playing. Never rolled:
Output, Engine, Source, Transpose, Key Track, Mode, Bend, Tune, the region, the browser, Steal,
Dice Mode.
After a roll the filter's whole sweep stays in a band per type (LP never under 1200 Hz, BP
400..1200 Hz, HP 40..300 Hz; Env Amt shrinks first, then the LFO depth, then LP), as Plume.
Nudge moves every rolled parameter a small step from where it is (a tenth of its range either
way, a choice one time in five, never the filter type). In the checks, 8 rolls per mode on each
engine are finite, distinct, peak at -2.6 dBFS at most and none is quieter than -24.8 dBFS RMS.
Tests: `tests/check.py` with `tests/loom_host.cpp` and `tests/smear_bench.cpp`.

## Ember (instrument, monophonic analog synth)

One voice, played like a classic mono synth: three oscillators that morph through Sine, Tri,
Saw and Pulse, Osc 2 hard-synced to Osc 1, Osc 3 as an audio-rate or sub-audio modulator, noise,
and the old trick of feeding the output back into the mixer, into a Ladder, SVF or Scream
filter, everything from the oscillators to the VCA at 2x (88.2 kHz). Drift, Detune and Wobble
are first-class controls: the instability is the point. No sequencer and no arpeggiator. Built
on `shared/peacock/analog.h` (the oscillators, the three filters, the 2x downsampler, drift and
the RC envelopes), so its Ladder is the same as Mirage's and Tide's.

Signal flow (one voice; the oscillators, FM 3>1, the filter, the VCA and the loop per sample
at 2x; Osc 3's pitch, wave and cutoff routings and the noise once per output sample):

```
Osc 3 (Lo: 7 octaves down; Key off: C4) ──┬─> Osc3>Pitch (Osc 1 and 2, exponential), FM 3>1
                                          │   (Osc 1, linear), Osc3>Wave (Osc 1 and 2),
                                          │   Osc3>Cutoff, all at audio rate
Osc 1, Osc 2 (Sync 2>1), Osc 3, Noise ────┴─> mixer (+ Feedback) ─> Ladder / SVF / Scream
   (crossfaded 20 ms) ─> VCA (amp envelope, 1.5 ms slew) ─> [Feedback tap: 20 Hz high pass,
   soft clip, back into the mixer one sample later] ─> x velocity x accent x feedback make-up
   ─> 2x down ─> DC blocker (5 Hz) ─> Output - 6.5 dB ─> limiter (0.75) ─> safety clip ─> both channels
```

- Oscillators (`an::Osc`, 4-point polyBLEP and polyBLAMP, hard sync corrected): Wave 0..100
  morphs Sine (0) - Tri (33) - Saw (67) - Pulse (100), each anchor a flat zone 1.5 % either
  side so a knob that reads "Saw" plays a pure saw; each wave is scaled to the saw's RMS and the
  saw is read falling so its fundamental is in phase with the sine's and the square's: the morph
  keeps its loudness (within -0.3..+0.1 dB) and never cancels the fundamental. PW 5..95 % shapes
  the pulse (and any morph that has pulse in it). Octave 32'..2', Semi ±12, Fine ±50 ct.
- Sync 2>1 resets Osc 2 on Osc 1's wrap. Env>Pitch 2 (±48 st) sends the filter envelope to
  Osc 2's pitch alone: synced, that is the classic sync sweep (the pitch stays on Osc 1, the
  timbre tears); unsynced, Osc 2 on its own makes zaps and drums.
- Osc 3: Lo drops it seven octaves (8' C4 = 2.04 Hz) to an LFO range; Key off holds it at C4
  plus its own tuning. Osc3>Pitch 0..24 st (skewed: fine at the bottom) moves Osc 1 and 2,
  Osc3>Cutoff ±100 % = ±4 octaves, Osc3>Wave 0..100 % = ±1.5 wave steps on Osc 1 and 2, FM 3>1
  linear FM of Osc 1 at index 1 (inc x (1 + Osc 3), never below 0: the core runs forward only).
  FM runs at 2x; the pitch, wave and cutoff routings follow Osc 3 once per output sample, so the
  filter's coefficients serve both 2x samples.
  Osc 3 modulates through unit weights, so its depth does not depend on its wave or level;
  Level 3 is only what is heard.
- Noise: white (xorshift) or pink (Paul Kellet's economy filter, within 0.5 dB of -3 dB/oct),
  both at the same RMS.
- Feedback: the VCA's output through a 20 Hz one-pole high pass and the core's cubic knee
  (`an::knee`, limit 2: unity gain when small, flat at 2) back into the mixer one sample later
  (11 us), small-signal loop gain 0.95 x Feedback divided by the filter's drive passband gain,
  so the loop does not grow with Drive. The knee rather than tanh: the tap sits on the filter's
  sample-to-sample path, where tanh's divide cost a sixth of the worst case's CPU (a tap two
  samples late was cheap too, but whistled near 20 kHz at high cutoff and resonance). The tap
  is after the amp envelope, so the loop dies with the note; velocity, accent and the make-up
  1 / (1 + 1.5 Feedback) come after the tap (Feedback 100 % is +3.1 dB on a saw, not +11).
- Filter: Ladder (4-pole, bass compensation 0.5), SVF (2-pole state variable) and Scream (two
  one-poles with diode-clipped feedback) from the shared core, with its Cutoff, Resonance
  and Drive (x1..x16 into the
  nonlinearity with a make-up). A model change crossfades over 20 ms; a model fading in starts
  from rest. Cutoff in octaves: Cutoff + Key Track (0..100 % of the key from C4) + Env Amt
  (±100 % = ±5 octaves at full envelope, scaled by Vel>Filter: velocity 0 at 100 % takes it
  all away) + the accent sweep (3 octaves at Accent 100 %) + LFO>Cutoff and the wheel (±4
  octaves) + drift (±0.2 octave), clamped to 8 Hz..46 kHz before the core's own clamp.
- Envelopes: filter and amp ADSR with RC curves (`an::Env`), stepped every 16 samples. A
  retrigger restarts the attack from the current level. The VCA follows the amp envelope
  through a 1.5 ms one-pole, which rounds a fast attack's corners so a retrigger does not tick.
  Vel Sens 0..100 % scales the level (100 %: velocity 0 is silent).
- Accent: a note at or above Accent Vel (default 100) is accented: 1 + 0.6 Accent louder
  (+4.1 dB at 100 %) and the filter swept by a pulse that decays in 180 ms, charged through a
  25 ms one-pole, so quick accents build up: a run of them sweeps higher than one alone.
- Play: one voice. Legato on: a key pressed while another is held changes the pitch without
  retriggering. Priority Last, Low or High picks the key that sounds; releasing it returns to
  the held key with priority, without retriggering. Glide 0..2000 ms (95 % of the way in its
  time), Glide Auto: only between overlapping keys. Bend 0..12 st. The mod wheel goes to
  vibrato (5.5 Hz, ±1 st at Wheel Amt 100 %) or cutoff (±4 octaves). Sustain pedal (CC 64), All
  Notes Off (CC 123) releases, All Sound Off (CC 120) fades in 8 ms.
- Instability: Drift 100 % wanders each oscillator ±25 ct on its own path (`an::Drift` at
  0.31, 0.23 and 0.41 Hz), the cutoff ±0.2 octave and the pulse widths ±5 %. Detune moves Osc 2
  up and Osc 3 down by its cents. Wobble: one slow pitch swing for all three oscillators (worn
  tape, a warped record), ±50 ct at 100 %, at Wobble Rate, its speed wandering 30 % and its depth
  25 % so no two cycles match.
- LFO: Sine, Triangle, Saw, Square, S&H and Drift (smooth random), free at LFO Rate or synced to
  LFO Div (locked to the song position while the transport runs), through a 1.5 ms one-pole so a
  square never steps. Depths: LFO>Pitch ±12 st (bipolar, as Glass's and Loom's), LFO>Cutoff
  ±4 octaves, LFO>PW ±45 %.
- Smoothing: every panel value glides through a 10 ms one-pole, stepped every 16 samples and
  ramped per sample across them; velocity and accent level 5 ms; Sync 2>1 and Osc 3's Lo and
  Key fade out, switch and fade in over 4 ms; Output 20 ms. A program change or All Sound Off
  fades the note over 8 ms (smoothstep), then the smoothing snaps to the new values (Output
  glides its 20 ms, since the fade ends mid-block); the output gain sits before the
  downsampler, with the VCA, so a gain coming back after a fade lets nothing old through.
- Output stage: voice x 0.5, DC blocker at 5 Hz, Output - 6.5 dB, a peak limiter at 0.75
  (0.2 ms down, 150 ms back) that catches a hot patch before the safety clip (untouched below
  0.8, a knee towards 1.0 above). The -6.5 dB is the set's level, the same for every program and
  not a parameter (Output still reads what the panel shows): on the set's shared phrase one
  voice played 7.5 LU over the other instruments' bank median. Init's saw peaks near -16.1 dBFS
  on C3. Latency about 14.5 samples at 44.1 kHz
  (the downsampler's 13.5, the oscillators' 1).
- Visualiser: Viz Level (output peak, levelToUnit, fall 300 ms), Viz Heat (how hot the coal
  glows: the amp envelope x (0.18 + 0.5 cutoff + 0.3 Drive + 0.25 Feedback + 0.1 Resonance),
  fall 120 ms), Viz Cutoff (the cutoff with its modulation, log 20 Hz..20 kHz onto 0..1),
  Viz Osc 1-3 (the amp envelope x each oscillator's level; Osc 3's is the larger of its level
  and its strongest routing, fall 120 ms). The scene is an ember: a coal whose seams glow with
  Heat and throw sparks, the filter's slope at the cutoff, three small coals for the oscillators.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB (decimals 1) |
| 1 | o1wave | Wave 1 | float | 0..100 | 66.67 (Saw) | Sine 0, Tri 33, Saw 67, Pulse 100, morphed between |
| 2 | o1oct | Octave 1 | choice | 32', 16', 8', 4', 2' | 8' | |
| 3 | o1semi | Semi 1 | int | -12..12 | 0 | st |
| 4 | o1fine | Fine 1 | float | -50..50 | 0 | ct |
| 5 | o1pw | PW 1 | float | 5..95 | 50 | % |
| 6 | o1lvl | Level 1 | float | 0..100 | 80 | % |
| 7-12 | o2wave .. o2lvl | Wave 2 .. Level 2 | | as Osc 1 | Saw, 8', 0, 0, 50, 0 | |
| 13-18 | o3wave .. o3lvl | Wave 3 .. Level 3 | | as Osc 1 | Tri, 8', 0, 0, 50, 0 | |
| 19 | sync | Sync 2>1 | bool | | Off | Osc 2 hard-synced to Osc 1 |
| 20 | envp2 | Env>Pitch 2 | float | -48..48 | 0 | st (decimals 1; the filter envelope into Osc 2's pitch) |
| 21 | fm31 | FM 3>1 | float | 0..100 | 0 | % (linear, index 1 at 100) |
| 22 | o3lo | Osc3 Lo | bool | | Off | (seven octaves down) |
| 23 | o3key | Osc3 Key | bool | | On | (Off: C4 whatever the key) |
| 24 | o3pit | Osc3>Pitch | float | 0..24 | 0 | st (decimals 2, skew 0.35; Osc 1 and 2) |
| 25 | o3cut | Osc3>Cutoff | float | -100..100 | 0 | % (100 = ±4 octaves) |
| 26 | o3wav | Osc3>Wave | float | 0..100 | 0 | % (100 = ±1.5 wave steps) |
| 27 | noise | Noise | float | 0..100 | 0 | % |
| 28 | ncol | Noise Color | choice | White, Pink | White | |
| 29 | fb | Feedback | float | 0..100 | 0 | % (loop gain 0.95 at 100) |
| 30 | drift | Drift | float | 0..100 | 0 | % (100 = ±25 ct, ±0.2 oct cutoff, ±5 % PW) |
| 31 | detune | Detune | float | 0..50 | 0 | ct (decimals 1; Osc 2 up, Osc 3 down) |
| 32 | wobble | Wobble | float | 0..100 | 0 | % (100 = ±50 ct) |
| 33 | wobrate | Wobble Rate | log | 0.05..8 | 0.5 | Hz (decimals 2) |
| 34 | filter | Filter | choice | Ladder, SVF, Scream | Ladder | |
| 35 | cut | Cutoff | log | 20..20000 | 1600 | Hz |
| 36 | res | Resonance | float | 0..100 | 15 | % |
| 37 | drive | Drive | float | 0..100 | 0 | % |
| 38 | fenv | Env Amt | float | -100..100 | 0 | % (100 = +5 octaves) |
| 39 | ktrk | Key Track | float | 0..100 | 50 | % |
| 40 | fvel | Vel>Filter | float | 0..100 | 0 | % |
| 41 | fatk | F Attack | log | 0.5..10000 | 1 | ms (decimals 1) |
| 42 | fdec | F Decay | log | 5..10000 | 600 | ms |
| 43 | fsus | F Sustain | float | 0..100 | 0 | % |
| 44 | frel | F Release | log | 5..20000 | 250 | ms |
| 45 | aatk | Attack | log | 0.5..10000 | 2 | ms (decimals 1) |
| 46 | adec | Decay | log | 5..10000 | 1000 | ms |
| 47 | asus | Sustain | float | 0..100 | 100 | % |
| 48 | arel | Release | log | 5..20000 | 150 | ms |
| 49 | vel | Vel Sens | float | 0..100 | 30 | % |
| 50 | accent | Accent | float | 0..100 | 0 | % (100 = +4.1 dB and a 3-octave sweep) |
| 51 | accvel | Accent Vel | int | 1..127 | 100 | (velocity at which a note is accented) |
| 52 | legato | Legato | bool | | Off | |
| 53 | prio | Priority | choice | Last, Low, High | Last | |
| 54 | glide | Glide | float | 0..2000 | 0 | ms (skew 0.4) |
| 55 | gauto | Glide Auto | bool | | Off | (glide only between overlapping keys) |
| 56 | bend | Bend | int | 0..12 | 2 | st |
| 57 | wdest | Wheel Dest | choice | Vibrato, Cutoff | Vibrato | |
| 58 | wamt | Wheel Amt | float | 0..100 | 50 | % (100 = ±1 st vibrato or ±4 octaves) |
| 59 | lsync | LFO Sync | bool | | Off | |
| 60 | lrate | LFO Rate | log | 0.02..40 | 5 | Hz (decimals 2) |
| 61 | ldiv | LFO Div | choice | 1/64 .. 2/1 (the SDK's divisions) | 1/8 | |
| 62 | lshape | LFO Shape | choice | Sine, Triangle, Saw, Square, S&H, Drift | Sine | |
| 63 | lpitch | LFO>Pitch | float | -12..12 | 0 | st (decimals 2) |
| 64 | lcut | LFO>Cutoff | float | -100..100 | 0 | % (100 = ±4 octaves) |
| 65 | lpw | LFO>PW | float | 0..100 | 0 | % (100 = ±45 % width) |
| 66 | vlvl | Viz Level | viz | 0..1 | | output peak, levelToUnit, fall 300 ms |
| 67 | vheat | Viz Heat | viz | 0..1 | | amp envelope x heat, fall 120 ms |
| 68 | vcut | Viz Cutoff | viz | 0..1 | | log cutoff with modulation |
| 69 | vosc1 | Viz Osc 1 | viz | 0..1 | | amp envelope x Level 1, fall 120 ms |
| 70 | vosc2 | Viz Osc 2 | viz | 0..1 | | amp envelope x Level 2 |
| 71 | vosc3 | Viz Osc 3 | viz | 0..1 | | amp envelope x Osc 3's strongest use |
| 72 | dice | Dice | bool | | Off | momentary |
| 73 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

No Knob FX mapping: Ember is an instrument, and the MPC Sample loads only effects.

Programs: Init (the defaults: Osc 1 a saw at Level 80 into the Ladder at 1.6 kHz, Resonance
15 %, Key Track 50 %, nothing modulated, Osc 2 and 3 silent; amp 2 ms / 1 s / 100 % / 150 ms),
then 127 in nine blocks: BASS 20, SUB 10, ACID 16 (Legato, Glide Auto and Accent: play them
with velocity 100 and above to accent), LEAD 20, SYNC 12 (Osc 2 synced, swept by Env>Pitch 2),
DRONE 12 (slow attacks, Osc 3 at Lo, drift), GROWL 14 (driven, Osc 3 into the cutoff at audio
rate, feedback), PERC 11 (Osc 2 alone, Env>Pitch 2 for toms, kicks and zaps; FM ticks;
resonant pings), FX 12. Keyed overrides of the defaults in `src/ember_programs.h`; each row
starts with its Output, which `tests/level_bank.py` writes: every program is measured at
Output 0 (the louder of the K-weighted loudest 400 ms of a bass line and of a held C3) and set
to the bank's median in 0.5 dB steps; the output stage's -6.5 dB then moves the whole bank
alike (on the set's phrase Init reads -20.4 LUFS and the bank -19.9, against the set's -18.1
and -20.9). Programs stop before the Viz parameters, so they keep Dice Mode.

Dice: Sound rolls the three oscillators (Wave on the knob, resting on Saw, Tri for Osc 3,
35 % of the time; Octave from a per-oscillator list centred on 16' and 8'; Semi of Osc 2 and 3
in musical intervals; Fine ±5 ct on Osc 1, ±15 on 2 and 3; PW 15..85; Level 1 55..90, Level 2
and 3 20..80 or off 30 and 55 % of the time), Sync (one in four), Env>Pitch 2 -12..36 (0 70 %),
FM 3>1 5..60 (0 75 %), Osc3 Lo (one in five), Osc3 Key (Off one in four), Noise 2..30 (0 65 %)
and its colour, Feedback 5..70 (0 half the time), Filter (Ladder twice as likely), Cutoff
150..8000 Hz log, Resonance 0..75, Drive 0..60, Env Amt -30..80, Key Track, Vel>Filter 0..60,
both envelopes on musical spans, Vel Sens 10..70 and Accent 20..80 (0 half the time). Motion
rolls Osc3>Pitch, Osc3>Cutoff, Osc3>Wave, Drift 0..60, Detune 1..20, Wobble 5..40 and its rate,
Glide 10..300 ms (0 60 %), the LFO (Sync one in three, Rate 0.1..10 Hz log, Div 1/16..2/1, the
shape with Drift twice as likely) and its three depths. After a roll Osc3>Pitch is held at 1 st
(5 st at Lo), and an Osc 3 dropped to Lo leaves the mixer. Never rolled: Output, Priority,
Legato, Glide Auto, Bend, Wheel Dest, Wheel Amt, Accent Vel, the Viz values, Dice and Dice Mode.

Tests: `plugins/Ember/tests/check.py` (tuning, waves, alias, sync, fm, osc3, noise, filter,
envelopes, play, accent, instability, lfo, feedback, bounded, recall, distinct, clicks,
programs, dice, cpu), measured in `plugins/Ember/README.md`.

## Glass (instrument, eight-voice physical-modelling synth)

Objects that do not exist, struck, plucked, bowed and blown. A voice is sixteen modal partials
whose ratios, loudness and damping come from a Material (Skin, Wood, Stone, Glass, Metal, Bell),
morphing from one family to the next, excited by a mallet, a pluck, a bow or a breath, with an
optional closed tube after it. Each partial can drift on its own and beat against a close twin,
so a held note breathes. The one synthesis method the rest of the set lacks. No sequencer and no
arpeggiator; no built-in space (Halo is the set's reverb). Built on `shared/peacock/analog.h`
(vector types, the knee, the hash and the drift source) and the shared voices, dice and viz.

Signal flow (per voice the partials, the exciters and the tube per sample, four voices to a SIMD
vector; control every 32 samples, ramped per sample across them):

```
Exciter (Strike | Pluck | Bow | Blow; Hardness, Pressure, Noise; wheel and pressure into Pressure)
  ─> 16 partials, coupled-form resonators (Material, Inharm, Position, Decay, Damping, Damper;
     Drift, Beat, Sag; pitch: glide, bend, LFO>Pitch, Transpose)
  ─> partial pans (Width) ─┬─ dry (1 - Tube) ──────────────────────────────┬─> voice sum
                           └─ closed tube at Tube Tune (odd harmonics) x Tube ┘
all voices: post filter (TPT SVF: LP / BP / HP) ─> DC blocker (5 Hz) ─> Output + 9.5 dB
     ─> ceiling (-1 dBFS)
```

- Partials (`glass_engine.h`): each a two-pole resonator in coupled form (a rotation by the
  partial's frequency scaled by its decay per sample), so frequency and decay can move every
  tick without a step in amplitude. r = 1 - z + z²/2 - z³/6 + z⁴/24 with z = ln(1000) x rate / sr
  (the series, not a fast exp2, whose error near 1 shortened decays by 7 %). Partials fade out
  between 0.41 and 0.45 of the sample rate and below 20 Hz. The output gains are divided by the
  root of the summed power of the audible partials (gain x Position weight, floored at 0.04), so
  Position, Material and a high note's missing partials change the colour more than the level.
- Materials (Material 0..100: Skin 0, Wood 20, Stone 40, Glass 60, Metal 80, Bell 100): a table
  each of 16 ratios, radiation gains, nearest-harmonic targets and a damping exponent. Skin: a
  membrane's Bessel modes; Wood: a marimba bar with its arch tuned to the double octave; Stone: a
  thick slab, dense and dull; Glass: a free bar's bending modes (1, 2.76, 5.40, 8.93 ...) with
  faint torsional ones; Metal: a plate, many close modes that ring long; Bell: prime, hum (an
  octave under), minor-third tierce, quint, nominal and up. Partial 0 is the note in every
  material, so a sweep keeps the pitch. Between two materials the ratios interpolate in log
  frequency (the geometric mean at the midpoint), the gains and the damping law linearly.
- Inharm: 0 % pulls every ratio to its harmonic target, 50 % leaves the material's own, 100 %
  pushes it twice as far (in log frequency). Position (the edge 0 .. the centre 100 %) weights
  partial k by sin(pi (k + 1) x), x = 0.03 + 0.47 Position, for every material: the centre
  cancels partials 2, 4, 6 ..., the edge leaves them all faint but even.
- Decay: T60 of the note's own partial at middle C, 50 ms..30 s; a higher key rings shorter (a
  quarter octave of rate per octave, clamped x0.3..x3). Damping: a partial's decay rate goes as
  ratio^(2 Damping x alpha): 0 % every partial rings as long as the note, 50 % the material's law,
  100 % twice it. Damper: after release, nothing at 0 % (the object rings out at its Decay) up to
  a T60 of 50 ms at 100 %, (2^(9.23 Damper) - 1) / 30 added to the rate.
- Strike: a raised-cosine force pulse of 6 ms x 0.012^Hardness (6 ms felt to 0.07 ms steel),
  velocity adding ±0.35 x Vel Sens to Hardness, plus a noise burst (Noise², into the partials and
  a little heard directly). Pressure under 50 % lets the mallet bounce (a falling series of hits
  12..82 ms apart); over 50 % presses it into the object (a dead stroke: an extra damping that
  dies away over 30..150 ms, about -60 dB in all at 100 %).
- Pluck: a 0.12 ms pulse with the partials tilted by ratio^-(1.7 - 1.5 Hardness) (finger to
  plectrum) and a pitch snap of (8 + 45 Pressure) x (0.4 + 0.6 velocity) cents that settles in
  25 ms.
- Bow: friction, sample by sample, over the lowest eight partials of every voice in lockstep: the
  bow's speed (0.12 x the exciter envelope) against the velocity under the bow, through a
  stick-slip curve whose slope goes 7 (light) to 2.5 (heavy) with Pressure, bounded by a knee.
  Each partial's coupling falls as ratio^-(3.5 - 2 Pressure) and (k + 1)^-1.5, so even Metal bows
  on its first partial. A heavy bow grips and holds the partials down; the level is lifted back
  by 1 / (1 - 0.7 p³) and then rises with Pressure, x (0.75 + 0.5 p) (-2.15 dB from 75 % to 25 %).
  Rosin noise: Noise² x (0.4 + 1.2 p). Sustains as long as the key is held.
- Blow: white noise through a one-pole at 150 x 2^(7 Hardness) Hz (capped at 0.4 sr) into the
  partials, each weighted so a long ring and a short one take the same power, tilted ratio^(1.6
  Pressure - 1.8) (Pressure overblows towards the upper partials); the air heard directly at
  Noise². With Tube on, the breath also goes into the tube.
- Wheel (CC 1) and pressure (channel or poly, the most recent per voice) add 0.5 x their value to
  Pressure for Bow and Blow.
- Attack: struck and plucked notes swell in over Attack (instant at 1 ms or less); bowed and
  blown notes push their exciter up over it instead (three time constants in max(Attack, 8 ms)).
  The exciter lifts in 30 ms after release.
- Drift: each partial wanders on its own (`an::Drift`), up to Drift² x 35 cents, at 0.12 + 0.5
  Drift Hz, recomputed every other tick. Beat: each partial is a close pair, split by
  12 x Beat^1.5 cents x a per-partial random 0.55..1.45 (capped at 14 Hz), rendered as the
  pair's beating envelope on the partial's left and right gains (the right a 0.15..0.35 x Width
  cycle behind), which is what the ear hears. Sag: the pitch starts Sag semitones off and settles with a quarter of the Decay
  (50 ms..2 s).
- Width: the partials alternate left and right, each at its own random distance (0.35..1 x
  Width); voices alternate ±0.25 x Width.
- Tube: a delay line closed at one end (an inverted reflection), so it rings at odd harmonics of
  its tuning, Tube Tune semitones from the note (that is Size, key-tracked). Its loop gain gives a
  T60 of 0.12 + 0.6 x min(Decay, 4 s) seconds, shortened by the damper after release; a one-pole
  in the loop follows Damping (its delay taken off the line); the input is scaled by 1 - g so a
  resonance comes out near unity whatever the decay; a cubic knee bounds the loop. Length, gain,
  input and wet ramp per sample; the dry share 1 - Tube per sample.
- Post filter: a TPT state-variable filter on the voices' sum, Q 0.71..25 (Resonance), LP, BP
  (unity peak) or HP, crossfaded over 10 ms on a change of type; coefficients ramp per sample.
- LFO, one per voice (Orbit's): Sine, Triangle, Saw, Square, S&H and Drift (a Catmull-Rom curve
  through a new random point every cycle), free at LFO Rate or synced to LFO Div (locked to the
  song position while the transport runs), through a 1.5 ms one-pole so a Square or S&H never
  steps. Depths at 100 %: LFO>Pos ±50 Position points, LFO>Matl ±50 Material points (two and a
  half materials), LFO>Pitch ±12 st. Material and Position follow the LFO every other tick.
- Play: eight voices in twelve SIMD lanes: a voice that gives way fades over 40 ms in its own
  lane while the new note starts in a free one. Steal: Released (default; never cuts a held key),
  Oldest, Newest, Quietest, Lowest, Highest (`shared/peacock/voices.h`). Mode: Poly (a repeated
  key takes a new voice), Mono (last-note priority, every note strikes; the object rings on
  into it), Legato (only the pitch moves), Poly 2 (a repeated key strikes the voice already
  playing it again, so the object rings on into the new hit and never stacks). Glide 0..2000 ms (95 % of the way in its time; in Poly only a stolen
  voice glides). Transpose ±24 st, Bend 0..12 st. Sustain pedal (CC 64); All Notes Off (CC 123)
  releases, so the objects ring out under the Damper; All Sound Off (CC 120) fades in 8 ms.
- Smoothing: every panel value through a 15 ms one-pole at the tick rate, ramped per sample;
  Transpose too. A program change, resume or state load fades the sounding voices over 25 ms on
  the old settings, then the next note plays the new ones.
- Output stage: a voice's partials x 0.07 (Bow x 4.5 and Blow x 4.0 on top, so a held note
  meets a struck one), the post filter, a 5 Hz DC blocker, Output (20 ms glide) + 9.5 dB, the
  ceiling. The +9.5 dB is the set's level, the same for every program and not a parameter
  (Output still reads what the panel shows): on the set's shared phrase the bank played 5.0 LU
  under the other instruments' and Init, at Output 0, 5.6 LU under their Init. +4 dB levelled
  the bank; 5.5 dB more puts Init on the set's Init, and every program's Output is 5.5 dB under
  the value it was levelled with, so the bank sounds as it did. The ceiling is the set's peak
  rule, held by the shape of the clip and not by each program's level, so it holds at any
  velocity and polyphony: unity to -4.4 dBFS (0.6), then a tanh shoulder that cannot pass
  -1.0 dBFS (0.891). A struck body has a 20 dB crest factor and eight hard notes can land on one
  sample (+6 dB over full scale before the ceiling, measured), which a limiter without lookahead
  lets through.
- Visualiser: Viz P1..P6, the energy of partial groups 1, 2, 3-4, 5-7, 8-11, 12-16 (levelToUnit,
  fall 250 ms); Viz Exc, the exciter's flash (a strike's hit, a bow's or breath's push, fall
  200 ms); Viz Level, the output peak (fall 300 ms). The scene is a quartz crystal whose six
  bands light with the partial groups, a spark at its side for the exciter, the level beneath.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB (decimals 1) |
| 1 | exc | Exciter | choice | Strike, Pluck, Bow, Blow | Strike | |
| 2 | hard | Hardness | float | 0..100 | 55 | % |
| 3 | press | Pressure | float | 0..100 | 50 | % (bounce / dead stroke, snap, bow pressure, breath) |
| 4 | noise | Noise | float | 0..100 | 10 | % (mallet noise, rosin, air) |
| 5 | matl | Material | float | 0..100 | 60 (Glass) | Skin 0, Wood 20, Stone 40, Glass 60, Metal 80, Bell 100 ("Glass 40" between) |
| 6 | inharm | Inharm | float | 0..100 | 50 | % (0 harmonic, 50 the material's, 100 twice as far) |
| 7 | pos | Position | float | 0..100 | 30 | % (the edge .. the centre) |
| 8 | decay | Decay | log | 50..30000 | 2500 | ms (T60 at middle C) |
| 9 | damping | Damping | float | 0..100 | 50 | % (50 the material's law) |
| 10 | damper | Damper | float | 0..100 | 30 | % (100 = T60 50 ms after release) |
| 11 | drift | Drift | float | 0..100 | 0 | % (100 = ±35 ct per partial) |
| 12 | beat | Beat | float | 0..100 | 0 | % (100 = pairs 12 ct apart) |
| 13 | sag | Sag | float | -12..12 | 0 | st (decimals 2) |
| 14 | width | Width | float | 0..100 | 50 | % |
| 15 | tube | Tube | float | 0..100 | 0 | % |
| 16 | ttune | Tube Tune | float | -24..24 | 0 | st (decimals 1) |
| 17 | cut | Cutoff | log | 20..20000 | 20000 | Hz |
| 18 | res | Resonance | float | 0..100 | 0 | % (Q 0.71..25) |
| 19 | ftype | Filter | choice | LP, BP, HP | LP | |
| 20 | atk | Attack | log | 0.5..10000 | 0.5 | ms (decimals 1) |
| 21 | vel | Vel Sens | float | 0..100 | 60 | % |
| 22 | lsync | LFO Sync | bool | | Off | |
| 23 | lrate | LFO Rate | log | 0.02..40 | 3 | Hz (decimals 2) |
| 24 | ldiv | LFO Div | choice | 1/64 .. 2/1 (the SDK's divisions) | 1/4 |  |
| 25 | lshape | LFO Shape | choice | Sine, Triangle, Saw, Square, S&H, Drift | Sine | |
| 26 | lpos | LFO>Pos | float | -100..100 | 0 | % |
| 27 | lmatl | LFO>Matl | float | -100..100 | 0 | % |
| 28 | lpitch | LFO>Pitch | float | -12..12 | 0 | st (decimals 2) |
| 29 | vmode | Mode | choice | Poly, Mono, Legato, Poly 2 | Poly | |
| 30 | glide | Glide | float | 0..2000 | 0 | ms (skew 0.4) |
| 31 | trans | Transpose | int | -24..24 | 0 | st |
| 32 | bend | Bend | int | 0..12 | 2 | st |
| 33 | steal | Steal | choice | Released, Oldest, Newest, Quietest, Lowest, Highest | Released | |
| 34-39 | vp1..vp6 | Viz P1..Viz P6 | viz | 0..1 |  | partial groups 1, 2, 3-4, 5-7, 8-11, 12-16 |
| 40 | vexc | Viz Exc | viz | 0..1 | | the exciter's flash |
| 41 | vlvl | Viz Level | viz | 0..1 | | output peak, levelToUnit |
| 42 | dice | Dice | bool | | Off | momentary |
| 43 | dicemode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

No Knob FX mapping: Glass is an instrument, and the MPC Sample loads only effects.

Programs: Init (the defaults: a soft mallet, Hardness 55, on a glass bar, Decay 2.5 s, nothing
moving, the filter open), then 127 in ten blocks: MALLET 13, BELL 13, BOWL 12, BOWED 13, GLASS 13,
WOOD 13, METAL 13, BREATH 12, PAD 13, FX 12. A program holds parameters 0..32: a change keeps
Steal, the Viz values, Dice and Dice Mode. Keyed overrides of the defaults in
`src/glass_programs.h`, each with an Output set by measurement: the K-weighted loudest 100 ms of
chord 48-55-60-64 at velocity 100 held 3 s (one note for Mono and Legato), aimed at -18.5 (struck)
or -19.5 (held) with Output 0, in 0.5 dB steps, and held down so four notes peak under -1.5 dBFS:
aim points from before the set's gain, which every program carries alike (every program after
Init names its Output, 5.5 dB under its levelled value). Eight notes at velocity 127 reach the
ceiling on the hardest mallets and stop there (-1.00 dBFS, MALLET Kalimba Drift). Init is the
defaults, at Output 0: on the set's phrase -18.3 LUFS (the set's Init -18.2), peak -1.08 dBFS.

Dice: Sound rolls Exciter (Strike 4, Pluck 2, Bow 2, Blow 2 in ten), Hardness 15..90, Pressure
20..85 (resting on 50 35 %), Noise 0..45, Material 0..100, Inharm 25..75 (resting on 50 35 %),
Position 5..95, Decay 300..12000 ms log, Damping 20..80, Damper 10..75, Tube 0..70 (0 60 %),
Tube Tune from -12, -5, 0, 7, 12, 19 (0 three times as likely), Width 20..90, Cutoff 1.5..20 kHz
log, Resonance 0..40, Filter (LP 5, BP 1, HP 1 in seven), Attack 0.5..800 ms log (0.5 half the
time) and Vel Sens 30..90. A rolled HP gets a cutoff of 40..400 Hz, a rolled BP 300..2500 Hz.
Motion rolls Drift 0..60 and Beat 0..70 (0 30 %), Sag ±1.5 st (0 60 %), the LFO (Sync one in
three, Rate 0.05..6 Hz log, Div 1/8, 1/4, 1/2, 1/1 or 2/1, the shape with Sine and Drift twice as likely),
LFO>Pos ±50 (0 40 %), LFO>Matl ±30 (0 60 %) and LFO>Pitch ±0.3 st (0 70 %). Nudge moves every
Sound and Motion value a tenth of its range at most and keeps the filter's type. Never rolled:
Output, Mode, Glide, Transpose, Bend, Steal, the Viz values, Dice and Dice Mode.

Tests: `plugins/Glass/tests/check.py` (tuning, partials, decay, exciters, motion, tube, lfosync,
voicing, pedal, steal, bend, controllers, recall, distinct, clicks, bounded, programs, dice,
cpu), measured in `plugins/Glass/README.md`.

## Felt (instrument, sixteen-voice modal piano)

Pianos that have lived a life. A voice is sixteen modal partials struck by a felt hammer, in four
instruments the set had no voice for: an upright with cloth on its hammers, a tine piano through
its pickup, a reed piano, and a toy piano's metal rods. Every key is a little out of tune with
its neighbours and stays that way; the whole instrument drifts, and the tape it was recorded to
wows, flutters, loses its top and drops out. The set had no keys at all before it. No sequencer
and no arpeggiator; no built-in space (Halo is the set's reverb). Built on
`shared/peacock/analog.h` (vector types, the knee, the hash and the drift source) and the shared
voices, dice and viz.

Signal flow (per voice the partials and the hammer per sample, four voices to a SIMD vector;
control every 32 samples, ramped per sample across them):

```
hammer (Hardness, velocity, the key) + felt noise + key thump (Mechanics)
  ─> 16 partials, coupled-form resonators (Model, Stretch, Decay, Damper; pitch: per-key Detune,
     Drift, Wow and Flutter, glide, bend, Transpose) x the strings beating (String Beat)
  ─> pickup: a knee, then even and odd shaping driven by the velocity (Bark; Tine and Reed)
  ─> voice pan by key (Width)
all voices: sum ─> soundboard (Body) ─> tone tilt at 700 Hz (Tone) ─> tape (Age: a one-pole,
     hiss, dropouts) ─> tremolo and auto-pan (Tremolo, Trem Pan) ─> DC blocker (5 Hz)
     ─> Output ─> the set's ceiling at -1 dBFS
```

- Partials (`felt_engine.h`): each a two-pole resonator in coupled form (a rotation by the
  partial's frequency scaled by its decay per sample), so frequency and decay move every tick
  without a step in amplitude. r = 1 - z + z²/2 - z³/6 + z⁴/24 with z = ln(1000) x rate / sr (the
  series, not a fast exp2, whose error near 1 would cut a 30 s decay to 13 s). Partials fade out
  between 0.41 and 0.45 of the sample rate and below 20 Hz. The output gains are divided by the
  root of the summed power of the audible partials, so a model, a stretch or a high note's
  missing partials change the colour more than the level.
- Models: a table each of 16 ratios, radiation gains, a damping exponent (alpha), a decay scale,
  a contact time, a release tilt, the pickup's even and odd shaping and a level tilt per octave.
  **Felt** computes its own ratios from the key: a stiff string's f(k) = k sqrt(1 + B k²) with
  B = 6e-5 (1 + 2^((key - 64)/12)), divided by sqrt(1 + B) because a tuner tunes the first
  partial and not the ideal string; without that division the treble reads 0.4 cents sharp. Its
  gains are a hammer-position comb, (|sin(pi k / 8)| exp(-(pi k / 20)²/2) + 0.085) / k: an eighth
  of the way along the string, a hammer a third of that wide, over a radiation tilt of 1/k, so
  partial 8 nearly cancels. **Tine**: the note, the tone bar's octave, then the tine's bending
  modes (3.01, 4.02, 6.27, 8.20 ...). **Reed**: odd partials strong and even ones faint.
  **Toy**: a free bar's modes (1, 2.76, 5.40, 8.93 ...), short and bright.
- Stretch moves every partial between the harmonic its table aims at (0 %), the instrument's own
  ratio (50 %) and twice as far out (100 %), in log frequency.
- Decay is the T60 of the note's own partial at middle C times the model's scale (Felt 1.00, Tine
  1.35, Reed 0.85, Toy 0.34); partial k's rate is that times ratio^alpha (Felt 0.62, Tine 0.42,
  Reed 0.78, Toy 0.50) and a key's is times 2^(keyRate (key - 60)/12) (0.62, 0.34, 0.46, 0.52),
  clamped to a factor of 0.2 to 8. Damper is the rate added at key up, times 0.45 + 1.1 x the
  release velocity, with the upper partials damping faster still (relTilt).
- The hammer: a raised-cosine force of unit area over the contact time, so a hard hammer puts
  the same energy in over less time and so reaches further up the series. Contact =
  contactMs x 0.030^Hardness x (0.30 + 0.70 (1 - velocity))^1.8 x 2^(-(key - 60)/34), clamped to
  0.04..20 ms. Velocity therefore changes the colour even at Vel Sens 0 (and the level by 2.6 dB,
  against 8.7 dB at Vel Sens 60). Attack ramps the voice in linearly instead, up to 10 s.
- String Beat: the strings of a key beat against each other. Partial k swings at f(k) x
  (2^(ct/1200) - 1) x a per-partial random, except partial 1, whose random is exactly 1 so the
  rate can be measured; a third string adds a slower second swing above 2 strings per key.
  Depth grows with the control to half the gain.
- Per-key Detune: a seeded shaped random per key, a(0.25 + 0.75a²), plus a tuning stretch of
  0.35 x clamp((note - 60)/40) octaves of the control, scaled so the widest key is exactly the
  control. It is the key's own, not the voice's: the same key is out by the same amount every
  time. Drift is the shared slow wander (up to 45 cents at 100 %, about 28 measured peak), Wow
  and Flutter a tape per voice (34 and 30 cents at 100 %).
- Mechanics: the key's thump (an 86 Hz resonator, T60 95 ms) under the strike, the felt's noise
  burst over it, and the damper's thud at key up, scaled by the release velocity.
- Body: two soundboard resonators (118 Hz T60 85 ms, 396 Hz T60 45 ms) on the sum, squared into
  the wet so the low half of the knob is the room and the top is the box.
- The pickup (Tine and Reed): a cubic knee, then x + bk2 x² + bk3 x³ with bk2 for the tine's
  even-order swing and bk3 for the reed's odd-order grit, scaled by Bark. The drive into it is
  kPickPre x (0.45 + 1.15 x velocity) and the output is divided by the same, which leaves the
  linear term alone and lets a hard strike bark whatever Vel Sens is doing to the level. The mod
  wheel and channel pressure add 45 points to Bark.
- The tape and the post section: a one-pole at 20 kHz x 2^(-4 Age) (1.25 kHz at Age 100), hiss,
  and dropouts (more likely the older the tape: a dip of up to 11 dB, 45 ms down and 90 ms up).
  The tone tilt is a 700 Hz one-pole split, the low half x (1 - 0.72 Tone) and the high half x
  (1 + 0.72 Tone), both gains walked per sample: stepping them once a tick put a burst of noise
  into the top of the sound every time Tone moved. The tremolo is one LFO, free or locked to the
  transport; Trem Pan turns its volume into movement, the channels opposite and the sum steady.
- The quiet path: when the tape, the tone tilt and the tremolo are all doing nothing and nothing
  is on its way there, the post section runs the DC blocker and the tilt's one-pole alone (the
  tilt has to keep following the signal, or turning Tone up puts the whole top of the sound into
  one step). That is what Init plays, and it is 1.9x cheaper per sample than the full path.
- Voicing: 16 voices in 5 groups of 4 lanes, the shared allocator (Released, Oldest, Newest,
  Quietest, Lowest, Highest), Poly, Mono, Legato and Poly 2, glide, bend, Transpose and the
  sustain pedal. A program change fades the sounding notes.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB (decimals 1) |
| 1 | model | Model | choice | Felt, Tine, Reed, Toy | Felt | |
| 2 | hard | Hardness | float | 0..100 | 45 | % (the hammer's contact time falls with it) |
| 3 | unison | String Beat | float | 0..50 | 6 | ct (decimals 1; how far a key's strings sit apart) |
| 4 | bark | Bark | float | 0..100 | 30 | % (the pickup's drive; Tine and Reed only) |
| 5 | body | Body | float | 0..100 | 50 | % (the soundboard) |
| 6 | mech | Mechanics | float | 0..100 | 35 | % (key thump, felt noise, damper thud) |
| 7 | decay | Decay | log | 200..30000 | 7000 | ms (T60 of the note's own partial at middle C) |
| 8 | damper | Damper | float | 0..100 | 70 | % (the rate added at key up) |
| 9 | stretch | Stretch | float | 0..100 | 50 | % (0 harmonic, 50 the model's own, 100 twice as far) |
| 10 | tone | Tone | float | -100..100 | 0 | % (tilt round 700 Hz) |
| 11 | atk | Attack | log | 0.5..10000 | 0.5 | ms (decimals 1) |
| 12 | vel | Vel Sens | float | 0..100 | 60 | % |
| 13 | drift | Drift | float | 0..100 | 0 | % (100 = up to 45 ct) |
| 14 | detune | Detune | float | 0..100 | 0 | ct (each key's own, seeded, plus the tuning stretch) |
| 15 | seed | Seed | int | 0..99 | 7 | (which keyboard) |
| 16 | wow | Wow | float | 0..100 | 0 | % (100 = 34 ct) |
| 17 | wrate | Wow Rate | log | 0.05..5 | 0.6 | Hz (decimals 2) |
| 18 | flutter | Flutter | float | 0..100 | 0 | % (100 = 30 ct) |
| 19 | age | Age | float | 0..100 | 0 | % (the tape's loss, hiss and dropouts) |
| 20 | trem | Tremolo | float | 0..100 | 0 | % |
| 21 | tsync | Trem Sync | bool | | Off | |
| 22 | trate | Trem Rate | log | 0.02..40 | 5.5 | Hz (decimals 2; Trem Sync Off) |
| 23 | tdiv | Trem Div | choice | 1/64 .. 2/1 (the SDK's divisions) | 1/8 | |
| 24 | tpan | Trem Pan | float | 0..100 | 0 | % (0 volume, 100 auto-pan) |
| 25 | width | Width | float | 0..100 | 40 | % (each voice panned by its key) |
| 26 | vmode | Mode | choice | Poly, Mono, Legato, Poly 2 | Poly | |
| 27 | glide | Glide | float | 0..2000 | 0 | ms (skew 0.4) |
| 28 | trans | Transpose | int | -24..24 | 0 | st |
| 29 | bend | Bend | int | 0..12 | 2 | st |
| 30 | steal | Steal | choice | Released, Oldest, Newest, Quietest, Lowest, Highest | Released | |
| 31..42 | vk1..vk12 | Viz K1..Viz K12 | viz | 0..1 | | the energy of the twelve key bands, A0 to C8 |
| 43 | vwow | Viz Wow | viz | 0..1 | | 0.5 + the tape's pitch offset |
| 44 | vlvl | Viz Level | viz | 0..1 | | output peak, levelToUnit |
| 45 | dice | Dice | bool | | Off | momentary |
| 46 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

No Knob FX mapping: Felt is an instrument, and the MPC Sample loads only effects.

Panel (`ui/art_felt.py`): the string plate of an upright with its front off. Twelve groups of
strings stand across it, long in the bass and short in the treble, each lighting with the energy
of its stretch of the keyboard (the engine's twelve bands of seven and a third semitones, A0 to
C8); a hammer under each leans in while it sounds. Under the plate the tape's needle leans off
centre with the wow, and the output meter sits below. Twelve strips of 24 frames, 6.0 MiB.

Programs: Init (the defaults) plus 127 in ten blocks: FELT (the cloth-hammered upright), KEYS
(pianos with the cloth taken out), TINE, REED, TOY, WORN (tape that has been through it), DREAM,
PAD, LOFI and FX. A program sets only the sound (the overrides stop before Steal), so Steal, Dice
Mode and the Viz values keep what they were across a change. Levels are matched the way
`tools/verify_all.py` measures them (the integrated LUFS of a 10 s render of the set's shared
phrase), aimed at the set's bank median of -20.9 LUFS in 0.5 dB steps of Output, then held down
so no program's peak passes -1.2 dBFS; the short percussive ones sit up to 2.7 LU under the aim
because their crest factor caps them there. Init is not levelled (it is the defaults): the
engine's own output gain puts it at -18.14 LUFS, the set's Init median.

The ceiling is -1.0 dBFS, held by the shape of the clip and not by each program's level, so it
holds at any velocity and polyphony: unity to -4.4 dBFS, then a tanh shoulder whose slope at the
knee is 1. A struck string has a 20 dB crest factor and sixteen hammers can land on one sample,
which no limiter without lookahead catches.

Dice: Sound rolls Model (Felt 4, Tine 3, Reed 2, Toy 1 in ten), Hardness 10..90, String Beat
0..26 (resting on 0 15 %), Bark 0..85, Body 15..95, Mechanics 0..75, Decay 700..20000 ms log,
Damper 20..95, Stretch 15..90 (resting on 50 30 %), Tone ±60 (resting on 0 30 %), Attack
0.5..700 ms log (0.5 half the time), Width 10..85, Vel Sens 30..90 and Age 0..75 (resting on 0
20 %), then holds a rolled Toy under 6 s of decay, a rolled Reed over 25 % of bark and a rolled
Felt under 60 %. Motion rolls Drift, Detune, Seed, Wow, Wow Rate, Flutter, Tremolo, Trem Sync,
Trem Rate, Trem Div and Trem Pan. Nudge moves every Sound and Motion value a tenth of its range
at most. Never rolled: Output, Mode, Glide, Transpose, Bend, Steal, the Viz values, Dice and
Dice Mode.

Tests: `plugins/Felt/tests/check.py` (tuning, partials, decay, hammer, unison, wear, bark, mech,
motion, tremsync, voicing, pedal, steal, bend, controllers, recall, distinct, clicks, bounded,
programs, dice, cpu), measured in `plugins/Felt/README.md`.

## Aura (instrument, eight-voice additive synthesizer)

Sound built one sine at a time. A voice is twenty-four sine partials whose levels come from two
spectra (Saw, Square, Organ, Bell, Glass, Odd, Even, Sub, Comb, Hollow and a seeded Random) that
Morph into each other partial by partial, tilted, thinned by Odd/Even and stretched off the
harmonic series, then shaped by a soft spectral filter with a movable Emphasis peak. On top of
that, Life: every partial drifts on its own path, twinkles at its own rate, enters late in a
Bloom and fades with its own Damping, with a close detuned twin beating against it. The one
synthesis method the rest of the set lacks. No sequencer and no arpeggiator; no formants, no
resonator and no space of its own (Halo is the set's reverb). Built on
`shared/peacock/analog.h` (vector types, the hash, the drift source and the RC
envelope) and the shared voices, dice, viz and units.

Signal flow (per voice the partials per sample, four voices to a SIMD vector; control every 32
samples, the gains ramped per sample across them):

```
per voice:  24 sine partials, coupled-form oscillators
              levels: Spec A/B + Morph ─> Odd/Even ─> Tilt (+ velocity) ─> Cutoff shoulder
                      ─> Emphasis ─> Low Cut shoulder ─> power normaliser
                      ─> Damping ─> Bloom ─> Shimmer
              pitch:  key + glide + bend + Transpose + LFO>Pitch, per partial h^Stretch,
                      + Drift, + Detune's beat
            ─> partial pans (Width) ─> voice sum (+ Noise through the same spectral filter)
all voices: sum ─> DC blocker (5 Hz) ─> Output ─> ceiling (-1 dBFS)
```

- Partials (`aura_engine.h`): each a sine in coupled (rotation) form, u' = c u - s v,
  v' = s u + c v with c = cos(2 pi f / sr), s = sin(2 pi f / sr). (u, v) walks the unit circle,
  so the amplitude never steps when f moves: pitch, glide, bend, the LFO, Drift and Detune are
  free of clicks by construction. The pair (c, s) is scaled to unit length when it is computed,
  so no magnitude bias builds up over a thirty-second pad, and the state is renormalised every
  64 ticks against rounding. Twenty-four partials is what the CPU budget buys (see CPU below).
- Spectra: a law each over the harmonic number h, peak-normalised, not a hand-drawn table, so
  every partial's level can be re-derived in the tests. Saw 1/h; Square 1/h on odd h; Organ the
  drawbar harmonics 1, 2, 3, 4, 6, 8 with a falling tail; Bell the prime, hum, tierce, quint and
  nominal of a bell's stretched partials; Glass a free bar's bending modes thinned upwards; Odd
  and Even one family only; Sub the first four partials with the rest faint; Comb every third
  partial loud and the rest 18 dB down; Hollow the middle of the series scooped out; Random a
  per-Seed scatter (32 seeds, hashed, so a Seed is a sound and a recall is exact).
- Morph is linear per partial between A and B, so a sweep crossfades the spectra rather than
  the knob. Odd/Even scales odd partials by (1 + oe) and even ones by (1 - oe) for h >= 2; h = 1
  is the pitch and is never touched. Tilt is x 2^(0.75 Tilt log2 h): a straight line in a log-log
  spectrum plot, -0.75 octave of level per octave of frequency at -100 %. Velocity adds
  Vel Sens x (vel - 0.7) x 0.5 to Tilt, so a hard key is brighter as well as louder.
- Stretch: partial h sits at f0 x h^(1 + 0.25 Stretch) instead of f0 x h, so +100 % puts the
  second partial 300 cents above the octave and -100 % pulls the series towards a cluster. The
  pitch (h = 1) does not move.
- The spectral filter is two soft shoulders and a peak, all in the partials' gains rather than in
  a filter: with x = log2(f / Cutoff) and hinge(x) = (x + sqrt(x^2 + 0.3)) / 2,
  gain = 2^(-4 hinge(x) + 2.6 Emphasis / (1 + 5 x^2) - 4 hinge(log2(Low Cut / f))). That is 24 dB
  per octave above the corner, -6.6 dB at it, a 0.45-octave-wide peak of up to 15.6 dB on the
  corner itself, and the same shoulder mirrored under Low Cut. Nothing resonates and nothing can
  self-oscillate: there is no feedback anywhere in Aura.
- The power normaliser: the voice is divided by the root of the summed power of the audible
  partials after the shape, Odd/Even, Tilt, Cutoff, Emphasis and Low Cut links, so colour changes
  colour and not level, and a high key missing its top partials does not grow quieter. Damping,
  Bloom and Shimmer sit outside it: they are meant to be heard as the sound fading, arriving and
  twinkling.
- Partials fade out between 0.41 and 0.45 of the sample rate and below 18 Hz, so no note aliases
  anywhere on the keyboard; the Partials count (4..24) fades the partial at its own edge instead
  of switching it off, so turning the count does not step the normaliser. The highest sounding
  partial sets how many blocks of four the audio loop runs, so a high note or a dark patch costs
  less.
- Life: **Drift**, each partial on its own `an::Drift` path, up to Drift^2 x 50 cents at
  Drift Rate (0.02..8 Hz), recomputed every fourth tick. **Shimmer**, each partial's gain x
  (1 + d sin 2 pi phase) with d = 0.6 Shimmer x (0.3 + 0.7 k / 23), each partial at its own rate
  (Shim Rate x 0.45..1.7) and phase, so the top of the spectrum twinkles and the bottom barely
  moves. **Bloom**, the partials entering one after another over 6 s x Bloom^2, low to high
  (Bloom > 0) or high to low (Bloom < 0), each over a sixth of that spread, smoothstepped.
  **Damping**, x 2^(-1.1 Damping^2 h^0.75 t) with t the note's age: the higher the partial
  the sooner it goes, as a struck object loses its brightness first. **Detune**, two partial
  sets Detune cents apart: two equal sines are exactly one sine at their mean times a cosine at
  half their difference, so the pair is rendered as one partial with that beating envelope on
  its left and right gains (the right a little behind, which is what spreads it); above a beat
  of 20 Hz the envelope would outrun the control rate, so the partial takes a fixed ±Detune/2
  offset instead, alternating by partial. **Width**: each partial has its own random place in
  the field (x Width) and voices alternate around it.
- Noise: white noise through the same spectral filter as the partials, at Noise^2, so the air
  moves with the Cutoff and the Emphasis instead of sitting on top of them.
- Envelopes: two RC ADSRs (`an::Env`) per voice. The amp envelope (Attack, Decay, Sustain,
  Release) is the voice's gain; the mod envelope (Mod Attack, Mod Decay, Mod Sustain,
  Mod Release) has depths into the filter (Env>Cutoff ±5 octaves), the peak (Env>Emph ±100
  points) and the morph (Env>Morph ±100 points), each depth added to the panel value and clamped
  to its range. A retrigger restarts the attack from the level the voice is at.
- LFO, one per voice: Sine, Triangle, Saw, Square, S&H and Drift (a Catmull-Rom curve through a
  new random point every cycle), free at LFO Rate (0.02..40 Hz) or synced to LFO Div (locked to
  the song position while the transport runs), restarted by each note, through a 1.5 ms one-pole
  so a Square or an S&H never steps a gain. Depths at 100 %: LFO>Morph ±100 points, LFO>Cutoff
  ±5 octaves, LFO>Pitch ±12 st.
- Wheel (CC 1) and pressure (channel or poly, the most recent per voice) each open the Cutoff by
  one octave, and both together by two.
- Play: eight voices in twelve SIMD lanes, so a voice that gives way fades over 40 ms in its own
  lane while the new note starts in a free one. Steal: Released (default; never cuts a held key),
  Oldest, Newest, Quietest (ranked on each voice's measured output power), Lowest, Highest
  (`shared/peacock/voices.h`). Mode: Poly, Mono (last-note priority, the envelope restarts),
  Legato (only the pitch moves), Poly 2 (a repeated key retriggers its own voice instead of
  stacking). Glide 0..2000 ms (95 % of the way in its time; in Poly only a stolen voice glides),
  Transpose ±24 st, Bend 0..12 st. Sustain pedal (CC 64); All Notes Off (CC 123) releases, so the
  partials ring out under the Release; All Sound Off (CC 120) fades in 8 ms.
- Smoothing: every panel value through a 15 ms one-pole at the tick rate, ramped per sample;
  Transpose and the partial count too. A program change, resume or state load fades the sounding
  voices over 25 ms on the old settings, then the next note plays the new ones.
- Output stage: the partials x 0.161 (set by measurement, so Init plays the set's shared phrase
  at -18.05 LUFS, the set's Init median), a 5 Hz DC blocker, Output (20 ms glide) and the safety
  soft clip: unity to -4.4 dBFS, then a tanh that cannot pass -1.0 dBFS (the set's ceiling, held
  by the shape of the clip so it holds at any velocity and polyphony).
- Visualiser: Viz B1..B16, the energy of the partial bands (the first eight partials alone, then
  the other sixteen in pairs; levelToUnit, fall 250 ms); Viz Cut, where the Emphasis peak sits
  across those bands; Viz Level, the output peak (fall 300 ms). The scene is an aurora over a
  dark sky: sixteen curtains of light, the low partials on the left, each brightening with its
  band and reddening at its tip as it burns taller, with the filter's peak travelling a partial
  ruler above them.

| # | id | Name | Kind | Range | Default | Unit |
|---|---|---|---|---|---|---|
| 0 | out | Output | float | -24..12 | 0 | dB (decimals 1) |
| 1 | spa | Spec A | choice | Saw, Square, Organ, Bell, Glass, Odd, Even, Sub, Comb, Hollow, Random | Saw | |
| 2 | spb | Spec B | choice | the same eleven | Organ | |
| 3 | morph | Morph | float | 0..100 | 0 | % (A to B, per partial) |
| 4 | seed | Seed | int | 1..32 | 1 | the Random spectrum's scatter |
| 5 | tilt | Tilt | float | -100..100 | 0 | % (±0.75 octave of level per octave) |
| 6 | oddeven | Odd/Even | float | -100..100 | 0 | % (-100 even only, +100 odd only) |
| 7 | stretch | Stretch | float | -100..100 | 0 | % (h^(1 + 0.25 Stretch)) |
| 8 | parts | Partials | int | 4..24 | 24 | |
| 9 | cut | Cutoff | log | 20..20000 | 20000 | Hz |
| 10 | emph | Emphasis | float | 0..100 | 0 | % (up to 15.6 dB on the corner) |
| 11 | lowcut | Low Cut | log | 20..800 | 20 | Hz |
| 12 | noise | Noise | float | 0..100 | 0 | % (air through the same filter) |
| 13 | drift | Drift | float | 0..100 | 0 | % (100 = ±50 ct per partial) |
| 14 | drate | Drift Rate | log | 0.02..8 | 0.3 | Hz (decimals 2) |
| 15 | shimmer | Shimmer | float | 0..100 | 0 | % (100 = ±60 % on the top partial) |
| 16 | srate | Shim Rate | log | 0.05..20 | 4 | Hz (decimals 2) |
| 17 | bloom | Bloom | float | -100..100 | 0 | % (+ low to high, - high to low; 6 s x Bloom²) |
| 18 | damp | Damping | float | 0..100 | 40 | % (upper partials fade first) |
| 19 | detune | Detune | float | 0..100 | 0 | ct (the twin's interval) |
| 20 | width | Width | float | 0..100 | 50 | % |
| 21 | atk | Attack | log | 0.5..10000 | 20 | ms (decimals 1) |
| 22 | dec | Decay | log | 1..20000 | 800 | ms |
| 23 | sus | Sustain | float | 0..100 | 100 | % |
| 24 | rel | Release | log | 1..20000 | 600 | ms |
| 25 | matk | Mod Attack | log | 0.5..10000 | 200 | ms (decimals 1) |
| 26 | mdec | Mod Decay | log | 1..20000 | 1500 | ms |
| 27 | msus | Mod Sustain | float | 0..100 | 0 | % |
| 28 | mrel | Mod Release | log | 1..20000 | 800 | ms |
| 29 | ecut | Env>Cutoff | float | -100..100 | 0 | % (±5 octaves) |
| 30 | eemph | Env>Emph | float | -100..100 | 0 | % (±100 points) |
| 31 | emorph | Env>Morph | float | -100..100 | 0 | % (±100 points) |
| 32 | lsync | LFO Sync | bool | | Off | |
| 33 | lrate | LFO Rate | log | 0.02..40 | 3 | Hz (decimals 2) |
| 34 | ldiv | LFO Div | choice | the SDK's divisions | 1/4 | |
| 35 | lshape | LFO Shape | choice | Sine, Triangle, Saw, Square, S&H, Drift | Sine | |
| 36 | lmorph | LFO>Morph | float | -100..100 | 0 | % (±100 points) |
| 37 | lcut | LFO>Cutoff | float | -100..100 | 0 | % (±5 octaves) |
| 38 | lpitch | LFO>Pitch | float | -12..12 | 0 | st (decimals 2) |
| 39 | vmode | Mode | choice | Poly, Mono, Legato, Poly 2 | Poly | |
| 40 | glide | Glide | float | 0..2000 | 0 | ms (skew 0.4) |
| 41 | trans | Transpose | int | -24..24 | 0 | st |
| 42 | bend | Bend | int | 0..12 | 2 | st |
| 43 | vel | Vel Sens | float | 0..100 | 60 | % (level and Tilt) |
| 44 | steal | Steal | choice | Released, Oldest, Newest, Quietest, Lowest, Highest | Released | |
| 45-60 | vb1..vb16 | Viz B1..Viz B16 | viz | 0..1 |  | partials 1..8 alone, then in pairs |
| 61 | vcut | Viz Cut | viz | 0..1 | | the Emphasis peak across the bands |
| 62 | vlvl | Viz Level | viz | 0..1 | | output peak, levelToUnit |
| 63 | dice | Dice | bool | | Off | momentary |
| 64 | dmode | Dice Mode | choice | All, Sound, Motion, Nudge | All | |

No Knob FX mapping: Aura is an instrument, and the MPC Sample loads only effects.

Programs: Init (the defaults: a saw against drawbars with Morph at 0, so it is a plain saw of
twenty-four partials, the filter open, Damping 40, nothing else moving), then 127 in ten blocks:
PAD 18, ORGAN 12, BELL 13, CHIME 10, DRONE 14, KEYS 12, BASS 11, LEAD 11, TEXTURE 14, FX 12. A
program holds parameters 0..43, Output through Vel Sens: a change keeps Steal, the Viz values,
Dice and Dice Mode. Keyed overrides of the defaults in `src/aura_programs.h`, each with an Output set by
measurement: the set's shared instrument phrase through the program, aimed at Init's -18.05 LUFS
in 0.5 dB steps, and held down so no program's phrase peaks over -1 dBFS and four and eight
notes at velocity 127 stay under it too. Every program but Init then plays 2.8 dB under its
row's Output (`kBankDb` in `program()`), which puts the bank's median at -20.9 LUFS, the set's
instrument bank median, and keeps the programs' balance against each other. Init is not
levelled (it is the defaults, and it lands on the set's Init median on its own).

Dice: Sound rolls the two spectra (Saw, Organ, Glass and Random twice as likely), Morph 0..100,
Seed, Tilt -70..50, Odd/Even -60..70, Stretch -40..60, Partials from 8..24 (24 three times as
likely), Cutoff 400 Hz..20 kHz log, Emphasis 0..70, Low Cut 20..300 Hz log (20 half the time),
Noise 0..35, Damping 0..85, Width 25..95, Attack 2..4000 ms log, Decay 200..12000 ms, Sustain
25..100, Release 150..8000 ms log and Vel Sens 30..90 (as Glass and Felt roll it). Motion rolls
Drift 0..70 with its rate 0.05..2 Hz, Shimmer 0..80 with its rate 0.2..12 Hz, Bloom -35..80
(asymmetric: Bloom's spread grows with the square of the control, and reversed it is the body
that arrives late, so a roll of -80 would leave a chord inaudible for three seconds), Detune
0..45 ct, the mod envelope, Env>Cutoff -60..80, Env>Emph -50..70, Env>Morph ±70, and the LFO
(sync one in three, rate 0.03..6 Hz log, division 1/8 to 2/1, the shape with Sine and Drift
twice as likely) with LFO>Morph ±60, LFO>Cutoff ±60 and LFO>Pitch ±0.4 st. Several values rest
at a neutral setting part of the time (Tilt, Odd/Even, Stretch, Emphasis, Noise, Sustain, Drift,
Shimmer, Bloom, Detune and every depth). After a Sound or All roll, two repairs keep the patch
playable: equal spectra would make Morph do nothing, so B is given a different one, and a
rolled Emphasis with the Cutoff at the top gets a Cutoff it can be heard in the middle of. All
rolls both groups; Nudge moves every Sound and Motion value at most a tenth of its range. Never
rolled: Output, Mode, Glide, Transpose, Bend, Steal, the Viz values, Dice and Dice Mode.

Tests: `plugins/Aura/tests/check.py` (tuning, spectrum, life, voicing, lfosync, pedal, steal,
bend, controllers, recall, distinct, clicks, bounded, programs, dice, cpu), measured in
`plugins/Aura/README.md`.

## Skin contract (for `ui/`)

- The skin generator resolves controls by parameter **name** through
  `plugins/<Name>/build/params.json` (the native build writes it), so a name change in C++ is
  caught at generation time.
- Viz parameters are bound only to `Image` film strips (no touch, no focus, no Q-Link).
- Only well-trodden widgets and the exact component shapes `vendor/mpc-plugin-builder-sdk/tools/gen_ui.py` emits:
  `Knob` FilmStrip, `Label`, `Button`, `Image` (Regular and FilmStrip), `Focus`,
  `KnobOverlay`, `MenuOverlay`. A parse failure shows no tabs at all, so nothing "less tested".
- `vendor/mpc-plugin-builder-sdk/tools/validate.py` must report 0 errors for every plugin.
- Pages and Q-Link groups for every plugin are declared in `ui/peacock_skin.py` (`PLUGINS`).
  Pulse, Dust, Helix, Veil and every plugin after them draw their visualisation panel in their
  own `ui/art_<scene>.py`, which registers its scene, icons, radio curves and preview values in
  the `SCENES`, `ICONS`, `CURVES` and `PREVIEW_VIZ` tables of `ui/peacock_art.py`.
- Each page takes the next function key; `Page(..., sub=True)` is instead the next sub-tab of
  the previous page's key. The generator fails above 6 keys, 8 sub-tabs per key or 32 tabs.
  Every page of a key with sub-tabs gets page dots right of the wordmark, so scenes keep that
  row clear. Sub-tabs cycle on the hardware (MPC OS 3.10.1, Orbit and Strata).
- The MPC draws a Q badge, about 40 px square, in the top-left corner of the active Q-Link
  rectangle (measured on MPC OS 3.10.1). Column titles start right of it, Iris's lone Mix
  slot gets a rectangle 16 px wider on each side, and the generator fails when the badge would
  cover a column title or a knob. Previews draw the badge.

## Verification contract

A plugin is done when all of these pass:

1. `python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/<Name>` builds native, arm32,
   arm64 with 0 validator errors.
2. `host_sim <native lib> test` reports no FAIL, at `--block 32`, default and `--block 512`.
3. The render harness (`tools/render/`) renders every program with musical input, finds no
   NaN/Inf, no DC above -40 dBFS, peaks under 0 dBFS at default output, no silence where sound
   is expected, and a typical-program CPU under the budget above.
4. Plugin-specific checks named in each plugin's README (for example: Halo with Oct Up puts
   energy an octave above the input; Cryo frozen loop keeps its level for 20 s with no input).
5. `tools/verify_all.py <Name>` reports no loudness or peak WARN: Init and the bank's median
   within 3 LU of the set's (a drum instrument has no target yet), no program over -1 dBFS.
6. An effect passes `tools/verify_all.py`'s dry check: at Mix 0, a 220 Hz sine at -0.2 dBFS
   comes out with its peak within 0.01 dB and every sample within 1e-6 of the input, once the
   plugin's latency is found. A FAIL, except for the released plugins (a WARN).
