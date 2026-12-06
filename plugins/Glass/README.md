# Glass

A physical-modelling synthesizer for Akai MPC standalone hardware, by Peacock.

Objects that do not exist, struck, plucked, bowed and blown. Each of eight voices is sixteen
modal partials, resonators tuned and damped by a Material (Skin, Wood, Stone, Glass, Metal,
Bell) that morphs smoothly from one family to the next, so a turn of the knob slides a marimba
bar into a slab of stone or a plate into a bell. A mallet, a pluck, a bow or a breath sets them
ringing; a closed tube can sing along at odd harmonics. Every partial can drift on its own and
beat against a close twin, so a held note never sits still. There are no samples: every sound
is computed while it plays.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Glass` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Load Glass on a plugin track: it is listed under External Plugins.
- Glass is an instrument, so it does not run on the MPC Sample.

Third-party plugins can crash the MPC. Save your project before you try a new plugin.

## Signal flow

```
per voice:  Exciter (Strike | Pluck | Bow | Blow; Hardness, Pressure, Noise)
            ─> 16 partials (Material, Inharm, Position, Decay, Damping, Damper; Drift, Beat, Sag)
            ─> partial pans (Width) ─┬─ dry ─────────────────────────────┬─> sum
                                     └─ tube at Tube Tune (odd harmonics) ┘
all voices: sum ─> filter (LP / BP / HP) ─> DC blocker (5 Hz) ─> Output + 9.5 dB
            ─> ceiling (-1 dBFS)
```

### The body

A partial is a two-pole resonator in coupled form: a rotation by its frequency, scaled by its
decay every sample. Its amplitude never jumps when the frequency or the decay changes, so pitch,
drift, glide, the LFO and the damper move every partial without a click.

| Material | Value | What it models |
|---|---|---|
| Skin | 0 | a membrane's modes (Bessel zeros): 1, 1.59, 2.14, 2.30 ... |
| Wood | 20 | a marimba bar, its arch tuned so the second mode sits near the double octave |
| Stone | 40 | a thick slab: dense, slightly stretched, dull |
| Glass | 60 | a free bar's bending modes (1, 2.76, 5.40, 8.93 ...) with faint torsional ones |
| Metal | 80 | a plate or gong: many close, inharmonic modes that ring long |
| Bell | 100 | prime, hum (an octave under), minor-third tierce, quint, nominal and up |

Between two materials the ratios interpolate in log frequency, so the midpoint of two partials
is their geometric mean, and the panel shows "Glass 40" for 40 % of the way to Metal.

- **Inharm** pulls the ratios to their nearest harmonics (0 %), leaves the material's own
  (50 %) or pushes them twice as far (100 %).
- **Position** is where the object is played: the edge (0 %) excites every partial a little,
  the centre (100 %) cancels partials 2, 4, 6 and up.
- **Decay** is the T60 of the note's own partial at middle C, 50 ms to 30 s; a higher key rings
  a little shorter. **Damping** sets how much faster the upper partials die: 0 % all as long as
  the note, 50 % the material's own law, 100 % twice it. **Damper** is what happens at key up:
  nothing at 0 % (the object rings out), a T60 of 50 ms at 100 %.
- **Tube**: a pipe closed at one end, tuned **Tube Tune** semitones from the note, that rings
  at odd harmonics and blends with the body. It follows the key (this is the object's size),
  rings up to 2.5 s with the Decay and is darkened by Damping.

### The exciters

- **Strike**: a mallet. Hardness is the contact time, 6 ms (felt) to 0.07 ms (steel), and
  velocity makes it harder. Pressure under 50 % lets the mallet bounce; over 50 % presses it
  into the object, a dead stroke. Noise adds the click of the hit.
- **Pluck**: a short snap with the partials tilted by Hardness (finger to plectrum) and a pitch
  that bends in by up to 53 cents and settles in 25 ms (Pressure: how hard the pull).
- **Bow**: friction, computed sample by sample: the bow's speed against the object's motion
  under it through a stick-slip curve. Pressure presses harder: louder, more rosin, a steeper
  grip. Noise is the rosin.
- **Blow**: breath through a low pass (Hardness: brightness) into the partials; Pressure
  overblows towards the upper partials; Noise lets the air itself be heard. With Tube on, the
  breath goes through the tube too: bottles and flutes.

The mod wheel and pressure (channel or poly aftertouch) add to Pressure for Bow and Blow. Attack
swells a struck or plucked note in; for Bow and Blow it is the time the bow or breath takes to
push.

### Life

- **Drift**: each partial wanders on its own path, up to ±35 cents at 100 %.
- **Beat**: each partial becomes a close pair, up to 12 cents apart, beating slower or faster
  per partial and at a different phase left and right.
- **Sag**: the pitch starts up to ±12 semitones away and settles as the note rings.
- **Width**: the partials alternate across the stereo field, each at its own distance.
- **LFO**, one per voice: Sine, Triangle, Saw, Square, S&H and Drift (a smooth random), free or
  synced to the tempo (locked to the song position while the transport runs), into Position
  (±50 points), Material (±50 points) and Pitch (±12 st).

### Filter, voicing and output

A state-variable filter on the voices' sum: LP, BP or HP, Resonance up to Q 25, crossfaded on a
change of type. 8 voices; Steal says which held note gives way when all are busy (Released, the
default, never cuts a held key). Mode: Poly, Mono (last-note priority, every note strikes again
and the object rings on into it), Legato (the pitch moves, nothing is struck), Poly 2 (a repeated
key strikes its own voice again instead of stacking). Glide, Transpose ±24 st, pitch bend ±Bend
semitones, sustain pedal (CC 64). All Notes Off (CC 123) releases, so the objects ring out under
the Damper; All Sound Off (CC 120) fades them in 8 ms. A program change fades the sounding notes
over 25 ms.

After Output comes a fixed +9.5 dB and the ceiling. The gain is the set's: measured on the set's
shared phrase Glass's bank played 5 LU under the other instruments' bank median and Init, at
Output 0, 5.6 LU under their Init -- quiet enough that a player would reach for the gain after
loading it, so the gain is here instead. +4 dB brought the bank level with the set; 5.5 dB more
brings Init there, and every program's Output is 5.5 dB under the value it was levelled with, so
the bank sounds as it did. It is not a parameter -- Output still reads what the panel shows, and
the +9.5 dB is the same for every program.

The ceiling is -1.0 dBFS, the set's peak rule, held by the shape of the clip rather than by each
program's level, so it holds at any velocity and polyphony. A struck body has a 20 dB crest
factor, so the level the set asks for lands on the strike's first millisecond: eight hard notes
landing on one sample reached +6 dB over full scale without it (measured on a probe build). A
limiter cannot catch that without lookahead -- a 0.2 ms attack passes the whole transient, also
measured -- so the shoulder does it, tape-style: unity slope to -4.4 dBFS, then a tanh that
cannot pass -1.0 dBFS.

There is no built-in reverb: put Halo after Glass.

## Controls

| Page | Q-Link columns |
|---|---|
| GLASS | EXCITER: Exciter, Hardness, Pressure, Noise · BODY: Material, Inharm, Position, Decay · RING: Damping, Damper, Tube, Tube Tune |
| MOTION | LIFE: Drift, Beat, Sag, Width · LFO: LFO Sync, LFO Rate (or LFO Div when synced), LFO Shape · DEPTH: LFO>Pos, LFO>Matl, LFO>Pitch |
| PLAY | FILTER: Cutoff, Resonance, Filter, Attack · VOICE: Mode, Steal, Glide, Bend · LEVEL: Vel Sens, Transpose, Output |
| DICE | Dice, Dice Mode |

The sixteen Q-Links, in groups of four: Material, Decay, Position, Inharm · Hardness, Pressure,
Drift, Beat · Damping, Tube, Cutoff, Noise · Width, LFO>Matl, Damper, Output.

The panel draws a quartz crystal. Its six bands, bottom to top, light with the energy of the
partial groups 1, 2, 3-4, 5-7, 8-11 and 12-16, so a dark wooden thump lights the base and a
steel strike the tip; a spark beside it flashes with the exciter, and the output level sits
beneath.

## Programs

**Init** (program 0, what Glass loads with) equals the parameter defaults: a soft mallet
(Hardness 55, Noise 10) on a glass bar (Material 60, Inharm 50, Position 30), Decay 2.5 s,
Damping 50, Damper 30, nothing moving, the filter open, Width 50, Vel Sens 60. On the set's
shared phrase it plays at -18.3 LUFS, on the set's Init (-18.2), and peaks at -1.08 dBFS.

128 programs in ten blocks, each name a tag and a name:

| Tag | # | Programs |
|---|---|---|
| MALLET | 1-13 | Felt Marimba, Glass Vibes, Kalimba Drift, Hollow Log, Steel Pan Ghost, Toy Piano, Soft Celesta, Bouncing Stone, Dead Stroke, Gamelan Bonang, Tongue Drum, Bright Xylo, Warped Music Box |
| BELL | 14-26 | Church Fog, Hand Bell, Tubular, Slow Detune, Glass Chime, Wind Chimes, Cracked Bell, Tiny Cymbal, Underwater, Agogo, Distant Carillon, Gong Swell, Prayer Bell |
| BOWL | 27-38 | Singing Bowl, Struck Bowl, Crystal Bowl, Tibetan Rim, Water Bowl, Bowl Swarm, Rim Ring, Copper Basin, Small Bowl Bounce, Breath Bowl, Low Gong Bowl, Healing Fifths |
| BOWED | 39-51 | Glass Rod, Metal Plate, Musical Saw, Cello Ghost, Wood Fiddle, Cymbal Scrape, Stone Moan, Vibraphone Bow, Ice Shelf, Erhu Glide, Rusty Hinge, Bell Drone, Wire Fence |
| GLASS | 52-64 | Wine Glass, Glass Harmonica, Shard Mallet, Bottle Blow, Glass Marimba, Frozen Lake, Prism Keys, Window Tap, Thin Ice, Chandelier, Lens Flare, Crystal Pluck, Breath Glass |
| WOOD | 65-77 | Wood Block, Log Drum, Balafon, Box Pluck, Temple Blocks, Hollow Bamboo, Seed Rattle, Wooden Flute, Bowed Branch, Driftwood, Slit Drum, Clave Dust, Soft Mallet Bass |
| METAL | 78-90 | Spring Plate, Anvil, Low Steel Drum, Rail Strike, Brake Drum, Pipe Clang, Tin Can, Bent Tine, Gong Roll, Thunder Sheet, Cymbal Swell, Robot Chime, Wire Pluck |
| BREATH | 91-102 | Bottle Choir, Shakuhachi, Ocarina, Wind in Pipes, Overblown Flute, Glass Whistle, Breathing Bell, Pan Pipes, Hollow Wind, Tube Drone, Steam Valve, Whispering Plate |
| PAD | 103-115 | Glass Cathedral, Frozen Choir, Aurora Plate, Slow Bloom, Tide Bowls, Drifting Organ, Breathing Glass, Warm Wood Drone, Bell Haze, Northern Ice, Stone Circle, Shimmer Field, Sunken Organ |
| FX | 116-127 | Glitch Shards, Laser Ice, Rising Metal, Broken Radio, Wobble Bowl, Morphing Object, Sonar Ping, Drunk Clock, Metal Rain, Alien Throat, Spectral Smear, Collapse |

A program is written in `src/glass_programs.h` as the values where it differs from Init, and it
sets only the sound: Steal, Dice Mode and the Viz values keep what they were across a change.

Levels are matched by loudness: the K-weighted (BS.1770 filters) loudest 100 ms of chord
48-55-60-64 at velocity 100, held 3 s (one note for Mono and Legato programs), aimed at -18.5 for
struck sounds and -19.5 for held ones, in 0.5 dB steps of Output, then held down so four notes
peak under -1.5 dBFS -- aim points from before the set's gain, which every program carries
equally, so the bank's shape is unchanged and it now sits where the rest of the set does. The
bank after Init spans -4.9 to +1.1 dB around its median of -15.38 (WOOD Seed Rattle the quietest,
a dry click; GLASS Glass Marimba the loudest). Init is levelled against the set's Init instead
(above), which puts it 7.1 dB over the bank's median on this measure. Eight notes at velocity 127 reach the ceiling on the
hardest mallets, which is where they stop: -1.00 dBFS (MALLET Kalimba Drift).

## Dice

DICE rolls a new patch; Dice Mode says what it may touch. Every roll stays in ranges a person
would set by hand, and some values rest at a neutral setting part of the time (Pressure and
Inharm at 50, Tube, Attack, Drift, Beat, Sag and the LFO depths at 0).

- **Sound**: the exciter (Strike most often), Hardness, Pressure, Noise, Material, Inharm,
  Position, Decay (300 ms to 12 s), Damping, Damper, Tube and Tube Tune (musical intervals),
  Width, the filter (cutoff 1.5 to 20 kHz, resonance up to 40 %, LP most often), Attack and Vel
  Sens. A rolled HP gets a cutoff of 40-400 Hz and a rolled BP 300-2500 Hz, so both are heard.
- **Motion**: Drift, Beat, Sag, and the LFO (sync, rate, division, shape, and its depths into
  Position, Material and Pitch, the last at most ±0.3 st).
- **All** rolls both. **Nudge** varies the patch instead of replacing it: every Sound and
  Motion value moves at most a tenth of its range, and the filter keeps its type.
- **Never rolled**: Output, Mode, Glide, Transpose, Bend, Steal, the Viz values, Dice and Dice
  Mode.

## CPU

Measured with the render harness on a desktop CPU (Apple M1 Max) as a share of real time, best
of three renders, the notes held the whole time. The project budget on this harness is 0.3 % for
the default program and 0.6 % for the worst case. Every figure below was taken while other
builds kept the machine busy (load average 7-8); a quiet machine reads lower.

- Init (the default program), eight notes held 10 s: **0.133 %**; with Decay 30 s, so that no
  partial dies away and none is skipped: 0.264 %. verify_all's four-note chord: 0.110 %.
- All 128 programs, eight notes: the costliest is PAD Warm Wood Drone, **0.517 %** (bowed, with
  the tube, Drift and Beat).
- Worst case: **0.571 %**: Bow at Material 70 with Decay 30 s, Tube 60, Drift 60, Beat 60, the
  LFO on Material and Position (every partial recomputed every other tick), Resonance 40, eight
  notes. verify_all's worst: 0.444 %.

What it costs. The partials run four voices to a vector, sixteen partials each, four multiplies
per partial per sample. Bow is the dearest exciter: its force depends on the
object's motion under the bow, so the lowest eight partials of every bowed voice run in
lockstep with the friction curve sample by sample. Everything else (pitch, drift, material,
decay laws, the exciters' weightings, pans and beating) is computed every 32 samples, and only
what moved: a struck note with nothing turning costs little more than its resonators. Pitch and drift are
recomputed every other control tick.

The MPC is expected to run this about 25 times slower (the project's rule of thumb); Glass has
not been measured on the hardware.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Glass
python3 tools/verify_all.py Glass
.venv/bin/python -I ui/peacock_skin.py Glass --validate
.venv/bin/python -I plugins/Glass/tests/check.py                  # every check, a few minutes
.venv/bin/python -I plugins/Glass/tests/check.py --only clicks,cpu --keep /tmp/glass
```

`tests/check.py` plays timed MIDI scores through `tests/glass_host.cpp`, which it compiles on
the fly.

Every check of the last full run (75, all passing):

| Check | What it measures | Result |
|---|---|---|
| tuning | struck C1-C7 and bowed C2-C6, every material | struck within 0.006 cent; bowed worst 10.2 cents: Skin 6.3, Wood 5.3, Stone 8.1, Glass 5.6, Metal 10.2, Bell 8.3 |
| partials | each material's partials against its table; Inharm 0 harmonic and 100 twice as far; the Material morph at the geometric mean | within 0.012 cent |
| decay | Decay as T60 at middle C; the Damping law; the Damper | 1.001 and 1.007 of the set T60; law exact to 0.4 %; Damper 100 % -60 dB in 55 ms, 0 % -1.8 dB after 1 s |
| exciters | Hardness and velocity brighten; bounce and dead stroke; Bow and Blow sustain and stop; Pluck's snap | centroid 301, 548, 682 Hz at Hardness 10, 50, 90; 13 hits at Pressure 0, a -64 dB choke at 100; sustain within 0.3 dB; snap 41 cents to 0.04 in 100 ms |
| motion | Beat, Drift, Sag, Width | Beat 0.3 to 15 dB swing; Drift 0.3 to 37 cents; Sag 184 cents settling to 0.6; Width 0 mono |
| tube | odd harmonics, in tune | the third harmonic 47 dB over the second; 0.004 cent |
| lfosync | 1/8 at 120 and 90 BPM | 4 and 3 Hz, ±100 cents, phase within 6 degrees |
| voicing, pedal, bend | Mono strikes and Legato does not, last-note priority, Glide's 95 % time, sustain, bend range | within 0.01 cent; glide 0.196 s for 0.2 |
| steal | each Steal mode with all voices busy; repeated keys in Poly and Poly 2; a chord kept while a line is overdubbed | the expected note gives way in every mode |
| controllers | wheel and channel or poly pressure add to Pressure, which is heard | equal to Pressure 75 within 0.01 dB; Pressure 25 2.15 dB softer |
| recall | every program traced out of the plugin and set again by name (36 values); program 0 is Init and equals the defaults; Steal and Dice Mode survive all 128 changes; names "TAG Name", 24 characters at most | 0 mismatches, sample-identical; longest name 23 |
| distinct | every two programs | at least 3 parameters apart (Init and FX Laser Ice) |
| clicks | every parameter moved while a chord plays, two bases (bowed and steady; struck with everything moving); program changes; idle; a positive control (gate 4) | worst 2.66 (Cutoff, struck base); program changes 1.15; control 23 |
| bounded | Bow with Tube, Resonance 100 and Pressure 100; Bow into BP; Blow into the tube; eight notes at velocity 127, 20 s, Output -12 dB | no NaN or Inf; the last 5 s within 0.11 dB of seconds 5-10; peak -1.00 dBFS (the ceiling) |
| programs | each program, 4 and 8 notes at velocity 100 and 127; every peak at or under -1 dBFS; loudness after Init within 6 dB of the median; Init on the set's phrase within 1 LU of -18.2 LUFS, peak at or under -1 dBFS; 40 random patches at Output -6 dB | worst -1.00 dBFS (Init, 520 renders); DC -69 dBFS or lower; loudness -4.9 to +1.1 dB; Init -18.3 LUFS, -1.08 dBFS; random -1.00 dBFS, no NaN or Inf |
| dice | each mode, eight rolls: only its group moves, never-rolled values stay, the button springs back | 8 distinct patches per mode; peaks -1.02 dBFS or lower (a roll plays at Init's level, Output 0, and the ceiling holds it); Nudge's largest knob step 0.084 |
| cpu | Init, Init at Decay 30 s, the costliest program and the worst case, 8 notes, best of 3 | 0.134, 0.261, 0.516 (PAD Warm Wood Drone) and 0.574 % at load average 7-8 |

## Known limits

- A bowed note is pulled off pitch by the friction, up to 10 cents (Metal, C2-C6); a struck
  one is exact.
- On the sparse materials (Skin to Glass) a bow locks to the first partial whatever the
  Pressure, so Pressure changes the level, the rosin and the bite more than the colour; on Metal
  and Bell it also brightens. Between Metal and Bell (Material 86-99) a bow can lock onto the
  hum, an octave under the note, rather than the prime.
- Eight hard mallets at full velocity reach the ceiling on the loudest programs, which holds
  them at -1 dBFS; the shoulder is audible as a touch of tape on the strike.
- No reverb or space of its own: use Halo.
- Nothing here has been measured on an MPC.

## Project layout

- `plugin.json`: the manifest (uid `PgLs`).
- `src/Glass.cpp`: parameters, programs, MIDI and voices, Dice, the output stage, the
  visualiser values.
- `src/glass_engine.h`: the materials, the partials, the exciters, the tube, the LFO and the
  post filter, four voices to a vector.
- `src/glass_programs.h`: the 127 programs after Init.
- `ui.json`: the fallback skin (SDK kit). The generated skin in `skins/` wins when present
  (`ui/peacock_skin.py`, `ui/art_glass.py`).
- `tests/check.py`, `tests/glass_host.cpp`: the checks above.

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands) and Peacock's shared
`peacock::analog`, `peacock::Dice`, `peacock::Voices`, `peacock::VizValue`, `peacock::vizParam`,
`peacock::valueWithUnit` and `peacock::levelToUnit` (MIT). No third-party code beyond those; the
material tables and the models are Glass's own.
