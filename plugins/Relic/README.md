# Relic

A disintegrating tape loop for Akai MPC standalone hardware, by Peacock.

Relic records what you play onto a loop of tape and lets the loop decay a little more on every
pass. The highs dull. The oxide flakes off in dropouts that stay in the same place on the tape,
thinning on every pass until they are gone. Saturation compounds. Hiss rises as the tape ages,
and the transport wavers with wow and flutter. Play a phrase, let Relic keep it, and play over
it while it turns into a ghost of itself.

Record **Always** for a long echo that keeps overdubbing, with **Feedback** setting how much of
each pass survives. **Capture** records one fresh loop, then holds it and lets it age. **Hold**
stops recording and keeps the loop aging.

It is the live-input twin of Loom's Tape engine: Loom does this to a sample you load, Relic to
what you play into it.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled. Go to Preferences → Enhancements
  (Beta), then turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Relic` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Add Relic as an insert effect: it is listed under External Plugins.
- **MPC Sample**: Relic also runs there as a Knob FX (firmware **v1.4.0 or later**).
  1. Turn on MIDI Config → Dev Enhancements (Beta) → Custom Plug-In Support.
  2. In SD Card Access mode, copy the folder to `VST2 Plugins` on the microSD card.
  It appears at the bottom of the FX Select list.

Third-party plugins can crash the MPC. Save your project before trying a new plugin.

## Signal flow

```
input ─┬─────────────────────────────────────────────────────────────── dry ──┐
       └─> Level ─> DC block ─> [anti-alias below unit speed] ─┐                │
                                                               v                │
     ┌─> Smear allpasses ─> x keep ─> + <─ x record ───────────┘                │
     │                                v                                         │
     │       Saturation (x makeup) ─> Darken low pass ─> DC block               │
     │                                v                                         │
     │                  x dropout spots ─> soft clip ─> [ tape, up to 45 s ]    │
     │                                                        │                 │
     └──────────── one loop back (the loop's own read) <──────┤                 │
                                                              v                 │
                  play head (one loop behind, or Reverse) ─> Tone ─> + hiss ─> mix ─> Output

  The tape moves at Speed x (1 + wow + flutter) cells per sample; the record head writes every
  cell it crosses, so varispeed, wow and flutter are real tape-speed changes.
  keep / record:  Always = Feedback / 1;  Capture and Hold = 1 / 0;  a capture = 0 / 1.
  Fade takes up to 3 dB off every pass in every mode.
```

What one pass does to the loop:

- **Darken**: a one-pole low pass, from a wire at 0 down to 1.8 kHz at full wear (14.8 kHz at
  Init). It compounds pass by pass: a held loop at full wear loses 34 dB at 4 to 12 kHz in a
  minute while its lows stay put.
- **Saturation**: Loom's tape curve, with a small-signal gain of exactly 1. Then what it took
  off the peaks is put back, with up to +6 dB of makeup (stereo, 30 ms). The loop keeps its
  level and the next pass drives the curve just as hard, so the saturation compounds.
- **Dropouts**: up to six spots on the loop. Each takes 15 to 70 % off its stretch of tape on
  every pass, so it thins, then vanishes, and it stays at the same place on the tape. Each pass
  has a chance of a new spot: Wear × Dropouts × (0.3 + 0.7 × age). A spot spans 12 to 62 ms of
  tape and fades in over 30 ms.
- **Smear**: two allpasses per channel in the loop. They keep the energy and spread the
  transients further on every pass. Their delay (61 ms) is taken off the loop's read, so the
  loop keeps its length.
- **Hiss**: not on the loop. It is the tape's own floor, under the play head, silent in the
  dropouts. At Wear and Hiss 100 % it rises from -49 dBFS on fresh tape to -35 dBFS at full
  age.

The tape's **age** (0 to 1, shown as the oxide's colour) grows on every pass at Wear's rate:
age += (1 - age) × 4 % × Wear. Age raises the hiss and the rate of new dropouts. **Restore**
gives the loop fresh tape: age 0, and the dropouts fade out over 30 ms. Whatever has already
worn into the sound stays in it.

## Controls

| # | Control | Range | What it does |
|---|---|---|---|
| 0 | Output | -24..+12 dB | Master level |
| 1 | Mix | 0..100 % | Dry/wet |
| 2 | Level | -24..+12 dB | Input level onto the tape: louder drives the Saturation harder |
| 3 | Record | Always, Capture, Hold | Always: a long echo that keeps overdubbing. Capture: record one loop when input comes, then keep it. Hold: stop recording, keep aging. Switching crossfades over 30 ms |
| 4 | Capture | press | Record one fresh loop over the tape, in any mode, starting when the input passes -50 dBFS; springs back |
| 5 | Sync | Off/On | On: loop length from Length and the MPC tempo. Off: from Time |
| 6 | Length | 1/16 .. 16/1 | Synced loop length: 1/16, 1/8, 1/4, 1/2 notes, then 1/1, 2/1, 3/1, 4/1, 6/1, 8/1, 12/1, 16/1: 1, 2, 3, 4, 6, 8, 12, 16 bars of the host's time signature |
| 7 | Time | 0.05..45 s | Free loop length |
| 8 | Feedback | 0..100 % | Always: how much of the loop survives each pass |
| 9 | Fade | 0..100 % | Level lost on every pass, in every mode, up to 3 dB a pass |
| 10 | Wear | 0..100 % | The macro: scales Darken, Dropouts, Saturation and Hiss, and sets how fast the tape ages |
| 11 | Darken | 0..100 % | High-frequency loss per pass |
| 12 | Dropouts | 0..100 % | How often the oxide flakes, and how deep |
| 13 | Saturation | 0..100 % | Compounding saturation per pass |
| 14 | Hiss | 0..100 % | The tape's noise floor, rising with age |
| 15 | Restore | press | Fresh tape: age 0, dropouts gone; springs back |
| 16 | Speed | 25..200 % | Varispeed: tape speed, pitch and time together. Changes glide like a motor (two 90 ms poles) |
| 17 | Reverse | Off/On | The play head reads the loop backwards, one loop at a time (20 ms crossfade on and off, 5 ms at every chunk) |
| 18 | Smear | 0..100 % | Diffusion on every pass |
| 19 | Wow | 0..100 % | Slow, random speed wander, up to about 50 cents |
| 20 | Wow Rate | 0.05..5 Hz | |
| 21 | Flutter | 0..100 % | The capstan's faster flutter, up to about 11 cents |
| 22 | Flutter Rate | 2..25 Hz | |
| 23 | Tone | -100..+100 % | Darker (-) or thinner (+) playback; transparent at 0 |
| 24 | Viz Pos | | The play head's place on the loop (display only) |
| 25 | Viz Wear | | The tape's age (display only) |
| 26..31 | Viz Drop 1..6 | | Where each dropout is on the loop (display only) |
| 32 | Viz Input | | The input's peak onto the tape (display only) |
| 33 | Dice | press | Roll a new patch (see Dice); springs back |
| 34 | Dice Mode | All, Sound, Motion, Nudge | What a press of Dice rolls |

### The loop

- **Length** changes of up to 15 % (a tempo change, a nudge of Time) glide like a tape changing
  speed. Larger changes crossfade from the old length to the new one over 30 ms.
- **Speed** is a tape's varispeed, so pitch follows the speed *difference* between recording
  and playback. Material already on the loop moves in pitch when Speed moves: an octave down at
  50 %, up at 200 %. Input recorded at a steady speed plays back at its own pitch, with a
  longer or shorter loop. Below unit speed the input is band-limited, as slow tape is, to
  0.42 × Speed × the sample rate.
- **Wow and Flutter** move the tape, so how far they bend the pitch depends on how much the
  speed changed during one pass. On a loop of a second or more they reach their full depth. On
  a 50 ms doubler they are a gentle shimmer.
- **Capture** records the loop length plus 20 ms and crossfades the seam into the tape, so the
  held loop has no click on any pass. Choosing Capture mode, or loading a program in Capture
  mode, arms it.
- **A program change** clears the tape (a 10 ms duck, then silence). No program loads in Hold,
  which would hold silence.

## Knob FX (MPC Sample)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| Knobs | Wear | Feedback | Mix |
| SHIFT | Length | Speed | Wow |

## Programs

65 programs. Program 0 is **Init**, the defaults and the sound Relic makes when loaded. It is
an Always loop of one bar on the MPC tempo with Feedback 60 % and Mix 50 %, and light wear:
Wear 25 % with Darken 50, Dropouts 30, Saturation 40 and Hiss 0. Wow is 10 % at 0.6 Hz,
Flutter 5 % at 7 Hz, and Speed 100 %. The other programs come in eight categories, and each
name starts with its category.

| Category | # | Programs |
|---|---|---|
| ECHO | 8 | Worn Quarter, Eighth Tape, Half Bar Haze, Drifting Space, Slow Wobble, Dark Dub, Sixteenth Grit, Dotted Drift |
| LOOP | 8 | One Bar Keeper, Two Bar Layers, Captured Phrase, Captured Two Bars, Overdub Haze, Half Bar Cycle, Free Three Seconds, Four Bar Bed |
| DECAY | 8 | Disintegration, Slow Erosion, Dropout Garden, Saturated Memory, Dulling Repeats, Fading Bars, Rust Loop, Smeared Ruin |
| GHOST | 8 | Far Room, Whisper Loop, Half Speed Shade, Memory Pad, Vapour Trail, Distant Choir, Backward Breath, Snowed Under |
| CASSETTE | 8 | Warped Tape, Seasick, Chewed Tape, Dusty Deck, Pocket Deck, Sunbleached, Third Dub, Wobble Keys |
| DYING | 8 | Running Down, Last Pass, Quarter Speed, Failing Motor, Burnt Capstan, Deep Sleep, Flaking Away, Melting Bar |
| REVERSE | 8 | Backwards Bar, Inverted Haze, Half Bar Swell, Slow Rewind, Captured Retro, Worn Rewind, Two Bar Mirror, Ghost Reverse |
| FX | 8 | Quarter Speed Lo-Fi, Sixteenth Stutter, Radio Ghost, Tape Doubler, Shredded, Overdriven Loop, Comb Tape, Reverse Stutter |

Eight programs capture: DECAY Disintegration, DYING Last Pass and LOOP Captured Phrase are
examples. They keep the first loop you play and let it age a little more on every
pass, so play into
them and listen. Press Capture to take a new one. For a loop that dies as a machine dies, move
Speed (SHIFT knob 2 on the MPC Sample) while a DYING program plays. A program sets every
parameter but the Viz values, Dice and Dice Mode, so browsing keeps the mode you chose.

## Dice

**Dice** rolls a new patch inside ranges chosen to sound like a worn tape loop, never across a
whole knob. **Dice Mode** picks what a press rolls:

- **Sound**: the loop and how it wears.
  - Sync is On four times in five.
  - Length: 1/4, 1/2, 1/1 or 2/1 (one or two bars), weighted 1 : 2 : 3 : 2.
  - Time: 0.5..4 s (log).
  - Feedback: 35..85 %.
  - Fade: 0..30 %, 0 seven times in ten.
  - Wear: 15..80 %.
  - Darken: 15..85 %.
  - Dropouts: 0..75 %, 0 a quarter of the time.
  - Saturation: 0..75 %.
  - Hiss: 0..60 %, 0 a quarter of the time.
  - Speed: 100 % six times in ten, otherwise 50 % (twice as likely), 75 % or 200 %.
  - Smear: 0..60 %, 0 a little over half the time.
  - Tone: -50..+20 %, flat about a third of the time.
- **Motion**: how the transport moves.
  - Wow: 0..60 %, at 0.1..2 Hz.
  - Flutter: 0..50 %, at 3..14 Hz.
  - Reverse: one time in five.
- **All**: both.
- **Nudge**: a variation of what is there. Every knob moves a small step, and a choice changes
  one time in five.
- **Never rolled**: Output, Mix, Level, Record, Capture, Restore, the Viz values, Dice and Dice
  Mode. A roll changes the tape, not how loud the track is or whether the loop is recording.

The longest roll is a 2-bar loop at half speed: 8 s at 120 bpm. A press heard on fresh tape
comes back within 8 s. A project saved with Dice on loads without rolling.

## CPU and memory

CPU was measured with the render harness on a desktop CPU (M1 Max), as a share of real time,
using medians of nine runs on a busy machine. The project's budget on this harness is 0.3 %
for a typical program and 0.6 % for the worst case. That stands in for 8 % and 15 % of an MPC
Live II core.

- Init: 0.23 %
- Heaviest program (REVERSE Half Bar Swell): 0.26 %
- Everything on (Wear and its parts 100 %, Smear 100, Reverse, Speed 50 %, Wow and Flutter
  100, Tone -60): 0.27 %

Memory: the tape is one block allocated in `prepare()`, a power of two of stereo float cells
that holds 45 s. At 44.1 kHz (the MPC) it is 2^21 cells, 16 MiB. At 48 kHz and up it is 32 MiB.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Relic
vendor/mpc-plugin-builder-sdk/.sdk-tools/host_sim plugins/Relic/build/native/relic.dylib test --block 32
.venv/bin/python -I plugins/Relic/tests/check.py            # all checks, about 15 seconds
.venv/bin/python -I plugins/Relic/tests/check.py --only clicks,capture --keep /tmp/relic
```

`tests/check.py` renders the sound scenarios through `tools/render/render`, with Wear, Wow,
Flutter, Tone and Smear at 0 where a check measures something else. Its test signals are a
sine and a smooth chord, both faded in over 50 ms: a loop keeps whatever it hears, so a
corner at 0 s would come back on every pass.

The bank and Dice checks run through `tests/fx_host.cpp` (the script builds it). It plays a
fixed input: 14 s of a drum loop over a held Cmaj7 pad, peaking at -6 dBFS. It moves
parameters at exact samples and reads every parameter back. The checks and their latest
results:

| Check | Result |
|---|---|
| Loop length, one bar at 120 and 90 bpm, 0.5 s free | every pass on the sample (error 0), each 4.44 dB lower at Feedback 60 % |
| Held loop, no wear, 60 s | 27 passes within 0.11 dB |
| Held loop, full Wear, Darken and Saturation, 60 s | 4..12 kHz -33.9 dB, 40..150 Hz +1.9 dB, whole +0.7 dB: duller, not quieter |
| Fade 100 % | -3.00 dB every pass |
| Dropouts, held pad at full wear | the deepest dip at the same place (1.547 s) on 10 passes, deepening from -31 to -62 dB |
| Capture | held loop within 0.002 dB over six passes; no click at the seam, from Capture mode or a press while Always plays |
| Clicks: Record modes, Capture, Restore, Length, Sync and Time, Speed 50 and back, Reverse, Smear, Tone, Wear, Feedback, Fade, on a sine and a pad, Wear 0 and 60 | worst 1 ms frame above 9 kHz is 2.7x its ±40 ms median (limit 4x), at -61 dB re the signal |
| Speed on a held 440 Hz loop | 50 %: 220.0 Hz, 200 %: 880.0 Hz (error under 0.001 cent) |
| Reverse on a held rising sweep | +150 Hz/s forward, -150 Hz/s reversed |
| Wow 100 %, Flutter 100 % on a 1 kHz tone | wow 52 cents peak (19 rms) at 0.65 Hz; flutter 11 cents peak, strongest at 6.94 Hz |
| Feedback 100 %, 60 s of drums at Level +12 dB, clean and with everything at 100 % | peaks -0.26 and -1.02 dBFS, no NaN/Inf |
| Smear 100 % on a held drum loop | the gaps fill in (envelope spread 19.4 to 13.7 dB) at a steady level (-0.35 dB) |
| Hiss at full Wear and Hiss | -45 dBFS fresh, -34 dBFS after 30 s |
| Init | program 0, named Init, equal to the defaults; wet +4.1 dB re the input (the input repeats every bar, so the passes add up in phase) |
| Recall | each of the 65 programs, set again parameter by parameter: same values, sample-identical audio |
| All 65 programs on the fixed input | peaks -4.4 dBFS at most, no NaN/Inf, no DC, none silent (quietest wet -6.4 dB re the input); every program within 2.5 dB of the bank median (limit 6) |
| Init and five heavy programs at blocks 32 and 512 | peaks -4.1 dBFS at most, no failures |
| Distinct | all 2080 pairs differ in 3 parameters or more |
| Dice, 8 presses per mode while the input plays | only the mode's controls move, the never-rolled ones never, Dice springs back, 8 different patches per mode; output -6.0..+2.8 dB re Init (limit 10 dB); Nudge moves a knob 0.063 of its travel at most |
| Dice, 40 presses of All | -6.4..+1.5 dB re Init |
| host_sim at blocks 32, 128, 512 | 0 failures, 0 warnings |

## Known limits

- The longest loop is 45 s. A Length longer than that at a slow tempo, such as 16 bars under
  86 bpm, is clamped to 45 s.
- The shortest loop is 62 ms: Smear's allpasses need that much of the loop. A Time under
  0.062 s plays at 0.062 s, and at Speed 200 % the loop is half that.
- A program change clears the tape.
- Reverse reverses the playback only. The loop itself keeps running forwards, so turning
  Reverse off returns to the same loop.
- In Always mode, an input that repeats in step with the loop adds up in phase: at 90 %
  Feedback a one-bar drum loop on a one-bar tape can stand 10 dB above the input. The soft
  clip in the loop keeps it under 0 dBFS.
- The plugin reports no tail length to the host: a held loop plays forever.

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PrLc`, Knob FX mapping).
- `src/Relic.cpp`: parameters, programs, the Dice rules and the per-sample tape transport.
- `src/relic_dsp.h`: the tape, the loop length glide, the dropout spots, the capture state
  machine, the reverse heads, wow and flutter, and the allpasses.
- `ui.json`: the fallback on-screen controls (UI kit "cyan").
- `skins/`: the Peacock skin, generated by `ui/peacock_skin.py Relic` (scene `ui/art_relic.py`).
- `tests/check.py`: the checks above.
- `tests/fx_host.cpp`: the effect host the bank and Dice checks play through (Cryo's).

## Licence

MIT. It uses the MPC Plugin SDK framework (MIT, inMusic Brands), including its state variable
filter (Cytomic / Andy Simper topology). It also uses Peacock's shared `peacock::Dice`,
`peacock::VizValue` and the analog core's `Drift` (MIT). It adapts parts of Loom (the tape curve
and the dropout spots) and Cryo (the Hermite tape, the length glide, the allpasses and the soft
clip). No third-party code beyond those.
