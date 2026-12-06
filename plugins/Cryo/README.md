# Cryo

A freeze delay for Akai MPC standalone hardware, by Peacock.

Cryo is a tempo delay with three colours (Clean, Tape, Lo-Fi), pitched repeats, a reverse
mode, diffusion and ping-pong. Press **Freeze** and it captures the delay period it was about
to play and loops it forever. While frozen, **Slice** cuts the loop to its first 1/2 ... 1/16
and **Speed** plays it at half or double speed, or backwards. All of it is built to be played
live: every switch, slice and speed change crossfades, and nothing clicks.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Cryo` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Add Cryo as an insert effect: it is listed under External Plugins.
- **MPC Sample**: Cryo also runs there as a Knob FX (firmware **v1.4.0 or later**; MIDI Config →
  Dev Enhancements (Beta) → Custom Plug-In Support; copy the folder to `VST2 Plugins` on the
  microSD card in SD Card Access mode). It appears at the bottom of the FX Select list.

Third-party plugins can crash the MPC. Save your project before trying a new plugin.

## Signal flow

```
input ─┬──────────────────────────────────────────────── dry ──┐
       └─> + ─> character ─> diffuse ─> tone ─> soft clip ─> [ 8 s delay ] ─┬─> reverse? ─> wet ─> mix ─> output
           ^                                                                │
           └──── Feedback ×  pitch shift (feedback path only) <─────────────┘
  Freeze: the wet signal crossfades (20 ms) to a loop of the last delay period, writing stops.
  Ping Pong: the input, summed to mono, enters on the left; each channel feeds the other.
```

The input is written unshifted, so with Pitch +12 the first repeat is at the pitch you played
and each repeat after it one octave above the one before. Character, Diffuse and Tone act on
everything written, so even the first repeat sounds like tape.

## Controls

| # | Control | Range | What it does |
|---|---|---|---|
| 0 | Output | -24..+12 dB | Master level |
| 1 | Mix | 0..100 % | Dry/wet |
| 2 | Sync | Off/On | On: delay time from Division and the MPC tempo. Off: from Time |
| 3 | Time | 10..2000 ms | Free delay time (Sync Off) |
| 4 | Division | 1/64 .. 2/1 | Synced delay time (Sync On), default 1/8 dotted |
| 5 | Feedback | 0..100 % | Repeats. At 100 % they hold (darkening slowly); a soft knee in the loop keeps it under 0 dBFS |
| 6 | Freeze | Off/On | Capture the last delay period and loop it; input keeps passing dry |
| 7 | Slice | 1/1 .. 1/16 | While frozen: loop only the first fraction of the capture (stutter) |
| 8 | Speed | Rev 2x, Rev 1x, Rev 1/2, 1/2x, 1x, 2x | While frozen: playback rate and direction (re-pitches the loop) |
| 9 | Pitch | -12..+12 st | Pitch shift added on every repeat |
| 10 | Reverse | Off/On | Each delay period is played backwards (5 ms crossfades between chunks) |
| 11 | Tone | -100..+100 % | Darker (-) or thinner (+) with every repeat; 0 is transparent |
| 12 | Character | Clean, Tape, Lo-Fi | Clean: untouched. Tape: soft saturation, 6 kHz roll-off, gentle wow. Lo-Fi: 300 Hz..4 kHz band, drive, 12-bit / 22 kHz crush |
| 13 | Ping Pong | Off/On | Repeats alternate left and right |
| 14 | Diffuse | 0..100 % | Smears repeats into a wash (two allpasses per channel; echoes stay on the grid) |
| 15 | Viz Pos | | Loop playhead while frozen, delay phase otherwise (display only) |
| 16 | Viz Level | | Wet peak (display only) |
| 17 | Dice | Off/On | Press to roll a new patch (see Dice); springs back |
| 18 | Dice Mode | All, Sound, Motion, Nudge | What a press of Dice rolls |

### How Freeze behaves

- The loop is exactly what the delay was about to play next, one delay period long. At Speed 1x
  and Slice 1/1, engaging Freeze is seamless: you hear no change until new input would have
  arrived.
- Pitch, Character, Tone, Diffuse and Feedback do not touch the frozen loop. Speed re-pitches it.
- Slice changes land in time: growing applies at once, shrinking applies at the next grid line
  of the new slice. Speed changes crossfade over 8 ms. Changing Division (or Time, or the tempo)
  while frozen changes the loop length at the end of the current pass.
- Turning Freeze off fades back to the live delay over 20 ms and resumes writing without a seam.
- Reverse works on the live delay. Frozen loops go backwards with the Rev speeds.

### Delay time changes

Small changes (up to 15 %, such as a tempo change or a nudge of Time) glide, which bends the
pitch of the repeats a little like tape. Larger changes (a new Division) crossfade from the old
time to the new one over 30 ms instead of sweeping.

## Knob FX (MPC Sample)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| Knobs | Division | Feedback | Freeze |
| SHIFT | Slice | Pitch | Mix |

## Programs

83 programs. Program 0 is **Init**, the defaults and the sound Cryo makes when loaded: a clean
1/8 dotted echo on the MPC tempo (Mix 40 %, Feedback 45 %; Time 375 ms when Sync is off) with
every extra off: Character Clean, Ping Pong Off, Pitch 0, Reverse Off, Tone 0, Diffuse 0,
Slice 1/1, Speed 1x. The rest come in nine categories; each name starts with its category.

| Category | # | Programs |
|---|---|---|
| ECHO | 10 | Dotted Echo, Quarter Note, Eighth Clean, Tape Quarter, Triplet Echo, Long Echo, Sixteenth Ripple, Free Time, Soft Repeats, Single Tap |
| SLAP | 8 | Slapback, Doubler, Rockabilly, Room Tap, Wide Double, Tape Slap, Lo-Fi Slap, Metallic |
| PING | 9 | Ping Pong Ice, Wide Eighths, Dotted Bounce, Tape Ping, Triplet Ping, Sixteenth Spray, Long Ping, Lo-Fi Ping, Diffuse Ping |
| PITCH | 10 | Rising Repeats, Falling Snow, Fifth Climb, Fourth Fall, Octave Down, Octave Ladder, Sinking Steps, Whole Tone Rise, Major Third, Minor Fall |
| REVERSE | 9 | Reverse Glide, Backwards 1/4, Bar Reverse, Swell Pad, Reverse Ping, Rising Reverse, Tape Rewind, Lo-Fi Reverse, Eighth Flip |
| LOFI | 8 | Telephone Echo, Radio Ghost, Bit Rain, Walkie Talkie, Dusty Dub, Cassette Octave, Broken Speaker, Toy Reverse |
| DUB | 9 | Dub Echo, Steppers, Spring Tape, Skank Delay, Deep Feedback, Dark Triplets, Lo-Fi Dub, Half Triplet, Falling Dub |
| WASH | 9 | Ambient Smear, Cloud Delay, Glass Wash, Dark Haze, Soft Bloom, Endless Hall, Shimmer Wash, Under Water, Lo-Fi Fog |
| FREEZE | 10 | Stutter Freeze, Bar Loop, Half Speed, Reverse Loop, Roll 1/16, Octave Up Loop, Slow Rewind, Buzz Roll, Frozen Pad, Reverse Stutter |

The seven programs of earlier versions sound as before, under these names: ECHO Dotted Echo
(the old default: Init's echo with Tape and Ping Pong), PING Ping Pong Ice, PITCH Rising
Repeats, PITCH Falling Snow, REVERSE Reverse Glide, FREEZE Stutter Freeze and WASH Ambient
Smear. None loads frozen (a frozen load would hold silence): the FREEZE programs set the loop
length, Slice and Speed, so play into one and press Freeze. A program sets every parameter but
Dice and Dice Mode, so browsing keeps the mode you chose.

## Dice

**Dice** rolls a new patch inside ranges chosen to sound like a delay, never across a whole
knob. **Dice Mode** picks what a press rolls:

- **Sound**: the echo. Sync (On four times in five), Division (1/16, 1/8T, 1/8, 1/4T, 1/8D,
  1/4, 1/4D, 1/2; the eighths and quarters most often), Time 90..900 ms (heard with Sync Off),
  Feedback 15..70 %, Tone -50..+30 % (flat one time in three), Character (Tape half the time,
  else Clean or Lo-Fi), Diffuse 0..60 % (0 half the time).
- **Motion**: how the repeats move. Pitch (0 seven times in thirteen, else +-12, +-7 or +-5),
  Reverse (one time in four), Ping Pong (two times in three), and for a frozen loop Slice
  (1/1 half the time, else 1/2..1/16) and Speed (1x four times in ten, else 1/2x, 2x, Rev 1x
  or Rev 1/2).
- **All**: both. **Nudge**: a variation of what is there: every knob moves a small step (a
  tenth of its Dice range either way; a knob resting at 0 mostly stays there) and a choice
  changes one time in five. A knob a program set outside the Dice range takes the same small
  step back towards it.
- **Never rolled**: Output, Mix, Freeze, the Viz values, Dice and Dice Mode. A roll changes the
  echo, not how loud the track is or whether the loop holds.

After a roll Cryo keeps pitched repeats at 55 % Feedback or less, because each repeat is
shifted again and higher feedback climbs or falls for many passes: Sound and All lower Feedback,
Motion leaves the repeats unpitched instead. A press always changes something you can hear:
a Motion draw that only moves Slice and Speed, silent until Freeze is on, is drawn again. A
project saved with Dice on loads without rolling.

## CPU

Measured with the render harness on a desktop CPU, as a share of real time (medians of
repeated runs; a single run occasionally reads up to 20 % high from the desktop's own
scheduling). The project's budget on this harness is 0.3 % for a typical program and 0.6 %
for the worst case, its stand-in for 8 % and 15 % of an MPC Live II core:

- Init: 0.15 %
- Heaviest program (LOFI Toy Reverse: pitch shifter, reverse and Lo-Fi): 0.32 %
- Worst combination found (Pitch, Reverse, Diffuse 100, Lo-Fi): 0.31 %
- Frozen: 0.08 % (the live path pauses)

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Cryo
vendor/mpc-plugin-builder-sdk/.sdk-tools/host_sim plugins/Cryo/build/native/cryo.dylib test --block 32
.venv/bin/python -I plugins/Cryo/tests/check.py            # all checks, about 20 seconds
.venv/bin/python -I plugins/Cryo/tests/check.py --only clicks,frozen --keep /tmp/cryo
```

`tests/check.py` renders the sound scenarios through `tools/render/render`, with Character
Tape and Ping Pong On set by name (the defaults before Init). The bank and Dice checks run
through `tests/fx_host.cpp` (the script builds it), which plays a fixed input, 6 s of a drum loop
over a held Cmaj7 pad peaking at -6 dBFS, moves parameters at exact samples and reads every
parameter back. The checks and their latest results:

| Check | Result |
|---|---|
| Delay time, 1/8 dotted at 120 bpm, Clean | 3 repeats within 0.01 samples |
| Same with Tape | mean drift 3 samples per repeat over 22 repeats; the wow moves single repeats by up to ±36 samples (0.8 ms) by design |
| Frozen loop level, 20 s, no input (1x, Rev 1x, Slice 1/4) | spread 0.000 dB |
| Clicks, freeze scenarios (freeze in/out, re-freeze, Slice and Speed changes, Division while frozen) and delay time changes, on a sine and a smooth pad, Clean and Tape | no 1 ms frame of content above 9 kHz louder than -70 dB re signal: nothing to detect |
| Clicks, live toggles (Reverse, Pitch +12/-7/0, Character, Ping Pong, Diffuse) | worst 1 ms frame above 9 kHz is 1.6x (sine) / 2.4x (pad) its ±40 ms median, at Lo-Fi's own crunch arriving; limit 4x |
| Pitch +12 cascade | repeats at 440, 880, 1760 Hz: 100 % of energy in the 1/3 octave around each target |
| Pitch -12 cascade | repeats at 880, 440, 220 Hz: 100 %, 100 %, 99.8 % in band |
| Feedback 100 %, 60 s of continuous drums (Clean, Tape, Lo-Fi, Pitch ±12 with Diffuse 100) | peaks -0.1 to -5.6 dBFS, no NaN/Inf |
| Feedback 100 % sustain (Clean, 1.5 s of drums then silence) | -9.5 dB at 2-12 s, -10.8 dB at 50-60 s |
| Ping Pong with mono input | L/R correlation 0.00 |
| Tape wow | 5.2 cents peak, 2.6 cents rms |
| Harmonics at -6 dBFS (THD) | Clean -152 dB; Tape -32 dB (2nd -35, 3rd -35); Lo-Fi -28 dB (3rd) |
| Lo-Fi band | -3 dB at 330 Hz and 3.6 kHz; one octave outside: -11 dB / -13 dB |
| Init | program 0, named Init, equal to the defaults; its wet signal +2.0 dB re the input |
| Recall | each of the 83 programs, set again parameter by parameter: same values, sample-identical audio |
| All 83 programs on the fixed input, each with a Freeze toggle | peaks -5.4 dBFS at most, no NaN/Inf, no DC, none silent (quietest wet signal -15.0 dB re the input); output -2.7 dB re the input at the bank median, every program within 6 dB of it (-5.8..+4.6) |
| Init and five heavy programs at blocks 32 and 512 | peaks -7.3 dBFS at most, no failures |
| FREEZE programs, frozen | every loop holds, quietest -13.5 dB re the input |
| Distinct | all 3403 pairs differ in 2 parameters or more |
| CPU, on the fixed input | Init 0.15 %, costliest LOFI Toy Reverse 0.32 % |
| Dice, 8 presses per mode while the input plays | only the mode's controls move, the never-rolled ones never, Dice springs back, 8 different patches per mode, peaks -6.9 dBFS at most; output -3.3..+1.5 dB re Init (limit 10 dB); Nudge moves a knob 0.054 of its travel at most |
| Dice fixes | pitched repeats never above 55 % Feedback (Motion on Ambient Smear, Sound on Falling Snow); Nudge from programs outside the ranges moves a knob 0.049 at most; 24 Motion presses from Init all change Pitch, Reverse or Ping Pong; a project saved with Dice on does not roll |

## Known limits

- Delay times are capped at 8 s (a Division longer than that at a slow tempo is clamped).
  Reverse chunks are capped at about 5.9 s at 44.1 kHz.
- At Feedback 100 % in Clean the top octave fades slowly (the fractional-delay interpolation
  loses up to 0.7 dB per repeat at 10 kHz); the rest of the spectrum holds.
- Ping Pong sends mono input into the left channel first, so with short feedback the left side
  is louder (7 dB on a single hit at 45 % feedback).
- Pitch uses a 40 ms delay-line shifter: smooth on sustained sounds, slightly grainy on sharp
  transients, as pitched delays tend to be.
- With Pitch on and a delay under about 28 ms, the pitched repeats land up to 20 ms late: the
  shifter needs 20 ms of look-ahead, which a shorter delay cannot give it.
- The plugin reports no tail length to the host (it depends on Feedback and Freeze).

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PBEE`, Knob FX mapping).
- `src/Cryo.cpp`: parameters, programs, the Dice rules and the per-sample signal flow.
- `src/cryo_dsp.h`: delay ring, delay-time glide, pitch stage, character stage, allpasses.
- `src/cryo_freeze.h`: the freeze state machine, loop player and reverse reader (state
  diagrams in its header comment).
- `ui.json`: the on-screen controls (UI kit "cyan", one page, four Q-Link columns).
- `tests/check.py`: the checks above.
- `tests/fx_host.cpp`: the effect host the bank and Dice checks play through.

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands), including its state variable
filter (Cytomic / Andy Simper topology), and Peacock's shared `peacock::PitchShifter` and
`peacock::VizValue` (MIT). No third-party code beyond those.
