# Felt

A synthesised piano for Akai MPC standalone hardware, by Peacock.

Pianos that have lived a life. Each of sixteen voices is sixteen modal partials struck by a felt
hammer, in four instruments: an upright with cloth on its hammers, a tine piano through its
pickup, a reed piano, and a toy piano's metal rods. Every key is a little out of tune with its
neighbours and stays that way, the strings of a key beat against each other, the whole instrument
drifts, and the tape it was recorded to wows, flutters, loses its top and drops out. There are no
samples: every sound is computed while it plays.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Felt` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Load Felt on a plugin track: it is listed under External Plugins.
- Felt is an instrument, so it does not run on the MPC Sample.

Third-party plugins can crash the MPC. Save your project before you try a new plugin.

## Signal flow

```
per voice:  hammer (Hardness, velocity, the key) + felt noise + key thump (Mechanics)
            ─> 16 partials (Model, Stretch, Decay, Damper; Detune, Drift, Wow, Flutter)
               x the strings beating (String Beat)
            ─> pickup (Bark; Tine and Reed) ─> pan by key (Width)
all voices: sum ─> soundboard (Body) ─> tone tilt at 700 Hz (Tone)
            ─> tape (Age: a one-pole, hiss, dropouts) ─> tremolo and auto-pan
            ─> DC blocker (5 Hz) ─> Output ─> ceiling (-1 dBFS)
```

### The strings

A partial is a two-pole resonator in coupled form: a rotation by its frequency, scaled by its
decay every sample. Its amplitude never jumps when the frequency or the decay changes, so pitch,
detune, drift, wow, glide and the damper move every partial without a click.

| Model | What it models |
|---|---|
| Felt | a struck string, stiff: partial k at k sqrt(1 + B k²), B from the key, over a hammer-position comb that nearly cancels partial 8 |
| Tine | the note, the tone bar's octave, then the tine's bending modes (3.01, 4.02, 6.27, 8.20 ...) |
| Reed | a flat reed: odd partials strong, even ones faint |
| Toy | a free bar's bending modes (1, 2.76, 5.40, 8.93 ...), short and bright |

A real piano is tuned by its first partial, not by the ideal string, so Felt's whole series is
shifted down by partial 1's own stiffness: every key lands on the key, within 0.01 cents from C1
to C7, and the series above it is as sharp as a stiff string's is.

- **Stretch** moves every partial between the harmonic its table aims at (0 %), the instrument's
  own ratio (50 %) and twice as far out (100 %).
- **Decay** is the T60 of the note's own partial at middle C, 200 ms to 30 s, times the model's
  own scale (Tine rings a third longer, Toy a third as long). The upper partials die faster, each
  model by its own law, and a higher key rings shorter: at Decay 7 s, C1 rings 23.7 s and C7
  2.1 s. **Damper** is what happens at key up: nothing at 0 % (the strings ring out), the felt
  on them at 100 %, and a key let go fast damps far harder than one let
  up slowly (release velocity, 60 dB apart a second later).
- **String Beat**: the two or three strings of a key, a few cents apart, beating against each
  other.
  The note's own partial beats at exactly the rate the control asks for (12 ct is 1.80 Hz at
  middle C, against 1.82 Hz in theory); the partials above it beat at their own rates and
  phases, so the beating is a shimmer and not a wobble.

### The hammer

The hammer is a raised-cosine push of fixed energy spread over its contact time, so a harder
hammer puts the same energy in over less time and so reaches further up the series.
**Hardness** is that contact time: 8 ms of soft felt at the bottom of the knob down to a
fortieth of that at the top, and velocity and a higher key shorten it further. From velocity 20 to 127 the spectral centroid of a middle C moves from 371 to
551 Hz with Vel Sens at its default; at Vel Sens 0 the colour still moves that far while the
level moves only 2.6 dB, because velocity is the hammer and not a volume knob.

**Mechanics** is the rest of the instrument: the key's thump under the strike, the felt's noise
over it, and the damper's thud as the key is let go. **Body** is the soundboard, two resonators
under the strings. **Attack** swells a note in instead of striking it, up to 10 s.

### The pickup

Tine and Reed sit over a pickup. **Bark** drives the note into it: the tine's even-order swing,
the reed's odd-order grit. How hard the key is struck drives it too, whatever Vel Sens is doing
to the level -- over a tine at Bark 100 %, the products the model has none of grow 9 dB from
velocity 20 to 127, and 8 dB from Bark 30 % to 100 %. The felt piano has no pickup: Bark leaves
it alone, sample for sample. The mod wheel and channel pressure (or poly aftertouch) add 45
points of Bark, so a hard-played line can bark under your thumb.

### Wear

- **Detune** is each key's own: a seeded amount, up to the control's cents, plus the tuning
  stretch a piano tuner leaves (the treble sharp, the bass flat). The same key is out by the
  same amount every time, which is what a piano sounds like; **Seed** picks another instrument.
- **Drift** is the whole instrument wandering: 36 cents between its extremes over four seconds
  at 100 %, and it never repeats.
- **Wow** and **Flutter** are the tape, one per voice: a slow sine at **Wow Rate** (34 cents at
  100 %) and a fast wobble (10 cents).
- **Age** is the tape's loss, its hiss and its dropouts: the top rolls off to 1.25 kHz, the hiss
  comes up, and the sound dips by a few dB now and then, more often the older it is.
- **Tone** tilts the balance either way around 700 Hz.

### Motion, voicing and output

**Tremolo** is one LFO on the output, free at **Trem Rate** or locked to the transport at **Trem
Div**; **Trem Pan** turns its volume into movement, the channels opposite and the sum steady.
**Width** puts each voice across the field by its key, bass left and treble right.

16 voices; Steal says which held note gives way when all are busy (Released, the default, never
cuts a held key). Mode: Poly, Mono (last-note priority, every note strikes again), Legato (the
pitch moves, nothing is struck), Poly 2 (a repeated key strikes its own voice again instead of
stacking). Glide, Transpose ±24 st, pitch bend ±Bend semitones, sustain pedal (CC 64). All Notes
Off (CC 123) releases, so the strings ring out under the Damper; All Sound Off (CC 120) fades
them. A program change fades the sounding notes.

The ceiling is -1.0 dBFS, the set's peak rule, held by the shape of the clip rather than by each
program's level, so it holds at any velocity and polyphony: unity to -4.4 dBFS, then a tanh
shoulder that cannot pass -1.0 dBFS. A struck string has a 20 dB crest factor and sixteen hammers
can land on one sample, which a limiter cannot catch without lookahead. Eight notes at velocity
127 on the hardest programs reach it, and that is where they stop (-1.00 dBFS, KEYS Funk Bite).

There is no built-in reverb: put Halo after Felt.

## Controls

| Page | Q-Link columns |
|---|---|
| FELT | HAMMER: Model, Hardness, String Beat, Bark · BODY: Body, Mechanics, Stretch, Tone · RING: Decay, Damper, Attack, Vel Sens |
| WEAR | KEYS: Drift, Detune, Seed · TAPE: Wow, Wow Rate, Flutter, Age |
| MOTION | TREMOLO: Trem Sync, Trem Rate (or Trem Div when synced), Tremolo · STEREO: Trem Pan, Width |
| PLAY | VOICE: Mode, Steal, Glide, Bend · LEVEL: Transpose, Output |
| DICE | Dice, Dice Mode |

The sixteen Q-Links, in groups of four: Hardness, Decay, Bark, String Beat · Body, Mechanics, Damper,
Drift · Detune, Wow, Age, Tone · Stretch, Attack, Width, Output.

The panel draws the string plate of an upright with its front off. Twelve groups of strings stand
across it, long in the bass and short in the treble, each lighting with the energy of its stretch
of the keyboard (A0 at the left to C8 at the right); a hammer under each leans in while it
sounds. Under the plate the tape's needle leans off centre with the wow, and the output level
sits below.

## Programs

**Init** (program 0, what Felt loads with) equals the parameter defaults: a felt upright
(Hardness 45, String Beat 6 ct, Body 50, Mechanics 35), Decay 7 s, Damper 70, Stretch 50, nothing
drifting, no tape, Width 40, Vel Sens 60.

128 programs in ten blocks, each name a tag and a name:

| Tag | # | Programs |
|---|---|---|
| FELT | 1-16 | Upright, Soft Hammers, Muted Strings, Close Mic, Pianissimo, Blanket, Wool Hammers, Parlour, Night Practice, Attic Upright, Low Bed, Dust, Lullaby Box, Warm Room, Staccato, Hushed Keys |
| KEYS | 17-29 | Studio Grand, Bright Upright, Honky Tonk, Saloon, Celeste, Music Box, Funk Bite, Harpsichord, Prepared, Pub Piano, Church Upright, Glass Keys, Steel Strung |
| TINE | 30-46 | Original, Cabinet, Stage Bark, Sparkle, Hard Bark, Soft Keys, Bell, Tremolo, Vintage Cab, Phased, Dusty, Pad, Chorus, Mellow, Bite, Octave Ring, Wet Keys |
| REED | 47-59 | Schoolroom, Grit, Bark, Soft Buzz, Tremolo, Hollow, Tape Reed, Dirty, Sweet, Bass Keys, Bell Reed, Pad, Short Stab |
| TOY | 60-69 | Upright, Tin Keys, Nursery, Wind Up, Tiny Bells, Clockwork, Box, Glockenspiel, Bars and Drift, Plastic |
| WORN | 70-84 | Tape Felt, Cassette, Lost Reel, Warped, Dropout, Attic Reel, Slow Wow, Damaged, Second Hand, Rust, Old Radio, Wobble Keys, Decayed Tine, Faded Reed, Video Tape |
| DREAM | 85-97 | Keys, Slow Bloom, Reverse Swell, Underwater, Memory, Halflight, Sleepwalk, Drift Keys, Detuned, Soft Focus, Night Drift, Fog, Ghost Notes |
| PAD | 98-109 | Felt Pad, Tine Bed, Reed Bed, Glass Bed, Breathing, Deep Bed, Shimmer, Cloud, Strings, Swell, Drone Keys, Worn Pad |
| LOFI | 110-119 | Upright, Dusty Loop, Bedroom Tape, AM Radio, Sampler Keys, Crushed Felt, Mono Tape, Thin Keys, Cheap Reel, Hiss and Keys |
| FX | 120-127 | Prepared Mess, Inside the Box, Harmonic Cloud, Knock and Ring, Metal Mute, Sub Thud, Tuning Fork, Broken Machine |

A program is written in `src/felt_programs.h` as the values where it differs from Init, and it
sets only the sound: Steal, Dice Mode and the Viz values keep what they were across a change.

Levels are matched the way `tools/verify_all.py` measures the set -- the integrated loudness
(BS.1770) of a 10 s render of the set's shared phrase -- aimed at the set's bank median of
-20.9 LUFS in 0.5 dB steps of Output, then held down so no program peaks over -1.2 dBFS. The
bank spans -23.6 to -20.6 LUFS; the short percussive programs are the quiet end, held there by
their peaks (REED Short Stab, TOY Clockwork). Init is the loudest at -18.14 LUFS: it is the
defaults, so it is not levelled, and the engine's own gain puts it on the set's Init median.

## Dice

DICE rolls a new patch; Dice Mode says what it may touch. Every roll stays in ranges a person
would set by hand, and some values rest at a neutral setting part of the time (Stretch at 50,
Tone at 0, String Beat and Attack at their bottoms).

- **Sound**: Model (Felt most often), Hardness, String Beat (0 to 26 ct), Bark, Body, Mechanics,
  Decay (700 ms to 20 s), Damper, Stretch, Tone, Attack, Width, Vel Sens and Age (the tape's
  loss, rolled with the sound as Ferro, Loom, Relic and Mirage roll theirs). A rolled Toy keeps
  under 6 s of decay, a rolled Reed gets at least some bark and a rolled Felt not too much.
- **Motion**: Drift, Detune, Seed, Wow, Wow Rate, Flutter, Tremolo, Trem Sync, Trem Rate, Trem
  Div and Trem Pan.
- **All** rolls both. **Nudge** varies the patch instead of replacing it: every Sound and Motion
  value moves at most a tenth of its range.
- **Never rolled**: Output, Mode, Glide, Transpose, Bend, Steal, the Viz values, Dice and Dice
  Mode.

## CPU

Measured with the render harness on a desktop CPU (Apple M1 Max) as a share of real time, best
of three renders, the notes held the whole time. The project budget on this harness is 0.3 % for
the default program and 0.6 % for the worst case.

- Init (the default program), eight notes held 10 s: **0.220 %**; with Decay 30 s, so that no
  partial dies away and none is skipped: 0.239 %. verify_all's four-note chord: 0.118 %.
- All 128 programs, eight notes: the costliest is DREAM Night Drift, **0.289 %** (a tine through
  the pickup, drifting, with the tape and the auto-pan running).
- Worst case: **0.290 %**: a reed through the pickup at Decay 30 s with String Beat, Drift, Detune,
  Wow, Flutter, Age, the tremolo and the auto-pan all moving, eight notes.

Init plays the cheap path through the output section: with the tape, the tone tilt and the
tremolo all at rest, it is the DC blocker and one filter per sample instead of nine.

## Known limits

- Sixteen keys held under the pedal on the hardest programs reach the ceiling. That is what it
  is for, and the sound is a tape-style shoulder, not a clip; back Output off if you want the
  crest back.
- Age's dropouts are random. Two renders of the same part are not the same part, which is the
  point of them, but it means Age over about 60 % is not something to bounce twice.
- A note struck while it still rings takes its own voice (Poly) or restrikes the one it has
  (Poly 2); it is never crossfaded, so a fast repeated key on a long decay will use voices up.
  Steal is what decides who gives way.
