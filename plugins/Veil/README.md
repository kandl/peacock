# Veil

An ensemble chorus for Akai MPC standalone hardware, by Peacock.

Veil hangs up to six modulated voices in front of the sound. **Chorus** is the classic: sine
LFOs spread evenly, a single wide sway. **Ensemble** adds a fast second LFO to every voice, the
string-machine shimmer that three voices and a little drift turn into a choir. **Dimension**
pairs the voices left against right and moves them in antiphase at a shallow depth: almost no
audible wobble, just width. **Drift** keeps the voices from ever locking together, and
**Character** colours the path: Clean, Warm, or BBD with its 5.5 kHz roll-off and its hiss.

Changing Voices, Mode or Character mid-performance is a 40 ms morph, not an edit. Nothing in
Veil clicks.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Veil` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Add Veil as an insert effect: it is listed under External Plugins.
- **MPC Sample**: Veil also runs there as a Knob FX (firmware **v1.4.0 or later**; MIDI Config →
  Dev Enhancements (Beta) → Custom Plug-In Support; copy the folder to `VST2 Plugins` on the
  microSD card in SD Card Access mode). It appears at the bottom of the FX Select list.

Third-party plugins can crash the MPC. Save your project before trying a new plugin.

## Signal flow

```
input ─┬──────────────────────────────── dry ──────────────────────────────┐
       │                                                                   │
       └─> + ─> Character pre ─> knee ─> [ 100 ms stereo ring ]            │
           ^                                      │                        │
           │                                      │  each active voice reads it at
           │                                      │  Delay + span x (1 + m_v) / 2,
           │                                      │  cubic, then pans across +-Width
           │                                      v
           └─ x Feedback ── wet <─ Tone <─ Low Cut <─ Character post <─ sum of voices
                             │
                             └──> out = (dry + (wet - dry) x Mix) x Output
```

The modulation is one-sided: the read sweeps from **Delay** up to **Delay + span**, where span
is Depth times the mode's maximum (6 ms in Chorus, 4 in Ensemble, 2 in Dimension), so the
voices never read ahead of what was just written. Low Cut and Tone act on the wet only, so at
Mix 0 with Output at 0 dB the dry signal passes through Veil unaltered.

### The phase wheel

The six voices' LFO phases are fixed for the life of the plugin instance, on a wheel of
0, 60, 120, 180, 240 and 300 degrees. A voice count takes a subset: 2 voices take 0 and 180,
3 take 0/120/240, 4 take 0/60/180/240, 6 take all of them.

That is what makes a Voices change inaudible as an edit: a voice that comes back arrives at the
phase it would have been at had it never left, and only its gain fades in. The cost is the
four-voice set, which is not evenly spaced — even spacing would be 0/90/180/270, which the
wheel cannot offer. 0/60/180/240 keeps the two antiphase pairs that Dimension needs.

## Controls

| # | Control | Range | What it does |
|---|---|---|---|
| 0 | Output | -24..+12 dB | Master level |
| 1 | Mix | 0..100 % | Dry/wet. At 0 the dry passes untouched |
| 2 | Mode | Chorus, Ensemble, Dimension | What the voices' LFOs do (see below) |
| 3 | Voices | 2, 3, 4, 6 Voices | How many voices read the ring |
| 4 | Rate | 0.05..10 Hz | LFO speed. Each voice runs a few percent off it (see Drift) |
| 5 | Depth | 0..100 % | How far the read sweeps: 6 ms in Chorus, 4 in Ensemble, 2 in Dimension |
| 6 | Delay | 2..30 ms | The shortest read delay. Short is flange-like, long is doubling. Halved in Dimension |
| 7 | Drift | 0..100 % | A slow random walk on every voice, up to ±1.5 ms, and the per-voice rate offset |
| 8 | Width | 0..100 % | Pan spread. 0 % puts every voice in the middle: a mono chorus |
| 9 | Character | Clean, Warm, BBD | Colour of the delay path |
| 10 | Tone | -100..+100 % | Darker (-) or thinner (+) wet; 0 is transparent |
| 11 | Low Cut | 20..800 Hz | Keeps the wet out of the bass, so the low end stays where it is |
| 12 | Feedback | 0..100 % | The voice sum back into the ring. Resonant at short Delay |
| 13 | Viz Phase | | LFO phase of voice 1 (display only) |
| 14 | Viz Level | | Wet peak (display only) |
| 15 | Dice | Off/On | Momentary: rolls a new patch (see Dice below) |
| 16 | Dice Mode | All, Sound, Motion, Nudge | What Dice rolls |

### Modes

| Mode | LFO | Span at Depth 100 | Pans |
|---|---|---|---|
| Chorus | One sine per voice at Rate | 6 ms | Spread evenly across ±Width |
| Ensemble | A sine at Rate plus one at Rate × 7.3 with a quarter of the span | 4 ms | Spread evenly across ±Width |
| Dimension | Triangle, each voice against the one 180° away on the wheel | 2 ms, base delay halved | 2 and 3 voices spread; 4 and 6 hard-pan the pairs |

Peak pitch deviation at Depth 100 % and Rate 0.5 Hz: **16.2 cents** in Chorus, **24.5** in
Ensemble (the fast LFO dominates it), **3.5** in Dimension. Pitch deviation scales with Rate,
so at 10 Hz Chorus reaches about 3 semitones: that is the vibrato end of the control.

### Character

- **Clean**: nothing. The only colour is the cubic interpolation of the moving read.
- **Warm**: gentle saturation and a 9 kHz one-pole low-pass on the wet.
- **BBD**: a 5.5 kHz 2-pole low-pass before *and* after the voices, compander-like soft
  saturation, and bucket hiss at -78 dBFS. The hiss is always there, as it is in the real
  thing; it sits under a signal at any sensible level and is audible only in silence.

Character crossfades over 40 ms between filters that both run, so a switch mid-note is a morph.

## Knob FX (MPC Sample)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| Knobs | Depth | Rate | Mix |
| SHIFT | Mode | Voices | Width |

## Programs

**Init** is program 0, what a fresh Veil loads: a plain two-voice stereo chorus. Mix 50 %,
Chorus, 2 Voices, Rate 0.5 Hz, Depth 50 %, Delay 9 ms, Width 100 %, Clean, with Drift, Tone and
Feedback at 0. Low Cut stays at 150 Hz. That is not an extra: with the wet's bass left in, the
read sweeping from 9 to 12 ms puts a comb notch sweeping from 56 down to 42 Hz, right across a
kick's fundamental. (Earlier
versions started on Ensemble, 3 voices, Drift 25, Warm: that sound is ENSEMBLE Silk Ensemble.)

80 programs in eight categories, each named with its category tag. The eight programs of
earlier versions keep their values: Wide Chorus (CHORUS), Silk Ensemble and String Machine
(ENSEMBLE), Dimension Air and Subtle Width (DIM), Flange Veil (FLANGE), Vintage BBD (VINTAGE)
and Deep Swirl (FX).

- **CHORUS** (14), one sine per voice, the classic: Wide Chorus, Classic Stereo, Slow Lush,
  Bright Sparkle, Clean Guitar, Keys Sway, Quad Spread, Six Voice Wash, Mono Chorus, Narrow
  Shimmer, Dark Velvet, Synth Lead, Bass Safe, Lazy Swirl.
- **ENSEMBLE** (12), the fast second LFO, strings and choirs: Silk Ensemble, String Machine,
  String Pad, Choir Breath, Glass Shimmer, Warm Organ, Slow Ensemble, Tape Strings, Bright
  Strings, Subtle Ensemble, Wide Choir, Mono Strings.
- **DIM** (10), Dimension, width with almost no wobble: Dimension Air, Subtle Width, Wide
  Stereo, Still Air, Bus Glue, Big Stereo, Vocal Width, Dark Width, Fast Spread, Vintage Space.
- **DOUBLE** (9), long delays, little depth, Drift doing the work: Tight Double, Wide Double,
  Vocal Thickener, Gang Vocals, Slapback Pair, Guitar Double, Loose Unison, Mono Thick, Drifting
  Twins.
- **FLANGE** (10), the shortest delays with feedback: Flange Veil, Jet Sweep, Slow Flange, Metal
  Comb, Soft Flange, Tape Flange, Fast Flange, Dark Flange, Stereo Flange, Resonator.
- **VIBRATO** (8), wet only, one voice a side, Low Cut open: Gentle Vibrato, Singer Vibrato,
  Tape Wobble, Warble, Seasick, Fast Tremble, Ensemble Vibe, Chorus Vibe.
- **VINTAGE** (9), Warm and BBD, darker and a little noisy on purpose: Vintage BBD, Bucket
  Chorus, Dusty Ensemble, Lo-Fi Wobble, Warm Tape, Old Pedal, Faded Strings, Murky Dim, Cassette
  Drift.
- **FX** (8), the far ends of every control: Deep Swirl, Underwater, Haunted Choir, Telephone
  Swirl, Metallic Shimmer, Drunk Tape, Spin Ensemble, Ghost Wash.

On a drum loop over a sustained chord the bank sits within -3.2 and +2.4 dB of its median
level, so a program change is never a jump in level. The median is 4.6 dB under the input, as
is Init (5.0 dB under): at Mix 50 the dry is halved, and the wet above Low Cut does not add up
coherently with it.

## Dice

Dice rolls a new patch from ranges chosen to sound like a chorus at its best, never the knobs'
full travel. Dice Mode picks what a press rolls:

- **Sound**: Mode, Voices (3 most often), Delay 5–22 ms (chorus to doubling, never the
  flanger end), Width 50–100 %, Character, Tone -50 to +30 (0 half the time), Low Cut
  60–300 Hz, Feedback up to 35 % (0 more often than not).
- **Motion**: the movement. Rate 0.1–2.5 Hz, Depth 20–90 %, Drift up to 60 % (0 four times in
  ten).
- **All** rolls both; **Nudge** moves every rolled knob by a tenth of its range at most and
  changes a choice one time in five, so the patch varies rather than changes.
- **Never rolled**: Output, Mix, the Viz parameters, Dice and Dice Mode. Flanging, vibrato and
  the extremes stay with the programs. A program change leaves Dice Mode alone.

After an All or Motion roll, Depth comes down wherever Rate × Depth would pass 0.6 (Depth in
percent ÷ 100): fast and deep together bends the pitch into a vibrato. That keeps a roll under
about 29 cents of pitch movement in Ensemble, 19 in Chorus and 4 in Dimension. Nudge leaves it
alone, so nudging a vibrato program keeps it a vibrato. Measured on the drum-and-chord input,
every roll sits within 1 dB of Init, and 40 rolls at Mix 100 within -5.7 and +4.0 dB.

## CPU

Measured with the render harness on a desktop CPU, as a share of real time (medians of
repeated runs; a single run occasionally reads up to 20 % high from the desktop's own
scheduling). The project's budget on this harness is 0.3 % for a typical program and 0.6 %
for the worst case, its stand-in for 8 % and 15 % of an MPC Live II core:

- Init (2 voices, Clean): **0.14 %**
- 6 voices with BBD: **0.38 %**
- Heaviest program (FX Haunted Choir: 6 voices, Ensemble, Warm, Drift 100, Feedback 35): **0.43 %**
- Worst combination found (6 voices, BBD, Rate 10 Hz, Drift 100, Tone -60, Feedback 100): **0.45 %**

Veil pays per *audible* voice, not per slot: the two-voice programs cost about a third of the
six-voice ones. Inaudible voices advance their phase accumulators once per block, which is
exact, because the accumulator is linear.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Veil
vendor/mpc-plugin-builder-sdk/.sdk-tools/host_sim plugins/Veil/build/native/veil.dylib test --block 32
.venv/bin/python -I plugins/Veil/tests/check.py              # all 62 checks, about 25 seconds
.venv/bin/python -I plugins/Veil/tests/check.py --only clicks,pitch --keep /tmp/veil
```

`tests/check.py` renders scenarios through `tools/render/render` and measures them. The bank
and Dice checks use `tests/fx_host.cpp`, compiled on demand, which plays a fixed input (a drum
loop over a sustained Cmaj7 pad, 8 s at 120 bpm) and reads every parameter back. The sound
checks were written against the defaults before Init (Ensemble, 3 voices, Drift 25, Warm) and
set those by name. The checks and their latest results, all passing:

| Check | Result |
|---|---|
| Wet level across 2/3/4/6 voices, all three modes, Width 0 and 100 | spread 0.41 to 1.18 dB (limit 1.5) |
| Mono input → stereo wet at Width 100, above 300 Hz | correlation 0.004 (2 voices) to 0.52 (6, which is its geometric floor); side/mid -0.03 to -5.1 dB |
| Mono input at Width 0 | correlation 1.000000, side -204 dB: exactly mono |
| Low Cut 150 / 400 / 800 Hz, sine an octave below | 22.7 / 36.0 / 36.1 dB down versus Low Cut 20 Hz |
| Feedback 100 %, 30 s of drums (6 voices Clean, 6 BBD, 2 Warm, 4 BBD) | peaks -7.3 to -11.4 dBFS; RMS at 25-30 s within 0.13 dB of RMS at 5-10 s: bounded, no growth, no NaN/Inf |
| Feedback 100 %, drums then silence | tail -240 dB: it decays |
| Pitch deviation at Depth 100 %, Rate 0.5 Hz (Hilbert instantaneous frequency) | Chorus 16.24 cents, Ensemble 24.46, Dimension 3.48; all within 0.4 % of theory |
| BBD hiss, no input | -78.35 dBFS (target -78); Clean and Warm are silent (-240) |
| Clicks: Voices, Mode, Character and Width moves on a 220 Hz sine and a smooth pad, blocks 32 and 512, once with Feedback 70 | worst 1 ms frame above 9 kHz is 1.5x to 2.8x its ±40 ms median, 58 to 67 dB below the signal; limit 4x |
| Program recall, all 81 programs, dumped and set back by name | identical values, identical audio (max sample difference 0) |
| Program 0 | named Init, equal to the defaults |
| The eight earlier programs | values unchanged |
| Names | 81, longest 24 characters, eight contiguous category blocks |
| Distinct | every pair at least 2 parameters apart |
| All 81 programs on the fixed input, block 128 | no NaN/Inf, peaks under 0 dBFS, nothing silent, no DC |
| Bank loudness | median 4.6 dB under the input; every program within -3.2 / +2.4 dB of it (window 9 dB) |
| Init and one program per category at blocks 32 and 512 | all clean |
| CPU (above) | Init 0.14 %, heaviest program 0.43 %, worst settings 0.45 %, against budgets of 0.3 / 0.6 |
| Dice, 8 rolls per mode from Init | All -0.7..+0.9 dB vs Init, Sound -0.7..+0.8, Motion -0.1..+0.2, Nudge -0.2..+0.2; peaks at most -5.2 dBFS; each mode moves only its group; Output, Mix and Dice Mode never move; Dice springs back; 8 distinct patches per mode |
| Nudge | largest knob step 0.061 from Init, 0.050 from four programs outside the Dice's ranges (limit 0.25) |
| 40 All rolls at Mix 100 | -5.7..+4.0 dB vs Init, peaks at most -2.4 dBFS |
| Rate × Depth over 56 All and Motion rolls | at most 0.608 against 0.6, the excess the displays' rounding allows; without the clamp 1.985 |
| A program change | keeps Dice Mode |
| A roll reaches the host | every changed parameter reported with its final value, 12 in one 1/30 s tick (limit 12) |
| `tools/verify_all.py Veil` | validator 0 errors 0 warnings; host_sim 0 FAIL at blocks 32, 128 and 512 |

Two of these measure differently than first planned, and the reasons are worth keeping:

- **Width is measured above 300 Hz.** Broadband correlation is dominated by bass below Low Cut,
  which is common to every voice; a chorus neither can nor should decorrelate it. Six evenly
  spread equal-power pans have a correlation floor of 0.513 whatever the signal.
- **The LFO sine is `0.775 y + 0.225 y |y|`**, not the plain parabola `4x(1-|x|)`. The parabola
  crosses zero 27 % steeper than a sine, which put all three pitch-deviation figures 27 % high.

A program vector one value short is silent: the SDK loads values until the shorter of the two
lengths runs out, so a missing value shifts every later one onto the wrong parameter. Neither
the compiler, `validate.py` nor `host_sim` notices. In `src/Veil.cpp` each program is Init's
values with only its differences written on top, keyed by parameter, in a vector whose length
`program()` sets itself, so a row cannot come up short or put a value on the wrong parameter.
`check_recall` dumps every program back out and plays it against the same values set by name.

## Known limits

- Below about 300 Hz the voices read the ring only milliseconds apart, so they sum coherently
  rather than independently. Veil compensates the *level* for this (see `kVoiceNorm` in
  `src/veil_dsp.h`) but cannot widen it: the bottom of the wet stays near mono. Low Cut, at
  150 Hz by default, is there to keep it out of the way rather than to fix it.
- With 4 or 6 voices, Dimension hard-pans its pairs instead of spreading them. That is the
  mode's character, but it means Width is more of a switch there than a spread.
- The 4-voice phase set is 0/60/180/240 degrees, not evenly spaced (see the phase wheel above).
- Feedback is scaled by the voices' coherent sum so the loop gain never exceeds 0.75. At
  Width 0 with 6 voices that scaling is at its strongest, so Feedback 100 resonates noticeably
  less there than with 2 voices. It is a stability floor, not a taste decision.
- Drift's random walk is per voice but shares one generator, so two instances started at the
  same moment drift identically. Audible only if you run two Veils in parallel on the same
  source.
- Rate and Delay changes glide (20 to 40 ms); Depth changes glide too. A large, fast Delay
  sweep therefore bends pitch rather than jumping, which is what you want, but it means Delay
  is not a sample-accurate control.
- The plugin reports no tail length to the host, because it depends on Feedback.

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PvEl`, Knob FX mapping).
- `src/Veil.cpp`: parameters, programs and the per-sample signal flow.
- `src/veil_dsp.h`: the ring and its cubic read, the phase wheel and voice bank, the drift
  walk, and the Character stage (the header comment explains why the phases are fixed).
- `ui.json`: the fallback skin (SDK UI kit "cyan", one page, four Q-Link columns).
- `skins/`: the generated skin, which wins when present. Two pages: VEIL (Mode, Voices, Rate,
  Depth | Delay, Drift, Width, Mix) and COLOUR (Character, Tone, Low Cut, Feedback | Output).
  Declared in `ui/peacock_skin.py`, drawn by `ui/art_veil.py` (threads, hem, mode signature).
- `tests/check.py`: the sound checks above.
- `tests/fx_host.cpp`: a minimal host for the bank and Dice checks (fixed input, parameter
  dumps, timed sets and program changes, automation reports).

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands), including its biquad and
smoother, and Peacock's shared `peacock::VizValue` and `peacock::valueWithUnit` (MIT). No
third-party code beyond those.
