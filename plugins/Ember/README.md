# Ember

A monophonic analog synthesizer for Akai MPC standalone hardware, by Peacock.

One voice, played like the classic mono synths: three oscillators that morph through Sine, Tri,
Saw and Pulse, Osc 2 hard-synced to Osc 1, Osc 3 as a third voice or as an audio-rate and
sub-audio modulator, noise, and the old trick of feeding the output back into the mixer for
bark and grit. All of it goes into a Ladder, SVF or Scream filter, and everything from the
oscillators to the VCA runs at 2x (88.2 kHz). Drift, Detune and Wobble are first-class controls:
an Ember patch is meant to move. There is no sequencer or arpeggiator; play it from pads, a
keyboard or the MPC's own sequencer. The oscillators, filters, downsampler, drift and envelopes
are the Peacock analog core (`shared/peacock/analog.h`), shared with Mirage and Tide.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Ember` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Load Ember on a plugin track: it is listed under External Plugins.
- Ember is an instrument, so it does not run on the MPC Sample.

Third-party plugins can crash the MPC. Save your project before you try a new plugin.

## Signal flow

```
Osc 3 (Lo: 7 octaves down; Key off: C4) ──┬─> Osc3>Pitch, FM 3>1, Osc3>Wave, Osc3>Cutoff
Osc 1, Osc 2 (Sync 2>1), Osc 3, Noise ────┴─> mixer (+ Feedback) ─> Ladder / SVF / Scream
   ─> VCA (amp envelope) ─> [Feedback: 20 Hz high pass, soft clip, back to the mixer]
   ─> x velocity x accent ─> 2x down ─> DC blocker ─> Output - 6.5 dB ─> limiter ─> safety clip
   ─> L, R
```

### Oscillators

Wave morphs Sine (0) - Tri (33) - Saw (67) - Pulse (100); each name holds a small flat zone, so a
knob that reads "Saw" is a pure saw, and between them the waves crossfade at one loudness (within
-0.3..+0.1 dB of the saw) without ever cancelling the fundamental. PW shapes the pulse (and any
morph with pulse in it). Octave 32' to 2', Semi ±12, Fine ±50 cents, Level. The waves are
band-limited (polyBLEP and polyBLAMP, corrected for hard sync and FM) and run at 88.2 kHz.

- **Sync 2>1** resets Osc 2 on every cycle of Osc 1. **Env>Pitch 2** (±48 st) sends the filter
  envelope to Osc 2's pitch alone: with sync on, that is the classic sync sweep (the note stays
  on Osc 1, the timbre tears open and closes); with Osc 2 alone, it makes zaps, toms and kicks.
- **Osc 3** is heard at Level 3 and modulates whatever its Level: **Osc3>Pitch** (Osc 1 and 2,
  up to 24 st), **FM 3>1** (linear FM of Osc 1), **Osc3>Wave** (sweeps the Wave of Osc 1 and 2)
  and **Osc3>Cutoff** (±4 octaves). **Osc3 Lo** drops it seven octaves into LFO range (8' C4 is
  2 Hz); **Osc3 Key** off holds it at C4 plus its own tuning, so it drones or modulates at a
  fixed rate. FM runs at 88.2 kHz, the other three routings at 44.1 kHz.

### Mixer and feedback

Noise is white or pink at the same RMS. **Feedback** sends the output of the VCA back into the
mixer one sample later, through a 20 Hz high pass and a soft clip: it thickens, then growls,
then barks; it dies with the note and cannot run away
(small-signal loop gain 0.95 at 100 %, bounded by the clip). The level it adds is mostly made
up: Feedback 100 % is +3.1 dB on a saw, not +11.

### Filter

**Ladder** (four poles, the bass that resonance takes partly restored), **SVF** (two-pole state
variable, rich but never self-oscillating) and **Scream** (two one-poles with diode-clipped
feedback, howls and growls with Drive). A change crossfades over 20 ms. Cutoff 20 Hz to 20 kHz,
Resonance (the Ladder sings
from 87 %, Scream from 90 %), Drive (into each filter's own nonlinearity, level kept). The cutoff
also follows Key Track (0..100 % of the key from C4), Env Amt (±5 octaves), Vel>Filter (how much
velocity scales Env Amt), the accent sweep, the LFO, the mod wheel and drift.

### Envelopes and accent

Filter and amp ADSR with RC curves. A new note restarts the attack from where the envelope is,
never from zero, and the VCA rounds the corners of a fast attack over 1.5 ms, so retriggers and
glides do not click. Vel Sens sets how much velocity changes the level.

**Accent**: a note at or above Accent Vel (100 by default) is louder (+4.1 dB at Accent 100 %)
and opens the filter with a pulse that decays in 180 ms and charges through 25 ms, so quick
accents build up: a run of them sweeps higher than one alone. The ACID programs are made for
it: play them from pads with
velocity, and hold a pad while pressing the next for the slide (Legato, Glide Auto).

### Playing

**Legato**: a key pressed while another is held moves the pitch without restarting the
envelopes. **Priority** Last, Low or High picks the sounding key among those held; releasing it
goes back to the held key with priority. **Glide** 0..2 s; **Glide Auto** glides only between
overlapping keys. **Bend** 0..12 st. The **mod wheel** adds vibrato (5.5 Hz, up to ±1 st) or
moves the cutoff (up to ±4 octaves), by Wheel Dest and Wheel Amt. Sustain pedal (CC 64); All
Notes Off (CC 123) releases; All Sound Off (CC 120) fades out in 8 ms.

### Instability and LFO

**Drift** wanders each oscillator on its own slow path (±25 cents at 100 %), with the cutoff
(±0.2 octave) and the pulse widths. **Detune** spreads Osc 2 up and Osc 3 down. **Wobble** is
one slow pitch swing for all three, worn tape or a warped record (±50 cents at 100 %, at Wobble
Rate), never quite periodic. One **LFO** (Sine, Triangle, Saw, Square, S&H, Drift) runs free at
LFO Rate or synced to LFO Div, locked to the song position while the MPC plays, with depths to
pitch (±12 st, the LFO upside down below 0), cutoff (±4 octaves) and pulse width.

Every control is smoothed: knobs glide over 10 ms, switches (Sync, Osc3 Lo and Key) fade out,
change and fade in over 4 ms, a program change fades the note over 8 ms before the new sound
takes over.

## Controls

| Page | Q-Link columns |
|---|---|
| OSC | OSC 1: Wave 1, Octave 1, Semi 1, Fine 1 · OSC 2: the same · OSC 3: the same |
| MOD | OSC 3: Osc3 Lo, Osc3 Key, Osc3>Pitch, Osc3>Cutoff · CROSS: Sync 2>1, Env>Pitch 2, FM 3>1, Osc3>Wave · TOUCH: Wheel Dest, Wheel Amt, Bend, Vel Sens |
| MIX | MIXER: Level 1, Level 2, Level 3, Noise · PULSE: PW 1, PW 2, PW 3, Noise Color · HEAT: Feedback, Drive, Cutoff, Resonance |
| FILTER | FILTER: Filter, Cutoff, Resonance, Drive · TRACK: Env Amt, Key Track, Vel>Filter, Accent · FILTER ENV: F Attack, F Decay, F Sustain, F Release |
| AMP | AMP ENV: Attack, Decay, Sustain, Release · PLAY: Legato, Priority, Glide, Glide Auto · LEVEL: Vel Sens, Accent, Accent Vel, Output |
| MOTION | LFO: LFO Sync, LFO Rate (LFO Div when synced), LFO Shape · DEPTH: LFO>Pitch, LFO>Cutoff, LFO>PW · DRIFT: Drift, Detune, Wobble, Wobble Rate |
| DICE | Dice, Dice Mode |

The panel is an ember: a coal whose seams glow brighter with the note, the cutoff, Drive,
Feedback and Resonance and throw sparks; beside it the filter's slope at the cutoff as it
moves, three small coals that glow with each oscillator, and the output level. The program
Q-Links are Cutoff, Resonance, Env Amt, Drive, Feedback, F Decay, Accent, Glide, Wave 1, Level 2,
Detune, Drift, LFO>Cutoff, Decay, Release and Output. A plain fallback layout (`ui.json`, the SDK
kit) has the same six pages, with Dice on MOTION.

## Programs

**Init** (program 0, what Ember loads with) equals the parameter defaults: Osc 1 a saw at Level
80 into the Ladder at 1.6 kHz, Resonance 15 %, Key Track 50 %; Osc 2 and 3 silent; nothing
modulated; amp envelope 2 ms / 1 s / 100 % / 150 ms. It peaks near -16.1 dBFS on C3.

127 programs in nine blocks, each name a tag and a name:

| Tag | # | Programs |
|---|---|---|
| BASS | 1-20 | Coal Bass, Low Ember, Round Three, Woody, Rubber, Fat Fifth, Pluck Bass, Drift Bass, Square Thump, Hollow Width, Grit Bass, Velvet, Analog Punch, Bend Slide, Dark Matter, Funk Pulse, Scream Bass, Wobble Low, Tape Bass, Feedback Bass |
| SUB | 21-30 | Pure Sine, Warm Tri, Rounded Saw, Deep Pulse, Glide Sub, Drifting Sub, Driven Sine, Long Boom, Octave Stack, Felt Sub |
| ACID | 31-46 | Classic Line, Square Line, Scream Squelch, Rubber Acid, Drunk Line, Driven Acid, Fast Snap, Long Sweep, Stepped Acid, Hollow Acid, Chewy, Low Acid, Bright Acid, Feedback Acid, Detuned Acid, Slide Lead |
| LEAD | 47-66 | Ember Lead, Singing Saw, Square Lead, Thin PWM, Fifth Lead, Distorted, Screamer, Soft Sine, Long Glide, Wobbly Lead, Octave Lead, Brass Lead, Whistle, Reed, Thick Unison, Hard Lead, Feedback Lead, Breath Lead, Tri Lead, Wide Bend |
| SYNC | 67-78 | Classic Sweep, Sync Lead, Tearing, Rising Sync, Brass Sync, Square Sync, Drifting Sync, Breathing, Bass Sync, Feedback Sync, Scream Sync, Wheel Sweep |
| DRONE | 79-90 | Embers Glow, Coal Seam, Ash Cloud, Slow Burn, Furnace, Tape Hum, Fifths Beat, Hollow Wind, Organ Smoke, Dark Pulse, Osc3 Throb, Cinders |
| GROWL | 91-104 | Gravel Throat, Beast, Metal Jaw, Snarl, Wah Growl, Bite, Engine, Distort Chew, Sub Snarl, Talk Box, Ripper, Rust, Vowel Grind, Hellfire |
| PERC | 105-115 | Ember Tom, Zap, Kick Coal, Snap Noise, Metal Tick, Blip, Wood Block, Resonant Ping, Sync Hit, Feedback Pop, Rising Zap |
| FX | 116-127 | Siren, Laser, Rising Smoke, Random Bleeps, Feedback Howl, Wind, Bell Shard, Space Drip, Geiger, Alarm, Ufo, Broken Radio |

ACID programs slide and accent: velocity 100 and above accents, an overlapping key slides. SYNC
programs sweep Osc 2 with Env>Pitch 2; most PERC programs are Osc 2 alone with a fast Env>Pitch 2.
A program is written in `src/ember_programs.h` as the values where it differs from Init, and it
sets only the sound: Dice Mode and the Viz values keep what they were across a program change.

Levels are matched by loudness: `tests/level_bank.py` measures each program at Output 0 dB (the
louder of a bass line from C3 and a held C3, K-weighted, loudest 400 ms) and sets its Output to
the bank's median in 0.5 dB steps. The bank spans -1.4 dB (Init) to +1.9 dB (ACID Rubber Acid)
around the median. Peaks, velocity 100 and 127, held and played: -5.96 dBFS at most (PERC Rising
Zap, where the limiter works).

The whole bank then plays 6.5 dB below that: one voice is hot for a monosynth, and on the set's
shared phrase Ember measured 7.5 LU over the other instruments' bank median, so the output
stage offsets Output by -6.5 dB for every program. Output still reads what the panel shows. On
that phrase Ember's Init now reads -20.4 LUFS and its bank -19.9, against the set's -18.1 and
-20.9.

## Dice

DICE rolls a new patch; Dice Mode says what it may touch. Every roll stays in ranges a person
would set by hand, and some values rest at a sensible place part of the time (a saw, Fine 0,
Osc 2 and 3 off, no noise, no feedback, no FM), so not everything is on at once.

- **Sound**: the three oscillators (Wave, Octave from musical choices, Semi of Osc 2 and 3 in
  intervals, Fine, PW, Level), Sync, Env>Pitch 2, FM 3>1, Osc3 Lo and Key, Noise and its colour,
  Feedback, the filter (model, Cutoff 150 Hz..8 kHz, Resonance up to 75 %, Drive up to 60 %,
  Env Amt, Key Track, Vel>Filter), both envelopes, Vel Sens and Accent.
- **Motion**: Osc3>Pitch, Osc3>Cutoff, Osc3>Wave, Drift, Detune, Wobble and its rate, Glide, and
  the LFO (sync, rate, division, shape) with its three depths.
- **All** rolls both. **Nudge** varies the patch instead of replacing it: every value moves a
  small step from where it is.
- **Never rolled**: Output, Priority, Legato, Glide Auto, Bend, Wheel Dest, Wheel Amt, Accent
  Vel, the Viz values, Dice and Dice Mode.

After a roll, Osc3>Pitch is held to 1 st at audio rate (5 st at Lo): more is a clang, which is
FM 3>1's job. An Osc 3 rolled to Lo leaves the mixer, since it is then a modulator.

## CPU

Measured with the render harness on a desktop CPU (Apple M1 Max) as a share of real time, best
of three 10 s renders, an eight-note chord held (one voice sounds). The project budget is 0.3 %
for the default program and 0.6 % for the worst case. Measured while other builds ran; Strata's
Init, interleaved as a reference, read 0.277-0.280 % against its quiet 0.272 %, so these are
about 2 % over quiet figures. The same three inside a full `check.py` run, straight after the
other 95 checks, read 0.240, 0.502 and 0.563 %.

- Init: **0.228 %**. verify_all's four-note chord: 0.160 %. Idle: 0.03 %.
- The costliest program, GROWL Hellfire (Scream, Drive 85 %, Feedback 55 %, three oscillators):
  **0.464 %**.
- Worst case: **0.542 %** (Scream; Ladder 0.47, SVF 0.51). Three oscillators with Osc 2 synced,
  FM 3>1, Env>Pitch 2, Osc 3 into pitch, cutoff and wave, pink noise, Feedback 80 %, Drive and
  Resonance 80 %, drift, wobble and the LFO on three destinations. verify_all's worst: 0.395 %.

What it costs. The filter at 2x is the largest single part (the Ladder about 29 ns per output
sample, two calls), then the downsampler (5 ns) and two oscillator calls per oscillator (7.5 ns).
The rest is the per-sample ramps that carry every control: they are stepped only in a tick where
something moves, and each ends exactly on its target, so a held note on a still patch runs with
every value constant (Init went from 0.30 to 0.23 % with this). Three choices keep the worst case
in budget: the feedback clip is the core's cubic knee rather than tanh (the tap sits on the
filter's sample-to-sample path, where tanh's divide cost 0.18 %); Osc 3's pitch, wave and cutoff
routings update at 44.1 kHz, so the filter's coefficients serve both 2x samples; FM stays at
88.2 kHz.

The MPC is expected to run this about 25 times slower (the project's rule of thumb); Ember has
not been measured on the hardware.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Ember
python3 tools/verify_all.py Ember
.venv/bin/python -I ui/peacock_skin.py Ember --validate
.venv/bin/python -I plugins/Ember/tests/check.py                  # every check, a few minutes
.venv/bin/python -I plugins/Ember/tests/check.py --only clicks,cpu --keep /tmp/ember
.venv/bin/python -I plugins/Ember/tests/level_bank.py --dry       # the bank's levels
```

`tests/check.py` plays timed MIDI scores through `tests/ember_host.cpp` (compiled on the fly)
and measures the output; the CPU figures come from `tools/render`.

Every check of the last full run (99, all passing):

| Check | What it measures | Result |
|---|---|---|
| tuning | Octave, Semi, Fine on all three oscillators; Detune; Osc3 Key off and Lo | worst 0.006 cent |
| waves | each anchor's harmonics; PW 25 %; the morph's level and fundamental | within 0.11 dB; PW 25 h2/h3 exact to 0.003 dB; morph -0.28..+0.06 dB of the saw |
| alias | saw, square and synced saw, C2 to C7, worst line below 16 kHz | saw -92..-78 dB, square -92..-86, sync -93..-75 |
| sync | synced Osc 2 periodic at Osc 1; Env>Pitch 2 moves Osc 2 alone; a sync sweep changes the timbre, not the pitch | floor -93..-98 dB; within 0.01 cent; pitch 3 cents, strongest h2-h8 +12.9 → -4.9 dB |
| fm | FM 3>1 at 1:1 | h2 -11.9 / -4.1 dB at 50 / 100 %, pitch 0 cents |
| osc3 | Lo square into pitch at 12 st; into cutoff and wave | ±1201 cents; 84 and 30 dB swing |
| noise | white flat, pink -3 dB/oct, same RMS | white 1.1 dB, pink 15.7 dB over five octaves (want 15); RMS -0.02 dB |
| filter | each model's crossing and slope at 1 kHz; Key Track; Env Amt; Vel>Filter; the wheel; Drive | 998 / 1013 / 1014 Hz, 22.7 / 11.4 / 11.4 dB/oct; ratios within 1 %; Drive level +0.3 / +3.6 / -3.7 dB |
| envelopes | attack, sustain, release; retrigger from the current level; Legato; Vel Sens | 0.2016 s, -6.002 dB, 0.299 s; rises 5.9 dB, dips 0.04 dB |
| play | Priority Last / Low / High; Glide 300 ms; Glide Auto; Bend; vibrato; pedal; All Notes Off; All Sound Off | within 0.01 cent; vibrato 99.95 cents at 5.5 Hz; All Sound Off -107 dB after 12 ms |
| accent | accented level and sweep; below Accent Vel and at Accent 0 nothing | +4.10 dB, 34.6 dB sweep; 0.03 dB |
| instability | Drift 0 still; Drift 100 per oscillator; Wobble | 6e-8 cent; 29-35 cents, correlation 0.38; 60 cents at 1.84 Hz |
| lfo | rate and depth; the depth's negative half; synced at 120 and 90 bpm | 99.97 cents; -1 st the same depth turned over (180.0°); phase -1.2° and -0.9° to the song |
| feedback | Feedback alone silent; harmonics grow with Feedback; level | -240 dBFS; h2+h3 -49.7 / -35.3 / -20.8 dB; level -23.5 / -23.4 / -20.4 dB |
| bounded | Resonance, Drive and Feedback 100 with every source full, each model, 20 s | peaks -20.4 / -14.3 / -24.6 dBFS, no growth (0.12 dB) |
| recall | every program traced out and set by name; Init = defaults; names; a program change keeps Dice Mode | 0 mismatches, sample-identical; longest name 19 |
| distinct | every two programs | at least 6 parameters apart (Init and SUB Warm Tri) |
| clicks | every parameter moved on a plain and a busy patch; switches; retriggers; glides; 6 program changes on a held note and all 127 consecutive ones in a release tail; idle; two planted clicks (gate 4) | worst 3.12 (a retrigger); program changes 2.55; planted 12.9 and 8.9 |
| programs | each program at velocity 100 and 127, held and as a line (Init at blocks 32, 128, 512); loudness; 40 random patches | no NaN or Inf; peak -5.96 dBFS; DC -74 dBFS; -1.4..+1.9 dB; random -6.53 dBFS |
| dice | each mode, eight rolls: only its group moves, never-rolled values stay, every roll sounds | 8 distinct patches per mode; peaks -5.52 dBFS or lower; Nudge's largest knob step 0.22 |
| cpu | Init, the costliest program and the worst case, eight notes held | 0.228, 0.464 (GROWL Hellfire), 0.542 % |

## Known limits

- One voice: Ember has no poly or paraphonic mode, by design.
- Latency about 14.5 samples (0.33 ms at 44.1 kHz): the downsampler's 13.5 and the oscillators'
  one. The MPC does not compensate it; at this size it is not heard.
- Osc 3's pitch, wave and cutoff routings follow it at 44.1 kHz, not 88.2: at high Osc 3
  pitches into Osc3>Cutoff the modulation is a little less clean than FM 3>1's.
- The envelopes, the LFO, drift and glide are computed every 16 samples (0.36 ms) and ramped
  between, and the VCA's 1.5 ms slew rounds every corner: the fastest attack is about 1.5 ms,
  whatever Attack says below it. That is what keeps retriggers from clicking.
- Nothing here has been measured on an MPC.

## Project layout

- `plugin.json`: the manifest (uid `PeMb`).
- `src/Ember.cpp`: parameters, MIDI and the voice, the control tick, the output stage, Dice.
- `src/ember_dsp.h`: the wave morph, the LFO, pink noise, the wobble and the safety clip.
- `src/ember_programs.h`: Init and the 127 programs.
- `ui.json`: the fallback skin (SDK kit). The generated skin in `skins/` wins when present
  (`ui/peacock_skin.py`, `ui/art_ember.py`).
- `tests/check.py`, `tests/ember_host.cpp`: the checks above. `tests/level_bank.py`: the bank's
  Output levels.

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands) and Peacock's shared analog core
(`shared/peacock/analog.h`), `dice.h`, `viz.h` and `units.h` (MIT). Pink noise is Paul Kellet's
economy filter (public domain). No other third-party code.
