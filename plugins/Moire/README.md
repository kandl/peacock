# Moire

A phaser and flanger for Akai MPC standalone hardware, by Peacock.

Moire is four ways of letting a sound interfere with itself, on one set of knobs. A **Phaser**
of one to eight notches placed by a chain of allpasses; a **Flanger** whose comb comes from a
delay a fraction of a millisecond to 20 ms long; a through-zero **Tape** flange, two heads where
the moving one passes the fixed one and the comb falls out of the sky; and **Barber**, three
phasers a third of a cycle apart on one endless climb, so the notches rise forever without ever
coming back down.

Three things move the sweep, and they add: an **LFO** free or locked to the bar, an **envelope
follower** that pushes the notches with every hit or pulls them down, and a slow random
**drift** with a **wobble** on top of it. Nothing in Moire repeats exactly unless you ask it to:
turn Drift off and two passes of the same bar land within a sixtieth of an octave of each other,
turn it to 70 % and they are nearly half an octave apart. A fresh Moire loads with 15 %.

It is built for the phaser that sits under an electric piano and never quite settles, the
flange that pulls a break through zero, and the climb that has no top.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Moire` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Add Moire as an insert effect: it is listed under External Plugins.
- **MPC Sample**: Moire also runs there as a Knob FX (firmware **v1.4.0 or later**; MIDI Config
  → Dev Enhancements (Beta) → Custom Plug-In Support; copy the folder to `VST2 Plugins` on the
  microSD card in SD Card Access mode). It appears at the bottom of the FX Select list.

Third-party plugins can crash the MPC. Save your project before trying a new plugin.

## Signal flow

```
loop in       dry + Feedback × soft clip(high pass 25 Hz of the last wet)
Phaser        2n allpasses in series, n = Notches; the odd pair's phase makes the notch
Flanger       one moving head of the delay line
Tape          0.5 × (fixed head at a whole sample − moving head), the two passing each other
Barber        three phasers on one climb, windowed sin² and scaled by 1/1.5: gains add to 1
wet           soft clip(Tone tilt of the mode's output), and the mode's weight fades over 30 ms
out           (dry + (wet − dry) × Mix) × Output, no latency

sweep (oct)   Depth × LFO  +  Env>Sweep × follower  +  0.6 × Drift × wander  +  Wobble × wow
Phaser        Centre + 1.25 oct × sweep        each notch pair offset by Spread, up to ±1.5 oct
Flanger       Delay × 2^(1.2 × sweep)          Spread puts the two sides' delays ±25 % apart
Tape          fixed × (1 + sweep)              the comb's first notch is sr / 2|moving − fixed|
Barber        Centre + 0.5 × (env + drift), plus the climb: 2 + 3 × Depth octaves per cycle
```

Everything above the sweep line runs per sample; everything below it runs once every 32 samples
and glides across them. Each control has its own time constant (the notch count 80 ms, Stereo
and Sensitivity 50 ms, Spread 40 ms, Feedback 30 ms, the rest 20 to 25 ms) through two
one-poles in series, so a glide starts from rest. Within a control tick every ramp rides **one shared S-curve**, which is
what makes the whole sweep C1 across a tick boundary rather than merely continuous: halving the
tick length used to take 7 dB off the residue above 9 kHz, and with the shared curve there is
nothing left for it to take.

### Where the notches are

A pair of first-order allpasses is a notch where the chain's total phase reaches an odd multiple
of π, and in a digital chain that is not simply the corner frequency. With 2N allpasses all
tuned to `fc` the notches sit at

```
f(k) = (sr / π) · atan( tan(π fc / sr) · tan((2k+1) π / 2N) ),   k = 0 .. N-1
```

so eight notches at a Centre of 400 Hz land at 39, 121, 214, 328, 487, 748, 1315 and 3954 Hz:
bunched below the corner and one thrown far above it. Moire places them from that formula, and
the test suite measures where they actually are — within **0.13 to 1.5 %** at 1, 2, 4 and 8
notches over three centres. One notch is the deepest (-47 to -65 dB), eight the shallowest
(-22 to -38 dB), because the chain shares its phase out among them.

**Notches** is a knob, not a switch. The output is a crossfade between the tap after `2(lo+1)`
allpasses and the tap two stages later, and the pair it lands between is worked out **per
sample** rather than per tick. That matters more than it sounds: a fade of 1 at one pair is the
very same filter as a fade of 0 at the next, so the crossing is continuous if and only if it
happens at the exact sample where the fade reaches its end. Choosing once a tick misses that
sample by up to a tick's travel, and the leftover was a click per pair crossed — eight notches
down to one firing seven of them, 26 dB under a 220 Hz sine. Read per sample there is no step
left to shrink.

**Spread** fans the pairs apart in frequency instead of stacking them: the outer pair moves up
to 1.5 octaves, which widens the notch pattern's span from 4.6 to 5.4 octaves and pulls the
lowest notch down and the highest up. With one notch there is nothing to fan, so Spread scales
in as the second notch arrives.

### The comb and the heads

The Flanger's comb has its first notch at `1 / 2d` and the rest at odd multiples of it: at 1 ms
that is 500 Hz every 1000 Hz, at 8 ms 62.5 Hz every 125 Hz — measured within **1.2 %**, 8 to 64
notches across the band. The delay line is read with 4-point Hermite interpolation.

**Tape** is the through-zero case and the reason the mode exists. The fixed head reads at a whole
number of samples, where the interpolator is exact; the moving head reads at `fixed × (1 +
sweep)` and the wet is half their difference. When the sweep passes zero the two heads coincide
and the difference is a true null, not a notch pattern: measured **-55.9 dB** at the pass, which
is 45 dB below the input's own quietest moment. Past the pass the comb comes back inverted, which
is the sound of two machines sliding past each other rather than of a delay sweeping.

A head has mass. A head may travel at most **0.3 of a sample per sample** of tape, and that one
limit is what separates a sweep from a splice: the fastest sweep the knobs allow (20 Hz at Depth
100) moves the head 0.22 of a sample per sample and passes untouched, while a square LFO's edge
wants 0.93 and comes out as a glide of about 20 ms. Without the limit a jumping shape at Depth 60
on a 3 ms delay asks for 86 samples of travel in 6 ms, and that measured 37 dB above the same
depth and rate on a sine. Tape's *fixed* head has the same limit, because the Delay knob steps it
a whole sample at a time and a whole sample is a splice; since the limit does nothing once the
knob stops, the head still comes to rest exactly on the sample it needs, and the null is
unchanged.

### Barber

Three phaser voices ride one log ramp, a third of a cycle apart, each windowed by sin². Those
three windows sum to 1.5 at every point of the climb, so scaled by 1/1.5 the gains add to exactly
1 and no voice's arrival or departure changes the level. Each voice climbs `2 + 3 × Depth`
octaves per cycle and restarts at the bottom while its window is closed, so the notches rise and
never descend — Shepard's trick, run on a phaser. **Saw Dn** as the Shape turns the climb into a
fall. The LFO's *value* does not reach Barber's corner frequency at all (the climb is on its
phase); the follower and drift still do, at half weight.

### Follower, drift and wobble

The follower takes the peak of the louder side with **Attack** and **Release**, in dB, over a
36 dB window whose top sits at `-48 × Sensitivity` dBFS: at 50 % a signal at -24 dBFS pushes it
fully. Positive **Env>Sweep** opens the sweep with the input, negative closes it; at ±100 % a
drum hit moves the notches 1.1 octaves. **Drift** is the shared analog core's slow random wander,
one lane per channel, at **Drift Rate**. **Wobble** is a sine at **Wobble Rate** with a fifth of
the drift mixed in: 0.12 octave on the notches, ±25 % on a delay head — tape speed rather than
tape position.

**Stereo** offsets the right LFO by up to half a cycle. **Feedback** is signed: positive
sharpens the peaks between the notches, negative moves the whole comb half a space. The loop
reaches 0.85 at the knob's end, runs through a 25 Hz high pass so nothing walks off into DC, and
reads the wet *after* the soft clipper, so no setting can run away: at Feedback 0, 50, 80 and
100 % on noise the output peaks at -3.1, -2.3, -0.8 and -0.3 dBFS, and after the input stops
every mode decays 220 dB and more.

**Tone** tilts the wet only: negative dulls the repeats, positive thins them. It is in the
feedback path, so it compounds — which is how a comb comes out sounding worn rather than merely
filtered.

## Controls

| # | Control | Range | What it does |
|---|---|---|---|
| 0 | Output | -24..+12 dB | Master level |
| 1 | Mix | 0..100 % | Dry/wet; 50 % is the classic full-depth notch |
| 2 | Mode | Phaser/Flanger/Tape/Barber | What interferes with what (see Signal flow); fades over 30 ms |
| 3 | Notches | 1..8 | Phaser and Barber: allpass pairs. A knob, crossfaded per sample |
| 4 | Centre | 60..6000 Hz | Phaser and Barber: where the notch pattern sits, before the sweep |
| 5 | Delay | 0.1..20 ms | Flanger and Tape: the head's distance; 0.3 ms is a jet, 12 ms a double |
| 6 | Feedback | -100..+100 % | Signed, up to 0.85 of the loop, high-passed at 25 Hz and clipped |
| 7 | Spread | 0..100 % | Phaser: fans the pairs up to ±1.5 oct. Delays: the two sides ±25 % apart |
| 8 | Depth | 0..100 % | The LFO's reach: 1.25 oct of notches, 1.2 oct of delay, 2–5 oct of climb |
| 9 | Sync | Off/On | On: Division at the MPC tempo, locked to the bar |
| 10 | Rate | 0.01..20 Hz | The free LFO; default 0.15 Hz |
| 11 | Division | 1/64..2/1 | 17 steps with triplets and dots; default 1/1 |
| 12 | Shape | Sine, Triangle, Saw Up, Saw Dn, Square, S&H, Drift | Saw Dn reverses Barber's climb |
| 13 | Stereo | 0..100 % | Right LFO offset, up to half a cycle |
| 14 | Attack | 0.5..200 ms | Follower attack |
| 15 | Release | 10..3000 ms | Follower release |
| 16 | Sensitivity | 0..100 % | Top of the 36 dB window: `-48 × Sens` dBFS |
| 17 | Env>Sweep | -100..+100 % | Follower into the sweep; negative ducks it |
| 18 | Drift | 0..100 % | The slow random wander's reach |
| 19 | Drift Rate | 0.02..5 Hz | How fast it wanders |
| 20 | Wobble | 0..100 % | Tape speed: 0.12 oct of notches, ±25 % of delay |
| 21 | Wobble Rate | 0.05..8 Hz | Its rate; a sine with a fifth of the drift mixed in |
| 22 | Tone | -100..+100 % | Tilts the wet, inside the feedback loop |
| 23–28 | Viz Sweep L / Sweep R / LFO / Env / Fringe / Level | 0..1 | Read-only, written by the plugin for the skin |
| 29 | Dice | Off/On | Momentary: rolls a patch, springs back |
| 30 | Dice Mode | All/Sound/Motion/Nudge | What a roll touches |

## Knob FX (MPC Sample)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| Knobs | Depth | Rate | Mix |
| SHIFT | Feedback | Mode | Centre |

## Programs

**Init** is program 0, what a fresh Moire loads: a 4-notch Phaser at 400 Hz, Mix 50 %, Feedback
40 %, a 0.15 Hz sine at Depth 60 (0.75 octave each way), Spread 25 %, Stereo 35 % and Drift 15 %
— a slow phaser that never quite repeats itself.

72 programs in nine categories of eight, each named with its category tag:

- **PHASE**, the slow ones that sit under an electric piano, a pad or a whole mix: Slow Keys,
  Four Holes, Deep Eight, Glass Sheet, Hollow Keys, Wide Vintage, Breathing Pad, Still Air.
- **FLANGE**, the comb from soft doubling to metal: Soft Double, Classic, Metal Comb, Negative,
  Wide Sweep, Chorus Edge, Bar Sweep, Drum Jet.
- **TAPE**, the two heads and the hole where they pass: Through Zero, Slow Pass, Break Flange,
  Two Machines, Bar Zero, Worn Reel, Half Speed, Drum Suck.
- **JET**, the shortest combs at the highest feedback: Jet Stream, Afterburner, Dive, Climb, Ring
  Phase, Hollow Tube, Snare Zip, Sync Whip.
- **BARBER**, the climb that never comes back: Endless Rise, Endless Fall, Glacial Climb, Bar
  Pole, Fast Spin, Deep Shepard, Sinking Keys, Wide Pole.
- **ENV**, the playing moving the sweep: Snare Phase, Duck Sweep, Kick Flange, Breath Phase, Pump
  Tape, Vocal Wash, Hat Zip, Slow Swell.
- **DRIFT**, no LFO worth the name, only the wander: Unsteady Keys, Two Tapes, Lost Phase,
  Wandering Comb, Sea Sick, Sand Phase, Stepped Sweep, Cold Room.
- **LOFI**, worn, narrow, dulled: Dusty Tape, Thin Phase, Radio Comb, Warped Vinyl, Dark Phase,
  Cassette Flange, Narrow Jet, Tired Motor.
- **FX**, the far ends of the knobs: Sheet Metal, Zero Hole, Phase Siren, Grid Lock, Underwater,
  Infinite Hole, Shivered Glass, Reverse Suck.

On a drum loop over a sustained chord the bank's median level sits 3.4 dB under the input and
every program lands within -4.3 and +5.4 dB of that median, so a program change is never a jump.
The programs that keep a narrow comb or a deep null carry Output up (Radio Comb +1, Zero Hole
+1.5) and the loud short-delay jets carry it down (Sync Whip -3, Jet Stream -2.5, Underwater and
Phase Siren -2). Every program peaks at **-1 dBFS or less** on that input.

## Dice

Dice rolls a new patch from ranges chosen to sound like Moire at its best, never the knobs' full
travel. Dice Mode picks what a press rolls:

- **Sound**, what the interference is: Mode (Phaser three times in eight, Flanger and Tape twice
  each, Barber once), Notches 2–8, Centre 120 Hz–2.2 kHz (the musical half of the dial), Delay
  0.3–12 ms, Feedback ±80 % (0 fifteen times in a hundred), Spread 0–80 % (0 a quarter of the
  time), Tone -55..+40 % (0 three times in ten).
- **Motion**, what moves it: Sync (on one time in three), Rate 0.03–3 Hz, Division 1/8 to 2/1
  (bars favoured), Shape (Sine then Triangle and Drift favoured), Depth 25–100 %, Stereo 0–90 %,
  the follower's Attack 2–80 ms, Release 60–1200 ms, Sensitivity 30–80 % and Env>Sweep ±70 %
  (0 nearly half the time), Drift 0–70 % at 0.05–1.2 Hz, Wobble 0–60 % at 0.1–3 Hz.
- **All** rolls both; **Nudge** moves every rolled knob by a tenth of its range at most and
  changes a choice one time in five, so the patch varies rather than changes.
- **Never rolled**: Output, Mix, the Viz parameters, Dice and Dice Mode. A program change leaves
  Dice Mode alone.

Two fix-ups are applied after a roll, and only to what the roll touched. A rolled **Tape** keeps
its Delay under 8 ms, because a long fixed head under a deep sweep reaches delays where the comb
is an echo rather than a comb; a rolled **Barber** keeps its Centre under 600 Hz, so the climb
has somewhere to climb. Everything else is bounded by the soft clipper wherever it lands.

Measured on the drum-and-chord input, Sound rolls land -1.7..+0.4 dB from Init, Motion
-0.3..+0.2, Nudge -2.0..+0.3, All -1.8..+0.6, peaks at most -3.1 dBFS. Moire colours rather than
removes, so the spread is narrow by design: no roll empties a mix.

## CPU

Measured with the render harness on a desktop CPU, as a share of real time. The project's budget
on this harness is 0.3 % for a typical program and 0.6 % for the worst case, its stand-in for
8 % and 15 % of an MPC Live II core:

- Init: **0.237 %**
- Heaviest program (JET Ring Phase, 8 notches at Feedback 92 %): **0.367 %**
- Worst settings found (Barber, 8 notches, Feedback 100, Depth 100, Spread 100, Drift 100,
  Wobble 100, Env>Sweep 100, Tone -80): **0.387 %**
- The same corner in Tape: **0.253 %**

Each figure is the median of three runs. The Phaser's chain and Barber's three voices are the
four lanes of one vector, so Barber costs what the Phaser does plus its windows. The chain runs
only the stages the notch count asks for, and the pair past the tap runs **only while the count
is moving** — standing still there is nothing about to come into use, and leaving it out takes a
quarter off the cost of the chain (0.298 % to 0.237 % at Init). The delay heads are read only
while the Flanger or Tape weight is above zero, which is why the Tape corner is cheaper than the
Barber one.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Moire
python3 tools/verify_all.py Moire
.venv/bin/python -I plugins/Moire/tests/check.py                      # every check, about 3 minutes
.venv/bin/python -I plugins/Moire/tests/check.py --only clicks,tape --keep /tmp/moire
```

`tests/check.py` renders scenarios through `tools/render/render` and measures them. The bank,
Dice and level checks use `tests/fx_host.cpp`, compiled on demand, which plays a fixed input (a
drum loop over a sustained chord at 120 bpm) and reads every parameter back. **96 checks, all
passing**; the results behind them:

| Check | Result |
|---|---|
| Notch frequencies against the allpass formula, 1/2/4/8 notches at Centre 200, 400, 1200 Hz | within 0.13–1.46 %, none missing; deepest notch -65 dB (1 at 1200 Hz), shallowest -22 dB (8 at 200 Hz) |
| Spread 0 → 100 at 4 notches | the pattern fans monotonically, 4.63 → 5.38 octaves of span; lowest notch 81 → 62 Hz, highest 1999 → 2583 Hz |
| Flanger comb at 1, 3 and 8 ms | first notch and spacing within 0.13 / 0.94 / 1.21 %, 8 / 24 / 64 notches found |
| Tape through zero, 0.05 and 0.25 Hz | null -55.9 dB, 45.1 dB below the input's own dip; the passes counted (1 and 6) match the rate |
| Tape at Mix 50 | the dry survives the pass: deepest dip -3.0 dB |
| Barber, Saw Up and Saw Dn | always one way, 5 wraps in 5 cycles, the ruler's span 0.50 |
| Sync 1/4, 1/1 and 2/1 at 120 bpm, blocks 32/128/512 | period within 0.012–0.14 % at every block size |
| Env>Sweep ±100 on drum bursts | the sweep moves 1.125 octaves either way |
| Drift 0 vs 70, two passes a cycle apart | 0.015 octave apart at 0, 0.40 at 70 |
| Feedback ±100 in every mode, plus the 8-notch 0.1 ms corner, 20 s of noise | peaks -0.3..-3.3 dBFS, no DC, envelope growth under 0.3 dB over 11 s, decay 222–230 dB after the input stops |
| Feedback 0 / 50 / 80 / 100 on noise | peaks -3.1 / -2.3 / -0.8 / -0.3 dBFS: a 2.8 dB rise across the whole knob |
| Clicks on every sweep control, on a sine and on a pad, blocks 32/128/512 | worst 1.96x; limit 4x |
| Clicks on every Mode switch | nothing detectable (0.0x), -117 dB re RMS |
| Clicks across program changes through every category | worst 1.46x |
| The delay head's residue: a square at 0.5 Hz against a sine at 12 Hz, both modes | within 0.7 dB of each other and under the -50 dB floor; a slow sine -94 dB. The leftover is the interpolator at the head's speed, not a splice |
| Delay sweeps at every block size, both modes | worst 3.38x, level -59 dB re RMS |
| Detector control: a 0.1 dB gain step and a one-sample 1e-3 tick, injected | seen at 8.6x and 20.1x, both at the right instant |
| Viz against the engine | Sweep L 0.434 where the arithmetic says 0.434; the two sides 0.15 apart under Stereo, all six inside 0..1 |
| Program recall, all 73, dumped and set back by name | identical values, identical audio (max sample difference 0) |
| Program 0 | named Init, equal to the defaults |
| Names | 73, longest 20 characters, nine contiguous category blocks of eight |
| Distinct | every pair at least 3 parameters apart |
| All 73 programs on the fixed input | no NaN/Inf, nothing silent, no DC; every peak under -1 dBFS |
| Bank loudness | median 3.4 dB under the input; every program within -4.3 / +5.4 dB of it |
| Init and one program per category at blocks 32 and 512 | all clean |
| Dice, 8 rolls per mode from Init | each mode moves only its group (Sound 5–7 knobs, Motion 11–14, All 16–19); Output, Mix and Dice Mode never move; Dice springs back; 8 distinct patches per mode; peaks at most -3.1 dBFS |
| Nudge | largest step 0.078 of a knob from Init, 0.153 from a program (limit 0.25) |
| A roll reaches the host | every changed parameter reported with its final value, at most 12 per 1/30 s tick |
| CPU | see above |

`verify_all.py Moire`: validator 0 errors 0 warnings, host_sim clean at blocks 32, 128 and 512,
every program finite, under 0 dBFS, no DC.

The click detector is Helix's (see its README): each 1 ms frame of the output above 9 kHz against
the median of the frames within ±40 ms, with frames below -70 dB re RMS gated out. The scenes
sweep every control under a sine and under a soft chord, where a step would show.

## Known limits

- **A square or S&H LFO on a delay is a glide, not a jump.** The head's speed limit turns an edge
  into about 20 ms of travel. That is deliberate — the alternative is a splice — but it means
  Grid Lock and the other stepped delay patches sound like a fast sweep rather than a switch. The
  Phaser and Barber have no head and do step (rounded by two 3 ms poles).
- **Eight notches are shallow notches.** The chain shares its phase out, so one notch reaches
  -47..-65 dB and eight reach -22..-38 dB. Depth of notch and number of notches are the same
  knob seen twice.
- **Tape's comb is not the Flanger's comb.** Its first notch is set by the *difference* between
  the heads, so near the pass the comb leaves the top of the band entirely and the mode is a
  null rather than a comb. A long Delay under a deep sweep reaches delays where it is an echo;
  Dice keeps a rolled Tape under 8 ms, the programs under 12.
- **Barber ignores the LFO's value, not its shape.** The climb runs on the LFO's phase, so Rate,
  Division and Sync set its speed and Saw Dn reverses it, but Sine, Triangle, Square and S&H all
  climb the same way. Depth sets how many octaves (2 to 5), not how fast.
- **The notch count's glide is audible as a glide.** 80 ms per step, so a sweep from 8 notches to
  1 takes about a fifth of a second to arrive. Shorter was measurably noisier (40 ms puts the
  residue at -56 dB under a 220 Hz sine, 80 ms under -64 dB).
- **The stages stop at 11.6 kHz and 20 Hz**, whatever Centre, Spread and the sweep ask for, and a
  delay head stops at 4 samples.
- **Tail length is not reported** (`tailSamples` 0): at Feedback 100 % the comb rings for as long
  as the knob says.
- **No latency.** The wet's delay is inside the wet, so Mix never combs the dry against itself.

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PmOi`, Knob FX mapping).
- `src/Moire.cpp`: parameters, programs, Dice, the control tick (LFO, follower, drift, wobble,
  mode weights, the notch position and the delay heads) and the per-sample core.
- `src/moire_dsp.h`: the allpass chain over the shared core's `f4` (four voices in one vector,
  the per-sample tap crossfade), the delay ring with 4-point Hermite reads, the shared S-curve
  glide, the ramps, the Tone tilt, the feedback high pass, the soft knee and the LFO shapes.
- `ui.json`: the fallback skin (SDK UI kit). The generated skin in `skins/` wins when present;
  its scene is `ui/art_moire.py`.
- `tests/check.py`: the sound checks above.
- `tests/fx_host.cpp`: a minimal host for the bank, Dice and level checks (fixed input, parameter
  dumps, timed sets and program changes, automation reports).

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands) and Peacock's shared code (MIT): the
analog core `peacock::analog` (`f4`, `Drift`, `onePoleG`, `fastExp2`, `sinTurns`), `peacock::Dice`,
`peacock::VizValue` and `peacock::valueWithUnit`. The allpass chain, the through-zero head pair,
the head speed limit, the shared glide and the Barber windows were made for this plugin. No
third-party code beyond those.
