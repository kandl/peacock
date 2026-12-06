# Prism

A spectral effect for Akai MPC standalone hardware, by Peacock.

Prism takes the sound apart into its partials, plays with them, and puts it back together.
**Freeze** holds a moment as a chord that stays alive instead of buzzing, and with Retrig it
captures a new one on every beat or bar. **Blur** smears the sound in time, from a softened
echo to a 30 second haze. **Drift** sends every partial out of tune on its own slow path, so a
single note turns into a chorus of itself. **Pitch**, **Shift** and **Stretch** move the
partials: Pitch keeps the harmonics harmonic, Shift (in Hz) turns them to metal, Stretch
spreads them apart or squeezes them together. **Thin** keeps only the strongest, for a glassy
skeleton of the sound; **Tilt** darkens or brightens it without changing how loud it is.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Prism` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Add Prism as an insert effect: it is listed under External Plugins.
- **MPC Sample**: Prism also runs there as a Knob FX (firmware **v1.4.0 or later**; MIDI Config
  → Dev Enhancements (Beta) → Custom Plug-In Support; copy the folder to `VST2 Plugins` on the
  microSD card in SD Card Access mode). It appears at the bottom of the FX Select list.

Third-party plugins can crash the MPC. Save your project before trying a new plugin.

## Signal flow

```
input ─┬──────────────────────── delayed 2560 samples (58 ms) ──────────── dry ──┐
       │                                                                          ├─> mix ─> Output
       └─> + ─> STFT ─> Blur ─> Freeze ─> partials: Stretch, Pitch, Shift, Drift ─┤
           ^    2048 pt          Retrig    ─> Thin ─> Tilt ─> inverse STFT ── wet ┘
           │                                                                 │
           └──────────── Feedback × knee ────────────────────────────────────┘
```

Every 512 samples (11.6 ms) Prism looks at the last 2048 samples, finds the partials (the
peaks of the spectrum, typically 100 to 300 of them) and moves each one together with the
bins around it, so a partial keeps its shape wherever it goes. With nothing turned the wet is
the input, delayed: measured 51 to 66 dB under it in error on a sine, a chord, a pluck, drums
and noise.

### Latency

Prism delays both the wet and the dry by 2560 samples (58 ms) and reports that to the host,
so they stay aligned with each other. 2048 samples are the analysis frame; the other 512 come
from spreading each frame's work across the next 512 samples, so a 32-sample block on the MPC
never carries a whole frame of work.

### What bounds it

Feedback is at most a loop gain of 0.85, through a soft knee bounded to ±1, and whatever
Tilt boosts is taken out of what goes round. At Feedback 100 % on noise and drums with Pitch,
Shift, Stretch, Tilt and Swell at their extremes, the output settles: over 30 s, peaks at most
+1.5 dBFS, and the last 5 s at most 4.2 dB louder than seconds 2 to 7 (Swell's slow rise).

## Controls

| # | Control | Range | What it does |
|---|---|---|---|
| 0 | Output | -24..+12 dB | Master level |
| 1 | Mix | 0..100 % | Dry/wet |
| 2 | Blur | 10 ms..30 s | How long each partial takes to fall 60 dB once the input stops feeding it. 10 ms is off |
| 3 | Freeze | Off/On | Holds the spectrum. Pressed in silence it waits for sound. Off lets the held sound fall away in Blur's time |
| 4 | Drift | 0..200 ct | How far each partial wanders from its pitch |
| 5 | Drift Rate | 0.02..8 Hz | How fast they wander |
| 6 | Pitch | -24..+24 st | Transposes every partial; the harmonics stay harmonic |
| 7 | Shift | -999..+999 Hz | Moves every partial by the same Hz: harmonics turn inharmonic, metallic |
| 8 | Stretch | -100..+100 % | Spreads (+) or squeezes (−) the partials above the lowest. +100 puts the 4th harmonic where the 8th was |
| 9 | Thin | 0..100 % | Keeps only the strongest partials; 100 % leaves the loudest few |
| 10 | Tilt | -100..+100 % | Darker (−) or brighter (+), up to 6 dB per octave about 1 kHz, at the same loudness |
| 11 | Swell | 0..100 % | Slows Blur's rise as well as its fall: partials fade in instead of starting at once |
| 12 | Feedback | 0..100 % | Sends the wet back into the input: the spectrum is processed again every 58 ms |
| 13 | Spread | 0..100 % | The right channel's partials drift on their own paths. 0 keeps a mono input mono |
| 14 | Blur Sync | Off/On | On: Blur is Blur Div at the MPC tempo |
| 15 | Blur Div | 1/64..2/1 | Blur's time with Blur Sync on, default 1/4 |
| 16 | Retrig | Off, 1/16..4/1 | With Freeze on, captures a new spectrum on every division |
| 17 | Viz Freeze | | How frozen the sound is (display only) |
| 18 | Viz Level | | Wet peak (display only) |
| 19-42 | Viz Band 1-24 | | The wet spectrum in 24 bands, 43 Hz to 20 kHz (display only) |
| 43 | Dice | Off/On | Momentary: rolls a new patch (see Dice below) |
| 44 | Dice Mode | All/Sound/Motion/Nudge | What Dice rolls |

Every control glides: Pitch, Shift, Stretch, Thin, Tilt and Drift over 60 ms, Blur over 150 ms
in log time, Mix, Output and Feedback per sample. Freeze crossfades in over 80 ms.

### Settings worth knowing

- **Freeze with Retrig 1/4 or 1/1** turns a played part into chords stepping on the beat or the
  bar. Each capture waits until most of the frame lies after the boundary, so it holds the new
  chord rather than the end of the old one. Retrig follows the MPC's bar position while it
  plays.
- **Freeze pressed in silence** arms it: the next sound is captured once it fills the frame,
  so pressing Freeze and then hitting a pad holds that pad.
- **Blur 2–10 s with Swell 30–60 %** is a pad made from whatever goes in: partials fade in
  and hang on.
- **Drift 10–30 ct at 0.1–0.5 Hz** is a chorus made of single partials, wider than a chorus
  of copies. Over 80 ct the pitch dissolves.
- **Pitch +12 or +19 with Thin 50 % and Blur 1–3 s** is glass. **Shift ±30–200 Hz** turns
  pitched sounds into bells and metal.
- **Pitch and Shift both downwards** push the bass below 16 Hz, where it is dropped: a kick
  can vanish. Turn one of them up.
- **Feedback over 60 % with Pitch +12** climbs: each pass is an octave higher than the last,
  until Tilt or the top of the spectrum lets it go.

## Knob FX (MPC Sample)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| Knobs | Blur | Drift | Mix |
| SHIFT | Freeze | Pitch | Stretch |

Pitch takes the slot Shift could have had: on three knobs the plainest transposition is the
one a player reaches for, and Shift's metal is in the SHIFT programs.

## Screen

Four pages, each in Q-Link groups of four: PRISM (Blur, Freeze, Drift · Pitch, Shift,
Stretch, Thin), MOTION (Blur Sync, Blur Div, Retrig, Swell · Drift Rate, Spread), COLOUR
(Tilt, Feedback, Output) and DICE. Mix is a group of its own in the panel, on every page, as
it is in Iris, Tide, Relic and Comet. Blur dims while Blur Sync is on, Blur Div while it is
off. The panel is a beam of white light entering a glass prism and leaving it split into 24 rays,
red (the lowest band) at the top to violet (20 kHz) at the bottom; each ray lands on a bar
that lights as far as its band of the wet is loud. Frost grows over the glass as the sound
freezes. `ui.json` is a plain two-page fallback for when the generated skin is absent.

## Programs

**Init** is program 0, what a fresh Prism loads: Mix 50 %, Blur 800 ms, Drift 6 ct at
0.25 Hz, Spread 50 %, everything else off. A soft spectral smear with a little life in it.

64 programs in seven categories, each named with its category tag:

- **BLUR** (10), echoes to hazes: Soft Echo, Haze Wash, Smeared Keys, Night Fog, Tape Ghost,
  Eighth Smear, Bar Wash, Endless Room, Slow Breath, Dust Trails.
- **FREEZE** (9), held and retriggered spectra: Bar Chords, Quarter Steps, Glass Stutter,
  Octave Steps, Drone Lock, Ice Shimmer, Frozen Fifths, Sub Hold, Press To Hold (Freeze off,
  set up for a press).
- **DRIFT** (9), partials out of tune: Partial Chorus, Seasick, Detuned Cloud, Warble,
  Dissolve, Old Cassette, Wide Unison, Flutter Bloom, Slow Melt.
- **GLASS** (9), Thin and Stretch, skeletal and bell-like: Skeleton, Crystal Keys, Bell
  Strings, Prism Air, Harmonics, Frost Lines, Celesta, Shards, Fifth Glow.
- **SHIFT** (9), octaves, metal and inharmonic: Octave Up, Octave Down, Metal Ring, Robot
  Choir, Inharmonic, Cascade Up, Falling Fourths, Dial Tone, Bent Strings.
- **GHOST** (9), dark and distant: Underwater, Distant Choir, Fading Memory, Hollow Body,
  Whisper Trail, Low Spirit, Phantom Pad, Breathing Room, Static Veil.
- **FX** (9), the far corners: Glitch Freeze, Alien Radio, Spectral Rise, Black Hole, Broken
  Prism, Laser Harp, Shattered Time, Endless Climb, Tape Spectre.

Each program carries an Output trim so that on a drum loop over a sustained chord the bank
sits within -0.3 and +0.5 dB of its median level (the median is 1.8 dB under the input): a
program change is never a jump in level. A program change fades the wet out over 10 ms,
empties it and fades it back in, so the last program's tail or frozen chord never carries
over and nothing clicks.

## Dice

Dice rolls a new patch from ranges chosen to sound like Prism at its best, never the knobs'
full travel. Dice Mode picks what a press rolls:

- **Sound**: the spectrum's shape. Blur 150 ms–12 s, Swell 0–45 %, Pitch (unison most of the
  time, else ±12, +7, -5 or +19 st), Shift ±180 Hz (0 two times in three), Stretch -35..+60 %,
  Thin 0–85 %, Tilt -60..+10 %, Feedback 0–55 %, Blur Sync (one time in four) and Blur Div
  (1/8 to 2/1). Most of these rest at 0 part of the time, so a roll changes a few things
  rather than everything.
- **Motion**: Drift 3–90 ct, Drift Rate 0.05–2 Hz, Spread 20–100 %, and Retrig (Off one time
  in three, else 1/16 to 1/1, waiting for Freeze).
- **All** rolls both; **Nudge** moves every rolled knob by a tenth of its range at most and
  changes a choice one time in five.
- **Never rolled**: Output, Mix, Freeze, the Viz parameters, Dice and Dice Mode. A roll changes
  the sound, not how loud it is or whether it holds. A program change leaves Dice Mode alone.
- After a roll, a downward Pitch with a downward Shift has its Shift turned upwards: together
  they push the bass below 16 Hz (one such roll came out 11 dB quieter).

Measured on the drum-and-chord input, 8 rolls per mode sit within -1.9 and +0.2 dB of Init,
and 40 rolls at Mix 100 within -3.9 and +2.2 dB, peaks at most -1.6 dBFS (300 rolls: at most
-1.4 dBFS). Tilt rolls no brighter than +10 %: brighter, with a wide Drift, sharpened the drums
of one roll in a hundred to +4.6 dBFS at the same loudness.

## CPU

Measured with the render harness on an M1 desktop, as a share of real time, while other builds
were running on the same machine (load average about 8; each figure the quietest of three to
six runs). The project's budget on this harness is 0.3 % for a typical program and 0.6 % for
the worst case, its stand-in for 8 % and 15 % of an MPC Live II core:

- Init: **0.256 %** (`verify_all.py` measured 0.236 %)
- All 65 programs: 0.247–0.274 %, the costliest FREEZE Sub Hold
- The heaviest combination the check uses (Mix 100, Feedback 100, Freeze with Retrig 1/16,
  Drift 200, Stretch 60, Pitch +7, Thin 40, Tilt 50, Blur 5 s, Spread 100, on noise):
  **0.273 %** (`verify_all.py`'s own worst case 0.282 %)

The load moves little with the settings: the work is the FFTs and a fixed pass over every bin,
plus one sine and cosine per partial. Busy material with many partials (a dense mix, noise)
costs a little more than a single instrument.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Prism
python3 tools/verify_all.py Prism
.venv/bin/python -I plugins/Prism/tests/check.py                      # every check, about 30 seconds
.venv/bin/python -I plugins/Prism/tests/check.py --only clicks,freeze --keep /tmp/prism
```

`tests/check.py` renders scenarios through `tools/render/render` and measures them. The bank,
recall, program-change and Dice checks use `tests/fx_host.cpp`, compiled on demand, which plays
a fixed input (a drum loop over a sustained Cmaj7 saw pad, 120 bpm), applies timed parameter
sets and program changes, and reads every parameter back. 47 checks, all passing:

| Check | Result |
|---|---|
| Latency | a click comes out 2560 samples late on both wet and dry; 2560 reported |
| Identity (Mix 100, Blur 10 ms, Drift 0, nothing else turned) | wet minus dry -63.9 (chord), -56.0 (drums), -66.4 (noise), -52.0 (pluck), -50.6 dB (sine) |
| Pitch, seven tones and intervals | within 0.02 Hz; the original tone -90.5 dB; anything else at most -48.7 dB |
| Shift, four tones and shifts | within 0.01 Hz; anything else at most -48.5 dB |
| Stretch ±50, ±100 on a harmonic tone | every partial within 0.26 Hz of `f (f / root)^e` |
| Thin, a 220 Hz saw | partials 2 and 8 against the fundamental: -6.0 / -18.1 dB at 0 (the saw), -20.7 / -76.9 dB at 100 |
| Tilt ±100 | slope change ±35 dB from 125 Hz to 8 kHz (six octaves at 6 dB); loudness within 0.5 dB on six inputs |
| Drift 0 / 50 / 200 ct | pitch deviation std 0 / 20.6 / 64.3 ct, max 0 / 37 / 147 ct |
| Blur 400 ms, 1 s, 4 s, 15 s | measured RT60 1.1, 1.0, 1.0 and 1.008 times Blur |
| Blur level vs dry, 10 ms..30 s, four inputs | -3.6..+2.9 dB |
| Freeze, chord, drums, noise, sine, held 10 s | level span while held at most 1.3 dB, hop-rate modulation -28 dB (drums) to -61 dB (sine); released into Blur 5 s, 20 to 22 dB down 2 s later |
| Freeze pressed in silence | captures the sound that arrives, held -4.3 dB from the input, span 0.26 dB |
| Blur Sync 1/4, 1/2, 1/1 | RT60 1.0, 0.998, 1.027 times the division |
| Retrig 1/4 at 120 and 90 bpm | every capture on the beat (8 of 8, 5 of 5) |
| Feedback 100 %, six extreme settings on noise and drums, 30 s | peaks -15.3..+1.5 dBFS, no NaN/Inf; the last 5 s at most +4.2 dB over seconds 2-7 (Swell's slow rise) |
| Clicks on moves of every control, sine and pad, and 12 program changes | worst 1 ms frame above 9 kHz 1.4x its neighbourhood; limit 4x |
| Detector controls: a 0.04 dB gain step and a one-sample -60 dBFS tick | seen at 31x and 184x, at the right instant |
| Spread 0 / 100 | mono in, side exactly 0 / L-R correlation 0.06 |
| Screen | loudest band is the 1 kHz tone's band (13); Viz Freeze reaches 1; Viz Level 0.78 |
| Program recall, all 65 dumped and set back by name | identical values, identical audio |
| Program 0 | named Init, equal to the defaults |
| Names | 65, longest 21 characters, seven contiguous blocks |
| Distinct | every pair at least 3 parameters apart |
| All 65 programs on the fixed input | no NaN/Inf, nothing silent, no DC; blocks 32 and 512 clean for Init and one per category |
| Bank loudness | median 1.8 dB under the input; every program within -0.3 / +0.5 dB of it (window 6 dB) |
| Dice, 8 rolls per mode | All -1.8..+0.1 dB vs Init, Sound -1.9..0.0, Motion -0.2..+0.1, Nudge -1.4..+0.2; each mode moves only its group; Output, Mix, Freeze and Dice Mode never move; 8 distinct patches per mode |
| 40 All rolls at Mix 100 | -3.9..+2.2 dB vs Init; peaks at most -1.59 dBFS (limit 0 dBFS) |
| A program change | keeps Dice Mode |
| A roll reaches the host | every changed parameter reported with its final value, at most 12 per 1/30 s tick |

`verify_all.py Prism`: validator 0 errors 0 warnings, host_sim clean at blocks 32, 128 and 512.

## Known limits

- **58 ms of latency.** Reported to the host, and wet and dry are aligned inside the plugin,
  but whether the MPC compensates an insert's reported latency has not been checked on the
  hardware. If it does not, a track through Prism plays 58 ms late against the others.
- A 2048-point frame is 46 ms long, so transients smear when the partials move: Pitch, Shift
  or Stretch on drums gives a soft pre-echo of up to 46 ms, the familiar phase-vocoder sound.
  At Init it does not happen, because live bins keep their own phases.
- The identity is close, not exact: -51 dB of error on a pure sine with nothing turned, from
  the phase-locking. It is far under the dry at Mix 50.
- Blur's loudness compensation is one fixed curve (3 dB per decade above 300 ms). Sustained
  material comes out up to 3.6 dB quieter than the dry at Blur 30 s, drums up to 2.9 dB louder.
- Tilt's loudness gain follows the sound over 250 ms, so a sudden change of material can be
  briefly louder or quieter while it catches up.
- Retrig follows the MPC's bar position while the transport plays; stopped, it counts from
  the tempo and is free-running.
- Tilt keeps the power, not the peaks: brightening drums sharpens their transients. On the test
  drum loop (peaking at -1.5 dBFS) at Init with Mix 100, Tilt +100 % peaks at +3.1 dBFS at the
  same loudness (+50 %: +1.2 dBFS), and with Blur at 333 ms Tilt +30 % already reaches +0.9 dBFS.
  Bring Output down when you tilt drums bright.
- Partials moved below 16 Hz or above 22 kHz are dropped, not folded.
- The plugin reports no tail length (Blur runs to 30 s, Freeze forever).
- CPU is measured on a desktop as a stand-in for the MPC (about 25 times faster); it has not
  been measured on an MPC.

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PpRs`, Knob FX mapping).
- `src/Prism.cpp`: parameters, programs, Dice, Retrig's tempo clock, the screen's bands.
- `src/prism_dsp.h`: the spectral engine (analysis, Blur, Freeze, the partials and their moves,
  Thin, Tilt, synthesis, the work spread over twelve slices a hop).
- `src/prism_fft.h`: a 2048-point real FFT, four lanes at a time (NEON on the MPC).
- `ui.json`: the fallback skin (SDK UI kit, two pages). The generated skin in `skins/` wins
  when present.
- `tests/check.py`: the checks above.
- `tests/fx_host.cpp`: a minimal host for the bank and Dice checks (fixed input, parameter
  dumps, timed sets and program changes, automation reports).

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands) and Peacock's shared
`peacock::Dice`, `peacock::VizValue` and `peacock::valueWithUnit` (MIT). The FFT and the
phase vocoder were written for this plugin. No third-party code beyond those.
