# Tide

A moving filter for Akai MPC standalone hardware, by Peacock.

Tide is two resonant filters that never sit still. They are the synths' own filters — the
ladder, the SVF and the Scream from Peacock's shared analog core, so Tide's ladder is Mirage's
ladder — plus a tuned comb, routed in series, in parallel or one per side. Three sources move
them: an **LFO** locked to the bar, an **envelope follower** that opens the filter with every
hit or ducks it, and a slow random **drift**. Spread pulls the two sides of the stereo field
apart, so a sweep walks across it.

It is built for slow tidal sweeps over a pad, resonant pings on every drum hit, two filters
wandering against each other in stereo and a filter that breathes with the input.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Tide` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Add Tide as an insert effect: it is listed under External Plugins.
- **MPC Sample**: Tide also runs there as a Knob FX (firmware **v1.4.0 or later**; MIDI Config
  → Dev Enhancements (Beta) → Custom Plug-In Support; copy the folder to `VST2 Plugins` on the
  microSD card in SD Card Access mode). It appears at the bottom of the FX Select list.

Third-party plugins can crash the MPC. Save your project before trying a new plugin.

## Signal flow

```
A's input     the input
B's input     A's output (Serial), or the input (Parallel, Stereo)
each filter   Drive > the Type, walked by Morph > its level for that resonance and Drive
wet           Serial: B      Parallel: (A + B) × 0.707      Stereo: A left, B right
out           (dry + (soft clip(wet) − dry) × Mix) × Output, the dry one sample late

cutoff (oct)  Cutoff ∓ Spread/2  +  LFO × LFO>Cut  +  follower × Env>Cut  +  drift × Drift>Cut
resonance     Resonance          +  LFO × LFO>Res  +  follower × Env>Res  +  drift × Drift>Res
```

The modulation runs every 16 samples and every value it makes moves in a straight line to its
next target across those 16 samples, so nothing steps.

- **Serial**: B filters A's output. A low-pass into a high-pass is a band you shape from both
  ends. **Parallel**: A and B side by side, summed at -3 dB each. **Stereo**: A on the left,
  B on the right. A filter set to **Off** is a wire, and the routing then makes the other
  filter the whole effect: Parallel with B Off is A alone, Stereo with B Off is A on both sides.
- Both filters on both sides run as the four lanes of one vector, which costs about what one
  filter does. B runs one sample behind A so the Serial chain fits the same call: Tide has
  **1 sample of latency**, reports it, and delays the dry signal to match, so Mix never combs.
- Type changes crossfade over 20 ms and Routing over 30 ms. Every control glides (cutoffs
  25 ms in octaves, resonance, morph, drive and depths 20 ms, Spread, LFO Phase and
  Sensitivity 50 ms), through two poles in a row so a glide starts from rest.

### The filter types

Each type has a **Morph** that walks it from its low-pass end to its high side, so the fourth
knob of a filter always does something. Each half of the walk is an S-curve, so the knob rests
on the pure shapes at 0, 50 and 100 %.

| Type | Morph 0 | Morph 50 | Morph 100 |
|---|---|---|---|
| LP 24 | ladder low-pass, 24 dB/oct | band-pass | high-pass 24 |
| LP 12 | ladder low-pass, 12 dB/oct | band-pass | high-pass 24 |
| SVF | low-pass | notch | high-pass |
| Scream | the diode low-pass | between | band-pass (the low-pass through a one-pole high-pass at the cutoff) |
| Comb | bright, metallic ring | between | dark, woody ring |

The **Comb** is a feedback comb tuned to Cutoff, which is its pitch (16 Hz up). At resonance 0
it is notches between the harmonics, a flanger when the LFO moves it; resonance sharpens the
peaks into a ringing string. Morph is the colour: the damping in its loop falls from 256 times
to twice the pitch. Its delay is corrected for the phase of its loop's filters, so it rings in
tune at every colour.

### Level against resonance

Turning resonance up on a filter takes level away (the ladder's feedback eats the bass), or
adds a peak that can be far louder than the rest. Each end of each type's Morph walk carries a
gain that depends on its resonance alone, fitted on a drum loop and on drums over a saw pad at
four cutoffs from 250 Hz to 3.5 kHz. The ladder also gives back part of the bass its resonance
takes (the core's compensation, at 0.75, fading out toward the band-pass).

- **Below the howl** (resonance 0–85 %) every type, at its low-pass end, middle and far end,
  stays within **6 dB** of its own level at resonance 0. The widest is SVF's high-pass at 400 Hz,
  +0.0..+5.9 dB.
- **Singing** (88–100 %) the filter's own tone has a level of its own whatever the input, and
  no gain of resonance alone can follow both a quiet and a loud input: there the window is
  **11 dB**. The widest is the Scream's band-pass at 400 Hz, -10.4..+2.8 dB.
- The band-pass and high-pass ends carry +6 dB of makeup (SVF's gentler high-pass +4 dB):
  they shed most of a mix's energy, and without it a Morph sweep would fall off a cliff.

### Drive

Drive is input gain into both filters' nonlinearity, x1 to x16 (the core's drive curve). Each
model's level rises with it by a curve measured on drums over a pad (+4.4 dB for the Scream to
+8.9 dB for the comb at Drive 100) and Tide takes that back off, ramped per sample, so Drive
changes the colour and not the loudness. A 2 Hz high-pass on the filters' sum catches the DC a
driven diode stage leaves; an Off filter's share goes round it.

### LFO

One phase, read at offsets: filter B **LFO Phase** behind A (90° by default, so the two sweep in
quadrature), the right side Spread × 180° behind the left. With **LFO Sync** on and the
transport playing, the phase is the song position over the division, so the LFO is locked to
the bar at any block size; stopped, it runs on at the host tempo. **S&H** and **Drift** draw
from a hash of the cycle number, so a synced LFO plays the same random line at the same bar on
every pass. A jump in phase (a relocation, a Sync or Div change, a new shape) glides over
30 ms, and the output passes two 3 ms poles, which turn the steps of Square, S&H and the saws
into short sweeps rather than clicks.

### Follower and drift

The follower takes the peak of the louder side with **Attack** and **Release**, in dB, over a
36 dB window whose top sits at -48 × Sensitivity dBFS: at 50 % a signal at -24 dBFS opens it
fully. Positive Env depths open the filter with the input; negative close it, so the hits
carve the sound out of themselves. **Drift** is the core's slow random wander on four lanes, one
seed each; Spread sets how far the left and right of one filter wander apart.

## Controls

| # | Control | Range | What it does |
|---|---|---|---|
| 0 | Output | -24..+12 dB | Master level |
| 1 | Mix | 0..100 % | Dry/wet |
| 2 | Routing | Serial/Parallel/Stereo | How A and B are joined (see Signal flow) |
| 3 | Drive | 0..100 % | Input gain x1..x16 into both filters, level held |
| 4 | Spread | 0..100 % | Left and right apart: cutoffs up to 1 octave, LFO up to 180° |
| 5 | Type A | Off, LP 24, LP 12, SVF, Scream, Comb | Filter A's model, default LP 24 |
| 6 | Cutoff A | 20..20000 Hz | A's cutoff, or the comb's pitch; default 1200 Hz |
| 7 | Resonance A | 0..100 % | Sings past about 87 % (the ladder) |
| 8 | Morph A | 0..100 % | Low-pass end to high side; the comb's colour |
| 9 | Type B | as Type A | Filter B's model, default Off |
| 10 | Cutoff B | 20..20000 Hz | Default 2400 Hz |
| 11 | Resonance B | 0..100 % | |
| 12 | Morph B | 0..100 % | |
| 13 | LFO Sync | Off/On | On: LFO Div at the MPC tempo, locked to the bar |
| 14 | LFO Rate | 0.01..20 Hz | Free rate (Sync Off), default 0.15 Hz |
| 15 | LFO Div | 1/16 .. 16/1 | Synced length of one cycle, default 1/1 (one bar) |
| 16 | LFO Shape | Sine, Triangle, Saw Up, Saw Dn, Square, S&H, Drift | |
| 17 | LFO Phase | 0..180° | B's LFO behind A's |
| 18 | LFO>Cut A | -6..+6 oct | Default 1 octave |
| 19 | LFO>Cut B | -6..+6 oct | Default 1 octave |
| 20 | LFO>Res | -100..+100 % | Both filters |
| 21 | Attack | 0.5..200 ms | The follower |
| 22 | Release | 10..3000 ms | |
| 23 | Sensitivity | 0..100 % | Where the follower's window sits |
| 24 | Env>Cut A | -6..+6 oct | +: opens with the input, -: ducks |
| 25 | Env>Cut B | -6..+6 oct | |
| 26 | Env>Res | -100..+100 % | |
| 27 | Drift Rate | 0.02..5 Hz | How fast the wander moves |
| 28 | Drift>Cut A | -6..+6 oct | |
| 29 | Drift>Cut B | -6..+6 oct | |
| 30 | Drift>Res | -100..+100 % | |
| 31 | Viz Cut A | | A's cutoff, drives the skin's wave (display only) |
| 32 | Viz Cut B | | B's cutoff (display only) |
| 33 | Viz Follow | | The follower's level, the swell (display only) |
| 34 | Viz LFO | | The LFO's phase, the moon (display only) |
| 35 | Dice | Off/On | Momentary: rolls a new patch (see Dice below) |
| 36 | Dice Mode | All/Sound/Motion/Nudge | What Dice rolls |

On the MPC the controls are on five pages of Q-Links: TIDE (the two filters), PATH (Routing,
Drive, Spread, Output), LFO, SWELL (the follower) and DRIFT, with Mix on its own on every page.

### Settings worth knowing

- **Init's LFO runs one octave into both cutoffs.** For a still filter, set LFO>Cut A to 0.
- **Serial, A low-pass, B high-pass (Morph B 100) under it** is a band-pass whose two edges you
  set apart; put the LFO on one depth only and the band breathes on one side.
- **Parallel, LP 24 and SVF's notch an octave apart** scoops a mix without losing its ends.
- **Stereo with LFO Phase 180** sweeps the two sides against each other; with Spread up as well,
  a single filter becomes a slow auto-pan of brightness.
- **Env>Cut negative with a short Attack** is a ducking filter: the kick closes it and the pad
  opens again behind. Sensitivity decides how loud a hit must be to close it all the way.
- **Comb, resonance 70–90 %, Cutoff on a note of the song** turns drums into a tuned
  instrument. The pitch follows the LFO, so give the comb's depths a little or none.
- **Resonance over 87 % with a fast Square or S&H** drives a singing peak several octaves in a
  few ms: a zap. It is rounded, not a click, but it is loud on purpose (see Known limits).

## Knob FX (MPC Sample)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| Knobs | Cutoff (A) | Reso (A) | Mix |
| SHIFT | LFO (LFO>Cut A) | Follow (Env>Cut A) | Type (A) |

## Programs

**Init** is program 0, what a fresh Tide loads: LP 24 on A at 1200 Hz with resonance 25 %,
B Off, Serial, Mix 100 %, and a 0.15 Hz sine moving the cutoff one octave each way: a slow,
gentle tide on anything.

72 programs in eight categories of nine, each named with its category tag:

- **SWEEP**, the LFO moving one filter, slow to quick, free and on the bar: Slow Tide, Bar
  Breather, Eighth Wobble, Half Note Wah, Rising Ramp, Falling Ramp, Slow Notch, Dotted Pump,
  Highpass Lift.
- **PING**, resonance struck by the follower, and combs that ring: Glass Comb, Wooden Comb,
  Ladder Pluck, Acid Snap, Bandpass Tick, Comb Chord, Tuned Pair, Soft Blip, Metal Rain.
- **BREATH**, the follower opening the filter slowly, the way air fills a phrase: Opening Pad,
  Soft Exhale, Warm Swell, Air Through, Lungs, Slow Bloom, Sigh, Dust Lung, Ghost Vowel.
- **DUCK**, the follower closing the filter, so the hits carve the sound out of themselves:
  Kick Hollow, Pump Shadow, Dark Dip, Bass Lift, Resonant Gasp, Stereo Sway, Swallow, Tape
  Choke, Underwater.
- **STEREO**, the two filters on the two sides, or one filter spread across them: Twin Tides,
  Wide Sweep, Ping Pong Wah, Split Colours, Orbiting, Mirror Comb, Drift Apart, Triplet Swing,
  Wide Notch.
- **DRIFT**, the wander, S&H and the Drift shape: filters that do not hold still: Worn Tape,
  Lost Signal, Old Radio, Sample And Hold, Wandering Comb, Random Steps, Fog, Unsteady Hand,
  Faulty Circuit.
- **SCREAM**, the diode filter, driven, swept and struck: Growl, Howl Sweep, Band Bite, Acid
  Shriek, Snarl Duck, Two Throats, Serial Rage, Stereo Snarl, Choked.
- **FX**, the filters as an effect of their own: Telephone, Jet Comb, Formant Talk, Notch
  Phaser, Gated Squares, Singing Ladder, Thin Air, Broken Speaker, Sub Underwater.

On a drum loop over a sustained chord the bank sits within -6.8 and +2.4 dB of its median level
(the median is 2.7 dB under the input), so a program change is never a jump in level. The
programs that keep only a band (Telephone, Thin Air, Band Bite, Sigh, the combs) carry +4 to
+8 dB of Output, and five that open wide or stack two filters -2 to -7.5 dB. Every program
peaks at -1.7 dBFS at most on that input, and at -1.2 dBFS at most on the verification's drums.

## Dice

Dice rolls a new patch from ranges chosen to sound like Tide at its best, never the knobs'
full travel. Dice Mode picks what a press rolls:

- **Sound**, what the two filters are: Routing (Serial and Stereo twice as likely as
  Parallel), Drive 0–45 % (0 four times in ten), Spread 0–80 %, Type A (LP 24 most often, then
  LP 12 and SVF, Scream, Comb), Type B (Off a third of the time), Cutoff A 180 Hz–4 kHz and
  Cutoff B 250 Hz–6 kHz, both Resonances 5–72 %, both Morphs (0 half the time).
- **Motion**, what moves them: LFO Sync (on two times in three), Rate 0.03–3 Hz, Div 1/8 to
  8/1, Shape (Sine and Drift favoured), Phase, LFO depths ±2.5 oct and ±25 % resonance; the
  follower's Attack 2–60 ms, Release 60–1500 ms, Sensitivity 30–80 %, depths -3..+4 oct and
  ±30 %; Drift Rate 0.05–1 Hz, depths ±1.5 oct and ±20 %. Most depths rest at 0 part of the
  time, so not every roll moves everything.
- **All** rolls both; **Nudge** moves every rolled knob by a tenth of its range at most and
  changes a choice one time in five, so the patch varies rather than changes.
- **Never rolled**: Output, Mix, the Viz parameters, Dice and Dice Mode. A program change
  leaves Dice Mode alone.

A roll is then checked, and corrected only within what its mode rolled. A high-pass end stays
under 600 Hz and under 1.5 kHz at the top of its modulation, and a band stays within 150 Hz to
2.5 kHz: higher, it empties a mix rather than thinning it, and those sounds stay with the
programs. In Serial the two passbands keep an octave in common (B's cutoff moves), since B
hears only what A passes. Resonance plus its three depths stays at or under 92 %, so a roll may
touch self-oscillation on a peak of its modulation but never sits in it (a Motion roll scales
the depths down, a Sound roll lowers the resonance).

Measured on the drum-and-chord input, Sound rolls land -9.4..+1.6 dB from Init, Motion
-0.2..+1.5, Nudge -0.4..+0.6, and 40 rolls of All -8.9..+4.2, peaks at most -2.2 dBFS. The
spread is wider than an effect that only colours: a roll that picks a band keeps less of the
mix, by design.

## CPU

Measured with the render harness on a desktop CPU, as a share of real time. The project's
budget on this harness is 0.3 % for a typical program and 0.6 % for the worst case, its
stand-in for 8 % and 15 % of an MPC Live II core:

- Init: **0.21 %**
- All 73 programs: 0.20–0.35 %
- Worst settings found (Comb A against Scream B in Parallel, resonance 90 %, Drive 100,
  Spread 100, a fast Drift LFO, follower and drift on): **0.43 %**

Each figure is the lowest of three or four runs on a busy machine. The four lanes of each model
run in one vector, so two filters in stereo cost about one. A model sleeps while no lane uses
it, so the cost is set by how many different models are in play: one model about 0.2 %, a comb
about 0.29 % (its delay line is read lane by lane), two different models 0.31–0.35 %
(Broken Speaker, Serial Rage).

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Tide
python3 tools/verify_all.py Tide
.venv/bin/python -I plugins/Tide/tests/check.py                      # every check, about 40 seconds
.venv/bin/python -I plugins/Tide/tests/check.py --only clicks,comb --keep /tmp/tide
```

`tests/check.py` renders scenarios through `tools/render/render` and measures them. The bank,
Dice and level checks use `tests/fx_host.cpp`, compiled on demand, which plays a fixed input (a
drum loop over a sustained Cmaj7 saw pad, 8 s at 120 bpm) and reads every parameter back.
47 checks, all passing; the results behind them:

| Check | Result |
|---|---|
| LP 24 at resonance 0: the -12 dB point against Cutoff A, 100 Hz..8 kHz, on noise | within 1.26 % (100 Hz), 0.56, 0.43, 0.16, 0.09 % |
| Comb at resonance 85 %, 55 Hz..1760 Hz, by the measure each colour is heard by | bright (harmonic spacing) within 1.1 cents, dark (fundamental) within 2.1, mid colour within 23.8 (limit 25) |
| Ladder at resonance 100 %, no input, 110 / 440 / 1760 Hz | sings at -1.0 / 0.0 / +5.6 cents, -17.5 to -19.1 dBFS |
| Free LFO 0.5 Hz, 2 octaves | period 2.004 s, brightness swing 4.05 octaves |
| Sync 1/4 and 1/1 at 120 bpm | 0.500 s and 2.002 s |
| Synced phase against the song position, blocks 32/128/512 | within 0.016 cycle (the viz's 1/30 s), identical audio at every block size |
| Spread 0 / 100 | sides identical / right 0.97 octave above the left, sweeps correlated -0.988 |
| Routing, LP 300 Hz and HP 3 kHz on noise | Serial 90.4 dB under Parallel; Stereo keeps each side's band 100+ dB over the other |
| An Off filter, every routing | identical audio (max difference 0), A Off and B Off |
| Follower, noise bursts, ±4 octaves | bursts 5.4 octaves brighter than the gaps (opens), 3.6 darker (ducks) |
| Drift 2 octaves at 0.5 Hz | 0.52 octave deviation against 0.05 at depth 0, no period (autocorrelation after 1 s at most 0.25) |
| Both filters Off, Mix 100 / 50 / 0 | the input one sample late, exactly |
| Worst corner: Comb into Scream, both at 100 %, Drive 100, every Res depth +100, square LFO at 8 Hz, 30 s of noise, drums, 55 Hz sine | peaks -12.0 to -13.9 dBFS, DC under -85 dBFS, no NaN/Inf; two howling ladders in Parallel and Stereo -18.1 and -16.1 dBFS |
| Level against resonance, every type at Morph 0/50/100, 400 Hz and 2 kHz | below the howl within 6 dB (widest +5.9), singing within 11 dB (widest -10.4) |
| Clicks on Cutoff, Resonance, Morph and Drive moves, resonance 70 % | nothing detectable (0.0x); limit 4x |
| Clicks on every Type switch, both filters | worst 1.9x |
| Clicks on Routing, Spread, Mix and Output | worst 1.1x |
| Clicks on every LFO control, shapes switched under a 1.5 octave swing | worst 1.3x |
| Clicks on the follower's and drift's controls | worst 2.7x |
| Clicks across program changes through every category | worst 2.7x |
| Detector control: a 0.04 dB gain step and a one-sample -60 dBFS tick, injected | seen at 7.1x and 30.5x, both at the right instant |
| Program recall, all 73 programs, dumped and set back by name | identical values, identical audio (max sample difference 0) |
| Program 0 | named Init, equal to the defaults |
| Names | 73, longest 21 characters, eight contiguous category blocks of nine |
| Distinct | every pair at least 3 parameters apart |
| All 73 programs on the fixed input, block 128 | no NaN/Inf, peaks under 0 dBFS, nothing silent, no DC |
| Bank loudness | median 2.7 dB under the input; every program within -6.8 / +2.4 dB of it (window 9 dB) |
| Init and one program per category at blocks 32 and 512 | all clean |
| Dice, 8 rolls per mode from Init | each mode moves only its group; Output, Mix and Dice Mode never move; Dice springs back; 8 distinct patches per mode; peaks at most -3.0 dBFS |
| Nudge | largest step 0.167 of a knob (LFO Phase, a picked value; limit 0.25) |
| 40 All rolls | -8.9..+4.2 dB vs Init (limit 10), peaks at most -2.2 dBFS |
| A program change | keeps Dice Mode |
| A roll reaches the host | every changed parameter reported with its final value, at most 12 per 1/30 s tick |
| CPU | see above |

`verify_all.py Tide`: validator 0 errors 0 warnings, host_sim clean at blocks 32, 128 and 512,
every program finite, under 0 dBFS, no DC.

The click detector is Helix's (see its README): each 1 ms frame of the output above 9 kHz
against the 90th percentile of the frames within ±250 ms. The scenes play a soft chord with
both filters at resonance 60–70 %, where a step under a ringing peak would show.

## Known limits

- **A jumping LFO at extreme depth zaps.** Square, S&H or a saw several octaves deep into a
  filter near self-oscillation moves a singing peak across octaves in about 10 ms. The 3 ms
  edges keep it a sweep, not a click, but it is a loud event; that is the sound of the setting.
  The click checks use 1.5 octaves.
- **Fast drift crackles a singing filter.** The drift has a quick component at seven times
  Drift Rate. Above about 2 Hz with Drift>Res high, it flutters a resonance in and out of
  self-oscillation, which sounds like crackle. Slower, or with less Drift>Res, it is a wander.
- **Singing filters hold their level only within 11 dB.** Past the howl a filter's own tone has
  a level that does not follow the input, so on a quiet source a singing Scream is louder, on a
  loud one quieter, than its unresonant self.
- **The comb between colours is less exactly tuned.** Bright and dark combs ring within about
  2 cents; at Morph 50 the lowest pitches are up to 24 cents off (55 Hz: the fundamental 24
  sharp, the harmonics' spacing 16 flat), because neither dominates there and the correction
  for the loop's high-pass serves both halfway. From 220 Hz up it is within 6 cents.
- **The cutoff stops at 0.45 of the sample rate** (19.8 kHz at 44.1 kHz) and the comb at
  16 Hz.
- **Tail length is not reported** (`tailSamples` 0): a resonant comb or ladder rings for as long
  as its resonance says.
- **One sample of latency**, reported to the host. The VST3 build forwards it.

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PtDe`, Knob FX mapping).
- `src/Tide.cpp`: parameters, programs, Dice, the control-rate modulation (LFO, follower,
  drift) and the per-sample routing.
- `src/tide_dsp.h`: the filter bank over the shared core's models (types, crossfades, Morph
  walks, the resonance and Drive level fits), the tuned comb, the LFO shapes and the output's
  soft clip.
- `ui.json`: the fallback skin (SDK UI kit). The generated skin in `skins/` wins when present;
  its scene is `ui/art_tide.py`.
- `tests/check.py`: the sound checks above.
- `tests/fx_host.cpp`: a minimal host for the bank, Dice and level checks (fixed input,
  parameter dumps, timed sets and program changes, automation reports).

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands) and Peacock's shared code (MIT):
the analog core `peacock::analog` (Ladder, Svf, Scream, Drift, HighPass), `peacock::Dice`,
`peacock::VizValue` and `peacock::valueWithUnit`. The resonance and Drive level curves and the
comb were made for this plugin. No third-party code beyond those.
