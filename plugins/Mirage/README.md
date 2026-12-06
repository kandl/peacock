# Mirage

An eight-voice analog polysynth for Akai MPC standalone hardware, by Peacock, whose soul is
instability.

Every note plays on one to four voice cards, the way an old polysynth stacks its cards on a
key. Each card keeps its own character for good (Vintage: its tuning, filter, envelope speed
and pulse width a little off), each oscillator wanders on its own (Drift), one tape wobbles
them all (Wobble and Flutter), and a BBD ensemble widens the sum. Underneath is a plain,
playable synth: two oscillators with saw and pulse mixable at once, hard sync and Poly Mod, a
sub and noise, a one-pole high pass, a Ladder (LP 24 / LP 12) or SVF filter, two envelopes, two
LFOs and an eight-slot matrix. The oscillators, filters, high pass and drift are the Peacock
set's shared analog core (`shared/peacock/analog.h`), so a Ladder sounds the same here as in
the set's other synths. The idea comes from the classic analog polys; the names, the sound and
the panel are Mirage's own.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Mirage` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Load Mirage on a plugin track: it is listed under External Plugins.
- Mirage is an instrument, so it does not run on the MPC Sample.

Third-party plugins can crash the MPC. Save your project before you try a new plugin.

## Signal flow

```
per card:   Osc 1 (saw + pulse) ─┬─ Poly Mod: F Env and Osc 2 into Osc 1's pitch, PW, cutoff
            Osc 2 (saw + pulse, hard-synced to Osc 1 with Sync)
            Sub (square or sine an octave under Osc 1), Noise
            ─> mixer (Level 1, Level 2) ─> Low Cut (one pole) ─> Ladder LP 24 / LP 12 or SVF
            ─> Amp Env × velocity ─> pan (unison place × Spread, the matrix)
all cards:  sum ─> Ensemble (Off, I, II, I+II, Drift) ─> DC blocker (5 Hz) ─> Output
            ─> limiter (0.75) ─> safety soft clip (above 0.8)
```

### Voice cards

A note is a voice (eight of them; Steal picks which gives way). A voice plays on 1 to 4 cards
(Unison): copies at fixed offsets across Detune (cents between the outer copies) and at fixed
places across Spread, scaled by 1/√copies so a unison note is as loud as a single one. A card is
one SIMD lane: 32 lanes in four banks of eight, a bank running only while one of its cards
sounds. New cards take the lowest bank with a free lane, round-robin inside it, so successive
notes land on different cards and meet different characters. A voice restarted while it
sounds (a steal, Mono, Poly 2) restarts in place, its envelopes from where they are.

### Instability

- **Drift**: each oscillator of each card wanders on its own, slow and aperiodic (0.35 Hz
  corner): about 10 cents RMS at 100 %, and the cutoff wanders with it (0.075 octave).
- **Vintage**: each card's fixed character, scaled by the knob: tuning up to ±15 cents, cutoff
  ±0.35 octave, envelope speed ×0.73 to ×1.37, pulse width ±5 points.
- **Wobble**: one tape for every card. Wow is a slow sweep with a little second harmonic and a
  depth that wanders ±30 %, 0.6 semitone peak at 100 %, at Wob Rate, or with Wob Sync locked to
  the song at Wob Div. **Flutter** is a faster irregular wander (1.8 Hz), 12 cents RMS at 100 %.

### Oscillators and Poly Mod

- Saw and Pulse levels mix freely on each oscillator; PW 5 to 95 %. Steps are corrected with
  the core's 4-point polyBLEP; hard sync resets Osc 2 at Osc 1's wrap, corrected too.
- **Osc2 Key** Off holds Osc 2 at C1 plus its Octave, Semi and Fine: a drone or a fixed-rate
  modulator.
- **Poly Mod**: PM Env sends the filter envelope (±36 semitones at 100 %) and PM Osc 2 sends
  Osc 2 (linear FM, index 1.5 at 100 %, per sample) to the targets that are switched on:
  PM>Pitch (Osc 1's pitch), PM>PW (its pulse width) and PM>Filter (the cutoff, 5 octaves from
  the envelope, 3 from Osc 2). Level 2 at 0 makes Osc 2 a pure modulator.

### Filter and amp

The core's Ladder (LP 24, or the LP 12 tap; self-oscillates from Resonance 87 %) or its SVF
state-variable filter (Morph from low pass through a notch at 50 % to high pass). Changing the
type crossfades the two models over 10 ms. Drive pushes the input into the filter's
nonlinearity with a make-up gain, so it changes the tone more than the level. Low Cut is a
one-pole high pass before the filter (20 Hz is off). Cutoff follows the filter envelope (Env
Amt, ±5 octaves, scaled by velocity through Vel>Filter) and the key (Key Track 100 % = an
octave per octave from note 60). Both envelopes are RC curves that arrive in their stated
times; Vel Sens scales the amp by velocity.

### Modulation

LFO 1 is per voice and restarts on every note, fading in over LFO1 Delay; LFO 2 is one for all
voices and, synced with the transport playing, locks to the song position. Shapes: Sine,
Triangle, Saw, Square, S&H, Drift.

Matrix sources: LFO 1, LFO 2, F Env, Amp Env, Velocity, Key ((note − 60) / 48), Wheel (CC 1),
Pressure (channel or poly, the latest wins), Random (a new value per note), Noise (per sample),
Wander (a slow random glide) and Jitter (a fast smoothed sample-and-hold). Destinations at
Amount 100 %: Pitch and Pitch 2 ±24 semitones, PW 1 and PW 2 ±50 points, Sub and Noise ±100
points, Cutoff ±5 octaves, Reso and Morph ±100 points, PolyMod and Amp ×(1 + m) clipped to
0..2, Drift ±100 points, Pan ±100 %, LFO1 Rate and LFO2 Rate ×/÷ 8. Noise into Pitch and
Cutoff runs per sample; every other route every 16 samples, interpolated.

### Ensemble

- **I** and **II**: two delay lines swept in antiphase by a triangle, 1.66 to 5.35 ms, at
  0.513 Hz and 0.863 Hz, the two-line chorus of the early-80s polys.
- **I+II**: the same lines fast and shallow (9.75 Hz, 3.3 ± 0.15 ms), a warble.
- **Drift**: three lines, 8 to 14 ms, each swept by its own slow sine (0.11, 0.17, 0.23 Hz)
  plus a random wander; wide, and never the same twice.

The wet is darkened (7.5 kHz, 6 kHz in Drift) and softly saturated where it is written, as a
bucket brigade would; Ens Mix sets how much. A mode change crossfades over 60 ms.

### Voicing

Poly, Mono (last note priority, every note retriggers), Legato (one envelope, the pitch
glides) or Poly 2 (a repeated key restarts its own voice instead of taking another). In Poly
only a stolen voice glides. Sustain pedal (CC 64); All Notes Off (CC 123) releases every
voice, All Sound Off (CC 120) fades them in 8 ms; pitch bend ±Bend semitones. A Mode change
releases every voice. A program change keeps the old sound until its voices have faded (8 ms)
or a new note arrives.

## Controls

| Page | Q-Link columns |
|---|---|
| MIRAGE | DRIFT: Drift, Vintage, Wobble, Flutter · WOBBLE: Wob Sync, Wob Rate or Wob Div · ENSEMBLE: Ensemble, Ens Mix, Output |
| OSC 1 | OSC 1: Saw 1, Pulse 1, PW 1, Level 1 · TUNE 1: Octave 1, Semi 1, Fine 1 · UNISON: Unison, Detune, Spread |
| OSC 2 (sub-tab of OSC 1) | OSC 2: Saw 2, Pulse 2, PW 2, Level 2 · TUNE 2: Octave 2, Semi 2, Fine 2, Osc2 Key · MIXER: Sub, Sub Wave, Noise |
| POLY MOD (sub-tab of OSC 1) | POLY MOD: PM Env, PM Osc 2, Level 2, Sync · TARGETS: PM>Pitch, PM>PW, PM>Filter · TUNE 2 |
| FILTER | FILTER: Filter, Cutoff, Resonance, Morph · SHAPE: Env Amt, Drive, Low Cut, Key Track · FILTER ENV |
| AMP | AMP ENV · VOICE: Mode, Steal, Glide, Bend · LEVEL: Vel Sens, Vel>Filter, Output |
| LFO | LFO 1: Sync, Rate or Div, Shape · LFO 2: the same · DELAY: LFO1 Delay |
| MOD 1-4, MOD 5-8 (sub-tabs of LFO) | SOURCE: 4 × Src · DEST: 4 × Dst · AMOUNT: 4 × Amt |
| DICE | Dice, Dice Mode |

The panel is a mirage over a desert horizon at dusk. Above the horizon the eight voices hang
as bands of heat shimmer, each in its own colour: a sounding voice shimmers, and a glint runs
along its band to where its pitch has wandered from the note (left flat, right sharp, the
middle in tune), so Drift, Vintage and Wobble can be watched. An idle voice is a faint dotted
line. Under the panel, the output level.

## Programs

**Init** (program 0, what Mirage loads with) equals the parameter defaults: Osc 1's saw alone
through the open LP 24, nothing drifting, the ensemble off, amp envelope 2 ms / 1 s / 100 % /
250 ms, nothing in the matrix.

127 programs in eleven blocks, each name a tag and a name:

| Tag | # | Programs |
|---|---|---|
| PAD | 1-16 | Dusk Choir, Warm Haze, Glass Horizon, Slow Bloom, Oceanic, Old Film, Velvet Fifths, Breathing, Polar Light, Cathedral, Soft Static, Distant Shore, Night Bloom, Hollow Wind, Amber Room, Silver Veil |
| DRIFT | 17-28 | Seasick, Unstable Fifth, Melting Clock, Out Of Tune, Broken Radio, Detuned Dream, Heat Haze, Lost Signal, Bent Choir, Wow And Flutter, Slow Slide, Mirage |
| KEYS | 29-40 | Worn Piano, Dream Tines, Soft Snap, Toy Bell, Organ Drift, Cassette Keys, Glass Keys, Felt Keys, Warm Reed, Music Box, Lofi Harpsi, Sunday Organ |
| POLY | 41-52 | Chord Stab, Sync Sweep, Sunset Chords, Night Drive, PWM Chords, Rave Stab, Soft Saws, Dub Chord, Fifth Stack, Velvet Stab, Detroit Keys, Wide Unison |
| BRASS | 53-62 | Analog Horns, Soft Section, Sync Brass, Fanfare Five, Tape Brass, Velvet Horns, Bright Stab, Low Brass, Swell Brass, Drifting Horns |
| STRING | 63-72 | Ensemble, Slow Strings, Cello Haze, Pizzicato, Worn Strings, Bright Strings, Viola Fifths, Choir Strings, Tremolo, Distant Strings |
| BASS | 73-86 | Round Sub, Acid Line, Pulse Bass, Sync Bass, Wobble Bass, Fat Unison, Drift Bass, Rubber Bass, Deep Pluck, FM Growl, Tape Bass, Ladder Low, Phasing Saws, Soft Pick |
| LEAD | 87-98 | Detuned Lead, Sync Lead, Square Lead, Whistle, Wobbly Lead, Fifth Lead, Screamer, Soft Flute, Portamento, Bent Lead, PWM Lead, Sine Drift |
| PLUCK | 99-109 | Bright Pluck, Glass Pluck, Kalimba, Harp Haze, Muted, Mallet, Koto Bend, Tape Pluck, Water Drop, Short Stab, Detuned Pluck |
| TAPE | 110-119 | Faded Memory, Warped Choir, Home Video, Summer Reel, Old Lullaby, Rewound, Dusty Keys, Chewed Strings, Sunbleached, Old Photo |
| FX | 120-127 | Rising Storm, Laser Drop, Radio Static, Alien Choir, Metal Rain, Glitch Chirp, Low Drone, Siren Swell |

Most programs carry some Drift and Vintage; DRIFT and TAPE are built on it. A program is
written in `src/mirage_programs.h` as the values where it differs from Init plus its matrix
routings, and it sets only the sound: Steal, Dice Mode and the Viz values keep what they were
across a program change.

Levels are matched by loudness: the K-weighted (BS.1770 filters) loudest 100 ms of chord
48-55-60-64 at velocity 100, held 3 s. A Mono or Legato program plays one note of it and gets a
higher Output for that. The bank spans −1.3 to +0.2 dB around its median (KEYS Felt Keys the
quietest, at its Output's +12 dB ceiling); Init sits +2.7 dB above it. Peaks, the worst of four
and eight notes at velocity 100 and 127: −1.03 dBFS at most (PAD Night Bloom, eight notes at
127, where the output limiter works).

Each card is scaled by 0.2 (−14 dB). After Output, a peak limiter holds the output at 0.75
(−2.5 dBFS) with a gain that falls in 0.2 ms and recovers over 150 ms, and the set's safety
soft clip is untouched below 0.8.

## Dice

DICE rolls a new patch; Dice Mode says what it may touch. Every roll stays in ranges a person
would set by hand.

- **Sound**: both oscillators (waves, PW, levels, octave, semitones in musical intervals, fine,
  Sync, Osc2 Key), sub, noise, Poly Mod, Unison, Detune and Spread, the filter (type, Morph,
  cutoff, resonance, drive, Low Cut, Env Amt, Key Track, Vel>Filter), both envelopes, Vel Sens,
  Glide, Vintage, Ensemble and Ens Mix.
- **Motion**: Drift, Wobble, Wob Sync, Wob Rate, Wob Div, Flutter, both LFOs, LFO1
  Delay and the eight matrix slots.
- **All** rolls both. **Nudge** moves every Sound and Motion value a little from where it is
  and keeps the filter type.
- **Never rolled**: Output, Mode, Bend, Steal, the Viz values, Dice and Dice Mode.

After a roll something is always heard (Saw 1 + Pulse 1 at least 60), Sync stays on only when
Osc 2 is loud enough and tuned above Osc 1, a negative Env Amt never shuts the filter below
400 Hz, and every matrix amount is held to a limit for its route (into Pitch: 8 % from an
envelope, 1 % from an LFO, 0.6 % from Wander or Jitter; into Cutoff 40 %; into Amp 50 %; ...),
the routes into one destination together too.

## CPU

Measured with the render harness on a desktop CPU (Apple M1 Max) as a share of real time, best
of three 10 s renders, eight notes held the whole time. The project budget on this harness is
0.3 % for Init and 0.6 % for the worst case. Several builds shared the machine (load average
about 9), so these read a little high.

- Init, eight notes: **0.214 %**. Idle: 0.04 %. verify_all's four-note chord: 0.14 %.
- The costliest program, POLY Wide Unison (Unison 4, Osc 2), eight notes: 0.524 %; DRIFT
  Mirage (Unison 4, the Drift ensemble): 0.47 %.
- Worst case: **0.555 %**, Init at Unison 4 (three banks, 24 cards for 8 notes). Every card
  feature at Unison 4 with the Drift ensemble (the guard leaves one bank): 0.517 %. Osc 2,
  Drift, Vintage, a matrix route and Ensemble I at Unison 4 (one bank): 0.357 %; at two banks
  that setting measured 0.61-0.62 %, which is why the guard gives it one.

**The guard.** A busy bank costs about the same whatever plays in it, so the cost is the
number of busy banks. `Engine::bankCost()` estimates one bank's cost in ns per sample from
what the settings switch on (40 for Init; +12 for Osc 2, +14.5 with Sync; +2.5 or +5 for Poly
Mod from Osc 2; +5 for the sine sub; +2.5 noise; +1 Low Cut; +1 SVF; +2.5 Drift or Vintage; +2 any
matrix slot; +8 and +9 for Noise into Pitch and Cutoff), fitted to Unison 2 minus Unison 1 at
eight notes. `Mirage::bankCap()` allows floor((131 − 9 − 17 with the ensemble) / bankCost)
banks, 1 to 4; 131 ns is 0.58 % at 44.1 kHz. A new note gets min(Unison, 8 × banks / notes)
cards, and when a bank would be needed past the cap, the voices with the most cards give up
the one in the highest bank with a 40 ms fade: copies go before voices, so it is heard as a
thinner stack, never as a lost note. In the bank (the guard's model run over every program),
all 20 unison programs keep every copy at four notes; at eight notes the 13 with two copies,
Osc 2 and the ensemble play one card a note, and DRIFT Out Of Tune, DRIFT Mirage, POLY Wide
Unison, STRING Distant Strings and LEAD Detuned Lead (three or four copies) play two.

The MPC is expected to run this about 25 times slower (the project's rule of thumb); Mirage has
not been measured on the hardware.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Mirage
python3 tools/verify_all.py Mirage
.venv/bin/python -I ui/peacock_skin.py Mirage --validate
.venv/bin/python -I plugins/Mirage/tests/check.py                  # every check, a few minutes
.venv/bin/python -I plugins/Mirage/tests/check.py --only clicks,cpu --keep /tmp/mirage
```

`tests/check.py` plays timed MIDI scores through `tests/mirage_host.cpp` (compiled on the fly)
and measures the sound. Every check of the last full run (113, all passing):

| Check | What it measures | Result |
|---|---|---|
| tuning | both oscillators over the keyboard, Osc2 Key Off, unison offsets and spread | worst 0.015 cent; unison within 0.57 cent |
| oscillators | saw 1/n, pulse 50 and 25 %, saw + pulse, hard sync, sub square and sine, alias floor C1-C8 | harmonics within 0.18 dB; sync's non-harmonic −90 dB; alias floor −81.5 (C1) to −41.8 dB (C8) |
| polymod | PM Env into pitch, PW and cutoff; PM Osc 2 into pitch and cutoff | ±1801 cents (want 1800); PW h2 within 0.01 dB; Osc 2 FM 458.8 / −617.9 cents (want 454.2 / −617.5) |
| instability | Drift, each card its own, Vintage per card, Wobble free and synced, Flutter | Drift 10.0 cents RMS, 99.5 % below 3 Hz; cards apart 14.7 cents; Vintage −10.9 to +14.1 cents, cutoff 9.7 dB, attack ×1.7; wow 67 cents free and synced (phase −0.04°); flutter 11.9 cents RMS |
| filter | Ladder slopes, SVF morph, Low Cut, Key Track, Env Amt and Vel>Filter, self-oscillation | 26.3 and 13.1 dB/oct; SVF notch −42 dB; Low Cut −11.9 dB at 125 Hz; key track ×2.00; self-oscillation −30.5 dBFS, 1.6 cents off |
| envelopes | amp attack, sustain, release; filter envelope; Vel Sens | attack 0.200 s; release to −60 dB 0.298 s (want 0.298); Vel Sens exact |
| matrix | every source on pitch, every destination against its knob, Amp and Pan, LFO rate, Noise per sample, pressure, wheel | within 0.1 cent; destinations −72 dB or better against the knob |
| lfo | LFO 1 and 2 synced at 90 and 120 bpm, LFO1 Delay | rates exact, phase within 2.6°; delay 8 / 119 / 239 cents at 0.1 / 0.5 / 1.8 s |
| ensemble | Off and Mix 0 are dry; each mode's sweep rate; Drift's width | exact dry; I 1.025 Hz, II 1.725 Hz, I+II 19.45 Hz beats (want 1.026, 1.726, 19.5); Drift L/R correlation 0.75 |
| voicing, pedal, steal, bend | Mono and Legato, glide, sustain, every Steal mode, Poly 2, overdub, bend ranges | every Steal mode silences the right note; glide exact; bends exact |
| unison | copies before voices: four notes keep four copies; eight heavy notes all sound | 4 copies; weakest of eight −10.8 dB |
| recall | every program set again by name (94 values): same values, same sound; Init equals the defaults; Steal and Dice Mode survive all 128 program changes; names | 0 mismatches, sample-identical; longest name 22 |
| distinct | every two programs | at least 11 parameters apart |
| clicks | every parameter moved while a chord plays (two bases), program changes, steals, idle; a one-sample −60 dB tick as the positive control (gate 4) | worst 2.39 (Filter type); program change 0.97; steal 0.99; control 20.9 and 14.5 |
| bounded | Resonance 100, Drive 100, each filter type, 20 s | peak −20.9 dBFS at most; last 5 s within 0.04 dB of seconds 5-10 |
| programs | each program, 4 and 8 notes, velocity 100 and 127; loudness within 6 dB of the median; 40 random patches | worst −1.03 dBFS; DC −70 dBFS or lower; loudness −1.3 to +2.7 dB; random −2.7 dBFS, no NaN or Inf |
| dice | each mode, eight rolls: only its group moves, never-rolled values stay, the button springs back | 8 distinct patches per mode; peaks −3.7 dBFS or lower; Nudge's largest step 0.148 |
| cpu | Init, the costliest program and the worst case, 8 notes held | 0.212, 0.526 (POLY Wide Unison) and 0.554 % |

## Known limits

- With Unison above 1 and eight notes, the guard thins the stack (see CPU): Osc 2, Drift and
  the ensemble together leave one bank of eight cards, so eight notes play one card each. The
  step is a whole bank: a setting just over a bank's worth of budget gets the smaller count.
- The oscillators' alias floor rises to −42 dB at C8 (the core's polyBLEP, no oversampling).
- LFO2 Rate as a destination follows the newest voice, because LFO 2 is shared.
- Sub-tabs (OSC 2, POLY MOD, MOD 1-4, MOD 5-8) follow the SDK documentation but have not been
  verified on the hardware, and nothing here has been measured on an MPC.

## Project layout

- `plugin.json`: the manifest (uid `PmRg`).
- `src/Mirage.cpp`: parameters, MIDI and voices, Dice, the CPU guard, the output stage.
- `src/mirage_engine.h`: the voice cards, their modulation, the instability, the cost model.
- `src/mirage_dsp.h`: the per-lane envelope, the LFOs, Wander and Jitter, the ensemble.
- `src/mirage_programs.h`: Init and the 127 programs.
- `ui.json`: the fallback skin (SDK kit). The generated skin in `skins/` wins when present
  (`ui/peacock_skin.py`, `ui/art_mirage.py`).
- `tests/check.py`, `tests/mirage_host.cpp`: the checks above.

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands) and Peacock's shared analog core,
`peacock::Voices`, `peacock::Dice`, `peacock::VizValue` and `peacock::vizParam` (MIT). No
third-party code beyond those.
