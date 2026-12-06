# Plume

A polyphonic granular synth for Akai MPC standalone hardware, by Peacock. Every held note is
a voice that scatters short grains from a source sample, so a single key can be a slowly
moving pad, a shimmering cloud, a rain of mallet hits or a reversed tide.

Instrument plugin: runs on MPC X, Live, Live II, One, One+, Key 61, Key 37, Force, Live III
and XL with MPC OS 3.10.1 or later (Preferences > Enhancements (Beta) > Enable Enhancements
and External Plugin Support). It does not run on the MPC Sample (instruments are not
supported there).

## How it sounds

Per voice (8 voices, one per held note):

```
scheduler (Density, +-30 % random spacing)
  -> grain at playhead + Spray (+ Drift), inside Start..End; pitch = note + Transpose +
     Pitch Rnd (+ Drift) (+ Shift Int with probability Shift Amt); reversed with probability
     Reverse; panned by Spread; shaped by Window; level normalised by the expected overlap
     (Density x Size)
  -> sum of the voice's grains (stereo)
  -> state-variable filter, LP / BP / HP (crossfaded when switched),
     cutoff + Env Amt x envelope + LFO>Cutoff x LFO
  -> amp ADSR x velocity
voices summed -> Output -> safety soft clip above -2 dBFS
```

- **Playhead**: starts at Position on note on and moves at Scan x real time (negative runs
  backwards, 0 holds it) through the region and its loop (below). LFO>Pos swings the grains
  by up to half the region round it.
- **Grains**: at most 16 per voice and 64 in total; when the pool is full the oldest notes
  are refused new grains first. Up to 3 octaves up and 4 down; grains pitched up read a
  pre-filtered half- or quarter-rate copy of the source so nothing aliases.
- **Window**: Smooth (Hann), Soft (Tukey 50 %, more body), Perc (2 % attack, exponential
  tail: plucked), Gate (5 % ramps: choppy).
- **Drift** (0 to 100 %, default 0) lets each voice wander on its own path, slowly and without
  a period, like an old instrument: its pitch (up to 25 cents at 100 %, about 10 cents RMS, the
  set's Drift) and where its grains are read (up to 150 ms of source round the playhead, about
  60 ms RMS, never more than a quarter of the region), so a frozen cloud (Scan 0) stops being
  static. Grains take both when they start, so turning Drift moves no sounding grain and never
  clicks. At 0 Plume plays sample for sample as 1.0.0 did; programs leave Drift where it is.
  A state saved by 1.0.0 carries no Drift, so loaded into an instance whose Drift is up it keeps
  that Drift (the SDK leaves a parameter a state does not name alone); a fresh instance, as a
  project load makes, starts at 0.
- **Key Track** Off plays every note at the source pitch (notes still trigger voices).
- **Sustain** glides: a held note follows a new Sustain over 20 ms (per 100 %), so a jump in
  it (a Dice roll) does not click.
- **LFO**: Sine, Triangle, Saw, Square, S&H; free (LFO Rate) or synced to the MPC tempo
  (LFO Div). It moves Position, Cutoff (+-3 octaves) and Size (x0.25 to x4).
- **Voices and Steal**: 8 voices. When all eight sound, a new note takes the quietest
  released voice (key up), then one the sustain pedal holds, and only then a held key, the one
  Steal names: Released (the default) takes none, so the new note does not sound and a held
  chord is never cut; Oldest, Newest (a held chord stays, a line replaces its own notes),
  Quietest, Lowest (the top line stays) or Highest (the bass stays). The voice taken keeps its
  grains, filter and envelope level, and the new note's envelope rises from there, so a steal
  does not click.
- **MIDI**: notes, velocity (Vel Sens), sustain pedal (CC 64), pitch bend (+-2 semitones), all
  notes off (CC 123 releases, CC 120 fades every voice out in 8 ms).

## Region and loop

Start, End, Loop Start and Loop End (0..100 % of the source, whichever source plays) choose the
part of the sample Plume plays.

- **Start..End** is where the grains read: no grain, however much Spray, Size or LFO>Pos,
  reads outside it. End below Start plays the same region (the lower one is the start). The
  region is at least 256 samples long (about 6 ms), so Start = End plays a tiny slice.
- **The playhead** starts at Position between Start (Position 0 %) and End (100 %). Scanning
  forward it runs to Loop End and jumps back to Loop Start, round and round; scanning backward
  it runs to Loop Start and jumps to Loop End. A playhead that starts past the loop runs to
  End and enters the loop from there. Turning Position while notes hold moves their playheads
  along the same path.
- **The loop** is Loop Start..Loop End (either order), kept inside Start..End: a loop outside
  the region shrinks to the region's nearer end, so the playhead stops there; a loop of zero
  length holds the playhead on that point (a frozen grain cloud, like Scan 0).
- **No clicks**: the four glide to a new value in 30 ms. A grain is placed whole inside the
  region when it starts (its playhead pulled in so it fits, its Spray scatter mirrored back
  from the region's ends, and a grain longer than the region shortened to fit), and a sounding
  grain never moves, so neither the jump at the loop nor a knob turned while notes sound cuts
  a grain. With the region on the whole source (the default), grains wrap round the ends,
  which are crossfaded, as before.
- **Any source length** works the same way: the values are fractions of the source, so a
  0.1 s file and a 60 s file both take 0..100 %. A short source (or a small region) shortens
  long grains, which keeps their level even.
- **On screen**: under the waveform on the GRAIN and SAMPLE pages a bar marks Start and End
  and a triangle each loop point (in steps of 1/64 of the source), with the playhead below.
- On a WAV loaded through the browser, the file's last 250 ms (at most a quarter of it) are
  crossfaded into its first 250 ms so the playhead can loop the whole file smoothly. So 100 %
  is the file without its last 250 ms, and a region from 0 % starts in that blend: its first
  attack is softened. A Start past the first 250 ms plays the file as recorded.

## Sources

Eight factory sources live in `Content/Sources/` (synthesised by `tools/make_sources.py`, see
`SOURCES.md` there): Aurora, Glass, Strings, Mallets, Breath, Drone, Pulse, Metal. They are
pitched at C (130.81 Hz), so MIDI note 48 plays them at their own pitch.

The ninth Source, **File**, plays a WAV you pick with the sample browser (below). Until a file
is loaded it plays Aurora. If a factory file is missing the plugin falls back to a built-in
soft saw chord, so it always makes sound.

## Sample browser

Plume walks the MPC's drives itself, so any WAV on them can be the grain source without
reloading the plugin.

**On the MPC**: open the SAMPLE page. Turn the data wheel or Q-Link 13 (top of the first
column) to move the cursor, push the data wheel to open the entry under it, and tap BACK for
the folder above. Opening a WAV loads it and switches Source to File; the waveform under the
list is the source that plays, with the region's marks and the grain playhead below it. The
second column, REGION, holds Start, End, Loop Start and Loop End, so its four Q-Links set
the region while you look at the waveform. The GRAIN page shows the same waveform and the
file name while Source is File.

Everything is a parameter, so a skin (or the plain parameter list) drives it:

| Parameter | What it does |
|---|---|
| Browse | the cursor: 0..1 across the entries of the current folder. Its text is the entry under the cursor |
| Open | on a folder: enter it (cursor on its first entry). On `../`: go up (cursor on the folder you came from). On a WAV: load it as the File source and switch Source to File |
| Back | up one folder; from a drive to the top level; nothing at the top level |
| Row 1..7 | read-only: the entries at cursor -3..+3, so Row 4 is the cursor and the rows past either end are empty. `../` is up, `Name/` a folder, a WAV shows its name without `.wav` |
| File | read-only: the loaded file's name, or `none` |
| Status | read-only: `loading...`, `loaded 12.3 s`, `first 60 s used`, `file missing`, `cannot read`, `not a WAV`, `unsupported WAV`, `too short`, `silent`, `cannot open`, `no drives`, `no WAVs here`, `first 2048 shown`, or empty |
| Wave 1..32 | read-only: the peak level (0..1) of each 1/32 of the current source, for drawing its waveform. No text |
| Folder | read-only: `drives` at the top level, else the folder's path below `/media` (its end kept when longer than 31 bytes) |

- **Open and Back are momentary**: write 1 and the plugin acts at the next audio block, then
  sets the value back to 0 and tells the host. Presses are handled in the order they came. An
  Open opens the entry the screen showed when it was pressed, and is ignored if the folder has
  changed since.
- **The top level** lists the drives in `/media`, plus the drive the plugin itself runs from
  (`/sdcard` on the MPC) when `/media` does not show it already.
  A folder lists its sub-folders, then its WAVs (`.wav` in any case), each alphabetically
  without regard to case; names starting with `.` are hidden. At most 2048 entries per folder
  are kept (the rest, last in that order, are left out and Status says so).
- **Texts** are at most 31 bytes (the host's limit); longer names keep their start and end
  around `..`, never cutting a UTF-8 character.
- **Files**: PCM 8/16/24/32-bit or 32-bit float WAV (also WAVE_FORMAT_EXTENSIBLE), 1 to 16
  channels mixed to mono, 8 to 384 kHz played at the right speed. The first 60 s are used, and
  never more than 2,880,000 frames (60 s at 48 kHz, 30 s at 96 kHz). A file plays at its own
  pitch on MIDI note 60 (the note the MPC names C3) with Key Track On; it is normalised, its DC
  removed, and its ends crossfaded so the playhead loops smoothly. A file that fails to load
  leaves the one playing in place.
- **Changing files while notes play** does not click: grains that are sounding finish on the
  old file and new grains read the new one. The swap after that waits until no grain reads the
  old file any more (at most one grain, 4 s at the very longest).
- **Projects** save the browser's folder and the file's path, not the audio. Loading the project
  reads the file again in the background (the File source plays Aurora meanwhile). If the file
  has gone, Status shows `file missing`, File shows `none`, the File source plays Aurora, and
  the path stays in the project, so saving it again does not lose it.
- **Memory**: a loaded file takes at most 10.1 MB (16-bit, plus half- and quarter-rate copies
  for pitched-up grains); reading one takes up to about 30 MB more for a moment. So 8 instances
  with 60 s files hold about 81 MB of the MPC's RAM, and a file loading while another is still
  draining can briefly hold three files at once in one instance.
- **Threads**: folders are read and files decoded on one background thread per instance (at a
  lower priority on the MPC). The audio thread never waits for it, allocates, frees or reads a
  file.

## Programs

128 programs: Init, then eight categories. Each name starts with its category's tag
("PAD Aurora Pad"); the nine programs Plume shipped with keep their sounds under new numbers
(PAD Aurora Pad, PAD Frozen Strings, PAD Octave Bloom, CLOUD Glass Cloud, CLOUD Mallet Rain,
CLOUD Breath Texture, DRONE Drone Engine, PULSE Pulse Scatter, FX Reverse Tide).

**Init** (program 0, and the defaults): Aurora played as recorded, one clean grain stream
following the source in real time (Position 0 %, Scan 100 %, 100 ms Smooth grains at 30 Hz,
10 ms Spray), the filter open (low pass at 18 kHz, no resonance, no envelope), nothing
modulated (Pitch Rnd, Shift Amt, Reverse, Spread and the LFO depths at 0), Attack 5 ms, Decay
1 s, Sustain 100 %, Release 200 ms.

- **PAD** (20): Aurora Pad, Frozen Strings, Octave Bloom, Vowel Drift, Dark Choir, Glass Halo,
  Warm Strings, Bright Horizon, Wind Organ, Pulse Wash, Mallet Haze, Metal Twilight, Shimmer
  Fifths, Slow Tide, Soft Focus, Velvet Vowels, Deep Strings, Backward Choir, Analog Dream,
  Wide Ensemble.
- **CLOUD** (19): Glass Cloud, Mallet Rain, Breath Texture, Starfield, Dust Choir, Fog Bank,
  Swarm, Glass Rain, String Mist, Pitch Smear, Crystal Spray, Arp Particles, Murmur, Sea Spray,
  Woodgrain, Tin Shimmer, Frost, Bloom Halo, Silk Static.
- **VOX** (12): Choir Aah, Choir Ooh, Choir Eeh, Vowel Morph, Breath Flute, Pan Pipe, Whistle,
  Low Monks, Angel Octave, Whisper, Gospel Swell, Distant Choir.
- **KEYS** (15): Glass Piano, Choir Pluck, String Pizz, Bell Tines, Tine Piano, Harp Glass,
  Steel Tongue, Jawari Pluck, Synth Stab, Glass Vibes, Music Box, Felt Keys, Marimba Tone,
  Breath Organ, Drone Harp.
- **BASS** (12): Pipe Sub, FM Growl, Tanpura Low, Pluck Bass, Wobble, Rubber, Analog Sub, Sub
  Drone, Metal Tread, Gated Sub, Glass Sub, Marimba Bass.
- **DRONE** (14): Drone Engine, Tanpura Bed, Buzzing Strings, Dark Matter, Choir Drone, Wind
  Howl, Glass Fifths, Iron Hum, Low Strings, Shruti Box, Abyss, Pulsar, Overtone Chant,
  Distant Bells.
- **PULSE** (16): Pulse Scatter, Source Arp, Half-Time Arp, Marimba Loop, Trance Gate, Step
  Filter, Glitch Arp, Choir Chop, Wah Arp, Mallet Shuffle, Metal Machine, Breath Rhythm,
  Pumping Pad, Bouncing Glass, Random Mallets, Double Arp.
- **FX** (19): Reverse Tide, Noise Riser, Falling Star, Reverse Gong, Scrape Storm, Alien
  Radio, Frozen Clang, Glass Shatter, Haunted, Underwater, Rewind, Bell Cascade, Foundry, Ice
  Cave, Whale Song, Insect Night, Sci-Fi Sweep, Static Choir, Glacial Stretch.

Every program uses a factory source, read where that source is what the program needs (for
example the pure C of Glass at 4 to 20 %, one vowel of Aurora, a C of the Pulse arpeggio, the
clangs or the scrapes of Metal). Output levels the bank: a 4-note chord's loudest 400 ms sits within 5 dB of
the bank's median for every program. Selecting a program while nothing sounds starts it as it
is (its output level and filter type do not glide in from the last one).

## Dice

**Dice** (momentary) rolls a new patch; **Dice Mode** says what it touches.

- **All** rolls Sound and Motion; **Sound** and **Motion** roll only their group; **Nudge**
  moves every parameter either group holds a small step from where it is (a tenth of its
  rolled range either way, a choice one time in five, never the filter type): a variation, not
  a new patch.
- **Sound** (what the patch is at a moment): Position, Size, Density, Shift Int, Shift Amt,
  Reverse, Window, Spread, Attack, Decay, Sustain, Release, Cutoff, Resonance, Filter, Env Amt,
  Vel Sens, Transpose.
- **Motion** (what moves it): Scan, Spray, Pitch Rnd, LFO Sync, LFO Rate, LFO Div, LFO Shape,
  LFO>Pos, LFO>Cutoff, LFO>Size, Drift.
- **Never rolled**: Output, Source (it may be your loaded file, which keeps playing), Key
  Track, the browser, the region, Steal, the visualiser values and Dice Mode. Programs do not
  set Dice, Dice Mode or Drift either.
- **Ranges** stay musical: Size 30 to 600 ms, Density 6 to 60 Hz, Spray 5 to 600 ms, Pitch Rnd
  off or 3 to 40 cents, Shift Amt off or 10 to 50 %, Reverse off or 10 to 60 %, Attack 2 ms to
  1.2 s, Sustain 60 to 100 %, Release 0.15 to 5 s, Resonance up to 50 %, Env Amt off or -20 to
  +50 %, Transpose mostly 0 (or an octave either way), Scan -40 to +120 % (held at 0 one time in
  five), LFO Rate 0.05 to 6 Hz, the LFO depths off or up to 40 % either way, Drift off or up to
  60 %.
- **After the roll** the filter's whole sweep (cutoff with Env Amt's +-4 and LFO>Cutoff's +-3
  octaves) stays where a chord loses at most about 6 dB on any source: a low pass never below
  1.2 kHz, a band pass within 400 to 1200 Hz, a high pass at most 300 Hz (a roll shortens Env Amt
  first, then the LFO depth, else falls back to low pass). The grain cloud keeps at least 1.5
  grains per voice on average (3 with the Perc window) and at most 10 at the longest LFO>Size.
  A patch already outside these bounds (a program can go further) is not pushed further out.
- **Held notes** follow a roll without a click (measured): Sustain glides (20 ms per 100 %),
  the filter type crossfades, and the grain settings act on new grains.
- In the checks, rolls from Init (Aurora) land within 3 dB of Init's level in every mode, and
  on each factory source within 9 dB of Init at the rolled Position.

## Parameters

Output, Source, Position, Scan, Size, Density, Spray, Pitch Rnd, Shift Int, Shift Amt,
Reverse, Window, Spread, Attack, Decay, Sustain, Release, Cutoff, Resonance, Filter, Env Amt,
Vel Sens, Transpose, Key Track, LFO Sync, LFO Rate, LFO Div, LFO Shape, LFO>Pos, LFO>Cutoff,
LFO>Size, then three read-only visualiser values (Viz Grains: active grains / 32, Viz Pos:
playhead of the newest voice, Viz Level: output peak) that animated skins bind to, then the
sample browser: Browse, Open, Back, Row 1..7, File, Status, Wave 1..32, Folder, then Start,
End, Loop Start, Loop End and Steal, then Dice and Dice Mode, then Drift (87 in all; later
parameters are always appended, so ids never move). Ranges and ids are in `docs/DESIGN.md`.
Programs set the first 34 and leave the browser, the region, Steal, the Dice and Drift alone:
the SDK sets a program as a prefix of the parameter list, and the browser comes right after the
sound parameters.

Pages: GRAIN (source, cloud), SAMPLE (browser, region), PITCH (pitch; Reverse, Key Track,
Vel Sens, Output), SHAPE (filter, amp), MOTION (LFO; its depths on Position, Cutoff and Size, and
Drift), DICE (Dice, Dice Mode; Steal).

## CPU

Measured with the desktop render harness (Apple M-series, 44.1 kHz, 128-frame blocks; the
MPC's Cortex-A17 is very roughly 25x slower):

| Case | Desktop load |
|---|---|
| Init, 4-note chord | 0.15 % |
| Init, 4-note chord, Drift 100 % | 0.15 % |
| Heaviest program (FX Ice Cave), 4-note chord | 0.38 to 0.41 % |
| 8 notes, Density 120, Size 1000 ms (64 grains, the most there can be) | 0.64 % (0.68 % at 32-frame blocks) |

No transcendental function runs per sample: grains use 32.32 fixed-point read positions,
4-point Hermite interpolation of int16 data and table windows; filter coefficients update
every 16 samples from a table.

## Build and test

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Plume
vendor/mpc-plugin-builder-sdk/.sdk-tools/host_sim plugins/Plume/build/native/plume.dylib test
tools/render/render plugins/Plume/build/native/plume.dylib --program 0 --notes 48,55,60,64 --out plume.wav
.venv/bin/python -I plugins/Plume/tests/browser_check.py
.venv/bin/python -I plugins/Plume/tests/play_check.py
.venv/bin/python -I plugins/Plume/tests/bank_check.py
.venv/bin/python -I plugins/Plume/tests/check.py      # all of the above, then Drift and 1.0.0
```

`tests/check.py` runs the three checks below, then Drift: `tests/drift_check.cpp` renders a
440 Hz sine as grains that never overlap, so each grain's pitch and level can be read alone,
and the script measures them. Drift 0 is in tune (0.07 ct) and in place; at 25, 50 and 100 % a
voice's pitch wanders 2.4, 4.8 and 9.6 ct RMS (21 ct peak), and at 100 % its grains' place
wanders about 61 ms RMS (140 ms peak; a sine whose level rises along the file gives the place); two
voices wander apart (correlation -0.20 in pitch, 0.00 in place). Drift jumping under a held
chord does not click and program changes keep it. Against Plume 1.0.0 (commit 7c6e7f2, built
from `git archive` into `build/v1.0.0`): every program, a 4-note chord and 8 notes at full
velocity, is the same sample for sample at Drift 0, and 1.0.0 states (defaults, a program with
the region moved, every parameter at random) load with every value as it was, Drift at 0, and
play the same as 1.0.0. Every program at Drift 100 % stays finite and under 0 dBFS. A few
minutes in all; exit code 1 on any failure.

`tests/play_check.py` builds `tests/play_check.cpp` and runs it on the native build (a few
seconds; exit code 1 on any failure). It loads WAVs through the browser and measures what
plays: a file of four tones in its four quarters shows which part the grains read (Start..End
in either order, a tiny region, Spray, reversed grains and LFO>Pos never leaving it), the six
loop cases (forward, backward, starting past the loop, a zero-length loop, a loop outside the
region, Position moved under a held note), knobs turned at random every block under a chord
with no click, sources from 0.1 s to 60 s, every Steal mode with a held 4-note chord and an
8-note line over it (Released: no chord note cut, the line does not sound while all eight are
held), and that programs leave the region and Steal alone. `tests/host.h` is the small host
all three checks share. The checks written before Init became the defaults set the old
defaults first (`oldDefaults()` in `tests/host.h`), so they go on measuring what they did.

`tests/bank_check.py` builds `tests/bank_check.cpp` and runs it on the native build (about 40
seconds): program 0 is Init and equals the defaults; names, categories and counts; every
program, traced out of the plugin, plays sample for sample the same when its values are set by
name, lands the same over another program and leaves Start, Steal, Dice Mode and Drift alone; every
program finite, under 0 dBFS, without DC, within 9 dB of the bank's median loudness (a
4-note chord, loudest 400 ms), and Init and six others the same at 32, 128 and 512-frame
blocks; every pair of programs differs in at least two parameters; the CPU of Init and the
costliest program against the budget; Dice in each mode (8 rolls at different moments: only
the mode's group moves, never-rolled parameters stay, the button springs back, every value
reaches the host, the result is finite, under 0 dBFS, distinct, in bounds and at a level near
Init's; Nudge moves no knob more than a quarter of its travel, also from 8 far programs); rolls
on every factory source; rolls under a held chord without a click; a state saved with Dice On
restores no roll; and a loaded WAV that keeps playing, at a pitch a roll can reach, through
four rolls.

`tests/browser_check.py` builds `tests/browser_check.cpp` and runs it on the native build: it
writes a folder of test WAVs (mono 16-bit 44.1 kHz, stereo 24-bit 48 kHz, an upper-case `.WAV`,
70 s, a broken file, a text file, a hidden file, 2100 files in one folder, a long UTF-8 folder
name), then browses it, loads each file and measures the pitch it plays, swaps files under a
held chord and checks for clicks and NaN, round-trips the project state (also with the file
deleted), and closes an instance mid-load. About 2 minutes; exit code 1 on any failure.

## Licence

MIT. All DSP is original to this project (grain engine in `shared/peacock/grain.h`); the
factory sources are synthesised by this project's own script. The SDK framework is used under
its own licence.
