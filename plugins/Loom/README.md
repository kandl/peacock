# Loom

A sampler for Akai MPC standalone hardware, by Peacock, that weaves one sample into playable
sound through three engines. **Tape** plays the sample as a tape loop per held note, each loop
a little longer than the last, so a chord drifts in and out of phase, wears with every pass and
can decay into its own echo. **Smear** freezes the sample into a still spectral pad, x2 to x100
slower than it was recorded. **Mosaic** rebuilds the sample from its own fragments, from a
gentle re-weave to a fractured collage. Eight bundled sources, or any WAV on the MPC's drives.

Instrument plugin: runs on MPC X, Live, Live II, One, One+, Key 61, Key 37, Force, Live III
and XL with MPC OS 3.10.1 or later (Preferences > Enhancements (Beta) > Enable Enhancements
and External Plugin Support). It does not run on the MPC Sample (instruments are not
supported there).

## How it sounds

Per voice (8 voices, one per held note):

```
the engine, reading the source at the voice's speed
  (note - root + Transpose + Tune + Bend + Glide + Drift + LFO>Pitch)
    Tape    read head -> its own loop (Phase) -> overdub -> wear (low pass, drive, hiss, Age's dropouts)
    Smear   two grains of the frozen spectral bank, the frame at the voice's position
    Mosaic  the guide steps through the region's slots; each slot plays the fragment Match picks
  -> engine change: the old engine fades out while the new one fades in (40 ms)
  -> state-variable filter, LP / BP / HP (crossfaded when switched),
     cutoff + Env Amt x envelope + LFO>Cutoff x LFO
  -> amp ADSR x velocity, panned by Width
voices summed -> Output -> safety soft clip above -2 dBFS
```

### Tape

The sample is a tape and the note sets the machine's speed: pitch and time move together
(varispeed, no time-stretch), an octave up plays the loop in half the time.

- **The loop**: each note plays from Start into Loop Start..Loop End, round and round. With
  **Phase** each note's loop is up to 25 % longer or shorter than the region's, by an amount no
  two notes of a chord share, so a held chord drifts in and out of phase and does not repeat
  (the incommensurate loops of tape music). Every jump, the seam of the loop included, is a
  crossfade between two heads, so a loop never clicks, however short.
- **Overdub** feeds each pass back into the loop (sound on sound): a delay line per voice, one
  loop long, its output mixed back at Overdub x 0.97 through a soft clipper, so it never runs
  away. A chord decays into its own haze. When a loop's length jumps (a new pitch, a region
  move) the overdub fades out, moves and comes back after one fresh pass instead of sweeping.
- **Wear** is generation loss: every pass the loop gets darker (a 12 dB/oct low pass sliding
  from 18 kHz to 560 Hz), more driven and hissier. **Age** starts the tape worn and leaves
  dropouts on it, 8 to 38 ms long, that come back every pass at the same place in the loop and
  deepen.
- **Wow** (slow, up to +-1.2 % speed) and **Flutter** (fast, up to +-0.25 %), each voice with
  its own rates. **Reverse** runs the tape backwards from End, turning round through a stop.

### Smear

A spectral freeze in the spirit of Paulstretch: each moment of the region keeps its spectrum
and loses its time, so any sound becomes a vast still pad, played pitched.

- The loader thread (never the audio thread) renders a **bank** of frozen loops, one per 93 ms
  of the region (at most 96): each a 16384-point spectrum with scattered phases, a 372 ms loop
  with no seam. **Blur** averages each frame's spectrum with its neighbours' (up to 1.5 s either
  side), so the smear's moments run into each other. The bank depends on the source, the region
  and Blur (in 5 % steps). While a new one renders, Status says `Weaving N %` and the old one
  plays; the grains move to the new bank as they end, so a change is a crossfade.
- **Stretch** (x2 to x100) is how slowly the voice moves through the bank, so it changes nothing
  in the bank and acts at once. **Scan** is where in the region it starts. **Shimmer** plays a
  share of the grains an octave up. Playback is two overlapping 186 ms grains per voice.

### Mosaic

The region cut into fragments, each analysed for loudness, brightness and tonality when the
source loads; a note plays the region rebuilt from fragments chosen by likeness.

- **Fragment** is the slot size (20 ms to 1 s); **Slice** Grid cuts there, Onset snaps each cut
  to the nearest onset in the sample.
- **Match** chooses, for each slot, among the slot itself and twelve others: 0 % plays the
  sample as it is, a little re-weaves it with its nearest likenesses, 100 % plays the most
  different fragment (a fractured version).
- **Shuffle** is the chance a slot takes a random candidate instead; **Wander** moves Match's
  aim up and down over time on a slow random curve; Drift adds timing slop.
- Fragments crossfade over up to 12 ms (in gain when one follows on from the last, in power
  otherwise), so the mosaic has no clicks at its seams.

### Shared by the engines

- **Drift**: each voice's pitch wanders up to +-35 cents on its own slow curve (Mosaic: timing
  slop up to +-12 ms too).
- **Filter**: LP / BP / HP, Cutoff 40 Hz to 18 kHz, Resonance, Env Amt (+-4 octaves on the amp
  envelope). Cutoff, Resonance, Env Amt and the LFO depths glide 20 ms, the filter type
  crossfades over about 9 ms, Sustain glides 20 ms per 100 %, so no knob clicks.
- **LFO**: Sine, Triangle, Saw, Square, S&H, Drift; free (LFO Rate) or synced to the MPC tempo
  (LFO Div). It moves Pitch (+-12 st), Cutoff (+-3 octaves) and Pos (+-50 % of the region: the
  Tape loop slides, Smear and Mosaic read elsewhere).
- **Voicing**: Mode Poly, Mono, Legato, Poly 2 (as Glass, Mirage, Orbit and Strata; Poly 2 gives
  a key struck again its own voice back instead of stacking), Glide, Bend 0 to 12 st. **Steal** chooses
  which voice gives way when all eight sound (default Released: a held key is never cut).
- **Width** spreads the notes of a chord across the stereo field.
- **Engine** is on the TAPE, SMEAR and MOSAIC pages; switching it under a held chord crossfades
  every voice. Source and region changes under held notes crossfade too.
- **A program change** fades the held notes out over 8 ms on the old sound, then starts the new
  program as it is (notes played in those 8 ms wait for it).

## Region and loop

Start, End, Loop Start and Loop End (0 to 100 % of the source) work as in Plume: the engines
read Start..End, End below Start swaps them, the loop is kept inside the region, and the four
glide 30 ms to a new value. Here they are sound parameters: programs set them (each program
reads the part of its source it needs), Dice never rolls them. Tape enters the loop from Start;
Smear's bank covers the region; Mosaic slices it.

## Sources

The eight factory sources of Plume (`Content/Sources/`, the same files): Aurora, Glass,
Strings, Mallets, Breath, Drone, Pulse, Metal, pitched at C (130.81 Hz), so MIDI note 48 plays
them at their own pitch. The ninth, **File**, plays a WAV picked with the sample browser (a
file plays at its own pitch on MIDI 60 with Key Track On); until one is loaded it plays Aurora.

## Sample browser

The browser is Plume's, with the same parameters and behaviour (see Plume's README): Browse,
Open, Back, Row 1..7, File, Status, Wave 1..32, Folder. On the SAMPLE page the data wheel or
the first column's top Q-Link moves the cursor, the second column (REGION) sets the region over the
waveform. Files: PCM or float WAV, mixed to mono, the first 60 s (at most 2.88 M frames), loaded
on a background thread; changing files under held notes does not click (the voices finish on
the old file). Projects save the file's path, not the audio. Status also shows `Weaving N %`
while a Smear bank renders.

## Programs

81 programs: Init, then eight blocks of ten. Each name starts with its block's tag
("TAPE Drifting Choir").

**Init** (program 0, and the defaults): Tape, Aurora as recorded, the whole source as one plain
loop, nothing worn or phased, the low pass open at 18 kHz, Attack 5 ms, Sustain 100 %, Release
300 ms.

- **TAPE** (phasing loops): Drifting Choir, Glass Loops, String Phasing, Breath Cycle, Mallet
  Canon, Pulse Shift, Drone Rings, Half Speed, Metal Spools, Short Loops.
- **HAZE** (Tape with overdub, wear and age: a chord decays into its own echo):
  Disintegration, Faded Strings, Worn Glass, Cassette Choir, Sound on Sound, Dust Drone, Broken
  Breath, Lost Pulse, Memory Loop, Rust Tone.
- **SMEAR** (still spectra): Frozen Choir, Glass Cloud, Endless Strings, Breath Field, Metal
  Bloom, Pulse Vapour, Mallet Halo, Drone Ocean, Slow Scan, Shimmer Veil.
- **PAD** (held chords, any engine): Aurora Bed, Warm Tape, Glass Organ, Breathing, Low Choir,
  Bowed Metal, Drift Strings, Pulse Wash, Velvet Drone, Mosaic Choir.
- **MOSAIC** (re-weaves): Gentle Reweave, Fractured Pulse, Mallet Puzzle, Glass Shards, String
  Collage, Breath Cuts, Metal Chop, Drone Weave, Stutter Arp, Choir Shuffle.
- **TEXTURE** (beds and grains): Granite, Rain on Glass, Wind Tunnel, Clockwork, Static Choir,
  Swarm, Deep Current, Tape Dust, Glitch Bed, Fog Bank.
- **KEYS** (played, velocity on): Glass Bells, Mallet Tape, Choir Stab, String Swell, Lo-Fi
  Keys, Pulse Lead, Smear Organ, Mosaic Plucks, Breath Flute, Metal Mallet.
- **FX** (backwards, far off pitch, scanned and gated): Reverse Choir, Varispeed Siren,
  Scanner, Down Below, Chipmunk Tape, Shatter, Square Gate, Backwards Bells, Warble Chamber,
  Random Scan.

Output levels the bank on the loudest 100 ms of a K-weighted 4-note chord: every program within
1 dB of Init, unless 8 notes at velocity 127 would then come within 1 dB of full scale (the
plucks give way there). The bank spans -3.3 to +0.3 dB around its median; no program peaks over
-1.0 dBFS with 8 notes at velocity 127. A program selected while nothing sounds plays sample
for sample what the same values set by name play.

## Dice

**Dice** (momentary) rolls a new patch; **Dice Mode** says what it touches.

- **All** rolls Sound and Motion; **Sound** and **Motion** roll only their group; **Nudge**
  moves every parameter either group holds a small step from where it is (a tenth of its rolled
  range either way, a choice one time in five, never the filter type).
- **Sound**: Phase, Wear, Age, Overdub, Reverse (Tape); Stretch, Scan, Blur, Shimmer (Smear);
  Match, Fragment, Slice (Mosaic); Width, Cutoff, Resonance, Filter, Env Amt, the amp envelope,
  Vel Sens, Glide.
- **Motion**: Wow, Flutter (Tape); Shuffle, Wander (Mosaic); Drift, the LFO and its three
  depths.
- A roll moves the shared parameters and **only the block of the engine playing**, so a Tape
  patch keeps its Smear and Mosaic settings for when you switch.
- **Never rolled**: Output, Engine, Source, Transpose (a part keeps its octave, as in every
  instrument of the set), Tune, Key Track, Mode, Bend, the region, the browser, Steal and Dice
  Mode.
- **Ranges** stay musical: Wear up to 70 %, Age up to 60 %, Overdub 20 to 85 % (or off),
  Stretch x3 to x60, Blur up to 80 %, Match up to 90 %, Fragment 40 to 400 ms, Resonance up to
  50 %, Attack 2 ms to 1.5 s, Release 0.15 to 6 s, LFO Rate 0.05 to 6 Hz, the depths off or
  small. After the roll the filter's whole sweep stays where a chord loses little (Plume's rule:
  a low pass never below 1.2 kHz, a band pass within 400 to 1200 Hz, a high pass at most
  300 Hz).

## Parameters

Output, Engine, Source; the Tape block (Phase, Wear, Age, Overdub, Wow, Flutter, Reverse); the
Smear block (Stretch, Scan, Blur, Shimmer); the Mosaic block (Match, Fragment, Slice, Shuffle,
Wander); Transpose, Tune, Key Track, Drift, Width, Cutoff, Resonance, Filter, Env Amt, Attack,
Decay, Sustain, Release, Vel Sens, Mode, Glide, Bend, LFO Sync, LFO Rate, LFO Div, LFO Shape,
LFO>Pitch, LFO>Cutoff, LFO>Pos, Start, End, Loop Start, Loop End; then read-only visualiser
values (Viz Pos, Viz Level, Viz Engine, Viz Voice 1..8) that the skin binds to; then the sample
browser (Browse, Open, Back, Row 1..7, File, Status, Wave 1..32, Folder); then Steal, Dice and
Dice Mode (106 in all; ids are final). Programs set the first 47 and leave the browser, Steal
and the Dice alone. Ranges and ids are in `docs/DESIGN.md`, section "Loom".

Pages (four Q-Links per column): TAPE (Engine, Phase, Wear, Age | Overdub, Wow, Flutter,
Reverse), SMEAR (Engine, Stretch, Scan, Blur | Shimmer, Drift, LFO>Pos, Width), MOSAIC
(Engine, Match, Fragment, Slice | Shuffle, Wander, Drift, LFO>Pos), SAMPLE (browser | region),
PLAY (pitch | voicing), SHAPE (filter | amp | Width, Output), MOTION (LFO | its depths and
Drift), DICE. The scene is a loom: the waveform as the warp, each voice a thread crossing it
at its play position, Tape's loops as rings that slide against each other, Smear as a mist,
Mosaic as tiles.

## CPU

Measured with the render harness (`tools/render/render`) on a desktop CPU (Apple M-series), as
a share of real time, best of several 10 s renders, eight notes held the whole time. The
project budget on this harness is 0.3 % for the default program and 0.6 % for the worst case;
the MPC's Cortex-A17 is very roughly 25x slower.

| Case, eight notes held | Full check run (machine busy, load 20 to 40) | Earlier, load about 10 |
|---|---|---|
| Init (Tape) | 0.261 % | 0.264 % |
| Init on Smear | 0.292 % | 0.297 % |
| Init on Mosaic | 0.251 % | 0.254 % |
| Costliest program (TEXTURE Tape Dust) | 0.496 % | |

No quiet machine was available for the final figures: a run at load average 113 read 0.55 %
for Init and 0.51 % for Tape Dust, so the numbers above are upper bounds of a quiet one.

What it costs: the filter and envelope per sample per voice, the engines' reads (4-point
interpolation of int16 data, two heads in a Tape crossfade, two grains in Smear, two fragments
in a Mosaic crossfade) and, on Tape, the overdub and wear chain, which run only when Overdub,
Wear or Age is up. Rendering runs in chunks of 32 samples; no transcendental call runs per
sample. Smear's bank is rendered off the audio thread:

| Smear bank render (loader thread) | Desktop | A17 estimate (x25) |
|---|---|---|
| per second of source | 3.3 ms | 83 ms |
| a 10 s sample, any Stretch (x50 included), Blur 100 % | 39.9 ms | about 1.0 s |
| a 10 s sample, Blur 20 % | 38.2 ms | about 1.0 s |

The bank does not depend on Stretch, so a 10 s sample at x50 is ready about a second after a
source, region or Blur change on the MPC (estimated); the old bank plays meanwhile. Memory per
instance: the overdub lines (1 MB per voice, 8 MB) and the Smear bank (at most 5.5 MB; a
replaced bank waits for its last grain, 186 ms, before it is freed, so a quick run of changes
holds a few at once). A loaded file takes about 10 MB at most, as in Plume, plus Mosaic's analysis of it.

## Build and test

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Loom
vendor/mpc-plugin-builder-sdk/.sdk-tools/host_sim plugins/Loom/build/native/loom.dylib test
tools/render/render plugins/Loom/build/native/loom.dylib --program 0 --notes 48,55,60,64 --out loom.wav
.venv/bin/python -I plugins/Loom/tests/check.py [--only recall,clicks,...] [--keep DIR]
python3 tools/verify_all.py Loom
```

`tests/check.py` builds `tests/loom_host.cpp` (a small host that plays a score of notes,
parameter moves and program changes at exact samples, and waits for a Smear bank before it
renders) and `tests/smear_bench.cpp`, then runs 67 checks (a few minutes; exit code 1 on any
failure). Its docstring says what each one asks. The figures of the last run:

| Group | What it measures | Result |
|---|---|---|
| recall | every program set again by name plays the same, sample for sample; Init is the defaults; a program change keeps Steal and Dice Mode; names and blocks | 81 programs, max difference 0 |
| distinct | every two programs differ in at least two parameters | fewest 4 |
| clicks | every sound parameter moved to its far end and back on each engine, every engine and source change, every program change, under a held chord: nothing new above 9 kHz (ratio under 4); a planted -60 dBFS tick and a 0.04 dB step are found | worst 3.35 (Env Amt), program changes 1.19, planted 6.2 to 13.3 |
| bounded | Overdub 100 % on a short loop, 8 notes at velocity 127, LFO>Pos and Wow, Resonance 100 %, 20 s | peaks -9.3, -8.2, -6.3 dBFS, no growth |
| tape | varispeed (an octave up halves the loop), Phase's first loop, Overdub keeps the old loop, Wear darkens, Reverse plays backwards, Age's dropouts | ratio 0.5, 0.8124 as designed, repeat 0.98 vs 0.29, highs -19.1 dB, correlation 0.99, dropout 18.2 dB |
| smear | stillness at x100 against Tape and x2, Blur smooths, Shimmer brightens, the FFT is exact, render time | spectral change 0.59 dB vs 8.9 and 2.7, Blur 3.6 to 2.0 dB, centroid x1.94, error 1.2e-7 |
| mosaic | Match 0 rebuilds the source (grid and onset), Match 100 re-weaves it, Shuffle and Wander move it | correlation 1.0, -0.03, 0.06 and 0.35 |
| lfosync | a synced square LFO on the beat at 120 and 90 BPM | 7 and 6 ms behind, fit 0.99 |
| voicing | Mono plays one voice, Released never cuts a held key (a ninth key does not sound), Legato glides | Mono and Released exact (difference 0), the glide audible |
| programs | every program at 4 and 8 notes, velocity 100 and 127: finite, under 0 dBFS, not silent, no DC; loudness spread; 40 random patches | worst peak -1.02 dBFS, spread -3.3 to +0.3 dB, random patches -8.2 dBFS |
| dice | 8 rolls per mode on each engine: only the mode's group and the playing engine's block move, the kept parameters never, every roll sounds | worst peak -2.6 dBFS, quietest -24.8 dBFS RMS |
| cpu | Init, Smear and Mosaic with 8 notes, and the costliest program | see CPU |

`python3 tools/verify_all.py Loom` passes (validator 0 errors and 0 warnings; host_sim at 32,
128 and 512-frame blocks with no failure and one warning, the re-saved state chunk differing
from the first, as Plume's).

## Known limits

- An overdub line holds 11.9 s at 44.1 kHz: a loop longer than that (a long region at a low
  pitch) overdubs as an echo of that length instead of onto itself.
- Smear re-renders on a source, region or Blur change (Blur in 5 % steps), not on Stretch; the
  new bank takes about a second for a 10 s region on the MPC (estimated) and the old one plays
  meanwhile.
- The synced LFO runs about 7 ms behind the song position (one chunk and its 1.5 ms smoothing).
- After a program change with notes sounding, notes in the next 8 ms wait for the old notes'
  fade (at most 8 ms and the rest of that block).
- CPU and render times are measured on a desktop; Loom has not been measured on the hardware.

## Licence

MIT. All DSP is original to this project; the browser and source loader are Plume's (copied
into `src/`), the LFO is Strata's. The factory sources are Plume's, synthesised by this
project's own script. The SDK framework is used under its own licence.
