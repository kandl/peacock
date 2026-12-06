# Ripple

A spectral delay for Akai MPC standalone hardware, by Peacock.

Ripple splits every repeat into 24 bands and lets each band echo at its own time, so one hit
falls apart. **Tilt** turns it into a falling (or rising) streak of pitches, **Scatter** into a
seeded spray of sparks, **Steps** into an arpeggio of its own partials, each stripe one step of
the grid later. **Drift** sends every band's delay wandering on its own, so the pattern breathes
and never quite repeats. Each pass can **Climb** in pitch with its partials kept harmonic, lose
its highs or its lows (**Damping**), and **Smear** into a wash; **Freeze** holds what goes round.
The base delay is synced or free, and a band with no offset repeats exactly on the grid.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Ripple` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Add Ripple as an insert effect: it is listed under External Plugins.
- **MPC Sample**: Ripple also runs there as a Knob FX (firmware **v1.4.0 or later**; MIDI Config
  → Dev Enhancements (Beta) → Custom Plug-In Support; copy the folder to `VST2 Plugins` on the
  microSD card in SD Card Access mode). It appears at the bottom of the FX Select list.

Third-party plugins can crash the MPC. Save your project before trying a new plugin.

## Signal flow

Per channel:

```
u   = in + Feedback x clip(w)
v   = u through a delay line, read at Time - 29 ms
w   = inverse STFT of: Smear(Damping(Climb(band b of STFT(v), read o_b later)))
wet = ceiling(High Cut(Low Cut(w)))
out = (in + (wet - in) x Mix) x Output
```

Band b's n-th repeat lands at n (Time + o_b) after the input. The offset o_b is the pattern's
share of the base delay: `|Spread| x Time x f_b`, plus Drift's wander. With b from 0 (the sub)
to 23 (the air), f_b is `1 - b/23` for a falling Tilt (the lows later) and `b/23` rising, a
seeded hash per band for Scatter, and `(S - 1 - j) / S` for stripe j of S for Steps (j/S when
Spread is negative). A band with f_b = 0 sits on the base delay, which
is a plain delay line read to the sample, so synced repeats land on the grid however many times
they have gone round: 8 repeats of a click at 1/8 and 120 bpm within 0.000 ms of the grid at
blocks 32, 128 and 512, and at 1/4D and 93 bpm within 0.013 ms.

Every hop of 256 samples (5.8 ms) the loop's last 1024 samples are analysed, and each band reads
its spectrum from the frames of its own offset, two frames crossfaded with a linear phase shift
so the offset is exact to the sample and moves smoothly. Each band above 860 Hz echoes a click
within 0.31 ms of the formula. The seven bands from 130 to 860 Hz are 2 or 3 bins wide, and an
echo that narrow cannot be placed closer than a few ms (within 3.0 ms measured). The sub band
below 130 Hz is not measured.

### Latency

None. The STFT's 1280 samples (1024 for the frame, 256 for spreading its work over the next hop
so a 32-sample block never carries a whole frame) are taken out of the base delay instead of
added to the dry. That is why Time starts at 30 ms. The dry is never delayed, never touched: at
Mix 0 the output is the input bit for bit, at any setting.

### What bounds it

Feedback reaches a loop gain of 0.95 at 100 %, through a clip that is exactly linear below 0.6
and bends towards 1.0. The wet passes the set's ceiling (unity to 0.7, never past -1 dBFS)
before the mix; the dry does not. On white noise at Feedback 100 % with Damping, Smear, Climb,
Scatter at 30 ms and Steps at their extremes, every render stays finite, peaks at -1.00 dBFS at
most, does not grow over 12 s, and dies away once the input stops.

## Controls

| # | Control | Range | What it does |
|---|---|---|---|
| 0 | Output | -24..+12 dB | Level after the mix. |
| 1 | Mix | 0..100 % | Dry to wet. 0: the input untouched. |
| 2 | Sync | Off / On | Time from Division at the host tempo. |
| 3 | Time | 30..2000 ms | The base delay, free. A jump over 15 % crossfades (30 ms); less glides like tape. |
| 4 | Division | 1/64..2/1 | The base delay, synced (the set's 17 steps). |
| 5 | Shape | Tilt, Scatter, Steps | How each band's delay departs from the base. |
| 6 | Spread | -100..+100 % | How far, as a share of the base delay. + the lows come later (a falling streak), - the highs. |
| 7 | Steps | 2..16 | Steps: how many stripes. At Spread 100 % and synced, each stripe lands 1/Steps of the division later. |
| 8 | Seed | 1..99 | Scatter: which pattern of sparks. |
| 9 | Feedback | 0..100 % | How much goes round, up to a loop gain of 0.95. |
| 10 | Damping | -100..+100 % | + the highs fade faster on every pass (4 dB per octave above 800 Hz per pass at 100 %), - the lows (below 400 Hz). |
| 11 | Freeze | Off / On | Holds the pattern going round: input closed, loop gain 1, Damping, Smear and Climb out. Pressed in silence it waits for the first echo. |
| 12 | Climb | -12..+12 st | Every repeat moved in pitch, the partials kept harmonic: a shimmer that climbs or sinks a step per pass. |
| 13 | Smear | 0..100 % | Every repeat's phases turned at random by up to Smear x 180 degrees: crisp echoes to a wash. |
| 14 | Drift | 0..100 % | How far each band's delay wanders on its own: up to 8 ms + 10 % of the base delay. |
| 15 | Drift Rate | 0.02..5 Hz | How fast; each band at 0.6 to 1.4 times this. |
| 16 | Width | 0..100 % | The right channel's pattern moves to its own: the tilt mirrored, the steps reversed, another seed, its own drift and smear. 0: a mono input stays mono. |
| 17 | Low Cut | 20..1000 Hz | On the wet. |
| 18 | High Cut | 500..20000 Hz | On the wet. |
| 19-44 | Viz Level, Viz Freeze, Viz Echo 1-24 | read-only | The screen. |
| 45 | Dice | | Rolls a patch (see Dice). |
| 46 | Dice Mode | All, Sound, Motion, Nudge | What a roll touches. |

### Settings worth knowing

- Steps at Spread 100 % on a synced Time is the rhythmic one: stripes land on 1/32 notes at
  1/8 and Steps 4. Negative Spread turns the arpeggio upwards.
- Climb ±0.25 st with Feedback around 70 % is a slow, detuning spiral rather than a shimmer.
- Damping below 0 thins each pass: with a Low Cut on the wet, repeats turn to glass.
- Width 100 % puts a falling streak on one side against a rising one on the other.

## Knob FX (MPC Sample)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| Knobs | Time | Spread | Mix |
| SHIFT | Feedback | Shape | Climb |

Knob 1 is Division, labelled Time: Init is synced, and a knob on the free Time would do
nothing until Sync is turned off, which the MPC Sample has no knob for.

## Screen

Four pages in Q-Link groups of four: RIPPLE (Sync, Time, Division, Feedback · Shape, Spread,
Steps, Seed), COLOUR (Damping, Climb, Smear, Freeze · Drift, Drift Rate, Width), OUTPUT (Low Cut,
High Cut, Output) and DICE. Mix is a group of its own in the panel, on every page. Time dims
while Sync is on, Division while it is off. The panel is a field of 24 fine lines, lows at the
bottom: each carries a pulse placed where its band's echo lands (from the base delay at the left
to twice it at the right) that flares as that band comes round, so a falling Tilt draws a
diagonal, Steps a staircase and Scatter a spray, and with Drift on the pulses slide along their
lines at different speeds. A gate at the lines' left end closes as Freeze takes hold. `ui.json`
is a plain two-page fallback for when the generated skin is absent.

## Programs

**Init** is program 0, what a fresh Ripple loads: a falling Tilt at Spread 40 %, synced 1/8,
Feedback 45 %, Damping 20 %, Width 30 %, Mix 35 %, Drift and everything else off.

Then 72 programs in nine blocks of eight:

- **CHIRP**: Tilt streaks, falling and rising, short zips to long dives.
- **SCATTER**: seeded sparks, from glass rain on 1/16 to slow soft shards.
- **STEPS**: arpeggios of the sound's own partials, on the grid, up and down.
- **CLIMB**: octave and fifth shimmers, sinking stairs, slow detuned spirals.
- **SMEAR**: washes, fog, a tape ghost, underwater.
- **FREEZE**: "Ready" programs are set up to be frozen (press Freeze); "Waiting" ones load
  frozen and hold the first thing that comes round.
- **DRUM**: short and synced, the low end kept out of the loop: hat sparkle, snare chirp, a dub
  tilt.
- **DRIFT**: every band wandering, from breathing to seasick.
- **FX**: the far ends: a 30 ms laser comb, robot chatter, an endless fall.

Every program is Init's values with a few overrides; programs stop before the Viz parameters,
so they keep Dice Mode. On the check input (a drum loop over a held chord) the bank's median sits
3.0 dB under the input and every program within -1.4..+1.5 dB of it, with no level trims needed;
every peak is at -1 dBFS or under. A program change fades the wet out over 10 ms, empties the
loop and fades it back in; Mix and Output glide to the new values, so the dry never steps.

## Dice

- **Sound** rolls the pattern and the passes: Shape (each one in three), Spread -90..+90 %, Steps
  (2, 3, 4 twice, 6, 8 twice, 12, 16), Seed 1..99, Feedback 20..70 %, Damping -40..+70 % (0 a
  fifth of the time), Climb (0 seven times in fifteen, ±12, +7, ±5, ±0.25 st), Smear 0..70 % (0
  half the time).
- **Motion** rolls the time and the wander: Sync (On three in four), Division (1/16 to 1/2,
  1/8 and 1/4 twice), Time 120..900 ms log, Drift 0..70 % (0 a fifth of the time), Drift Rate
  0.05..2 Hz log, Width 0..100 %.
- **All** rolls both; **Nudge** moves each by a small step.
- Never rolled: Output, Mix, Freeze, Low Cut, High Cut, the Viz parameters, Dice and Dice Mode.
  A Sound or All roll that climbs keeps Feedback at 60 % or under.

Measured from Init, 8 rolls per mode: All -0.5..+0.5 dB, Sound -0.5..+0.8, Motion -0.4..+0.5,
Nudge -0.5..+0.9 against Init; 40 more All rolls at Mix 100 -3.2..+2.4 dB, peaks at most
-1.38 dBFS.

## CPU

Measured with the render harness on an M1 Max desktop, as a share of real time, while other
builds ran on the same machine (load average 6.5 to 8; medians of three runs). The budget on
this harness is 0.3 % for a typical program and 0.6 % for the worst case:

- Init: **0.19 %** (`verify_all.py`: 0.188 %)
- Costliest program: DRIFT Detuned Haze, **0.37 %**. Climb's vocoder is the expensive part. Any
  Climb other than 0 adds about 0.17 % (Init 0.19 %, Init with Climb +7 0.35 %).
- Worst settings found (Climb +12, Smear 100, Feedback 100, Drift 100 at 5 Hz, Width 100,
  Scatter at Spread 100, both cuts in): **0.38 %**; the same with a Seed change every 60 ms,
  so a pattern crossfade (every band read twice) never stops: **0.40 %**

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Ripple
python3 tools/verify_all.py Ripple
.venv/bin/python -I plugins/Ripple/tests/check.py                      # every check, a few minutes
.venv/bin/python -I plugins/Ripple/tests/check.py --only sync,freeze --keep /tmp/ripple
```

`tests/check.py` renders scenarios through `tools/render/render` and measures them. The bank,
recall, program-change and Dice checks use `tests/fx_host.cpp`, compiled on demand. 73 checks,
all passing:

| Check | Result |
|---|---|
| Sync: 8 repeats of a click, 1/8 at 120 bpm (blocks 32, 128, 512) and 1/4D at 93 bpm | worst 0.000 ms and 0.013 ms off the grid; each repeat 4.9 dB under the last at Feedback 60 % |
| Tilt ±40 %, +100 %: each band's echo against `T (1 + Spread f_b)` | within 0.19 ms above 860 Hz, 3.0 ms from 130 to 860 Hz |
| Steps 4 at +100 %, 3 at -100 %, 8 at +60 % | stripes in order, 62.5 / 83.3 / 18.75 ms apart as the formula says (measured 62.4..62.6, 83.33..83.36, 17.7..18.75); bands within 0.31 ms above 860 Hz |
| Scatter, seeds 1 and 2, against the hash | within 0.16 ms above 860 Hz; the other seed moves 22 of 23 bands by more than 5 ms |
| Climb +7, -5, ±12, +0.25 st on a 440 Hz sine | within 0.0001 cents; anything else at most -46 dB |
| Climb +7 and -5 on an 8-partial tone | every partial within 0.0001 cents of `f k 2^(st/12)` |
| Feedback 100 %, nine extreme settings on noise | finite, no DC, peaks at most -1.00 dBFS, growth at most 0.28 dB, -10.8..-218 dB once the noise stops |
| Freeze held 20 s on a drum loop (Init; Scatter with Drift, Smear and Climb; Tilt still) | level span 0.44 / 0.62 / 0.89 dB |
| Freeze closes the input | input leak -122 dB |
| Freeze released | -93 dB three seconds later |
| Freeze pressed in silence | catches the first echo, holds it within 0.96 dB |
| Mix 0, Init and every wet control at its extreme, blocks 32/128/512 | the input bit for bit |
| Width 0 / 100 on a mono input with Smear, Drift, Climb | side exactly 0 / L-R correlation 0.03 |
| Clicks: every continuous control jumped, every Shape, Steps, Seed, Sync, Division and Freeze change, blocks 32/128/512, sine and pad; 10 program changes | worst 1 ms frame above 9 kHz 2.1x its neighbourhood; limit 4x |
| Detector controls: a 0.1 dB gain step and a one-sample -60 dB tick | seen at 16.5x and 21.5x, at the right instant |
| Screen | pulses placed along the Tilt within one place of the formula; at most 8 reports per tick; Viz Freeze reaches 1 |
| Program recall, all 73 dumped and set back by name | identical values, identical audio |
| Program 0 | named Init, equal to the defaults |
| Names | 73, longest 24 characters, nine contiguous blocks |
| Distinct | every pair at least 2 parameters apart |
| All 73 programs on the fixed input | no NaN/Inf, nothing silent, no DC, peaks at -1 dBFS or under; blocks 32 and 512 clean for Init and one per category |
| Bank loudness | median 3.0 dB under the input; every program within -1.4 / +1.5 dB of it (window 6 dB) |
| Dice, 8 rolls per mode, Nudge from four programs outside the ranges, 40 All rolls | see Dice |
| A program change | keeps Dice Mode |
| A roll reaches the host | every changed parameter reported with its final value, at most 12 per 1/30 s tick |
| CPU | see CPU |

`verify_all.py Ripple`: validator 0 errors 0 warnings, host_sim clean at blocks 32, 128 and 512,
dry exact at Mix 0, latency 0; Init -3.1 LU and bank median -3.1 LU against the drum loop (the
set's effects: -1.3 / -1.5). `tools/rtcheck/rtcheck.py Ripple`: nothing allocated, locked or
waited on in `process()`.

## Known limits

- **Bass bands are coarse.** The 1024-point frame makes the bands below 860 Hz 2 or 3 bins wide.
  Their echoes are smeared over the 23 ms window and land within a few ms of where they should.
  A partial that straddles two bands with different delays splits into two copies.
- **Offsets stop at 2.95 s** at 44.1 kHz (2.71 s at 48 kHz). The spectral history holds 512
  frames. Time 2 s at Spread 100 % fits at 44.1 kHz. Synced 2/1 at Spread 100 % clamps its
  latest bands there.
- **Time starts at 30 ms**, the STFT's latency.
- A pure tone through bands at different delays picks up a hop-rate sideband. On a 1 kHz sine at
  Init, Mix 100, the worst spur is -45.9 dB (-38.3 dB at Drift 100 %). Smear adds its own
  hop-rate flutter on purpose.
- Feedback with Spread on loses a little per pass where bands split a partial, so the knob's
  loop gain is an upper bound. Freeze makes it up with a slow gain per band. With Drift on, a
  lone partial's frozen level still breathes by a few dB as two bands' delays wander apart and
  back. A loud frozen loop sits on the loop's clip, which squashes it a little.
- Width 100 % decorrelates the sides almost completely (L-R correlation 0.03). A mono fold-down
  of the wet loses some of it.
- Damping is bipolar (-100..+100 %), where the set's other Damping knobs run 0..100 %. Its
  negative half thins the lows instead.
- The plugin reports no tail length (Feedback runs on, Freeze forever).
- CPU is measured on a desktop as a stand-in for the MPC; it has not been measured on an MPC.
  Memory: about 8.5 MB per instance (8 s of delay line and 3 s of spectra per channel).

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PrPp`, Knob FX mapping).
- `src/Ripple.cpp`: parameters, programs, Dice, the screen's band frames.
- `src/ripple_dsp.h`: the engine (the delay line, the STFT, the band reads, Climb, Damping,
  Smear, Freeze and its level hold, the wet's cuts and ceiling, the work spread over eight slices
  a hop).
- `src/ripple_fft.h`: a 1024-point real FFT, four lanes at a time (NEON on the MPC), Prism's.
- `ui.json`: the fallback skin (SDK UI kit, two pages). The generated skin in `skins/` wins
  when present.
- `tests/check.py`: the checks above.
- `tests/fx_host.cpp`: a minimal host for the bank and Dice checks.

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands) and Peacock's shared
`peacock::Dice`, `peacock::VizValue` and `peacock::valueWithUnit` (MIT). The FFT is Prism's;
the band reads and the phase vocoder were written for this plugin. No third-party code beyond
those.
