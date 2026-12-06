# Shard

A beat repeater for Akai MPC standalone hardware, by Peacock.

Shard makes the edits a producer makes by hand on a drum break, live and on the beat.
On every grid step it may replace the step with an edit of the audio that just played: a
ratchet of the step's own hit, the step before played again or backwards, a slice from up to
four beats back, a tape stop or spin-up, a slice dissolving into a cloud of grains, or, with
**Freeze**, a slice held as a loop. Repeats can step or glide in pitch, fade, gate, drift off
the grid and sweep a filter. The grid comes from the MPC's tempo and song position, so the same
seed edits the same steps every time the sequence plays. Every edit crossfades in and out, and
its peaks stay within about half a dB of the input's, whatever the settings.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Shard` into a folder named `VST2 Plugins` at the
  root of a USB drive, SD card or the internal drive, then restart the MPC if it does not show
  up. Add Shard as an insert effect on the track with the beat: it is listed under
  External Plugins.
- **MPC Sample**: it also runs there as a Knob FX (firmware **v1.4.0 or later**; MIDI Config →
  Dev Enhancements (Beta) → Custom Plug-In Support; copy the folder to `VST2 Plugins` on the
  microSD card in SD Card Access mode). It appears at the bottom of the FX Select list.
- It edits only while the sequence plays (it needs the MPC's tempo and position). Stopped, it
  passes the input through.

Shard was called Break Mutator up to 0.1.1. Delete the old folder from `VST2 Plugins` when
you install Shard. It keeps 0.1.1's uid (`PZ5h`), and the first eleven parameters keep their
ids, order and ranges (see "Changes from 0.1.1").

Third-party plugins can crash the MPC. Save your project before trying a new plugin. To
uninstall, delete the folder from `VST2 Plugins`.

## The test beat

`Content/Demo/Peacock-Test-Beat-140.wav` is an eight-bar stereo break at **140 bpm** (44.1 kHz,
16-bit), synthesised for this project. In the MPC browser open the drive with the plugin, then
`VST2 Plugins → Peacock - VST - Shard → Content → Demo`. Load the WAV onto a pad (One
Shot, so it plays to the end), set the sequence to 140 bpm and eight bars, put one note at the
start, add Shard to the track and loop the sequence.

## Signal flow

```
input ─┬────────────────────────────────────────────────────────────── dry ──┐
       └─> history (11 s, plus half- and quarter-rate copies for pitching up)  │
             │  one Edge before each grid line: edit or not (Mutation, Seed),   │
             │  which kind (Stop, Smear, Reverse) and which slice (Scatter)     │
             └─> edit voice: repeats ─> Pitch, Drift ─> Gate ─> Decay ─> Filter sweep ─> Tone ─┐
                 + smear cloud (grains) ─> Tone ─────────────────────────────────────────────┤
                 crossfaded (Edge) from the edit before                                        │
  out = (dry + (wet - dry) x Mix) x Output        <── wet ───────────────────────────────────┘
```

Between edits the wet signal is the dry signal, so Mix only matters while an edit plays. Every
edit is decided one Edge before its grid line. A forward edit starts reading early so the
slice's first frame (a drum hit) lands on the grid line at full level; a reversed slice or a
spin-up starts on the line and fades in over Edge. While Freeze holds, the history stops
being written.

## Controls

| # | Control | Range | Default | What it does |
|---|---|---|---|---|
| 0 | Output | -24..0 dB | 0 dB | Output level (smoothed over 10 ms). |
| 1 | Mutation | 0..100 % | 35 % | The chance that a grid step is edited. 0 passes the input (unless Freeze is on). |
| 2 | Repeats | 1..8 | 2 | Repeats in one step. The slice is Grid / Repeats long. With 2 or more (forward) the slice is the step's own start, captured as it plays: a ratchet of the hit on the grid line. With 1, reversed or smeared it is the slice just before the step. |
| 3 | Reverse | 0..100 % | 20 % | The chance that an edit plays its slice backwards. |
| 4 | Mix | 0..100 % | 100 % | Dry/wet while an edit plays. 0 passes the input. |
| 5 | Grid | 1/4, 1/8, 1/16, 1/32 | 1/8 | The step: how often an edit is decided. |
| 6 | Scatter | 0..100 % | 0 % | How far back a slice may come from: up to four beats at 100 %, in whole slices, so it stays on the beat. |
| 7 | Freeze | Off, On | Off | From the next grid line, loops the slice playing (or the one just before) until turned off, again on a grid line. |
| 8 | Tone | 500..18000 Hz | 18 kHz | Low-pass on the edits only (18 kHz is open). |
| 9 | Edge | 0.5..10 ms | 2 ms | Crossfade into and out of every edit, and the seam between repeats (at most a quarter of the slice). Longer softens the hits. |
| 10 | Seed | 1..9999 | 42 | Which steps are edited, and how. The same seed at the same song position always makes the same edit. |
| 11 | Pitch | -12..+12 st | 0 | Pitch per repeat: in Step mode repeat k plays k x Pitch semitones from the original (up to +24 / down to -36); in Glide mode Pitch semitones per slice length, continuously, like tape. |
| 12 | Pitch Mode | Step, Glide | Step | See Pitch. |
| 13 | Decay | 0..100 % | 0 % | The repeats fade across the step: -30 dB from start to end at 100 %. |
| 14 | Gate | 10..100 % | 100 % | How much of its slot each repeat sounds; the rest is silence (also on a frozen loop). |
| 15 | Stop | 0..100 % | 0 % | The chance that an edit is a tape stop of the step (one in four of them a spin-up from rest instead). |
| 16 | Filter | -100..+100 % | 0 % | A sweep across the step: negative closes a low-pass from 18 kHz (down six octaves at -100 %), positive opens a high-pass from 20 Hz (up seven octaves at +100 %). Not on a frozen loop. |
| 17 | Drift | 0..100 % | 0 % | Loosens the edit: repeats after the first land up to 15 ms (at most a quarter slot) off the grid and up to 40 cents out of tune; tape stops vary in length; smear grains detune further. |
| 18 | Smear | 0..100 % | 0 % | The chance that an edit dissolves: its repeats fade out over the first half of the step as a cloud of grains from around the slice rises in their place. |
| 19-22 | Viz Grid, Viz Slice, Viz Event, Viz Level | | | Read-only values the skin draws (the step in the bar, where the slice came from, the edit playing, the output level). |
| 23 | Dice | Off, On | Off | Press: roll a new patch (springs back). |
| 24 | Dice Mode | All, Sound, Motion, Nudge | All | What Dice rolls. |

Parameters 0-10 are 0.1.1's. On the MPC the pages are **MUTATE** (Mutation, Repeats, Grid,
Freeze; Reverse, Stop, Smear, Scatter), **SHAPE** (Pitch, Pitch Mode, Drift, Filter; Decay, Gate,
Edge), **OUTPUT** (Tone, Seed, Output) and **DICE**; Mix sits in the panel on every page. The
panel shows the bar's grid with the step playing, four beats of history with where the slice
was cut, the edit playing (repeats round a ring, reversed, stop, spin, smear, freeze) and the
output level.

### How an edit is chosen

On each grid step: Mutation decides whether to edit (Freeze always does). If so, Stop decides
whether it is a tape stop or spin-up; otherwise Smear decides whether the slice dissolves into
grains, and Reverse whether it plays backwards. Scatter picks how many slices back it reaches.
Each choice is its own random draw from the Seed and the step's position, and Mutation's,
Scatter's and Reverse's draws come first and in 0.1.1's order.

### Freeze

Turn Freeze on and from the next grid line the slice playing (or, between edits, the slice
just before the line, with the Reverse and Scatter chances) loops until Freeze is turned off.
Repeats, Reverse, Scatter and Mutation do not change a loop that holds; Gate, Tone and Mix do.
At Mix 100 % only the loop is heard. Turning Freeze off returns to the beat on the next grid
line, and the history starts again from there. Stopping the transport releases the loop. No
program loads frozen.

## Knob FX (MPC Sample)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| Knobs | Mutation | Mix | Repeats |
| SHIFT | Grid | Reverse | Pitch |

## Programs

78 programs. Program 0 is **Init**, the defaults and 0.1.1's Init: about a third of the eighth
notes repeated twice, one edit in five reversed, nothing else. Programs 1-5 are 0.1.1's five,
at the same numbers and with the same values, under a category tag: FILLS Ghost Fills, ROLL
Ratchet, REVERSE Reverse Cut, SCATTER Shuffle and GLITCH Broken Radio. Then 72 in nine blocks;
each name starts with its category.

| Category | # | Programs |
|---|---|---|
| FILLS | 8 | Light Touch, Hat Stutter, Ghost Notes, Soft Echo, Quick Flip, Snare Drag, Sparse Rolls, Dusty Fills |
| ROLL | 8 | Snare Roll, Rising Roll, Falling Roll, Machine Gun, Triplet Stutter, Fading Ratchet, Gated Roll, Sweep Roll |
| REVERSE | 8 | Backmask, Half Flip, Swell Beats, Rewind Roll, Suck Back, Octave Flip, Dark Rewind, Stutter Back |
| PITCH | 8 | Octave Up, Octave Down, Fifth Stairs, Tom Drop, Glide Up, Glide Down, Semitone Rise, Detuned Rolls |
| TAPE | 8 | Stop Ends, Brake, Stop and Start, Warped Loop, Slow Down, Dusty Brake, Wow Repeats, Power Cut |
| SCATTER | 8 | Beat Swap, Far Memory, Shuffle 16ths, Cut Up, Loose Shuffle, Faded Recall, Backward Mix, Rolling Dice |
| SMEAR | 8 | Grain Wash, Haze Fills, Ghost Cloud, Quarter Blur, Reverse Haze, Octave Blur, Dark Cloud, Sparkle Rolls |
| GLITCH | 8 | Bit Stutter, Buffer Error, Chirps, Skipping Disc, Data Bend, Thin Wire, Micro Loops, Robot Voice |
| FREEZE | 8 | Beat Hold, Half Beat Loop, Stutter Hold, Buzz Hold, Reverse Hold, Dark Hold, Drifting Hold, Gated Hold |

The FREEZE programs set the loop (Grid, Repeats, Reverse, Gate, Tone) and edit lightly: play
into one and press Freeze. No program uses an Edge under 1 ms. A program sets every parameter
but Dice and Dice Mode, so browsing keeps the mode you chose. Changing program while the beat
plays keeps the edit playing and the history: the next grid line edits with the new settings,
so browsing neither clicks nor waits for the history to refill.

The bank is levelled with Output on the check input (a drum loop over a pad): every program
is within 1.8 dB of the bank's median loudness (-1.8..+0.7 dB), except ROLL Ratchet, which keeps 0.1.1's values
and plays 3.2 dB above it (four repeats of the hit in every beat).

## Dice

**Dice** rolls a new patch inside ranges chosen to sound like break edits, never across a
whole knob. **Dice Mode** picks what a press rolls:

- **Sound**: what an edit sounds like. Repeats (1, 2, 3, 4, 6 or 8; 2 most often), Grid (1/8
  and 1/16 most often), Pitch (0 five times in seventeen, else +-0.3, +-1, +-2, +3, +-5, +7 or
  +-12), Pitch Mode (Glide one time in three), Decay 10..70 % (0 45 %), Gate 35..95 % (100 %
  45 %), Filter -80..+60 % (0 half the time), Drift 5..60 % (0 40 %), Tone 2.5..18 kHz log
  (open half the time), Edge 1..5 ms.
- **Motion**: how often and what kind. Mutation 20..85 %, Reverse 5..60 % (0 30 %), Stop
  5..35 % (0 55 %), Smear 5..45 % (0 55 %), Scatter 10..80 % (0 40 %), and the Seed (1..9999),
  which deals the pattern: a new seed edits different steps, which is motion, not sound.
- **All**: both. **Nudge**: a variation of what is there: every knob moves a small step and a
  choice changes now and then; Nudge keeps the Seed, so the pattern stays.
- **Never rolled**: Output, Mix, Freeze, the Viz values, Dice and Dice Mode. A roll changes
  the edits, not how loud the track is or whether a loop holds.

A press always changes something: a draw that moved nothing is drawn again (up to three
times), and so is a Nudge that moved a knob more than a fifth of its travel. A project saved
with Dice on loads without rolling.

## CPU

Measured with the render harness on a desktop CPU, as a share of real time (best of three
runs, on an otherwise quiet machine). The project's budget on this harness is 0.3 % for a
typical program and 0.6 % for the worst case, its stand-in for 8 % and 15 % of an MPC Live II
core:

- Init: 0.059 %
- Heaviest program (GLITCH Micro Loops: eight repeats of 1/32 with a filter sweep): 0.112 %
- A smear (SMEAR Dark Cloud, a 16-grain cloud): 0.096 %
- Every program, `tools/verify_all.py`: 0.046..0.114 %

Memory: the history is 11 s of stereo audio and two lower-rate copies, about 7 MiB per
instance at 44.1 kHz (14 MiB at 48 kHz, where the ring rounds up to the next power of two).

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Shard
vendor/mpc-plugin-builder-sdk/.sdk-tools/host_sim plugins/Shard/build/native/shard.dylib test --block 32 --playing
.venv/bin/python -I plugins/Shard/tests/check.py            # all checks, about 20 seconds
.venv/bin/python -I plugins/Shard/tests/check.py --only clicks,tempo --keep /tmp/shard
python3 tools/verify_all.py Shard
```

`tests/regression.cpp` carries 0.1.1's audio tests over (timing through a jittery host clock at
block sizes 32/96/512 and fractional tempos, Freeze, seeks and loops, bounds at 30-300 bpm,
history wrap) and adds the 1.0 edits; `tests/check.py` builds it under AddressSanitizer and
UBSan and runs it first. The bank and Dice checks play through `tests/fx_host.cpp` (the script
builds it): a fixed input, 6 s of a drum loop over a held Cmaj7 pad peaking at -6 dBFS, with the
transport playing from sample 0, parameters moved at exact samples and read back. The checks and
their latest results:

| Check | Result |
|---|---|
| Regression (0.1.1's 26 and 12 new, ASan and UBSan) | 38 of 38 pass: a ratchet repeats its own step's start live at the original pitch; Decay 100 % -22.5 dB first to last repeat; Gate 40 % silent after 40 % of the slot; Pitch +12 puts the second repeat of a 220 Hz tone at 439.9 Hz; tape stops and spin-ups bounded (8 and 2 in 10 beats); a program change keeps the history, any other reset forgets it |
| Clicks: every kind of edit at Mutation 100 on a smooth pad and a sine (16 edits), 25 control moves while edits play, Freeze in and out, 28 program changes while playing | worst 1 ms frame above 9 kHz is 2.97x (pad, Edge 1 ms) its ±40 ms median; controls 2.95x; program changes 2.07x; limit 4x |
| Tempo: ratchets of a click at 90, 137.3 and 174 bpm | 132 ticks, none missing, every one on its grid line to the sample |
| Transport | stopped or Mutation 0: output = input (2.8e-8); the second step after Play ratchets exactly |
| Freeze after the input stops (5 cases) | every loop holds, level spread 0.0002 dB, quietest -19.9 dBFS |
| Extremes (11 cases: 8 repeats at 1/32, Pitch ±12 and glides, Filter ±100, Drift, Stop, Smear, Scatter 100, all at once) | peaks at most +0.54 dB over the input's, RMS at most +3.4 dB (eight kicks in a beat are denser than one, not amplified) |
| Viz | the grid steps with the beat (9 positions in 16 samples), the event shows edits, the level 0.47..0.94 |
| Init | program 0, named Init, equal to the defaults; edits clearly there (difference 0.71 of the input RMS), peak -6 dBFS |
| Recall | each of the 78 programs, set again parameter by parameter: same values, sample-identical audio |
| All 78 programs on 16 s of the input, each with a Freeze toggle | peaks -5.1 dBFS at most, no NaN/Inf, no DC, every one edits audibly (least 0.27 of the input RMS); median -0.03 dB re the input, spread -1.8..+3.2 dB (limit 4 dB) |
| Init and the five costliest programs at blocks 32 and 512 | peaks -5.5 dBFS at most, no failures |
| Distinct | all 3003 pairs differ in 3 parameters or more; no name over 24 characters |
| CPU | Init 0.059 %, costliest GLITCH Micro Loops 0.112 % |
| Dice, 8 presses per mode while the input plays | only the mode's group moves, the never-rolled ones never, Dice springs back, 8 different patches per mode, peaks -6.0 dBFS; output -4.4..+0.4 dB re Init (limit 8 dB); Nudge moves a knob 0.13 of its travel at most; 12 All rolls inside the ranges above |
| `tools/verify_all.py` | validator 0 errors, 0 warnings; host_sim 0 FAIL, 0 WARN at blocks 32, 128, 512; every program finite, under 0 dBFS, DC at most 0.006 |

## Known limits

- It needs the transport running and a valid tempo and position from the host: 30-300 bpm.
  Outside that, or stopped, it passes the input.
- It edits the audio passing through, not MIDI or the MPC's sample pool. A slice is cut on the
  grid, with no transient detection and no time-stretch.
- Stop, a jump in the sequence or a loop wrap starts the history again: the first step after
  it plays dry, and Scatter cannot reach behind it. Position jitter up to 1/960 beat plus two
  samples is taken for the host's rounding and keeps the timing smooth (the MPC Live II reports
  a slightly quantised position).
- A tempo change mid-step keeps the slice length until the next decision; a frozen loop keeps
  the length it was captured at.
- Edge under 1 ms is a hard cut: on sustained sounds the seams click. That is the point of so
  short an edge; the bank stays at 1 ms or more.
- Dense ratchets of loud hits raise the RMS (up to +3.4 dB on the check input at Repeats 8)
  while peaks stay at the input's: four kicks in a beat are simply more kick. ROLL Ratchet sits
  3.2 dB above the bank for this reason.
- A pitched-up repeat cannot read audio that has not been played yet: a ratchet of the live
  step with Pitch up repeats the slice before instead.
- With Repeats at 8 and short Edge, the seams between repeats can sound slightly gated.
- Very short repeats of a kick's attack (1/16 or 1/32 with many repeats) carry a little DC
  while they play, the attack's first half-wave repeated; a positive Filter removes it (GLITCH
  Bit Stutter and Micro Loops use one).
- A project or program saves the settings, not the captured audio: after loading, the beat has
  to play again before edits come.
- The plugin reports no tail length to the host.

## Changes from 0.1.1

- A new name, Shard. The rest of the identity is 0.1.1's: manufacturer, uid `PZ5h`, the eleven
  parameters' ids, order, kinds, ranges and defaults, the six programs at the same numbers and
  values. 0.1.1's random draws come first in the same order, so a saved project edits the same
  steps and reverses the same ones it did.
- A ratchet (2 or more repeats, forward) now repeats the start of its own step, captured as it
  plays, where 0.1.1 repeated the slice before the boundary: the hit on the grid line is the
  one that repeats. One repeat, a reversed slice and Scatter still take the slices before.
- Scatter reaches back in whole slices (0.1.1 by any number of samples), so a scattered slice
  stays on the beat.
- Every edit crossfades in and out over Edge, starting before the grid line so hits land on it
  at full level; 0.1.1 cut on the line. A reset fades the edit out instead of cutting it, and a
  program change no longer clears the history.
- New: Pitch and Pitch Mode, Decay, Gate, Stop, Filter, Drift, Smear, the Viz values, Dice and
  Dice Mode; the Peacock skin; 72 new programs.
- The values a program sets are reported to the MPC's screen from the plugin itself (0.1.1
  needed a local SDK patch for it).

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PZ5h`, Knob FX mapping).
- `src/Shard.cpp`: parameters, programs, the Dice rules, the transport clock and the
  choice of edit on each grid step.
- `src/shard_dsp.h`: the history (with half-band decimated copies), the edit plan, the edit
  voice (repeats, pitch, gate, decay, filter sweep, tone), the smear cloud.
- `ui.json`: the fallback on-screen controls (UI kit "lime"), used where the skin is not.
- `skins/`: the Peacock skin, generated by `ui/peacock_skin.py Shard` (scene in
  `ui/art_shard.py`).
- `Content/Demo/Peacock-Test-Beat-140.wav`: the test beat.
- `tests/regression.cpp`, `tests/check.py`, `tests/fx_host.cpp`: the tests above.

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands) and Peacock's shared
`peacock::Dice`, grains (`grain.h`) and `peacock::VizValue` (MIT). The half-band filter is a
copy of Iris's. The test beat is synthesised by 0.1.1's drum generator, kept in
`tests/regression.cpp` (no third-party samples). No third-party code beyond those.
