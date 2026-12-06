# Aura

An additive synthesizer for Akai MPC standalone hardware, by Peacock.

Sound built one sine at a time. Each of eight voices is twenty-four sine partials, and you set
them from two spectra at once -- a saw against drawbars, a bell against a comb, a seeded random
scatter -- morphing between them partial by partial, tilting the whole series, thinning the odd
or the even partials, and stretching them off the harmonic grid until a chord rings like
something struck instead of something played. Then the partials come alive: each drifts on its
own path, twinkles at its own rate, arrives late in a bloom, fades at its own speed and beats
against a close detuned twin. There are no samples and no filters in the usual sense: every
partial's level is computed from a law, so a held pad never quite repeats itself.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Aura` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Load Aura on a plugin track: it is listed under External Plugins.
- Aura is an instrument, so it does not run on the MPC Sample.

Third-party plugins can crash the MPC. Save your project before you try a new plugin.

## Signal flow

```
per voice:  24 sine partials
              level: Spec A/B + Morph ─> Odd/Even ─> Tilt ─> Cutoff ─> Emphasis ─> Low Cut
                     ─> normaliser ─> Damping ─> Bloom ─> Shimmer
              pitch: key, glide, bend, Transpose, LFO>Pitch; partial h at h^Stretch;
                     + Drift, + Detune's beat
            ─> partial pans (Width) ─> sum (+ Noise through the same filter)
all voices: sum ─> DC blocker (5 Hz) ─> Output ─> ceiling (-1 dBFS)
```

### The spectrum

A partial is a sine oscillator in coupled form: a rotation by its own frequency, every sample.
Its amplitude cannot jump when the frequency changes, so pitch, glide, bend, drift and the
detuned twin move every partial without a click.

| Spectrum | What it is |
|---|---|
| Saw | every harmonic at 1/h: the full series |
| Square | the odd harmonics at 1/h: hollow, clarinet-like |
| Organ | the drawbar harmonics 1, 2, 3, 4, 6, 8 with a falling tail |
| Bell | a bell's stretched partials: hum, prime, tierce, quint, nominal |
| Glass | a free bar's bending modes, thinned towards the top |
| Odd | the odd partials only, evenly weighted |
| Even | the even partials, so the pitch sits an octave under the body |
| Sub | the first four partials loud, the rest a whisper |
| Comb | every third partial loud, the rest 18 dB down |
| Hollow | the middle of the series scooped out |
| Random | a scatter, one per **Seed** (32 of them): a seed is a sound, and it recalls exactly |

- **Morph** crossfades A into B one partial at a time, so the sweep is the spectrum changing
  rather than two sounds fading.
- **Tilt** tips the whole series: at -100 % each octave up is 0.75 octave quieter (dark and
  round), at +100 % the top of the spectrum takes over. Velocity tilts it too, so a hard key is
  brighter as well as louder (**Vel Sens**).
- **Odd/Even** takes one family out: -100 % leaves only the even partials, +100 % only the odd.
  The pitch itself is never touched.
- **Stretch** moves partial h to h^(1 + 0.25 Stretch): +100 % puts the second partial 300 cents
  above the octave, so nothing is in tune with anything and a held chord shimmers like metal;
  -100 % pulls the series into a cluster. The pitch stays where it is.
- **Partials** thins the series from 24 down to 4, fading the one at the edge so the count can be
  turned while a note sounds.
- **Cutoff**, **Emphasis** and **Low Cut** are a filter drawn straight onto the partials: 24 dB
  per octave above the Cutoff, a peak of up to 15.6 dB sitting on the corner, and the same
  shoulder mirrored under the Low Cut. Nothing resonates and nothing can self-oscillate -- there
  is no feedback anywhere in Aura -- so the Emphasis is a loud band you can sweep, not a scream.
- The voice is divided by the root of the summed power of its audible partials, so a colour
  change is a colour change and not a level change, and a high key that has run out of partials
  does not go quiet.

### Life

- **Drift**: every partial wanders on its own path, up to ±50 cents at 100 %, at **Drift Rate**.
  A pad never settles.
- **Shimmer**: every partial twinkles at its own rate around **Shim Rate**, the top of the
  spectrum swinging up to ±60 % and the bottom barely at all.
- **Bloom**: the partials arrive one after another instead of all at once, over up to 6 seconds,
  low to high (the sound opening up) or high to low (the body arriving under a thin top).
- **Damping**: the upper partials fade first, as a struck object loses its brightness before its
  body.
- **Detune**: every partial becomes a pair, up to 100 cents apart, beating against itself a
  little differently left and right.
- **Width**: each partial takes its own place in the stereo field, and the voices spread around
  it.
- Two envelopes: the amp (Attack, Decay, Sustain, Release) and a mod envelope with depths into
  the Cutoff (±5 octaves), the Emphasis and the Morph.
- One **LFO** per voice -- Sine, Triangle, Saw, Square, S&H and Drift (a smooth random) -- free
  or synced to the tempo (locked to the song position while the transport runs), restarted by
  each note, into Morph, Cutoff (±5 octaves) and Pitch (±12 st).
- The mod wheel and pressure (channel or poly aftertouch) each open the Cutoff by an octave, and
  both together by two.

### Voicing and output

8 voices; **Steal** says which held note gives way when all are busy (Released, the default,
never cuts a held key; Quietest goes by what each voice is actually putting out). **Mode**: Poly,
Mono (last-note priority, the envelope restarts), Legato (the pitch moves, nothing retriggers),
Poly 2 (a repeated key retriggers its own voice instead of stacking). Glide, Transpose ±24 st,
pitch bend ±**Bend** semitones, sustain pedal (CC 64). All Notes Off (CC 123) releases, so the
partials ring out under the Release; All Sound Off (CC 120) fades them in 8 ms. A program change
fades the sounding notes over 25 ms.

The ceiling is -1.0 dBFS, the set's peak rule, held by the shape of the clip rather than by each
program's level, so it holds at any velocity and polyphony: unity slope to -4.4 dBFS, then a
tanh that cannot pass -1.0 dBFS. Additive sound has a low crest factor -- twenty-four sines of
random phase, not a struck transient -- so the clip is rarely reached: the loudest thing the bank
does on the set's phrase is -3.74 dBFS, under the ceiling on its own.

There is no built-in reverb: put Halo after Aura.

## Controls

| Page | Q-Link columns |
|---|---|
| SPECTRUM | SHAPE: Spec A, Spec B, Morph, Seed · COLOUR: Tilt, Odd/Even, Stretch, Partials · FILTER: Cutoff, Emphasis, Low Cut, Noise |
| LIFE | MOTION: Drift, Drift Rate, Shimmer, Shim Rate · BODY: Bloom, Damping, Detune, Width · AMP: Attack, Decay, Sustain, Release |
| MOD | MOD ENV: Mod Attack, Mod Decay, Mod Sustain, Mod Release · DEPTH: Env>Cutoff, Env>Emph, Env>Morph, Vel Sens · LFO: LFO Sync, LFO Rate (or LFO Div when synced), LFO Shape |
| PLAY | SWEEP: LFO>Morph, LFO>Cutoff, LFO>Pitch · VOICE: Mode, Steal, Glide, Bend · LEVEL: Transpose, Output |
| DICE | Dice, Dice Mode |

The sixteen Q-Links, in groups of four: Morph, Cutoff, Tilt, Emphasis · Drift, Shimmer, Bloom,
Damping · Detune, Stretch, Odd/Even, Attack · Release, Width, Noise, Output.

The panel draws an aurora over a dark sky. Sixteen curtains of light stand side by side, the
lowest partials on the left and the highest on the right -- the first eight partials have a
curtain each, the other sixteen share one per pair. A curtain brightens with its band's energy
and climbs the colour ramp as it burns taller, green at the foot and red at the tip, so a dark
drone lights the left and a bell lights the whole sky. Above them a ruler carries the filter's
Emphasis peak, which travels across the partials as the Cutoff moves; the output level sits
underneath.

## Programs

**Init** (program 0, what Aura loads with) equals the parameter defaults: a saw of twenty-four
partials (Spec B is Organ but Morph is 0, so none of it is heard yet), the filter open, Damping 40,
Width 50, Vel Sens 60, nothing moving.

128 programs in ten blocks, each name a tag and a name:

| Tag | # | Programs |
|---|---|---|
| PAD | 1-18 | Aurora, Slow Bloom, Glass Choir, Warm Drawbars, Ice Field, Breathing Air, Deep Velvet, Upper Air, Tilted Light, Falling Bloom, Soft Engine, Still Water, Wide Comb, Harmonic Haze, Night Organ, Rising Veil, Two Spectra, Low Shimmer |
| ORGAN | 19-30 | Full Drawbars, Soft Flutes, Beating Pipes, Odd Pipes, Reed Stop, Hollow Stop, Church Air, Tremulant, Percussive, Sub Pedal, Bright Sixteen, Drifting Tines |
| BELL | 31-43 | Struck Glass, Blooming Bell, Temple, Tubular, Soft Carillon, Metal Shell, Ice Bell, Low Gong, Sine Drop, Reverse Bloom, Detuned Pair, Singing Rim, Hammer Struck |
| CHIME | 44-53 | Sparkle, Music Box, Toy Piano, Wind Bells, Celeste, Late Sparkle, Struck Pipe, Frost, Kalimba, Soft Tine |
| DRONE | 54-67 | Moving Filter, Turning Comb, Deep Hold, Slow Sweep, Rising Partials, Falling Partials, Beat Field, Tape Organ, Synced Sweep, Upper Hold, Stretched Air, Pressure Swell, Glass Wall, Low Beating |
| KEYS | 68-79 | Electric Tine, Soft EP, Snap Pluck, Felt Piano, Glass Keys, Harp, Drifting Keys, Reed Bark, Marimba, Bloom Keys, Stacked Fifth, Dark Tine |
| BASS | 80-90 | Sine Sub, Saw Weight, Hollow Round, Odd Reed, Growl, Pluck Low, Drifting Sub, Square Fat, Env Sweep, Comb Edge, Soft Pad Low |
| LEAD | 91-101 | Glass Line, Square Reed, Sine Whistle, Hollow Cry, Bright Saw, Comb Edge, Shimmer Lead, Odd Horn, Soft Flute, Stretched Line, Pitched Drift |
| TEXTURE | 102-115 | Grain Field, Static Bloom, Shiver, Slow Wander, Metal Dust, Breath Bed, Spectral Rain, Cold Room, Harmonic Dust, Tuning Drift, Comb Wash, Fading Stars, Paper Organ, Deep Current |
| FX | 116-127 | Inharmonic Cloud, Compressed Stack, Six Second Bloom, Morph Machine, Siren, Spectral Slip, Dropping Spectrum, Beating Wall, Noise Organ, Four Partials, Shepard Drift, Collapse |

A program is written in `src/aura_programs.h` as the values where it differs from Init, and it
sets only the sound: Steal, Dice Mode and the Viz values keep what they were across a change.

Levels are matched by loudness: the set's shared instrument phrase (15 notes over 10 s) played
through each program, measured with the BS.1770-4 meter and aimed at Init's -18.05 LUFS in
0.5 dB steps of Output, then held down so no program's phrase peaks over -1 dBFS. Every program
but Init then plays 2.8 dB under its row's Output (`kBankDb`), so the bank sits where the set's
other instruments sit: its median is -20.89 LUFS against the set's -20.9, and it spans -0.9 to
+0.3 dB around it (KEYS Snap Pluck the quietest, a short pluck whose loudest moment is its
attack; DRONE Pressure Swell the loudest). Init is not levelled -- it is the defaults -- and lands
on the set's Init median of -18.05 LUFS anyway, 0.001 LU off it: 2.8 LU over the bank, the same
gap as between the set's Init and bank medians.

## Dice

DICE rolls a new patch; Dice Mode says what it may touch. Every roll stays in ranges a person
would set by hand, and many values rest at a neutral setting part of the time (Tilt, Odd/Even,
Stretch, Emphasis, Noise, Sustain, Drift, Shimmer, Bloom, Detune and every modulation depth).

- **Sound**: the two spectra (Saw, Organ, Glass and Random come up twice as often), Morph, Seed,
  Tilt, Odd/Even, Stretch, Partials (24 three times as likely), Cutoff 400 Hz to 20 kHz,
  Emphasis, Low Cut, Noise, Damping, Width, both halves of the amp envelope, and Vel Sens
  (30 to 90 %, as Glass and Felt roll it).
- **Motion**: Drift and Shimmer with their rates, Bloom, Detune, the mod envelope and its three
  depths, and the LFO (sync one in three, rate, division, shape -- Sine and Drift twice as likely
  -- and its depths into Morph, Cutoff and Pitch, the last at most ±0.4 st).
- **All** rolls both. **Nudge** varies the patch instead of replacing it: every Sound and Motion
  value moves at most a tenth of its range.
- **Never rolled**: Output, Mode, Glide, Transpose, Bend, Steal, the Viz values, Dice and Dice
  Mode.
- Two repairs keep a roll playable: equal spectra would leave Morph doing nothing, so B is given
  a different one, and a rolled Emphasis with the Cutoff at the very top gets a Cutoff it can be
  heard in the middle of. Bloom's reverse direction is rolled only to -35 %: its spread grows
  with the square of the control, and reversed it is the body that arrives late, so a full
  reverse roll would leave a chord inaudible for three seconds.

288 rolls were measured (96 of each mode): the quietest came out at -28.9 LUFS and the loudest
peak at -2.27 dBFS, so a roll is always something you can hear and never something that clips.

## CPU

Measured with the render harness on a desktop CPU (Apple M1 Max) as a share of real time, best
of three renders, eight notes held the whole time. The project budget on this harness is 0.3 %
for the default program and 0.6 % for the worst case.

- Init (the default program), eight notes held 10 s: **0.268 %** (0.283 % on a busier machine).
  verify_all's four-note chord: 0.114 %.
- All 128 programs, eight notes: the costliest is PAD Breathing Air, **0.457 %**.
- Worst case: **0.473 %** (0.483 % busy): 24 partials at Random against Comb, Morph 50, with Damping, Drift,
  Shimmer, Detune and Bloom all up, Noise 50, and the LFO and the mod envelope both on the
  spectrum, so every partial's gain is recomputed every tick.

What it costs, and why there are twenty-four partials. The oscillator bank is essentially the
whole cost: two multiplies and two adds per partial per sample for the rotation, then a ramped
gain for each of the two channels. Measured against the partial count it is a straight line,
0.100 % fixed plus 0.0077 % per partial, and the inner loop already runs at about four fifths of
this machine's SIMD throughput, so the count is what the budget buys: 24 partials cost 0.27 %
against the 0.30 % bar, 32 cost 0.33 % and 48 cost 0.48 %. Everything that is not the oscillator
-- the spectrum's laws, drift, shimmer, bloom, damp, the beating pairs, the pans, the envelopes
and the LFO -- is computed every 32 samples, and only when something has moved: a still pad
recomputes nothing and only runs its oscillators. A dark patch or a high note costs less, because
the highest sounding partial decides how many blocks of four the audio loop runs at all.

The MPC is expected to run this about 25 times slower (the project's rule of thumb); Aura has not
been measured on the hardware.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Aura
python3 tools/verify_all.py Aura
.venv/bin/python -I ui/peacock_skin.py Aura --validate
.venv/bin/python -I plugins/Aura/tests/check.py                  # every check, a few minutes
.venv/bin/python -I plugins/Aura/tests/check.py --only clicks,cpu --keep /tmp/aura
```

`tests/check.py` plays timed MIDI scores through `tests/aura_host.cpp`, which it compiles on the
fly, and re-implements every level law in Python so the engine is checked against the laws this
document states rather than against itself.

Every check of the last full run (96, all passing):

| Check | What it measures | Result |
|---|---|---|
| tuning | C1-C7, Transpose, and aliasing up to the top of the keyboard | within 0.01 cent; no alias within 103 dB of the fundamental (worst at C5) |
| spectrum | each spectrum's partial levels against its law; the Random seeds; Morph per partial; Stretch's exponent; Tilt's slope; Odd/Even; the Cutoff shoulder, the Emphasis peak, the Low Cut shoulder; the Partials count | levels within 0.64 dB; Stretch within 0.013 cent; Tilt exact to 0.0002 dB; the silenced family 108 dB down; the shoulder -23.4 dB per octave; the Emphasis peak lands on the partial nearest the corner (1177 Hz for a 1200 Hz Cutoff) and lifts it 15.3 dB where the law says 15.7; Low Cut's law within 0.34 dB |
| life | Drift's cents and its square law; Shimmer's depth; Bloom's entry times both ways; Damping's h^0.75 law; Detune's beat rate at 20 and 50 ct; Width | Drift 0.08, 5.8, 23.4 cents RMS (ratio 4.00 against the law's 4); Shimmer 0.003, 0.26, 0.52; Bloom's entries within 0.02 s of the law; Damping's T60 ratios 1.68, 2.83, 4.69, 7.92 against 1.68, 2.83, 4.76, 8.00; the beat within 0.3 Hz of the interval; Width 0 is mono |
| voicing | the amp envelope; Env>Cutoff's five octaves; velocity; Mono and Legato retrigger; last-note priority; Glide's 95 % time; Poly 2 | the attack peaks 30 ms after its 200 ms, the sustain is 0.5 dB off the -6.02 dB that 50 % asks for, the release is 26 dB down in 0.2 s; the centroid lands on the five-octave target to 0.03 %; velocity 40 to 127 is 234 to 411 Hz and 5.7 dB; Mono bumps 12.0 dB and Legato 0.2; glide 0.9517 at its time; Poly 2 does not stack (3.6 dB under Poly) |
| lfosync | 1/8 and 1/4 at 120 and 90 BPM; LFO>Pitch at 1, 2 and 6 st; the restart | within 3 %; the pitch depth exact to 0.1 cent at every depth; restart correlation 0.89 |
| pedal, bend, controllers | the sustain pedal in Poly and Mono; All Notes Off; bend at 2 and 12 st; the wheel and channel pressure into the Cutoff | the pedal holds and lifts (-195 dB after); bend exact to 0.1 cent; the wheel and pressure each match a one-octave Cutoff render to 0.0 dB, and both together a two-octave one |
| steal | each Steal mode with all eight voices busy, on a chromatic cluster so no partial can hide another's loss; a held chord under a fast line | every mode gives up exactly the key it names; the chord survives within 4 dB |
| recall | every program traced out of the plugin and set again by name (47 values); program 0 is Init and equals the defaults; Steal and Dice Mode survive all 128 changes; names "TAG Name" | 0 mismatches, sample-identical; longest name 22 |
| distinct | every two programs | at least 7 parameters apart (ORGAN Full Drawbars and Bright Sixteen) |
| clicks | every parameter moved and moved back while a chord plays, three bases (steady, everything moving, and the same at block 512); program changes; voice steals; idle; and the detector's own sensitivity | worst 2.07 (Detune on the steady base); program changes 0.96, steals 0.94, idle 1.34, all under the bar of 4; the detector catches a one-sample tick at -40 dBFS, where the programs' own content above 9 kHz sits at -62 |
| bounded | everything up at once; the LFO and envelope on the spectrum; a stretched beating patch; 20 s renders | no NaN or Inf; the last 4 s within 0.62 dB of seconds 4-8; peaks -7.9, -6.3 and -10.5 dBFS |
| programs | each program on the set's phrase, and at 4 and 8 notes at velocity 100 and 127; 40 random patches at Output -6 dB | worst phrase peak -3.74 dBFS (KEYS Snap Pluck); worst chord peak -1.16 dBFS (KEYS Marimba, 520 renders); DC -105 dBFS or lower; Init 0.001 LU off the set's Init median; the bank's median -20.89 LUFS, 0.01 LU off the set's -20.9, every program within 6 LU of it; random patches -9.04 dBFS, no NaN or Inf |
| dice | each mode, eight rolls: only its group moves, never-rolled values stay, the button springs back | 8 distinct patches per mode; peaks -3.8 dBFS or lower; the quietest roll -29.6 LUFS; Nudge's largest knob step 0.089 |
| cpu | Init, the costliest program and the worst case, 8 notes, best of 3 | 0.268, 0.457 (PAD Breathing Air) and 0.473 % against budgets of 0.3, 0.6 and 0.6 |

Three demos were rendered to check it by ear as well as by number (12 s each, through
`tools/render/render`): a slow pad on PAD Slow Bloom (Bloom 80, Drift 18), where the measured
spectral centroid opens from 239 to 345 Hz as the partials arrive; a struck bell on BELL Blooming
Bell; and a drone on DRONE Moving Filter, whose 0.09 Hz triangle walks the centroid from 219 to
364 and back to 165 Hz across one full swing.

## Known limits

- Twenty-four partials, not the 32 to 64 an additive synth would like. The CPU budget is the
  reason and the numbers are above. The known way to 32 is to replace the two ramped per-partial
  stereo gains with four pan buckets (about a fifth off the inner loop), at the cost of each
  partial's own place in the field and the stereo side of the detuned beat -- which is most of
  what makes a held chord move, so it was not taken.
- Stretch and Detune at their extremes put partials close enough together that the beating
  envelope hits its 20 Hz cap and the pair becomes a fixed offset instead. It is a change of
  character at that point, not a glitch, but it is audible.
- Bloom's longest settings (over about 4 s) hold a note's body back far enough that a short note
  never arrives. Four programs were rewritten for this during voicing; the dice avoids it.
- No reverb or space of its own: use Halo.
- Nothing here has been measured on an MPC.

## Project layout

- `plugin.json`: the manifest (uid `PaUr`).
- `src/Aura.cpp`: parameters, programs, MIDI and voices, Dice, the output stage, the visualiser
  values.
- `src/aura_engine.h`: the spectra, the partials, the spectral filter, Life, the envelopes and
  the LFO, four voices to a vector.
- `src/aura_programs.h`: the 127 programs after Init.
- `ui.json`: the fallback skin (SDK kit). The generated skin in `skins/` wins when present
  (`ui/peacock_skin.py`, `ui/art_aura.py`).
- `tests/check.py`, `tests/aura_host.cpp`: the checks above.
- `docs/DESIGN.md`, section "Aura": the laws, the parameter table and the design decisions.

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands) and Peacock's shared
`peacock::analog`, `peacock::Dice`, `peacock::Voices`, `peacock::VizValue`, `peacock::vizParam`,
`peacock::valueWithUnit` and `peacock::levelToUnit` (MIT). No third-party code beyond those; the
spectra and the laws are Aura's own.
