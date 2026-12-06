# Helix

A spiral frequency shifter for Akai MPC standalone hardware, by Peacock.

Helix is one idea built out properly: a single-sideband frequency shifter sitting inside a
short feedback delay. Because every trip round the loop shifts the signal again, the loop's
resonances never stand still — they slide in one direction and never come back. Short delays
give **barber-pole sweeps** that rise or fall forever. Long delays give **echoes that climb**
a little further on every repeat. Turn Shift up to a few hundred Hz and the loop stops
sounding like pitch at all and rings like struck metal.

Shift is in Hz, not semitones, and that is the whole point: a fixed offset in Hz is
inharmonic, so there is no octave to come home to.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Helix` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Add Helix as an insert effect: it is listed under External Plugins.
- **MPC Sample**: Helix also runs there as a Knob FX (firmware **v1.4.0 or later**; MIDI Config
  → Dev Enhancements (Beta) → Custom Plug-In Support; copy the folder to `VST2 Plugins` on the
  microSD card in SD Card Access mode). It appears at the bottom of the FX Select list.

Third-party plugins can crash the MPC. Save your project before trying a new plugin.

## Signal flow

```
input ─┬─────────────────────────────────────────────────────────── dry ──┐
       │                                                                   ├─> mix ─> Output
       └─> + ─> [ single-sideband shift by Shift Hz ] ─┬─> 20 Hz HP ─> knee ─┴─ wet
           ^                                           │
           │                                          knee
           │                                           v
           └── Feedback × ── [ Delay ms ] <── tone ── DC blocker, top stop
```

The shifter splits the signal into two paths 90° apart (an IIR Hilbert pair) and multiplies
them by a quadrature oscillator:

```
Up:   out = I × cos(φ) − Q × sin(φ)      a tone at f leaves at f + Shift
Down: the oscillator runs backwards      a tone at f leaves at f − Shift
```

The wet signal has already been through the shifter once when it enters the delay, so with a
long Delay repeat *k* sits at `f + (k + 1) × Shift`, not `f + k × Shift`.

### Why it sweeps forever

Inside the loop the comb peaks sit one loop delay apart and drift at `Shift ÷ loop delay` Hz
per second, so they cross exactly one comb spacing every `1 ÷ Shift` seconds — and the pattern
after one spacing is the pattern it started from, one peak over. That is the barber-pole
illusion, and it is why nothing ever arrives.

The loop delay is a little longer than the Delay knob says, because the allpass chains have
group delay of their own: 0.40 ms averaged over 300 Hz–6 kHz, so Delay 6 ms measures 6.21 ms.

### What bounds it

Loop gain is at most 0.97, a soft knee bends anything above 0.7 towards that ceiling, and the
loop is band limited at *both* ends — a shifter marches content out of both of them. A 2 Hz DC
blocker catches what folds around zero; a fixed Chebyshev II low pass catches what would
otherwise reach Nyquist, fold back and pile up.

## Controls

| # | Control | Range | What it does |
|---|---|---|---|
| 0 | Output | -24..+12 dB | Master level |
| 1 | Mix | 0..100 % | Dry/wet |
| 2 | Sync | Off/On | On: one sweep per Division at the MPC tempo. Off: Shift sets it |
| 3 | Shift | 0.01..2000 Hz | How far the sideband moves. `1 ÷ Shift` is one sweep |
| 4 | Division | 1/64 .. 2/1 | Synced sweep rate (Sync On), default 1/1 |
| 5 | Direction | Up/Down | Which way the spiral turns |
| 6 | Feedback | 0..100 % | How many times round; 100 % is a loop gain of 0.97 |
| 7 | Delay | 0.5..1000 ms | The loop's length: short is a comb, long is echoes |
| 8 | Tone | -100..+100 % | Darker (−) or thinner (+) on every pass; 0 is transparent |
| 9 | Stereo | 0..100 % | Right channel's oscillator phase, up to 180° behind the left |
| 10 | Viz Phase | | Sweep phase, drives the skin's coil (display only) |
| 11 | Viz Level | | Wet peak (display only) |
| 12 | Dice | Off/On | Momentary: rolls a new patch (see Dice below) |
| 13 | Dice Mode | All/Sound/Motion/Nudge | What Dice rolls |

### Settings worth knowing

- **Shift under 1 Hz with Feedback 0** is a stereo detune: the two sides beat against each
  other at the shift rate and never settle.
- **Shift 0.1–2 Hz with Feedback 70–90 % and Delay under 20 ms** is the barber-pole.
- **Delay over 200 ms** turns the same mechanism into echoes that walk up or down the
  spectrum.
- **Stereo 50 %** puts the two channels in quadrature: their combs interleave, which is the
  widest the effect gets without the sides cancelling in mono. Stereo 100 % is antiphase —
  check your mono fold-down.
- **Down with Shift between about 20 and 200 Hz** moves whatever sits near Shift Hz to near
  0 Hz. A 20 Hz high pass on the output takes that rumble out (a tone landing on 5 Hz comes
  out 24 dB down), so what you hear is a kick losing its body, not your speakers pumping air.
  For big metallic shifts, Up keeps the low end; Down is at home under 12 Hz or above a few
  hundred.

## Knob FX (MPC Sample)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| Knobs | Shift | Feedbk | Mix |
| SHIFT | Delay | Dir | Tone |

## Programs

**Init** is program 0, what a fresh Helix loads: Mix 50 %, Shift 0.2 Hz Up, Feedback 60 %,
Delay 6 ms, Tone 0, Stereo 0, Sync Off. A plain barber-pole rise in mono with nothing else
engaged. (Earlier versions started at Feedback 70 % and Stereo 50 %: that sound is SWEEP
Endless Rise.)

80 programs in seven categories, each named with its category tag. The eight programs of
earlier versions keep their values: Endless Rise, Endless Fall and Down the Drain (SWEEP),
Slow Barber (SYNC), Spiral Echoes (ECHO), Metal Ring (METAL), Wide Detune (DETUNE) and Jet
Stream (JET).

- **SWEEP** (16), barber-pole rises and falls, free-running: Endless Rise, Endless Fall, Down
  the Drain, Glacial Rise, Glacial Fall, Rising Tide, Bright Ascent, Quick Rise, Quick Fall,
  Deep Spiral, Gentle Climb, Wide Barber, Mono Barber, Long Comb Rise, Tight Comb Fall, Phase
  Rise.
- **SYNC** (11), sweeps locked to the MPC tempo: Slow Barber, Bar Rise, Half Bar Fall, Beat
  Spin, Quarter Sink, Eighth Whirl, 16th Flutter, Triplet Twist, Dotted Drift, Two Bar Sink,
  Dotted Half Rise.
- **ECHO** (13), long loops whose repeats climb or fall: Spiral Echoes, Falling Echoes, Quarter
  Climb, Eighth Ladder, Dark Descent, Slapback Shift, Microtonal, Shimmer Steps, Sinking Dub,
  Long Spiral, Wide Climb, Ghost Repeats, Sparkle Trail.
- **METAL** (12), shifts of tens to thousands of Hz, rings and bells: Metal Ring, Bell Tower,
  Tin Can, Gong Bath, Robot Voice, Alien Radio, Steel Drum, Low Clank, Clang, Wire Harp,
  Shattered, Sonar.
- **DETUNE** (10), little or no feedback, width and beating: Wide Detune, Slow Beat, Chorus
  Shift, Phase Drift, Subtle Shimmer, Warm Wobble, Thick Double, Rotor, Gentle Phaser, Shifted
  Air.
- **JET** (8), the shortest loops at high feedback, flangers that never turn round: Jet Stream,
  Slow Flyover, Landing, Turbine, Afterburner, Wind Tunnel, Dive Bomb, Thin Jet.
- **FX** (9), the extremes: Infinite Riser, Bottomless Pit, Underwater, Telephone Ghost, Spin
  Cycle, Tape Haunt, Arcade Laser, Frozen Wind, Vortex.

On a drum loop over a sustained chord the bank sits within -1.5 and +3.4 dB of its median
level (the median is 1.6 dB under the input), so a program change is never a jump in level.

## Dice

Dice rolls a new patch from ranges chosen to sound like Helix at its best, never the knobs'
full travel. Dice Mode picks what a press rolls:

- **Sound**: Feedback 30–85 % (always audible, well under the loop's knee), Delay 1.5–40 ms
  (jet to short comb), Tone -50 to +40, Stereo 0–80 % (mono a quarter of the time).
- **Motion**: the sweep. Shift 0.05–4 Hz, Direction, Sync (on one time in three) and its
  Division, 1/8 to 2 bars.
- **All** rolls both; **Nudge** moves every rolled knob by a tenth of its range at most and
  changes a choice one time in five, so the patch varies rather than changes.
- **Never rolled**: Output, Mix, the Viz parameters, Dice and Dice Mode. Echo-length delays
  and metallic shifts stay with the programs. A program change leaves Dice Mode alone.

No roll needs correcting afterwards: the loop is bounded by its knee whatever Feedback and
Delay land on. Measured on the same drum-and-chord input, every roll sits within 2 dB of Init,
and 40 rolls at Mix 100 within 6.2 dB.

## CPU

Measured with the render harness on a desktop CPU, as a share of real time. The project's
budget on this harness is 0.3 % for a typical program and 0.6 % for the worst case, its
stand-in for 8 % and 15 % of an MPC Live II core:

- Init: **0.20 %**
- All 80 programs: 0.20–0.23 % (one run beside other builds measured 0.36 % for one program)
- Worst combination found (Mix 100, Feedback 100, Shift 2000 Hz, Delay 0.5 ms, Tone -100,
  Stereo 100): **0.19 %**

The load barely moves with the settings, because the engine is the same work every sample
whatever the knobs say: two seven-section allpass chains, one complex rotation and one delay
read per channel.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Helix
python3 tools/verify_all.py Helix
.venv/bin/python -I plugins/Helix/tests/check.py                      # every check, about 25 seconds
.venv/bin/python -I plugins/Helix/tests/check.py --only clicks,image --keep /tmp/helix
```

`tests/check.py` renders scenarios through `tools/render/render` and measures them. The bank
and Dice checks use `tests/fx_host.cpp`, compiled on demand, which plays a fixed input (a drum
loop over a sustained Cmaj7 pad, 8 s at 120 bpm) and reads every parameter back. The sound
checks were written against the defaults before Init (Feedback 70 %, Stereo 50 %) and set
those by name. 51 checks, all passing; the results behind them:

| Check | Result |
|---|---|
| Image sideband, Shift 100 Hz Up, tones 100 Hz..10 kHz | worst -62.2 dB, best -82.8 dB; frequency placement within 0.15 Hz |
| Image sideband, Down, 220 Hz..10 kHz | worst -61.0 dB, best -72.6 dB; within 0.16 Hz |
| Image at the band edges | -73.8 dB at 40 Hz, -66.1 dB at 15 kHz |
| Down 100 Hz: 105 Hz in lands on 5 Hz, 140 Hz on 40 Hz, against 300 Hz landing on 200 Hz | 5 Hz at -23.8 dB, 40 Hz at +0.2 dB |
| Image with a 1500 Hz shift (1 kHz in, 2.5 kHz out) | -65.1 dB |
| Feedback 100 %, 30 s of noise, at seven settings (flat, dark, thin, 0.5 ms, 1000 ms, 900 Hz shift, Down) | peaks -0.3 to -4.1 dBFS, no NaN/Inf, \|DC\| < 8e-5, level settled to within 0.17 dB over the last 10 s, sub-20 Hz energy at most -46 dBFS |
| Feedback 100 %, input removed after 2 s | -64 dB at 3-5 s, silent by 25 s: it decays |
| Sync 1/1 at 120 bpm | 2.000 s sweep period (want 2) |
| Sync 1/2 at 120 bpm, 1/1 at 90 bpm | 1.000 s (want 1), 2.644 s (want 2.667) |
| Comb drift ÷ comb spacing, Sync 1/1 | 0.4996 sweeps per second against Shift 0.5 Hz; comb spacing 161 Hz = a 6.21 ms loop |
| Barber-pole, Endless Rise and Endless Fall, 20 s | 0.196 and -0.196 spacings per second against ±0.2; all 39 windows drift the same way |
| Echoes climb, 25 Hz shift, 375 ms delay | repeats at 1024.8, 1050.1, 1075.0, 1099.9 Hz; error at most 0.15 Hz |
| Clicks on Shift moves, Sync toggles, Division jumps and a Direction flip (sine and pad) | worst 1 ms frame above 9 kHz is 1.9x its neighbourhood; limit 4x |
| Clicks on Delay moves across the whole range, including 1000 ms → 6 ms | nothing detectable (0.0x) on either source |
| Clicks on Feedback, Tone, Stereo and Mix moves | worst 1.9x (sine), 2.4x (pad) |
| Clicks with nothing touched: Endless Rise, Metal Ring, Jet Stream | nothing detectable (0.0x) |
| Detector control: a 0.04 dB gain step and a one-sample -66 dBFS tick, injected | seen at 7.3x and 10.5x, both at the right instant |
| Stereo 0 / 50 / 100 | L/R correlation 1.000 / 0.000 / -1.000, balance within 5e-9 dB |
| Program recall, all 80 programs, dumped and set back by name | identical values, identical audio (max sample difference 0) |
| Program 0 | named Init, equal to the defaults |
| The eight earlier programs | values unchanged |
| Names | 80, longest 21 characters, seven contiguous category blocks |
| Distinct | every pair at least 2 parameters apart, except Endless Rise / Endless Fall, which earlier versions shipped one Direction apart |
| All 80 programs on the fixed input, block 128 | no NaN/Inf, peaks under 0 dBFS, nothing silent, no DC, the band under 8 Hz at least 24.5 dB under each program's level (limit 20) |
| Bank loudness | median 1.6 dB under the input; every program within -1.5 / +3.4 dB of it (window 9 dB) |
| Init and one program per category at blocks 32 and 512 | all clean |
| Dice, 8 rolls per mode from Init | All -1.2..+1.8 dB vs Init, Sound -0.9..+1.6, Motion -0.7..-0.2, Nudge -0.6..+0.3; peaks at most -1.4 dBFS; each mode moves only its group; Output, Mix and Dice Mode never move; Dice springs back; 8 distinct patches per mode |
| Nudge | largest knob step 0.054 from Init, 0.071 from four programs outside the Dice's ranges (limit 0.25) |
| 40 All rolls at Mix 100 | +2.0..+6.2 dB vs Init, peaks at most -0.3 dBFS |
| A program change | keeps Dice Mode |
| A roll reaches the host | every changed parameter reported with its final value, 9 in one 1/30 s tick (limit 12) |

`verify_all.py Helix`: validator 0 errors 0 warnings, host_sim clean at blocks 32, 128 and 512.

### A note on the click detector

The detector compares each 1 ms frame of the output above 9 kHz against the 90th percentile of
the frames within ±250 ms. It uses a high percentile of a long window rather than a local
median because a click is one frame in five hundred, which cannot move a percentile, whereas
the loop has a noise floor of its own that recurs on every pass: at high feedback the recursive
filters' float32 rounding error circulates and comes back once per loop delay. That floor sits
around -93 dBFS and the waveform through it is smooth to the sample, but against a local median
it looked exactly like a click. The two injected controls in the table exist so that a run
proves the detector can still see a real one.

## Known limits

- The image sideband is about -62 dB at worst, not inaudible. On a sustained pure tone with a
  large shift you can hear it as a faint second tone moving the other way. Fixing it further
  means more allpass sections for a part of the sound almost nothing reveals.
- The allpass chains add group delay to the loop, so the comb spacing is set by Delay plus
  about 0.4 ms. At Delay 0.5 ms the loop is nearly twice as long as the knob says. The
  knob is still monotonic and smooth; it is just not a calibrated millisecond at the very
  bottom of its range.
- Delay moves bigger than 15 % jump and crossfade over 30 ms instead of gliding. Smaller moves
  glide and bend the pitch a little, like tape. A continuous glide across the whole range
  would drag the read head through the buffer at several times playback speed, which clicks.
- At Feedback 100 % with Tone at -100 % the loop holds about -39 dBFS of energy below 20 Hz.
  It is stable, not accumulating, and it is the 2 Hz DC blocker's corner letting through what
  the loop's low pass has concentrated down there. The output's 20 Hz high pass leaves -46 dBFS
  of it. Moving the loop's corner to 4 Hz would cost four times the bass decay, which is the
  wrong trade for a delay effect.
- Sync follows the host tempo, but not the host's transport position: the sweep is free-running
  and does not re-align to the bar.
- The plugin reports no tail length to the host (it depends on Feedback).

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PhLx`, Knob FX mapping).
- `src/Helix.cpp`: parameters, programs and the per-sample signal flow.
- `src/helix_dsp.h`: the Hilbert pair and its fitted coefficients, the quadrature oscillator,
  the delay ring and its glide/crossfade, and the loop's tone, DC blocker and top stop.
- `ui.json`: the fallback skin (SDK UI kit, one page). The generated skin in `skins/` wins
  when present.
- `tests/check.py`: the sound checks above.
- `tests/fx_host.cpp`: a minimal host for the bank and Dice checks (fixed input, parameter
  dumps, timed sets and program changes, automation reports).

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands) and Peacock's shared
`peacock::VizValue` and `peacock::valueWithUnit` (MIT). The Hilbert pair's coefficients were
fitted for this plugin rather than taken from anywhere. No third-party code beyond those.
