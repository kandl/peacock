# Orbit

An FM synthesizer for Akai MPC standalone hardware, by Peacock.

Four operators (A, B, C, D) in eight algorithms. Each operator has its own ratio, wave,
envelope and mode, so an operator can phase-modulate the next one (FM), multiply it (Ring), or
push it through a wavefolder (Fold). After that come a per-voice filter, two LFOs, a mod
envelope and an eight-slot matrix whose Noise source runs at audio rate, so noise really
roughens a pitch or a filter instead of stepping it.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Orbit` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Load Orbit on a plugin track: it is listed under External Plugins.

Third-party plugins can crash the MPC. Save your project before you try a new plugin.

## Signal flow

```
per voice:  D (self-feedback) ─> C ─> B ─> A   operators in algorithm order, D first
            carriers × Pan ─> SVF (LP 24 / LP 12 / BP / HP) ─> Spread pan and detune
all voices: sum ─> Output ─> safety soft clip
```

Algorithms (`X>Y`: X modulates Y):

| # | Name | Graph | Carriers |
|---|---|---|---|
| 1 | Stack | D>C>B>A | A |
| 2 | Pair | C>B, D>B, B>A | A |
| 3 | Fork | D>C>A, B>A | A |
| 4 | Twins | D>C, B>A | A, C |
| 5 | Crown | D>A, D>B, D>C | A, B, C |
| 6 | Trio | D>C | A, B, C |
| 7 | Tower | D>C>B | A, B |
| 8 | Organ | none | A, B, C, D |

- **Frequency** = note × Ratio × 2^(Fine / 1200). Ratios run from x0.25 to x16.
- **Drift** (0..100 %, default 0) lets every operator of every voice wander in pitch on its
  own path, slowly and without a period (the set's Drift: up to 25 ct at 100 %, about 11 ct
  RMS), so the ratios between operators move a little and an FM tone breathes. At 0 Orbit
  plays sample for sample as 1.0.0 did; programs leave Drift where it is.
- **Depth.** A modulator at Level 100 % and Index 100 % deviates the phase by 2π rad at its
  peak. Index (0..200 %) scales every modulator, never a carrier. Feedback is D's
  self-modulation, 100 % = 1.5 rad, averaged over D's last two samples so it cannot hunt.
- **Waves.** Sine (a polynomial, max error 7.4e-7), Tri, Saw, Square and Half (half-wave
  rectified sine) read band-limited tables, one per half octave. Noise is white noise sampled
  and held at the operator's frequency: low ratios crunch, high ratios hiss.
- **Modes.** FM bends the operator's phase by its input. Ring multiplies the operator's wave by
  the input (clamped to ±4). Fold adds the input to the wave and folds the sum back with a
  triangle folder. With nothing routed into an operator, all three modes are the plain wave,
  sample for sample. A routed modulator that is turned down silences a Ring operator, as a
  ring modulator should.
- **Envelopes.** One ADSR per operator. The carriers' envelopes are the amp envelope. Times are
  full scale: Attack is silence to full, Decay and Release are full to silence (-60 dB).
- **Vel Sens**: level × (1 − VelSens × (1 − velocity)). **Key Scale**: ±6 dB per octave from
  MIDI 60 at ±100 %, with boosts capped at +12 dB.
- **Filter.** A TPT state-variable filter per voice. LP 24 is two sections, the second at a
  fixed low Q so the response peaks only once. Resonance 100 % comes close to
  self-oscillation and stays bounded.

### Modulation

Sources: LFO 1 (per voice, restarts on every note), LFO 2 (one for all voices; when synced and
the transport plays, it locks to the song position), Mod Env, Velocity, Key ((note − 60) / 48),
Wheel (CC 1), Pressure (channel or poly, the most recent wins per voice), Random (a new value
per note), Noise.

Destinations, at Amount 100 %: Pitch ±24 st, Index, Feedback and the four Levels ±100 points,
Cutoff ±5 octaves, Reso ±100 points, Pan ±100 %, Amp × (1 + m) clipped to 0..2, LFO 1 and
LFO 2 Rate × or ÷ 8.

Every source except Noise updates every 16 samples, and the value is interpolated linearly
across the 16. Noise goes in per sample everywhere except the two LFO rates. Each slot's
amount moves in 10 ms; a slot whose source or destination changes fades its old route out
before it fades the new one in. Each destination then has a 2 ms smoother per voice, so a
Square LFO becomes a fast, soft step.

### Voicing

8 voices. Poly, Mono (last note priority, every new note retriggers) or Legato (the envelopes
keep running, the pitch glides). Glide takes the same time over any interval: τ = Glide / 3, so
the pitch is 95 % of the way there at the Glide time. In Poly, only a stolen voice glides.
Sustain pedal (CC 64); All Notes Off (CC 123) releases every voice and All Sound Off (CC 120)
fades them out in 8 ms; pitch bend ±Bend semitones.

## Controls

| Page | Q-Link columns |
|---|---|
| ORBIT | ALGO: Algorithm, Feedback, Index, Spread · FILTER: Cutoff, Resonance, Filter, Env Amt · VOICE: Mode, Glide, Drift, Output |
| OP A..D | TUNE: Ratio, Fine, Level, Wave · ENVELOPE: Attack, Decay, Sustain, Release · RESPONSE: Mode, Vel Sens, Key Scale, Pan |
| LFO | LFO 1: Sync, Rate, Div, Shape · LFO 2: the same · MOD ENV: Attack, Decay, Sustain, Release |
| MOD 1-4, MOD 5-8 (sub-tabs of LFO) | SOURCE: 4 × Src · DEST: 4 × Dst · AMOUNT: 4 × Amt |
| PLAY (sub-tab of LFO) | PLAY: Transpose, Bend, Steal |

The panel draws the current algorithm as an orbital diagram. The sun in the middle is the
output. Carriers sit on the inner orbit; modulators circle further out, with a path into what
they modulate. Each operator's node lights with its envelope (newest voice). Under the diagram
are the sounding voices and the output level.

## Programs

128 programs in nine categories, numbered as the MPC lists them. Each name starts with its
category tag, for example "BASS Rubber Bass".

| Tag | # | Programs |
|---|---|---|
| | 0 | Init |
| KEYS | 1-18 | Tine Keys, Bright Tines, Stereo Trem, Reed Bark, Funk Snap, Harpsichord, Toy Piano, Celesta, FM Grand, Chorus Tines, Soft Felt, Crystal EP, Jazz Organ, Rock Organ, Church Organ, Musette, Lo-Fi Keys, Drawbars |
| BELL | 19-34 | Glass Bell, Mallet Drop, Tubular, Church Bell, Vibraphone, Marimba, Xylophone, Kalimba, Music Box, Glockenspiel, Gamelan, Steel Pan, Singing Bowl, Crystal Chime, Ring Bell, Handbells |
| PLUCK | 35-47 | Nylon Guitar, Steel String, Harp, Koto, Pizzicato, Sitar Buzz, Banjo Twang, Neon Pluck, Tight Arp, Glass Pluck, Dulcimer, Harmonics, Muted Pick |
| BASS | 48-65 | Rubber Bass, Slap Pop, Solid FM, Sub Sine, Fingered, Upright Wood, Saw Sweep, Acid Line, Detune Growl, Wobble FM, Fold Growl, Picked, Pluck Punch, Sub Boom, Ring Mod, Hollow Square, Fretless, Glass Bass |
| LEAD | 66-80 | Solar Lead, Sync Sweep, Chip Square, Breathy Flute, Pan Pipe, Clarinet, Oboe, Whistler, Ether Sine, Fold Scream, Bell Lead, Twin Saw, Ring Lead, Harmonica, Fiddle |
| BRASS | 81-91 | Brass Rise, Trumpet, Trombone, French Horn, Section Stab, Synth Brass, Tuba, Tenor Sax, Soprano Sax, Wah Mute, Brass Swell |
| PAD | 92-107 | Nebula Pad, Warm Crown, Glass Pad, String Ensemble, Air Choir, Breathing, Slow Sweep, Dark Drone, Shimmer, Hollow, Bell Pad, Analog Soft, Data Stream, Tidal, Wind Pad, Fifths |
| PERC | 108-119 | Static Kit, FM Kick, FM Snare, Closed Hat, Open Hat, FM Tom, Clap Burst, Cowbell, Woodblock, Conga, Shaker, Anvil |
| FX | 120-127 | Laser Zap, Data Burble, Riser, Ocean Waves, Siren, Metal Drone, Glitch Grid, Radio Tuning |

**Init** is program 0 and the parameter defaults, so a new Orbit starts there: one sine on A at
Ratio x1 and Level 100 % in Stack, B, C and D at Level 0, Index 100 %, no feedback, no spread,
the filter open (LP 24 at 20 kHz, no resonance, Env Amt 0), Poly, no glide. Every operator has
Attack 2 ms, Decay 1 s, Sustain 100 %, Release 200 ms, Mode FM, no velocity or key scaling. Both
LFOs and the mod envelope run but nothing listens: every matrix slot is Off. Turning up Level B
is the first step of an FM sound.

The nine programs of the earlier bank keep their sounds: Tine Keys (formerly the defaults),
Glass Bell, Rubber Bass, Brass Rise, Mallet Drop, Nebula Pad, Static Kit, Drawbars and Solar
Lead. A program holds the sound only, parameters 0 to 96: changing programs keeps Steal, Dice,
Dice Mode and Drift as the player set them.

The bank is levelled on loudness: the loudest 100 ms of the K-weighted signal (the weighting
of ITU-R BS.1770) for the chord 48-55-60-64 at velocity 100. The median is -17.8 dB; every
program is within 6 dB of it (Shaker -5.8, Tine Keys +4.9) and 121 of the 128 within 3 dB. Mono
and Legato programs play one note of that chord, so they sit a little under the Poly ones. Most
programs leave Output at 0 dB and set their level with the operators; the monophonic ones raise
Output a few dB, so a single bass or lead note sits with a chord of keys.

Each voice is scaled by 0.12 (-18.4 dB), so Init's four-note chord peaks near -10 dBFS. After
Output, a safety soft clip leaves everything below 0.8 untouched and bends what is above it
into a tanh knee towards 1.0, so even eight voices at full velocity and +12 dB of Output stay
under 0 dBFS.

## Dice

Dice (parameter 104) rolls a new patch when pressed and springs back to Off. Dice Mode
(parameter 105) chooses what it rolls:

- **All**: Sound and Motion together.
- **Sound**: the algorithm, Feedback, Index, Spread, the filter (Cutoff, Resonance, type: LP 24,
  LP 12 or HP), Glide, and every operator's Ratio, Fine, Level, Wave, envelope, Mode, Vel Sens,
  Key Scale and Pan.
- **Motion**: what moves the sound: both LFOs (Sync, Rate, Div, Shape), the mod envelope, Env
  Amt, the eight matrix slots, and Drift (off one time in three, otherwise up to 45 %).
- **Nudge**: a small variation of the current patch. Each rolled knob moves by at most a tenth
  of its musical range; a choice changes one time in five. The algorithm, the filter type, every
  operator's Mode and the carriers' Ratio stay, since changing those makes a new patch.

Never rolled: Output, Mode (Poly, Mono, Legato), Transpose, Bend, Steal, the Viz values, Dice
and Dice Mode. They are how loud Orbit is, how it is played and where it sits on the keyboard.

The ranges are the musical ones, not the knobs' full travel: A's Ratio is x1 most of the time
and otherwise x0.5 or x2; the modulators' ratios come from x0.5 to x9 with x1 and x2 most
likely; Fine stays at 0 70 % of the time, within ±7 ct otherwise; Feedback reaches 80 % (it
never turns to noise in Orbit: 87.6 dB harmonic-to-noise at 100 %); Index 40-130 %; Resonance
under 55 %; operator Mode is FM eight times in ten; Noise is only ever D's wave. After the roll:

- All and Sound draw the levels again by role: A at 60-100 %, another carrier at 40-85 % with
  a Ratio of x0.5 to x4, a modulator at 8-65 % or off. The carriers are scaled so their levels
  sum in power to no more than one carrier at 100 %. Ring leaves the carriers (a ring carrier's
  level would hang on its modulators), and an HP filter keeps its Cutoff under 250 Hz so it
  thins rather than empties the sound.
- An operator in Ring needs something audible coming in, or it plays FM.
- Matrix amounts stay inside each route's limit. Into Pitch: 12 % from the mod envelope
  (2.9 st), 8 % from the wheel or pressure (1.9 st), 2 % from an LFO (0.48 st of vibrato), 1 %
  from anything else (0.24 st). From Noise 15 %; into Amp and the operator levels 50 %; into
  Cutoff and Resonance 40 % (two octaves). A Nudge keeps a route it did not change as deep as
  the patch had it.
- The routes into one destination add up, so together they stay inside that destination's
  widest limit, scaled down evenly: two slots on Amp at -50 % would close it.
- Env Amt never swings the filter shut: an LP or BP is not pulled under 400 Hz, an HP or BP not
  pushed over 8 kHz (in Sound mode the Cutoff moves, in the others Env Amt does). A Nudge leaves
  a patch that already did so alone.

How far a roll moves the level, measured as above against the patch it was rolled from (100
rolls per mode from Init, 40 per mode from eleven programs of the bank): from Init, All lands
within -5.8..+5.0 dB, Sound -6.5..+6.3, Motion -3.0..+3.2 and Nudge -2.2..+3.2. From the
tonal programs tried, every mode stays within -11.0..+7.6 dB, except Motion on Radio Tuning
(+10.5: its band pass makes its level hang on pitch). Every roll peaked under 0 dBFS (the
loudest at -0.4 dBFS). The exception is a short percussive program: All and Sound give it new,
longer envelopes but keep its Output and Transpose, so a roll from Shaker or Closed Hat comes
out up to 14-15 dB louder than the hit it replaced, at the level of a held note of the bank;
and a Nudge of Closed Hat, a high-passed burst at 7 kHz, can lose up to 11.5 dB.

## CPU

Measured with the render harness on a desktop CPU (Apple M1 Max), as a share of real time,
best of three 10 s renders. The project budget on this harness is 0.3 % for a typical program
and 0.6 % for the worst case:

- Init, eight-note chord held: **0.26 %** (0.28 % at Drift 100 %); with verify_all's
  four-note chord 0.18 %. Init is
  Stack, and Stack's chain D → C → B → A is computed in full even with B, C and D at Level 0:
  the same patch in Twins measures 0.23 %, in Organ 0.21 %.
- The bank, eight-note chord: median 0.23 %. The costliest are String Ensemble (0.31 %), Twin
  Saw, Detune Growl and Radio Tuning (0.29-0.31 % from run to run). Tine Keys (the default
  before Init): 0.23 %.
- Worst settings found: **0.46 %** (0.49 % with Drift 100 % on top). Crown, every operator on Saw, Ring on A and Fold on B,
  LP 24, and Noise into Cutoff, Pitch, Reso, Index, Level A, Pan and Feedback, with an LFO on
  Amp, eight voices. The search covered all eight algorithms × the three cost classes of wave
  (polynomial sine, table, noise) with audio-rate Noise into Cutoff and Pitch; the worst of
  those 24 was 0.43 %, and the rest above was then stacked on it.
- Not a setting but worth knowing: switching Algorithm every 12 ms, so the engine is
  crossfading two structures all the time, measured 0.57 % on the worst settings.

What limits it. All eight voices are computed together as eight lanes of one vector, in two
passes per 16 samples: operators first, then filter and pan. The work is throughput-bound,
at about 3.7 instructions per cycle. An ablation of an earlier build (0.26 %) split Tine Keys
(then the default program) as 37 % operators, 23 % filter, 21 % control rate (envelopes,
matrix, ramp targets) and 18 % fixed overhead. Two things set the operator cost. D's feedback is a
dependency chain of 36-46 cycles per sample, which the eight-lane interleave hides behind the
other lanes' work. And the per-sample sine is an integer fold plus a 7th-order polynomial.
The worst case adds per-sample exponentials and a reciprocal for the noisy cutoff, a
per-sample exponential on each operator's phase increment for noisy pitch, and per-lane table
reads for the table waves. Voices that are not sounding still cost their lanes, so CPU barely
depends on how many notes are held; it depends on the settings.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Orbit
python3 tools/verify_all.py Orbit
.venv/bin/python -I ui/peacock_skin.py Orbit --validate
.venv/bin/python -I plugins/Orbit/tests/check.py                 # every check, a few minutes
.venv/bin/python -I plugins/Orbit/tests/check.py --only clicks,matrix --keep /tmp/orbit
```

`tests/check.py` renders scenarios through `tools/render/render`, and timed MIDI scores through
`tests/score.cpp`, which it compiles on the fly. score also dumps every parameter (`--dump`,
`--dump-end` after a render, `--dump-programs` for the whole bank) and takes a knob's normalized
value as `@x`, and saves or loads a state chunk (`--save-state`, `--load-state`). 234 checks,
all passing:

| Check | Result |
|---|---|
| Algorithms: carriers (each operator alone) | all 8 algorithms sound exactly their carriers |
| Algorithms: edges. With Y in Ring mode, its path to a carrier and X switched on, the line at f(path) + f(X) must appear; ratios x1, x3, x7, x13 with distinct Fine | 69 pairs checked; every edge 20+ dB over the render without X (weakest -10.8 dB under the loudest line); every non-edge at least 122.7 dB under the loudest line |
| Ratios, all 22 | worst frequency error 2.7e-6 |
| Fine -1200..+1200 on every operator | worst 0.005 cents |
| FM / Ring / Fold with nothing routed, all 6 waves | sample-identical to the plain wave (difference 0) |
| Modes with input | FM sidebands 19 dB over the carrier; Ring sum and difference equal (0.03 dB), carrier gone (-138 dB); Fold's 3rd harmonic where FM has none |
| Envelopes: Attack 200, Decay 400 to Sustain 40 %, Release 300 | full at 198 ms; sustain 0.400; sustain reached at 597 ms; -60 dB at 302 ms |
| Vel Sens, Key Scale | worst error 4e-6 dB and 0.04 dB against the formulas, cap at +12 dB |
| Every source into Pitch (Velocity, Key ±, Wheel, Pressure, Mod Env, LFO 1 and 2 square both halves, Off) | 11 cases, worst 4.5e-5 st |
| Random | 0..+6 st at 25 %, a different value on each note |
| Every destination against its own knob (Index ±, Feedback, Levels A-D, Cutoff ±, Reso) | the two renders differ by at most -120.5 dB |
| Pitch, Pan, Amp | +6.00 st at 25 %; Pan ±100 % puts 135 dB between the sides, 50 % halves the left (-6.02 dB); Amp +100 % = +6.02 dB, -100 % = silence |
| LFO 1 and LFO 2 Rate destinations | × 8 exactly (period 0.25 s from 2 s) |
| Noise into Pitch and into Cutoff is audio rate | no notch at the 2756 Hz control rate (-0.3 and -0.07 dB against the neighbouring bands); a 16-sample hold, the positive control, shows -9.8 dB |
| LFO 1 synced 1/4 (from note on), LFO 2 synced 1/4 (song position), 120 and 90 bpm | every edge within 0.36 ms of the beat grid after the 2 ms smoother's 1.39 ms |
| Mono / Legato | Mono retriggers (4.7× jump), Legato does not (1.01×); pitch exact going up and back to the held key |
| Glide 300 ms, 1 and 2 octaves | 0.368 left after 100 ms, 0.050 after 300 ms for both intervals; an unstolen Poly voice starts on pitch |
| Sustain pedal, Poly and Mono | held level unchanged (7e-9 dB), silent after the pedal lifts |
| Pitch bend range | Bend 0, 2, 7, 12, both ways: worst 4.5e-5 st |
| Pressure | channel moves both voices, poly only its note, the later channel value 0 wins over the earlier poly |
| Mod wheel | smoothed: 1.6 st of 6 after 5 ms, then 6.00 |
| Program recall: each of the 128 programs dumped from the plugin, then set again by name on a fresh instance (choices by label, knobs at their exact normalized value), a chord played both ways | all 100 non-viz parameters equal (delta 0), the renders equal sample for sample; the bank loads with nothing in the log |
| Program 0 | named Init; equal to a fresh instance (delta 0) and to params.json's defaults (4.6e-7, its rounding) |
| A program change keeps the player's settings | Steal on Oldest, Dice Mode on Motion and Drift at 40 % survive changes to Init, Rubber Bass and Radio Tuning, while the sound loads |
| Names | 128 unique, longest 19 characters, "TAG Name" in 9 contiguous blocks |
| Distinct | all 8128 pairs differ in at least 5 parameters (Init and Siren are the closest) |
| Clicks, on Tine Keys: algorithm, operator modes, waves, filter type, 16 core knob moves, 14 operator knob moves, 11 matrix moves, voice mode, Drift jumping 0-100-0-45-100-0, 5 program changes (old-bank programs by name), nothing touched | worst 2.0× (program change); algorithm 0.47×, filter type 0.54×, Drift 0.004×; limit 4× |
| Click detector controls: a 0.04 dB gain step, a one-sample -60 dBFS tick | found at 14.1× and 11.0× by both detectors, at the right instant |
| Alias floor: Tine Keys at notes 60-103; Saw, Square, Tri, Half at notes 84-103 | non-harmonic lines at most -88.7 dB and -103.8 dB under the loudest |
| Resonance 100 %, eight notes at velocity 127, cutoff swept 60 Hz-19 kHz, all 4 types | finite, peaks -12.6 to -15.5 dBFS at Output -24, DC 0.0005 |
| Init's carrier turned down under a held note | the filter rings down to zero with no sample under 1e-30 (the unflushed filter left 191) |
| Every program in order while a 6-note chord is held and struck again 0.12 s after each change (tools/rtcheck's drive), blocks 32, 128 and 512 | finite throughout; 1.0.0 went NaN for good from PERC FM Kick (from KEYS Drawbars at block 32) |
| The filter after its coefficients sat out a while: LP 24 after a 200 Hz to 20 kHz sweep under LP 12 on a held chord; a note whose first chunk is 1, 4 or 8 samples long after the cutoff moved in silence | finite; 1.0.0 went NaN for good in both |
| All 128 programs at block 128, Init and the nine of the old bank at 32 and 512 too: a 4-note chord, and 8 notes at velocity 127 | finite; peaks -20.5 to -5.1 dBFS, at most -1.3 dBFS with 8 notes; RMS at least -45.5 dBFS; DC under 0.0024 |
| Bank loudness | median -17.8 dB, every program within 6 dB (window 9 dB) |
| CPU | Init 0.26 % (0.28 % at Drift 100 %), Tine Keys 0.23 %, the costliest program 0.31 %, the worst settings 0.46 % (above) |
| Dice, 8 rolls per mode from Init, and All and Nudge from Rubber Bass | only the mode's group moves; Output, Mode, Transpose, Bend, Steal and Dice Mode never; the button springs back every time; 8 distinct patches per mode, all finite and under -5 dBFS; loudness within -3.6..+4.2 dB of the start; Nudge moves a knob 0.16 of its travel at most |
| Drift on Init's A at 440 Hz, 30 s at 0, 25, 50 and 100 % | in tune at 0 (0.006 ct); 2.8, 5.6 and 11.2 ct RMS, in proportion, 24.9 ct peak at 100 % |
| Drift: two voices (C4 and G4), and two operators of one voice (Organ, B at x1.5) | each wanders on its own path: correlation 0.18 and 0.15 |
| Drift 100 % on all 128 programs | finite, loudest peak -5.3 dBFS |
| Orbit 1.0.0 (commit 7c6e7f2, plugins/Orbit and shared/ taken with `git archive` into `build/v1.0.0` and built there): every program, a 4-note chord at block 128 and 8 notes at velocity 127 at block 512 | all 256 renders the same sample for sample at Drift 0; Drift 1 % differs (the control) |
| 1.0.0 states (Init, a played program with Steal, Dice Mode, Cutoff and a matrix slot set, every parameter moved, the last program) loaded into this build | every 1.0.0 value as it was (99 parameters moved), Drift 0, and both builds play the same (difference 0) |

### Two notes on the checks

The click check compares, for each move, the loudest 1 ms frame above 9 kHz while the move
happens with the loudest frame of the steady sound on either side. It uses this rather than
Helix's running percentile because an FM patch is not a smooth pad: at a high index every cycle
carries a short burst of upper sidebands, one or two frames in twelve, which is too few to
raise a 90th percentile. The percentile then flags the sound itself. Both detectors run on the
injected controls.

The algorithm check needs Ring mode on the target, because in FM mode an operator sounds
whether or not anything reaches it. In Ring mode it sounds only if its input does, so a line at
the sum of the path's frequencies proves the path is there. Pairs where X already feeds the
path further down are skipped: intermodulation would put the same line there.

## Known limits

- Sub-tabs (MOD 1-4, MOD 5-8, PLAY) follow the SDK documentation but have not been verified on
  the hardware.
- Every voice's lanes are computed whether the voice sounds or not, so one held note costs
  about as much as eight. This is what keeps the worst case predictable.
- Noise into the LFO rates updates every 16 samples, not per sample.
- LFO 2 Rate as a matrix destination follows the newest voice's value, because LFO 2 is shared.
- A state saved by 1.0.0 carries no Drift, and the SDK leaves a parameter a state does not name
  where it is. Loaded into an instance whose Drift is turned up, it keeps that Drift; a fresh
  instance, as a project load makes, starts at 0.

## Project layout

- `plugin.json`: the manifest (uid `PoRb`).
- `src/Orbit.cpp`: parameters, Dice, MIDI, voice allocation, output stage.
- `src/orbit_programs.h`: the factory bank, each program as its changes from Init.
- `src/orbit_engine.h`: the eight-lane voice engine: control rate, operators, filter.
- `src/orbit_dsp.h`: vector types, the polynomial sine, wave tables, noise, envelopes, LFOs.
- `ui.json`: the fallback skin (SDK kit). The generated skin in `skins/` wins when present
  (`ui/peacock_skin.py`, `ui/art_orbit.py`).
- `tests/check.py`, `tests/score.cpp`: the sound checks above.

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands) and Peacock's shared
`peacock::VizValue`, `peacock::valueWithUnit` and `peacock::levelToUnit` (MIT). No
third-party code beyond those.
