# Flint

A drum synthesizer for Akai MPC standalone hardware, by Peacock.

Eight synthesised voices (Kick, Snare, Clap, Closed Hat, Open Hat, Low Tom, High Tom, Perc),
each a small synth with four models: analog circuits, FM, physical models (a struck membrane,
a bar, a plate, glass) and sculpted noise. One kit can put an analog kick beside a wooden log
drum and an FM zap. **Vary** makes every strike a little different, so a repeated hit is never
a machine gun, and **Drift** lets the whole kit wander slowly out of tune. Eight outputs: every
voice on 1-2, or split over four stereo pairs for the MPC's mixer. Nothing is sampled.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Flint` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Load Flint on a plugin track: it is listed under External Plugins.
- Flint is an instrument, so it does not run on the MPC Sample.

Third-party plugins can crash the MPC. Save your project before you try a new plugin.

## Playing it

MIDI notes 36 to 43 play Kick, Snare, Clap, C.Hat, O.Hat, L.Tom, H.Tom and Perc. Every other note wraps onto the same
eight: note 44 is the Kick again, 48 the O.Hat, 60 the Kick.

- Drums are one-shots: note offs are ignored, and a strike always plays out its decay.
- A new strike of a voice starts fresh while the last one fades out over 4 ms: fast rolls never
  click and never cut a tail dead.
- The closed hat chokes the open hat (an 8 ms fade) while **Hat Choke** is on.
- Velocity sets the level and, a little, the brightness (Vel Sens; velocity 100 is neutral).

## Signal flow

```
note on -> voice (note - 36) mod 8 -> its knobs, read at the strike
  (Model, Tune, Decay, Tone, Shape; + Drift, + Vary, + velocity)
  -> the model writes the strike's recipe -> a fresh slot plays it
strike: body (sine with pitch sweep | FM pair | up to 8 resonators | up to 6 band-limited squares)
        + noise (filtered; one decay, clap bursts or crackle) + click
        -> post filter -> soft clipper -> gain
voice:  its strikes -> Level, Pan -> its output pair (Routing)
pair:   DC blocker (5 Hz) -> Tone (tilt) -> Drive (tanh) -> Output -> ceiling (-1 dBFS)
```

A strike's knobs are read when it starts and never change while it sounds, so turning Model,
Tune, Decay, Tone or a shape control cannot click; the next hit takes the new value. Level and
Pan glide over 12 ms, Drive, Tone and Output over 20 ms, and a Routing change crossfades each
voice between pairs over 20 ms.

## Voices and models

Every knob means the same in every model of a voice. **Tune**: semitones from the voice's base
pitch (Kick 50 Hz, Snare 180, Clap 1150, hats 300, Low Tom 98, High Tom 147, Perc 520).
**Decay**: the body's time to -60 dB. **Tone**: dark to bright (a filter, drive, a mallet's
hardness or an FM index). The fifth knob is the voice's own character control.

| Voice | Its control | Models |
|---|---|---|
| Kick | Punch | **Analog**: a sine falling from above its pitch; Punch is how far and how fast. **Hard**: a held, driven sine with a fast sweep and a noisy tick. **FM**: Tone moves the modulator's ratio (0.5 to 3, inharmonic between), Punch the index and the sweep: knocks, zaps, growls. **Skin**: a struck membrane; Tone is the beater, Punch the head's pitch drop as it settles |
| Snare | Snap | **Analog**: two sines and noise for the wires; Snap is the wires. **FM**: an inharmonic, clanging body. **Skin**: a struck head whose wires rattle with it. **Crack**: a rim's high, short modes and a sharp band of noise |
| Clap | Spread | **Analog**: four bursts of band-passed noise, then the tail; Spread spaces them. **Crowd**: eight hands, each its own pitch and moment. **Foley**: one slap into a small woody body; Spread is its resonance. **Crackle**: sparse impulses whose rate falls with the decay: leaves, embers |
| C.Hat, O.Hat | Metal | **Analog**: six squares at inharmonic ratios and noise through one band; Metal is the squares' share. **Noise**: a band of noise; Metal is its resonance, up to a whistle. **FM**: a bright inharmonic pair. **Plate**: a struck metal plate's modes; Metal spreads them apart |
| L.Tom, H.Tom | Bend | **Analog**: a sine with a falling pitch and a soft thump. **Skin**: a struck membrane; Bend is its settling pitch. **FM**: a synth tom, a falling "pew" at full Bend. **Log**: a slit drum's wooden tongue, a fifth higher |
| Perc | Ring | **Wood**: a struck bar; Ring is how long its upper modes last. **Cowbell**: two squares a near fifth apart through a band. **Glass**: four modes, each a pair a little apart, so they beat. **Zap**: a sine diving from far above |

Each model is trimmed so that all four models of a voice are equally loud at the defaults
(K-weighted, the loudest 100 ms of one strike at velocity 100): switching a model changes the
sound, not the level.

**Vary** (per voice), a fresh random draw at every strike; at 100 %: pitch +-60 cents, decay
x/ 2^0.4, Tone +-12 and the shape control +-10 points, level +-3 dB. **Drift** (the kit): each
voice follows its own slow random walk, a new target every 0.6 to 1.8 s; at 100 %: +-50 cents,
decay x/ 2^0.25 and Tone +-8 points.

## Controls

Pages, most-played voices first; a function key with two pages cycles them (the dots under the
tagline show which):

| Key | Pages | Q-Link columns |
|---|---|---|
| 1 | KICK | KICK: Model, Tune, Decay, Tone · HIT: Punch, Vary, Level, Pan |
| 2 | SNARE, CLAP | the same for Snare (Snap) and Clap (Spread) |
| 3 | C.HAT, O.HAT | the same for the hats (Metal) |
| 4 | L.TOM, H.TOM | the same for the toms (Bend) |
| 5 | PERC | the same for Perc (Ring) |
| 6 | KIT, DICE | BUS: Drive, Tone, Routing, Output · PLAY: Vel Sens, Drift, Hat Choke · DICE: Dice, Dice Mode |

- **Model** (choice, four per voice), **Tune** -24 to +24 st, **Decay** 10 ms to 5 s, **Tone**
  0-100 %, the shape control 0-100 %, **Vary** 0-100 %, **Level** 0-100 %, **Pan** -100 to
  +100 % (equal power), for each of the eight voices.
- **Output** -24 to +12 dB. **Drive** 0-100 %: bus saturation per output pair (tanh, with a
  make-up gain that keeps quiet material at its level). **Tone** -100 to +100 %: a tilt around
  650 Hz, +-6 dB at the ends. **Vel Sens** 0-100 %. **Drift** 0-100 %. **Hat Choke** On/Off.
- **Routing**: **All Main** (default) or **Split**: Kick, Snare and Clap on outputs 1-2, the
  hats on 3-4, the toms on 5-6, Perc on 7-8. The main voices stay on the main pair; hats and
  toms, the voices most often treated as a group, get a pair each. In the MPC's mixer, choose
  the plugin track's outputs to give each pair its own channel. If a host gives Flint fewer than
  eight outputs, a pair it lacks plays on 1-2.
- **Dice**, **Dice Mode**: below.

The visualisation: a flint, struck, throwing one spark per voice. A spark lights from the stone
to its ember when its voice strikes and burns away from the stone outwards as the strike
decays. Below it, the outputs each voice leaves by.

## Programs

**Init** (program 0) equals the defaults: an analog kit (every voice on its first model), Vary
and Drift at 0, no Drive, Routing All Main.

64 kits in eight blocks of eight, each name a tag and a name:

| Tag | # | Programs |
|---|---|---|
| ANALOG | 1-8 | Warm Circuit, Long Boom, Tight Funk, Hard Drive, Soft Room, Cowbell Fever, Steel Pulse, Night Drive |
| IDM | 9-16 | Brittle Code, Drill Glass, Rubber Machine, Folded Paper, Acid Rain, Bent Wires, Pulse Lattice, Grain Swarm |
| GLITCH | 17-24 | Zap Fragments, Bitten Signal, Static Bloom, Broken Modem, Shard Loop, Spark Gap, Data Rot, Insect Logic |
| EARTH | 25-32 | Hand Drums, Log Drum Circle, Wooden Room, Clay Pots, Forest Floor, Frame Drum, Bamboo Rain, Tongue Drum |
| METAL | 33-40 | Foundry, Bell Tower, Chain Mail, Gamelan Steel, Pipe Works, Cymbal Wash, Rust Engine, Anvil Strike |
| DUB | 41-48 | Deep Pressure, Basement Steppers, Sub Rumble, Echo Chamber, Heavy Weight, Rainy Yard, Late Night Lab, Low Tide |
| MICRO | 49-56 | Click Grid, Glass Dust, Tick Tock, Pin Drop, Paper Cuts, Circuit Bent, Sand Grains, Crystal Lattice |
| CINEMA | 57-64 | Titan Impact, Trailer Hits, Iron Doors, Dust Storm, Monolith, War Drums, Collapse, Deep Space |

ANALOG is the warm reference; IDM and GLITCH mix FM and physical voices with more Vary and
Drift; EARTH is skins, logs, wood and hands; METAL plates, bells and driven FM; DUB deep and
dark with long tails; MICRO tiny, bright and short; CINEMA long, heavy impacts. Two kits (METAL
Cymbal Wash, DUB Echo Chamber) turn Hat Choke off so the open hat rings over the closed one.

A kit sets the sound only: Routing, Dice Mode and the Viz values keep what they were across a
program change, so a split mixer setup survives browsing the bank. Strikes still sounding at a
program change fade out over 8 ms.

Levels are matched by loudness: each kit's Output brings it to Init's K-weighted power over a
two-bar groove of all eight voices at 120 bpm (accents at velocity 127). The bank spans -0.8
to +0.1 dB around its median (MICRO Tick Tock the quietest; four MICRO kits stop short of the
match to keep 1.2 dB of headroom on their sharpest transients). Peaks over that groove: -1.30
dBFS at most (MICRO Glass Dust).

The output ends in a ceiling, the set's peak rule: unity to -1.94 dBFS, then a tanh shoulder
that cannot pass -1.0 dBFS. It costs the bank nothing (the median and the spread are the same to
the tenth of a decibel) and it is what holds the rule on the sharpest kits at velocity 127,
where four of them used to pass it -- MICRO Pin Drop read -0.02 dBFS.

## Dice

DICE rolls a new kit; Dice Mode says what it may touch.

- **Sound**: each voice's Model (any of four), Tune and Decay inside that voice's territory (a
  kick stays a kick: Tune -7..+7 st and Decay 150 ms to 1.4 s; a closed hat 25-160 ms), Tone
  15-85 %, the shape control 10-90 %, the pans of Clap, the hats and toms and Perc, Drive (5-50
  %, off two times in five) and Tone (-40..+40 %, flat three times in ten). After a roll the
  kit stays a kit: the open hat rings at least twice as long as the closed one and sits where
  it does, and the low tom stays at least three semitones under the high tom whatever their
  models.
- **Motion**: each voice's Vary (5-60 %, 0 three times in twenty, so some voices stay tight)
  and Drift (5-60 %, 0 one time in five).
- **All** rolls both. **Nudge** varies the kit instead of replacing it: every value moves at
  most a tenth of its range and a model changes one time in five.
- **Never rolled**: Output, the eight Levels (the kit's balance), Vel Sens, Hat Choke, Routing,
  the Viz values, Dice and Dice Mode.

## CPU

Measured with `tests/check.py` on a desktop CPU (Apple M1 Max) as a share of real time, best of
three 10 s renders at block 128, three runs each. The project budget on this harness is 0.3 %
for the default program and 0.6 % for the worst case. Other builds kept the machine busy (load
average 9 to 16) during these runs; an earlier quiet run, before the bank, read 0.186 % for Init
and 0.386 % for the worst case.

- Init, all eight voices struck together on every 16th note at 120 bpm: **0.19 %**.
- The costliest program on the same pattern, CINEMA Titan Impact: 0.27 % (0.27-0.28).
- Worst case: the heaviest model of every voice, 5 s decays, Vary, Drift, Split, Drive and
  Tone, eight voices on every 16th: 0.41 % (0.41-0.42).
- verify_all's harness (notes 48, 55, 60 and 64 held: O.Hat, C.Hat, Kick, O.Hat): Init
  0.027-0.029 %, the costliest program 0.073-0.093 % (two runs).

What it costs: a strike is rendered in runs of up to 64 samples with every layer's loop
specialised; layers more than 100 dB down retire, and so does a strike. Measured per sounding
strike (cycles per sample, Init's models): Kick 14, Snare 17, Clap 8, C.Hat 11, O.Hat 20,
toms 16, Perc 14. The hats' six squares run four to a vector with a branch-free polyBLEP; the
modal voices run their resonators as complex one-poles. The MPC is expected to run this about
25 times slower (the project's rule of thumb); Flint has not been measured on the hardware.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Flint
python3 tools/verify_all.py Flint
.venv/bin/python -I ui/peacock_skin.py Flint --validate
.venv/bin/python -I plugins/Flint/tests/check.py                 # every check, under a minute
.venv/bin/python -I plugins/Flint/tests/check.py --only programs --loudness
```

`tests/check.py` plays timed MIDI scores through `tests/flint_host.cpp` (compiled on the fly)
and measures what comes out of all eight outputs. Every check of the last full run (37, all
passing):

| Check | What it measures | Result |
|---|---|---|
| notes | notes 36..43 strike their voices, every other note wraps; note offs change nothing; the harness notes 48-55-60-64 play the kit | 16 notes right; note-off difference 0; harness -19.0 dB |
| retrigger | every model, long and loud, struck again at 0.6 s: the energy above 9 kHz around the second strike against that strike alone (gate 2) | worst 1.59 (Perc Wood) |
| choke | the closed hat silences a long open hat with no click (gate 2 above 15 kHz); with Hat Choke off it rings on | -128 dB after the choke, HF ratio 0.99; off: -4.1 dB |
| latched | Model, Tune, Decay, Tone, shape and Vary of every voice, Vel Sens, Drift and Hat Choke moved while all eight ring: nothing sounding changes | 51 moves, largest difference 1.5e-8 (a block split moves where a layer 100 dB down retires) |
| velocity | Vel Sens 0: velocity does nothing; 100: velocity 64 is -6.1 dB and darker; 50: -2.5 dB | as expected (-5.95 dB by the formula); centroid -655 Hz |
| vary | Vary 0: every strike identical; Vary 100: strikes spread | 0 cents and 0.07 dB at 0; 102 cents and 5.0 dB at 100 |
| drift | Drift 100 wanders slowly; Drift 0 does not | 73 cents spread, 3.5 cents median step; 0 at 0 |
| routing | All Main and Split put each voice on its pair, nothing elsewhere | 16 renders, 0 wrong |
| bus | Tone tilts, Drive adds harmonics without jumping in level | centroids 231 / 683 / 2458 Hz; harmonics -88 → -32 dB; +2.7 dB |
| trims | every model at the defaults against its voice's target | worst -0.03 dB (Kick Skin) |
| recall | every program traced out of the plugin and set again by name: same values, same sound; Init equals the defaults; Routing and Dice Mode survive 65 program changes; names | 0 mismatches, sample-identical; longest name 21 |
| distinct | every two programs | at least 24 parameters apart |
| clicks | Output, Drive, Tone, Routing and every Level and Pan moved on long, dark tails (plain and driven); program changes; idle; two positive controls (gate 4) | worst 2.50 (Routing, driven); program change 0.57; controls 11.8 and 41.8 |
| bounded | every voice at Level 100, Tone 100 and 3 s decays on 16ths, Drive 100, Output +12, bus Tone at both ends, 10 s | peak -1.02 dBFS; the last 3 s within 0.007 dB of seconds 3-6 |
| programs | every program over the groove at velocity 100 and 127 (Init at blocks 32/128/512), every peak at or under -1 dBFS; loudness within 3 dB of the median; 40 random patches | peak -1.30 dBFS; DC -68 dBFS; -0.8 to +0.1 dB; random -1.55 dBFS, no NaN or Inf |
| dice | each mode, eight rolls: only its group moves, never-rolled values stay, the button springs back, the kick and toms stay in territory | 8 distinct kits per mode, peaks -1.8 dBFS or lower; Nudge's largest step 0.10 |
| cpu | Init and the costliest program at 16ths, and the worst case | 0.19, 0.27 and 0.41 % at load average 9-16 |

## Known limits

- The open hat's choke and the retrigger fades are fixed (8 ms and 4 ms); there is no per-voice
  choke group beyond the hats.
- Vary and Drift draw from one random stream that keeps running, so with either turned up a
  pattern played twice is not the same twice (that is the point), and a bounce repeats exactly
  only from a fresh load.
- The extra output pairs need a host that offers them: on the MPC choose the outputs on the
  plugin track. In the VST3 build, Out 3-4, 5-6 and 7-8 are auxiliary buses, off until the DAW
  turns them on; a pair whose bus is off is added into 1-2, so Split still plays every voice there.
- Sub-tabs (CLAP, O.HAT, H.TOM, DICE) follow the SDK documentation but have not been verified
  on the hardware, and nothing here has been measured on an MPC.

## Project layout

- `plugin.json`: the manifest (uid `PfLn`, eight outputs).
- `src/Flint.cpp`: parameters, MIDI, strikes, Vary and Drift, mixing and routing, the output
  pairs, Dice.
- `src/flint_models.h`: the 24 models: each voice's knobs to a strike's recipe, and the level
  trims.
- `src/flint_dsp.h`: the engine every model shares: bodies, noise, click, filters, the slot
  renderer.
- `src/flint_kits.h`: the bank.
- `ui.json`: the fallback skin (SDK kit). The generated skin in `skins/` wins when present
  (`ui/peacock_skin.py`, `ui/art_flint.py`).
- `tests/check.py`, `tests/flint_host.cpp`: the checks above.

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands) and Peacock's shared
`peacock::Dice`, `peacock::VizValue`, `peacock::vizParam` and `peacock::levelToUnit` (MIT). No
third-party code beyond those.
