# Patina

An input-reactive texture layer for Akai MPC standalone hardware, by Peacock. Whatever plays
through Patina plays a layer of texture with it: rain, drips, a brook, wind, fire, paper, sand,
gravel, glass, vinyl, tape, radio, electrical crackle, mains hum, a motor, a clock, machine
chatter, a drone, a shimmer, a singing bowl, or a WAV of your own. A hat gets a splash of
water, a piano a bed of cassette hiss that breathes with it, a voice a rain that sings its
line. The texture is read by overlapping grains from moving random positions, so it never
loops audibly; Match lays the input's tone onto it; Drift lets it wander.

Effect plugin: runs on MPC X, Live, Live II, One, One+, Key 61, Key 37, Force, Live III and XL
with MPC OS 3.10.1 or later (Preferences > Enhancements (Beta) > Enable Enhancements and
External Plugin Support). It also runs on the MPC Sample as Knob FX (firmware 1.4.0 or later;
MIDI Config > Dev Enhancements (Beta) > Custom Plug-In Support), installed through the MPC
Sample's microSD card.

## How it sounds

```
texture (20 factory or File, mono)
  -> grain cloud: four overlapping Hann grains of Grain ms (+-30 % random spacing), each read
     at the playhead (moving through the texture in real time) + Scatter x a random place,
     pitched by Pitch + Fine (+ Drift), panned left and right in turn by Width
  -> Match: crossfade to the texture carrying the input's spectral shape (16 bands)
  -> Low Cut, High Cut (24 dB/oct each, Drift wanders them)
  -> x Amount x follower x Duck, 2 dB under -> soft clip (ceiling -1 dBFS)
out = (input (unless Input Mute) + texture) x Output
```

Nothing touches the input on its way through: at Amount 0 the output is the input times
Output, sample for sample. The level work is all on the texture and in the programs. The 2 dB
is the set's, not a program's: measured on the set's drum loop and pad Patina came out about
2 LU over the other effects, hot enough to be heard as "better" when it is only louder, so the
texture plays 2 dB under what Amount says in every program. The soft clip is on the texture
alone, unity to -1.94 dBFS and then a tanh shoulder that cannot pass -1.0 dBFS, so a full
Amount on a hot input cannot reach full scale on its own. The set's peak rule (no program over
-1 dBFS on the set's drum loop and pad) is met by levels: the programs whose texture lands on
the hits carry an Output cut (see Programs).

- **Mode** decides what plays the texture:
  - **Follow**: the input's level, through Rise and Fall. The texture breathes with the part
    and lingers after it by Fall; Sensitivity is how hard the input drives it, and under
    Threshold nothing sounds.
  - **Hit**: every transient (above Threshold) throws a burst of texture that rises in Rise and
    dies away in Fall, as loud as the hit was. Each drum hit gets its own splash.
  - **Free**: the follower off, a steady bed at Amount.
  Changing Mode crossfades over 30 ms.
- **Amount** is the texture's level: 50 % plays it 2 dB under its own level (about -22 dB),
  100 % 12 dB above that, 25 % 12 dB below. **Input Mute** keeps only the texture, still played by the input.
  **Duck** pulls the texture down by up to 30 dB while the input is loud.
- **Pitch** (semitones) and **Fine** (cents) retune the texture; grains pitched up read a
  half- or quarter-rate copy, so octave-up textures stay clean. **Scatter** is how far each
  grain's read position jumps (0: all grains read the same moving place, the texture plays
  through as recorded; 100 %: anywhere in it). **Grain** is the grains' length: short grains
  chop it into a granular spray, long ones keep its gestures whole. **Width** spreads the
  grains left and right.
- **Match**: the texture takes the input's spectral shape: sixteen bands from 80 Hz to 12 kHz
  measure where the input's energy is and move the texture's there, keeping the texture's
  level. Rain under a pad takes the chord's colour; wind under a voice its vowels. 0 % is the
  plain texture.
- **Drift**: slow random wander of the texture's pitch (+-0.4 semitone, each grain +-12 cents
  more), of Low Cut and High Cut (+-1 octave) and of where it plays from.
- **File**: open any WAV on the MPC's drives from the FILE page (Browse, then Open; Back goes up
  a folder) and Texture switches to File. Mono or stereo, 8 to 32 bit, any sample rate, up to
  60 s; it is mixed to mono, its ends crossfaded into a loop and levelled to the factory
  textures. The file is saved with the project.

## Knob FX (MPC Sample)

| Knob | Normal | With SHIFT |
|---|---|---|
| 1 | Amount | Pitch |
| 2 | Fall | High Cut |
| 3 | Texture | Match |

Fall rather than Rise: it is how long the texture hangs on after the input, the one most worth
turning by ear; Rise mostly wants to stay fast.

## Programs

65 programs. Program 0 is **Init**, the defaults and the sound Patina makes when loaded: soft
Rain in Follow at Amount 50 %, Rise 15 ms, Fall 350 ms, Sensitivity +12 dB, Threshold -50 dB,
Scatter 50 %, Grain 250 ms, Width 70 %, the filters open, and no Match, Drift, Duck or Input
Mute. The rest come in eight categories; each name starts with its category.

| Category | # | Programs |
|---|---|---|
| DRUM | 8 | Rain Splash, Gravel Steps, Glass Hits, Paper Snare, Ember Tails, Sand Shaker, Glitch Spray, Drip Kit |
| KEYS | 8 | Cassette Bed, Vinyl Dust, Soft Rain, Bowl Halo, Shimmer Dust, Brook Under, Radio Ghost, Wind Through |
| VOX | 8 | Rain Choir, Breath Wind, Paper Whisper, Crackle Throat, Glass Formants, Radio Double, Sibilant Brook, Sand Vocoder |
| PAD | 8 | Drone Bed, Singing Bowl, Shimmer Veil, Wind Swell, Tonal Rain, Hum Undertone, Turbine Drift, Frozen Stream |
| LOFI | 8 | Dusty Record, Worn Cassette, Late Night Radio, Crackle Breaks, Mains Hum, Rainy Window, Sampler Hiss, Paper Room |
| FOLEY | 8 | Campfire, Gravel Path, Creek, Cave Drips, Sand Pour, Gusts, Glass Chimes, Rain on Roof |
| MACHINE | 8 | Clockwork, Server Room, Data Stream, Transformer, Motor Hits, Escapement, Modem Choir, Factory Floor |
| FX | 8 | Rain Vocoder, Glass Rain Pitch, Underwater, Gated Static, Ghost Drone, Crackle Swarm, Wind Tunnel, Bowl Strikes |

DRUM are Hit splashes (put Patina on a drum bus or a single drum), KEYS and PAD Follow beds
with long Fall, VOX the Match programs, LOFI, FOLEY and MACHINE mostly steady beds (Free,
with Duck on some so the mix stays on top), FX the far ends: FX Rain Vocoder and FX Ghost Drone
mute the input and play only the texture carrying its shape. The bank is levelled: on a drum
loop over a pad the texture sits 7.5 to 12 dB under the input (3 dB for the two Input Mute
programs). Fifteen programs whose texture lands on the hits carry an Output cut so none passes
-1 dBFS on the set's drum loop and pad: DRUM Paper Snare and Gravel Steps -2 dB, DRUM Sand
Shaker -1.5, KEYS Vinyl Dust, VOX Breath Wind, VOX Paper Whisper and FX Crackle Swarm -1, and
DRUM Glitch Spray, KEYS Radio Ghost, VOX Sand Vocoder, PAD Tonal Rain, LOFI Crackle Breaks,
FOLEY Campfire, FOLEY Cave Drips and MACHINE Modem Choir -0.5 (the bank's hottest is now
-1.13 dBFS on the drum loop, -1.48 on the pad). A program sets every parameter up to Input Mute and leaves the browser, the loaded
file and Dice Mode alone, so browsing programs keeps your file and the mode you chose.

## Dice

**Dice** rolls a new patch inside ranges chosen to sound like a texture layer. **Dice Mode**
picks what a press rolls:

- **Sound**: what the texture is. Texture (a factory one; a loaded File stays), Pitch (0 six
  times in fourteen, else an octave or two down, an octave up, a fifth or a fourth), Fine
  -30..30 ct (0 half the time), Low Cut 40..800 Hz (off 40 % of the time), High Cut 1.5..16 kHz (open
  30 %), Match 10..100 % (off 45 %), Width 35..100 %. A Sound roll always brings a new
  texture (unless yours is a File) and a new tone.
- **Motion**: how it moves. Drift 10..70 % (0 30 %), Scatter 15..100 %, Grain 60..700 ms, Rise
  2..150 ms, Fall 80..2500 ms.
- **All**: both. **Nudge**: every knob a small step from where it is (a tenth of its Dice range
  either way; a knob at rest mostly stays there), a choice changes one time in five.
- **Never rolled**: Output, Amount, Input Mute, Mode, Sensitivity, Threshold and Duck (how
  loud the texture is and what plays it stay yours), the browser and the File, the Viz values,
  Dice and Dice Mode.

After a roll High Cut stays at least two octaves above Low Cut. A project saved with Dice on loads without
rolling.

## Parameters

Output, Texture, Mode, Amount, Rise, Fall, Sensitivity, Threshold, Pitch, Fine, Scatter, Grain,
Width, Low Cut, High Cut, Match, Drift, Duck, Input Mute, then the read-only visualiser values (Viz Input:
the follower's envelope, Viz Texture: the texture's peak, Viz Patina: a slow average of how
much texture plays, which the skin's copper surface oxidises with, Viz Grain 1..4: where the
grains read), then Plume's sample browser (Browse, Open, Back, Row 1..7, File, Status, Wave
1..32, Folder), then Dice (a button that springs back) and Dice Mode. 73 in all. Exact ranges
and ids are in `docs/DESIGN.md`.

## Textures

The twenty factory textures are synthesised or physically modelled by
`tools/make_textures.py` (bubbles after Minnaert for water, modal impacts for gravel, glass and
the clock, shaped noise, additive tones), with fixed seeds, so a rerun writes identical files.
Each is a seamless 4.5 to 6 s mono loop at 44.1 kHz, levelled to a weighted loudness of -20 dB
with peaks under -1 dBFS; 9.2 MB in all. `Content/Textures/TEXTURES.md` lists what each one is
and its measurements. The tonal ones (Drone, Shimmer, Bowl) are on C.

## CPU

Measured with the desktop render harness (Apple M1 Max, 44.1 kHz, 128-frame blocks, best of
three; the MPC's Cortex-A17 is very roughly 25x slower):

| Case | Desktop load |
|---|---|
| Init, drum loop | 0.13 % |
| Heaviest programs (the ones with Match on, such as VOX Breath Wind) | 0.18 % |
| Match 100 %, Grain 20 ms, Pitch +24, Drift 100 %, Free | 0.18 % |

Match (32 band passes per sample, four at a time) is the one cost that shows: about 0.045 %.

## Build and test

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Patina
vendor/mpc-plugin-builder-sdk/.sdk-tools/host_sim plugins/Patina/build/native/patina.dylib test
tools/render/render plugins/Patina/build/native/patina.dylib --program 0 --in drums --out patina.wav
.venv/bin/python -I plugins/Patina/tests/check.py            # all checks, about 4 minutes
.venv/bin/python -I plugins/Patina/tools/make_textures.py    # regenerate Content/Textures
```

`tests/check.py` plays fixed inputs through `tests/fx_host.cpp` (Iris's small VST2 host, plus
a wait event and the state chunk in and out). It measures the sound: Init's texture sits under
the input and follows it; Follow closes under Threshold and lets go after the input stops;
Hit makes one burst per transient; Free plays a steady bed with no input; Duck takes the
texture down under a loud input; Input Mute removes exactly the dry signal, at any input
level; the texture alone never passes -1 dBFS at full Amount on a hot input (worst -1.00);
Match moves the texture's spectrum toward the input's
and keeps its level; no control move and no program change makes a click (a smooth texture
over a smooth pad, 9 kHz click detector, blocks of 32 and 512); a WAV opened through the
browser plays, shows its name and waveform and comes back from the saved state; every program
recalls the same values and samples whether loaded or set by name, sounds, stays at or under
-1 dBFS at blocks of 32, 128 and 512 (the bank's worst peak -2.62), and sits within the bank's level windows; no two programs are
alike; the CPU; and the Dice: each mode moves only its group and never a kept parameter, keeps
a File and an open tone band, and every roll's texture sounds within 10 dB of Init's.

## Known limits

- Match has sixteen half-octave bands: the texture takes the input's tone and vowels, not its
  exact pitch. A pitched texture (Drone, Shimmer, Bowl) under Match keeps its own notes.
- In Follow, a texture with silences of its own (Gravel's steps, the Clock's ticks) breathes
  with its own rhythm as well as the input's; raise Scatter and lower Grain to smear it.
- The File texture is mono: a stereo WAV is mixed down, and Width spreads it again.

## Licence

MIT. All DSP and every texture are original to this project (grain engine in
`shared/peacock/grain.h`; the sample browser is a copy of Plume's). The SDK framework is used
under its own licence.
