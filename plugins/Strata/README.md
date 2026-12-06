# Strata

A wavetable synthesizer for Akai MPC standalone hardware, by Peacock.

Three oscillators read sixteen wavetables of 64 frames each. Position morphs through a table's
frames without steps, and Warp reshapes the phase before the read (Bend, Sync, Mirror, Crush).
Each oscillator plays up to four detuned unison copies. A sub oscillator and a coloured stereo
noise join them, then a drive stage and a per-voice filter with its own envelope, two LFOs, a
mod envelope and an eight-slot matrix whose Noise and Osc 3 sources run at audio rate. The idea
comes from the big wavetable polysynths; the tables, the names and the panel are Strata's own.
Every table is computed from formulas when the plugin loads: there are no sample files.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Strata` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Load Strata on a plugin track: it is listed under External Plugins.
- Strata is an instrument, so it does not run on the MPC Sample.

Third-party plugins can crash the MPC. Save your project before you try a new plugin.

## Signal flow

```
per voice:  Osc 3 (1-4 copies) ──────────────┬─> FM 3>1, FM 3>2, Ring 1x3, matrix source "Osc 3"
            Osc 1, Osc 2 (1-4 copies each) ──┤
            Sub (Osc 1 an octave down), Noise ┴─> mixer (Level, Pan, unison spread)
            ─> Drive ─> SVF (LP 24 / LP 12 / BP / HP / Notch) ─> Amp Env × velocity ─> Pan
all voices: sum ─> DC blocker (5 Hz) ─> Output ─> safety soft clip
```

### Wavetables

| # | Table | Position 0 → 100 % |
|---|---|---|
| 0 | Basic | sine → triangle → saw → square |
| 1 | Pulse | pulse width 50 % → 3 % |
| 2 | Reso | a saw through a resonant low pass whose peak climbs from harmonic 1.5 to 64 |
| 3 | Vowel | a bright voice through A, E, I, O, U |
| 4 | Choir | softer, wider formants through Oo, Oh, Ah, Eh |
| 5 | Additive | harmonics enter one at a time, up to 48 |
| 6 | Organ | five drawbar registrations |
| 7 | HardSync | a saw restarted every cycle at 1x → 7.5x its rate |
| 8 | Fold | a sine into a wavefolder, gain 1 → 8 |
| 9 | PhaseDst | a cosine through a bent phase, then a windowed resonance |
| 10 | FM | a sine phase-modulated by itself, index 0 → 6 |
| 11 | Bell | sparse partials moving from the hum to the strike |
| 12 | Glass | fundamental and octave with a climbing cluster of odd partials |
| 13 | Comb | a saw through a comb whose notches widen |
| 14 | Digital | a staircase saw built from binary digits |
| 15 | Grit | a saw whose partials scatter into a hiss-like buzz |

Each frame is defined by its first 256 harmonics and stored band-limited at nine levels (256,
128, ... 1 harmonics), so a note reads the fullest level its pitch allows. A read interpolates
within a frame and crossfades the two frames around Position. The tables are built once, by the
first instance, and shared by every instance: 30 ms on a desktop (under a second expected on the
MPC by the project's 25x rule, not measured), 14.75 MB. How each level's length is chosen is in
`src/strata_tables.h`: the shortest that keeps the interpolation's images 50 dB under the
frame's strongest harmonic.

### Oscillators

- **Warp** (0 % is the plain table in every mode): **Bend** moves the cycle's midpoint towards
  the start, so the first half plays faster and the second slower; **Sync** reads the frame up
  to 8x faster and restarts it every cycle (capped where it would pass 0.45 × the sample rate);
  **Mirror** plays forward to a fold point and back; **Crush** steps the phase into 1024 → 4
  treads. The steps and corners a warp makes get a polyBLEP / polyBLAMP, and the mip level
  follows the warped read's real speed.
- **Unison** 1-4 copies per oscillator, spread symmetrically by Detune (cents between the
  outer copies) and across Width; **Drift** gives each copy its own slow wander, up to 10 cents.
- **Sub**: a sine or square an octave under Osc 1. **Noise**: stereo, Color -100 % dark (low
  pass down to 500 Hz) through white to +100 % bright (high pass up to 2 kHz), its RMS held.
- **FM 3>1, FM 3>2**: Osc 3 phase-modulates Osc 1 or 2 (100 % is 2π peak). **Ring 1x3**
  crossfades Osc 1 towards Osc 1 × Osc 3. **Osc3 Key** Off holds Osc 3 at C1 plus its Coarse and
  Fine, so it can be a drone or a fixed-rate modulator.

### Filter and amp

A TPT state-variable filter per voice: LP 12, BP, HP and Notch from one stage, LP 24 from two
(the second held at Q 0.707). Resonance 100 % approaches self-oscillation; a soft clip inside
the loop bounds it. Changing the type crossfades. Drive saturates the mix before the filter,
with a make-up gain that keeps a typical mix at its level, so Drive changes the tone more than
the volume (+3.3 dB RMS at 100 %). Cutoff follows the filter envelope (Env Amt, ±5 octaves,
scaled by velocity through Vel>Filter) and the key (Key Track 100 % = one octave per octave
from MIDI note 60).

### Modulation

Sources: LFO 1 (per voice, restarts on every note), LFO 2 (one for all voices; synced and with
the transport playing, it locks to the song position), Mod Env, Velocity, Key ((note − 60) / 48),
Wheel (CC 1), Pressure (channel or poly, the most recent wins per voice), Random (a new value per
note), Noise, Osc 3, Wander, Jitter, Grit.

Four kinds of random, per voice, each -1..1 except Random (0..1):
- **Random**: one value per note, held.
- **Wander**: glides to a new random target every 0.5 to 1.5 s (two 250 ms poles). A slow
  drift of pitch, position or cutoff; each note starts at its own point on the path.
- **Jitter**: the same every 40 to 120 ms through 20 ms poles: a smoothed sample-and-hold.
  This is what most players expect from "noise into cutoff".
- **Grit**: noise band passed 60 to 400 Hz: a rough, growly movement, between Jitter and Noise.
- **Noise**: white noise per sample. Into Cutoff it averages away within a few milliseconds
  and is heard as a fine rasp, not as movement (the `random` check measures it: the band above
  1.2 kHz moves 1.1 dB in 10 ms frames with Noise, 3.0 with Grit, 6.0 with Wander, 10.4 with
  Jitter, at 40 % around 1 kHz).

Destinations, at Amount 100 %: Pitch ±24 st; Pos 1-3 and Pos All, Warp 1-3, Level 1-3 and
Noise ±100 points; Cutoff ±5 octaves; Reso ±100 points; FM 3>1 ±100 points; Pan ±100 %; Amp
× (1 + m) clipped to 0..2; LFO 1 and LFO 2 Rate × or ÷ 8.

Noise and Osc 3 go in per sample into Pitch, the positions, the levels, Noise, FM 3>1, Cutoff
and Amp. Osc 3 into its own pitch, position or level uses its value at the start of each
16-sample chunk (a loop through itself has no per-sample order). Every other source updates
every 16 samples and is interpolated across them (Grit included: it is generated at that rate).
The Noise source is a stream of its own, independent of the Noise you hear.

### Voicing

8 voices. Poly, Mono (last note priority, every note retriggers) or Legato (the envelopes keep
running, the pitch glides). In Poly only a stolen voice glides. Sustain pedal (CC 64); All Notes
Off (CC 123) releases every voice, All Sound Off (CC 120) fades them in 8 ms; pitch bend ±Bend
semitones. A Sustain change glides over 10 ms on held notes.

## Controls

| Page | Q-Link columns |
|---|---|
| OSC 1 | WAVE: Table 1, Position 1, Warp 1, Warp Mode 1 · TUNE: Coarse 1, Fine 1, Level 1, Pan 1 · UNISON: Unison, Detune, Width, Drift |
| OSC 2 | WAVE · TUNE (as OSC 1, for Osc 2) · NOISE: Noise, Noise Color, Sub Level, Sub Wave |
| OSC 3 | WAVE · TUNE (for Osc 3) · CROSS: FM 3>1, FM 3>2, Ring 1x3, Osc3 Key |
| FILTER | FILTER: Cutoff, Resonance, Filter, Drive · SHAPE: Env Amt, Key Track, Vel>Filter · FILTER ENV: F Attack, F Decay, F Sustain, F Release |
| AMP | AMP ENV: Attack, Decay, Sustain, Release · VOICE: Mode, Glide, Bend, Vel Sens · LEVEL: Output |
| LFO | LFO 1: Sync, Rate, Div, Shape · LFO 2: the same · MOD ENV: Attack, Decay, Sustain, Release |
| MOD 1-4, MOD 5-8 (sub-tabs of LFO) | SOURCE: 4 × Src · DEST: 4 × Dst · AMOUNT: 4 × Amt |

The panel draws the oscillator's table as strata: every other one of its 64 frames as a layer,
position 0 at the front and 100 % at the back, each layer hiding what is behind it and coloured
by its depth. Beside the stack, one rail per oscillator with a bead at the position it plays
(the newest voice, with its modulation); beneath, that voice's amp envelope and the output
level. The OSC 2 and OSC 3 pages show their own oscillator's table; the other pages show
Osc 1's.

## Programs

**Init** (program 0, what Strata loads with) equals the parameter defaults: Osc 1 alone, a Basic
saw (Position 60) at Level 80, one copy, no drift; Osc 2 silent and Osc 3 a sine that only FM
and Ring would hear; the LP 24 open at 20 kHz with no resonance, drive or envelope; amp envelope
2 ms / 1 s / 100 % / 250 ms; nothing in the matrix, both LFOs and the mod envelope routed nowhere.

128 programs in eight blocks, each name a tag and a name:

| Tag | # | Programs |
|---|---|---|
| BASS | 1-20 | Fold Bass, Sub Floor, Rubber Squelch, Detune Tread, Pulse Punch, FM Knock, Growl Wobble, Bitcrush, Acid Slide, Sync Bite, Wood Thumb, Vowel Wah, Ring Iron, Hollow Square, Fat Stack, Mirror Grind, Phase Snap, Dark Matter, Muted Pluck, Boom Glide |
| LEAD | 21-38 | Vowel Lead, Sync Lead, Hyper Stack, Saw Classic, Square Pipe, Bend Scream, FM Solo, Fold Siren, Ether Sine, Fuzz Grit, Ring Robot, Pixel Hero, Yah Formant, Comb Flange, Flute Breath, Glitch Pulse, Octave Glide, Mirror Horn |
| PAD | 39-58 | Strata Pad, Choir Ahh, Warm Strings, Glass Sheen, Wander Vowels, Organ Haze, Harmonic Bloom, Low Reso, Comb Shimmer, Crystal Bed, PWM Ensemble, Breathing Choir, Sync Sweep, FM Clouds, Phase Silk, Digital Dusk, Fold Swell, Notch Phaser, Slow Swell, Sand Strings |
| KEYS | 59-72 | Tine Piano, Drawbars, Click Organ, Funk Snap, Harpsi Pluck, Synth Brass, Rave Stab, Reed Piano, Glass Keys, Soft Poly, FM Keys, Vocal Keys, Reso Poly, Mirror Keys |
| PLK | 73-86 | Glass Pluck, Nylon Pick, Pizz Strings, Harp Strum, Koto Bend, House Pluck, Byte Pluck, Fold Snap, Reso Ping, Sync Zap, Noise Pick, Phase Drop, Vowel Plink, Ring Pluck |
| BELL | 87-97 | Digi Bells, Tower, Glass Bowl, FM Chime, Gong Ring, Wood Mallet, Vibes Trem, Kalimba, Music Box, Comb Chimes, Steel Pan |
| SEQ | 98-109 | Trance Gate, Dub Wobble, Random Filter, PWM Pulse, Vowel Chop, Sync Steps, Tremolo Keys, Glitch Bits, Pump Pad, Comb Sweep, Pan Ping, Crush Pulse |
| FX | 110-127 | Wind Tunnel, Riser Up, Fall Down, Laser Zap, Robot Talk, Surf Wash, Deep Drone, Alien Chimes, Static Field, Siren, Space Pulse, Thunder Roll, Computer Bleeps, Dive Bomb, Shimmer Air, Bowed Metal, Ghost Voices, Warp Engine |

The nine programs from before the bank keep their values (Strata Pad, the old default, is now
PAD Strata Pad). A program is written in `src/Strata.cpp` as the values where it differs from
Init plus its matrix routings, and it sets only the sound: Steal, Dice Mode and the Viz values
keep what they were across a program change. The SEQ programs sync their LFOs to the tempo.

Levels are matched by loudness: the K-weighted (BS.1770 filters) loudest 100 ms of chord
48-55-60-64 at velocity 100, held 3 s. A Mono or Legato program plays one note of it and gets a
higher Output for that. The bank spans -2.2 to +1.7 dB around its median (Init the quietest,
PAD Strata Pad the loudest). Peaks, the worst of four and eight notes at velocity 100 and 127:
-0.6 dBFS at most (PLK Nylon Pick, eight notes at 127, where the output limiter works).

Each voice is scaled by 0.17 (-15.4 dB): chord 48-55-60-64 peaks near -9 dBFS on Init and -7 on
PAD Strata Pad. After Output, a 5 Hz DC blocker (a warped cycle can carry DC that the low passes
keep), a peak limiter at 0.75 and the same safety soft clip as the other Peacock synths:
untouched below 0.8, a knee towards 1.0 above.

## Dice

DICE rolls a new patch; Dice Mode says what it may touch. Every roll stays in ranges a person
would set by hand, and some values rest at 0 part of the time (Warp, Fine, Pan, the levels of
Osc 2 and 3, Noise, Sub, FM, Ring, Glide), so not everything is on at once.

- **Sound**: the three oscillators (table, position, warp and its mode, coarse in musical
  intervals, fine, level, pan), unison, detune, width and drift, noise and its colour, sub,
  FM 3>1, FM 3>2, Ring and Osc3 Key, the filter (cutoff 250 Hz to 12 kHz, resonance up to 65 %,
  type, drive up to 50 %, envelope amount, key track, Vel>Filter), the filter and amp
  envelopes, Glide and Vel Sens.
- **Motion**: both LFOs (sync, rate, division, shape), the mod envelope, and all eight matrix
  slots (source, destination, amount up to 60 %).
- **All** rolls both. **Nudge** varies the patch instead of replacing it: every Sound and
  Motion value moves at most a tenth of its range from where it is, and a choice changes one
  time in five.
- **Never rolled**: Output, Mode, Steal, Bend, the Viz values, Dice and Dice Mode.

After a roll that includes Motion, a matrix amount is held down where it would be harmful:
into Pitch 2 % from an audio-rate source (Noise, Osc 3, Grit), 3 % from an LFO and 8 % from
anything else (24 cents per percent); into Amp 50 %; an audio-rate source into Cutoff or FM 3>1
40 %.

## CPU

Measured with the render harness on a desktop CPU (Apple M1 Max) as a share of real time, best
of three 10 s renders, the notes held the whole time. The project budget on this harness is
0.3 % for a typical program and 0.6 % for the worst case.

- PAD Strata Pad (the default program before Init), eight-note chord held: **0.285 %** on a
  quiet machine. With the harness's default note length (held 6 of 8 s): 0.26 %. verify_all's
  four-note chord: 0.14 %. Idle: 0.02 %.
- Init (the default program), eight notes held: 0.281 %, measured while other builds kept the
  machine busy (load average 11-14); 0.272 % at load average 5. Under load PAD Strata Pad reads
  0.309-0.320 %, the same as the build before the bank on the same sound (0.319 against 0.318,
  interleaved). Now that it is not the default it is held to the 0.6 % of any program, not to
  the default's 0.3 %, which it met with no margin and failed on a busy machine.
- All 128 programs, eight notes held, one run each under that load: 0.09-0.55 %, median 0.30.
  The costliest, PAD Choir Ahh: 0.548-0.569 % best of three under load (0.53 quiet); then LEAD
  Hyper Stack 0.51, KEYS Rave Stab 0.50, BELL Gong Ring 0.50, SEQ Trance Gate 0.50.
- Worst case: **0.535 %** on a quiet machine (0.562-0.577 under load). Unison 4 on all three
  oscillators, each warped 50 % in Sync, Noise and Osc 3 into Pitch and into Cutoff, eight
  notes. Without the guard below it measures 1.27 %; with it, six voices sound, each oscillator
  with one copy.

**The guard.** Strata estimates, in units of 0.002 %, what the sounding voices cost (the model
is in `guardCost()` in `src/Strata.cpp`, fitted to 20 measured settings, which it predicts to
within 0.02 %). When eight voices would pass 275 units (0.55 %, plus the 0.02-0.03 % of an idle
instance), the unison count drops for every oscillator alike, never below one; extra copies fade
like a Unison change, so it is heard as a thinner stack. If one copy each is still over budget,
a new note in Poly takes the oldest voice above the number that fits, with the 8 ms fade of
All Sound Off. Two programs are touched, both at eight notes (the guard's model run over every
program): LEAD Hyper Stack plays three copies instead of four, PAD Digital Dusk one instead of
two. The voice limit acts only at note on, so a knob turned while eight
heavy notes are held can pass the budget until notes are released.

What limits it. PAD Strata Pad splits as 60 % control, 20 % table reads, 18 % filter and
2 % output stage (Time Profiler, eight notes held). Control is the per-voice work done every
16 samples: envelopes, the matrix, each oscillator's setup (mip level, warp coefficients, frame
pair, copy gains and pitches) and the phase sums the copies read from. It is scalar code per
voice and oscillator, so its cost grows with voices × oscillators, not with unison copies. A
copy itself is cheap: four samples per pass, two 8-byte loads per sample; the guard's 2.4 units
for a plain copy come to about 3.5 cycles per sample at 3.2 GHz, mixing included. The filter
runs four voices per vector, two stages in stereo, and is bound by arithmetic throughput.
PAD Strata Pad, then the default, was settled by this measurement: with three copies and LP 24 it measured 0.36-0.40 %,
over the budget; two copies and LP 12 measure 0.285 %. The worst case adds
per-sample exponentials for the noisy pitch, a per-sample cutoff with a reciprocal per filter
stage, and the warp kernels' extra reads.

The MPC is expected to run this about 25 times slower (the project's rule of thumb); Strata has
not been measured on the hardware.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Strata
python3 tools/verify_all.py Strata
.venv/bin/python -I ui/peacock_skin.py Strata --validate
.venv/bin/python -I plugins/Strata/tests/check.py                  # every check, a few minutes
.venv/bin/python -I plugins/Strata/tests/check.py --only clicks,cpu --keep /tmp/strata
```

`tests/check.py` plays timed MIDI scores through `tests/strata_host.cpp` and measures the
tables through `tests/tables_probe.cpp`; it compiles both on the fly.

Every check of the last full run (161, all passing):

| Check | What it measures | Result |
|---|---|---|
| tables | build time and size (15 builds), FFT round trip | median 29.8 ms, max 51.8 ms, 14.75 MB; FFT error 2e-6 |
| bandlimit | the worst alias image of every table at Position 0, 50 and 100 %, per octave C1-C8 (gate -45 dB) | -48.8 dB worst (C2, Digital at 100 %) |
| position | the morph between frames; a Position sweep's worst cycle-to-cycle step | crossfade error 0.9 %; a sweep steps 1.6-2.6x the median, a stepped read would be 29x |
| warpzero | Warp 0 is the plain table; 0.01 % is next to it | identical; -43 to -82 dB |
| warpalias | the worst alias floor of each warp mode at Warp 50 and 100 % on three frames, per octave C1-C8 (gate -40 dB to C5, -25 dB at C6) | Bend -69 to -45, Sync -57 to -49, Mirror -68 to -44, Crush -68 to -48 dB up to C5; at C6 -29 to -43 dB |
| tuning | Coarse, Fine, unison spread, Osc3 Key Off | worst 0.13 cent |
| subnoise | sub sine and square, noise colour tilt and level | noise RMS within 0.12 dB across Color |
| cross | FM 3>1 and 3>2 against Bessel sidebands, Ring 1x3 | sidebands within 0.001 dB |
| filter | each type against the analog prototype; Key Track, Env Amt, Vel>Filter; Drive | within 0.02 dB; cutoff ratios exact; Drive 100 +3.3 dB RMS |
| envelopes | amp and filter envelope times and levels, Vel Sens | attack 0.200 s, release within 2 % |
| matrix | every source and every destination against its panel equivalent | equal to -96 dB or better |
| audiorate | Noise and Osc 3 into Pitch and Cutoff really per sample | Noise: within 0.7 dB of a per-sample model, 9-23 dB from a control-rate one; Osc 3: true sidebands 54 dB (Pitch) and 111 dB (Cutoff) over folded ones |
| lfosync, voicing, pedal, bend, controllers | tempo sync, Mono / Legato / glide, sustain, bend range, wheel and pressure | all within 0.01 semitone or 2 degrees |
| recall | every program traced out of the plugin and set again by name (95 values): same values, same sound; program 0 is Init and equals the defaults; Steal and Dice Mode survive a change through all 128 programs; names "TAG Name", 24 characters at most, one block per tag | 0 mismatches, sample-identical; longest name 19 |
| distinct | every two programs | at least 8 parameters apart (FX Siren and FX Computer Bleeps) |
| clicks | every parameter moved while a chord plays (two bases on PAD Strata Pad), tables, warp modes, program changes, idle; two positive controls (gate 4) | worst 1.91 (idle); controls 5.4 and 8.2 |
| bounded | Resonance 100, Drive 100, every source at full level, eight notes at velocity 127, each filter type, 20 s, Output -24 dB | no NaN or Inf; the last 5 s within 0.19 dB of seconds 5-10; peak -19.1 dBFS |
| programs | each program, 4 and 8 notes, velocity 100 and 127 (block 128; Init and the nine older programs at 32/128/512 too); loudness within 6 dB of the median; 40 random patches | worst -0.62 dBFS (PLK Nylon Pick); DC -77 dBFS or lower; loudness -2.2 to +1.7 dB; random -0.4 dBFS, no NaN or Inf |
| dice | each mode, eight rolls: only its group moves, never-rolled values stay, the button springs back | 8 distinct patches per mode, peaks -4.4 dBFS or lower; Nudge's largest knob step 0.19 |
| guard | the voice limit takes the oldest voices in the worst case | 6 of 8 voices sound; the first two are gone (-124 dB) |
| cpu | Init, the costliest program and the worst case, 8 notes held | 0.272, 0.544 (PAD Choir Ahh) and 0.554 % at load average 5 |

## Known limits

- Warped notes alias at the top of the keyboard: a warped saw's steps and corners are corrected
  to two samples, and above about C6 what is left is audible (the table above). Oversampling
  would fix it and costs twice the reads.
- Notes below F2 roll off above their 256th harmonic (8.4 kHz at C1).
- The guard's voice limit acts at note on only (see CPU).
- Osc 3 modulating its own pitch, position or level does so at the 16-sample rate.
- Noise and Osc 3 into the LFO rates update every 16 samples; LFO 2 Rate as a destination
  follows the newest voice, because LFO 2 is shared.
- Sub-tabs (MOD 1-4, MOD 5-8) follow the SDK documentation but have not been verified on the
  hardware, and nothing here has been measured on an MPC.

## Project layout

- `plugin.json`: the manifest (uid `PsTr`).
- `src/Strata.cpp`: parameters, programs, MIDI and voices, the matrix, the CPU guard, the
  output stage.
- `src/strata_dsp.h`: vector types, envelopes, LFOs, the oscillator read kernels, the filter
  lanes.
- `src/strata_tables.h`: the sixteen tables' formulas, the FFT, the mip levels.
- `ui.json`: the fallback skin (SDK kit). The generated skin in `skins/` wins when present
  (`ui/peacock_skin.py`, `ui/art_strata.py`).
- `tests/check.py`, `tests/strata_host.cpp`, `tests/tables_probe.cpp`: the checks above.

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands) and Peacock's shared
`peacock::VizValue`, `peacock::vizParam`, `peacock::valueWithUnit` and `peacock::levelToUnit`
(MIT). No third-party
code beyond those; the FFT and every table formula are Strata's own.
