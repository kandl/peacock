# Swarm

A detune cloud for Akai MPC standalone hardware, by Peacock.

Swarm plays up to sixteen copies of the sound, each **truly pitch-shifted** to its own constant
offset, so they beat against each other the way detuned oscillators do. A chorus wobbles its
copies around the original pitch; Swarm holds each one a few cents sharp or flat for good, and
then lets every copy **drift** on its own slow random path. A few cents and a few milliseconds
thicken a vocal or a pad; a hundred cents over sixteen voices is a supersaw wall made from one
oscillator; Drift and **Wobble** turned up make it a seasick choir. A smaller **interval cloud**
an octave, a fifth or a fourth away sits under or over it at its own level, and a **feedback
loop** that detunes again on every pass turns long tails into a slowly beating wash.

The cloud is as loud as the input at any voice count, a mono source comes out wide and a stereo
one keeps its image. Nothing in Swarm clicks: voices fade in and out, a program change fades the
wet out and back in.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Swarm` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Add Swarm as an insert effect: it is listed under External Plugins.
- **MPC Sample**: Swarm also runs there as a Knob FX (firmware **v1.4.0 or later**; MIDI Config →
  Dev Enhancements (Beta) → Custom Plug-In Support; copy the folder to `VST2 Plugins` on the
  microSD card in SD Card Access mode). It appears at the bottom of the FX Select list.

Third-party plugins can crash the MPC. Save your project before trying a new plugin.

## Signal flow

```
input ─┬─────────────────────────────────────────────── dry ──────────────────────┐
       │                                                                          │
       └─> [ 371 ms stereo ring ] ─┬─> cloud: up to 16 voices, each a tap whose   │
                                   │   delay moves at 1 - 2^(cents/1200) per      │
                                   │   sample, spliced when it runs out of range, │
                                   │   panned at Spread, x level                  │
                                   │                         │                    │
                                   └─> interval cloud: 4     │                    │
                                       voices at the Interval│                    │
                                       x Int Level           │                    │
                                                             v                    │
            ┌──── feedback loop: 4 voices in a ring ──── sqrt(1 - g²) x cloud     │
            │     each detuning again, high pass 60 Hz,                           │
            │     Damping low pass, knee, gain g per pass                         │
            v                                                                     │
  wet = cloud + interval + Feedback/2 x loop ─> Low Cut ─> Tone ─> knee           │
                                                  │                               │
                                                  └─> out = (dry x cos(Mix) + wet x sin(Mix))
                                                        x Output
```

Each voice's pitch in cents is Detune x its place in the cloud + Drift x its own wander +
Wobble x the shared wow (+ the Interval for the interval cloud). Smear delays each voice by its
own share of the Smear time. Low Cut and Tone act on the wet only, so at Mix 0 with Output at
0 dB the dry passes through untouched.

Mix crossfades as power, not as amplitude: cos and sin of the same quarter turn, which hold
dry² + wet² at 1 all the way across. A linear crossfade halves both at the middle, and the wet
of a detune cloud is not the dry, so the two add as power and the middle of the knob came out
4.4 LU under the ends — a plugin that got quieter the moment it was turned on. With the equal-
power law the loss at Mix 50 is 0.86 dB on drums and 0.02 dB on a chord, and Mix 0 and 100 are
untouched. Nothing limits the sum, so the dry is never bent: at Mix 0 the output is the input
times Output, sample for sample, and the bank meets the set's -1 dBFS peak rule by its levels
(the hottest program peaks at -1.11 dBFS on the set's drum loop, -4.22 on its pad). The wet's
own knee bounds the cloud at 0.97, so nothing inside hard-clips, but a full-scale input can
leave hotter than it came: a drum loop at -0.1 dBFS peaks at -0.66 dBFS at Mix 50 and -1.12 at
Mix 100, while a steady sine at -0.2 dBFS reaches +2.7 dBFS at Mix 50, where the cloud's copies
of it line up with the dry.

### The shifter

A voice is a read tap whose delay changes by (1 - ratio) every sample, which plays the input at
`ratio` times its speed: a constant pitch, not a vibrato. A delay cannot change one way for ever,
so when the tap is about to leave its range it **splices**: a second tap starts at the far end
and the two crossfade. Two things make that splice inaudible where the classic shifter is not:

- **One tap sounds most of the time.** The classic shifter always plays two taps half a window
  apart, a comb filter whose notches sweep with the crossfade (prototyped: dips to -20 dB on
  sines, a third of all drum hits played twice).
- **The new tap is aligned.** Among the delays near the far end, the one whose last few
  milliseconds best match what the sounding tap plays wins (a coarse search on a decimated
  copy, a fine one at full rate, then a parabola for the fraction of a sample), so the two taps
  are in phase when they cross. The crossfade is lifted by what the correlation says is
  missing, so even unrelated taps do not dip.

At small detunes a tap crosses its range in seconds, so a voice is almost always a plain delayed
copy at a new pitch. **Grain** shortens a tap's life on purpose (1.5 s down to 25 ms), lets a
growing share of splices (Grain squared) land unaligned, and shortens their crossfades from
12 ms to 2.5: from smooth to audible grains, steadily, at every pitch.

### Level

Detuned copies of sustained sound add as power, so the voices are scaled to keep the wet as
loud as the input at any count. Copies of a drum hit a few milliseconds apart add partly as
amplitude instead; Swarm measures, over the last second, how far the voices add up beyond their
own powers and takes exactly that out (never lifting more than 1.5 dB). Measured on drums and a
chord at Detune 0, 15 and 60 and Spread 0 and 100: 2, 4, 8 and 16 voices within 0.9 dB of each
other.

### The wash

A cloud fed straight back into its own ring cannot be bounded by its gains: detuned copies going
round again stay partly in phase, so a gain that let a wash ring for seconds also let some
frequencies grow for good. Swarm feeds the cloud into a loop of its own instead: four voices,
each with its own ring, each handing what it plays to the next. A rotation neither gains nor
loses, so every pass is exactly the loop gain, through a 60 Hz high pass, the Damping low pass
and a knee. Each loop voice detunes again by its share of Detune and its own drift, summing to
zero round the loop, so a tail spreads into a beating haze around the cloud's pitches instead
of climbing away. Feedback sets the tail on a log scale; measured on a chord after it stops
(Damping 40): about 16 dB a second at 50 %, 7 at 75 %, 4 at 100 %. The interval cloud is not fed
in: that would climb into a shimmer, which is Halo's job.

## Controls

| # | Control | Range | What it does |
|---|---|---|---|
| 0 | Output | -24..+12 dB | Master level |
| 1 | Mix | 0..100 % | Dry/wet, crossfaded as power (cos/sin). At 0 the dry passes untouched |
| 2 | Voices | 2..16 Voices | Copies in the cloud. A change fades voices in or out and re-spreads the detunes over 60 ms |
| 3 | Detune | 0..100 ct | The cloud's total spread: the outer pair at ±Detune/2. The first 45 % of the knob covers 0..20 ct |
| 4 | Smear | 0..80 ms | How far apart in time the copies sit. A change glides, bending the pitch by about a semitone at most |
| 5 | Spread | 0..100 % | How far apart in the stereo field. 0 is mono for a mono source |
| 6 | Grain | 0..100 % | Smooth shifting (0) to audible grains (100) |
| 7 | Drift | 0..100 % | Each copy's own slow random pitch wander, up to about ±50 ct |
| 8 | Drift Rate | 0.02..2 Hz | How fast it wanders |
| 9 | Wobble | 0..100 % | One shared wow: the whole cloud sways together against the dry, up to ±30 ct |
| 10 | Wobble Rate | 0.05..8 Hz | Its speed; past 4 Hz it is a vibrato |
| 11 | Interval | Oct Down, 5th Down, 4th Down, 4th Up, 5th Up, Oct Up | Where the second, smaller cloud sits. A change fades it out, moves it, fades it in |
| 12 | Int Level | 0..100 % | Its level. 0 is off and costs nothing |
| 13 | Feedback | 0..100 % | The cloud round the detuning loop: from nothing to a long wash |
| 14 | Damping | 0..100 % | Darkens each pass of the loop, 18 kHz down to 1.2 kHz |
| 15 | Tone | -100..+100 % | Darker (-) or thinner (+) wet; 0 is transparent, and it passes through 0 without a step |
| 16 | Low Cut | 20..800 Hz | Keeps the cloud out of the bass |
| 17-32 | Viz Pitch 1-16 | | Each voice's pitch offset (display only) |
| 33-48 | Viz Amp 1-16 | | Each voice's level (display only) |
| 49 | Viz Level | | Wet peak (display only) |
| 50 | Dice | Off/On | Momentary: rolls a new patch (see Dice below) |
| 51 | Dice Mode | All, Sound, Motion, Nudge | What Dice rolls |

## Knob FX (MPC Sample)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| Knobs | Detune | Drift | Mix |
| SHIFT | Voices | Smear | Feedback |

## Programs

**Init** is program 0, what a fresh Swarm loads: eight voices 15 cents apart in all, drifting
gently (Drift 20 % at 0.2 Hz), Smear 4 ms, Spread 80 %, Mix 50 %, Low Cut 60 Hz, everything else
off.

72 programs in nine blocks of eight, each named with its block's tag:

- **THICKEN**, a few cents and milliseconds, felt more than heard: Vocal Double, Silk Pad, Keys
  Glue, Tape Twins, Lead Fattener, Bass Halo, Drum Bus, Breath.
- **SUPERSAW**, the unison stack, wet and wide: Rave Wall, Trance Stack, Seven Saws, Dark
  Unison, Rave Stab, Analog Drift, Octave Stack, Sub Stack.
- **WIDEN**, little detune, the copies spread in time and space: Mono To Wide, Stereo Air, Wide
  Vocal, Pad Panorama, Guitar Spread, Hat Spray, Keys Halo, Bass Mono Safe.
- **SEASICK**, out of tune on purpose: Warped Tape, Queasy Keys, Melted Pad, Old Cassette, Lost
  Signal, Swaying Choir, Vinyl Warp, Fever Dream.
- **CHOIR**, many voices and the interval cloud: Octave Choir, Low Monks, Fifth Voices, Fourth
  Hymn, Angel Air, Distant Chant, Ghost Unison, Vocoder Bloom.
- **WASH**, the loop, tails that build into a beating haze: Endless Choir, Beating Haze, Slow
  Bloom, Bright Mist, Dark Ocean, Drum Smear, Frozen Keys, Sub Bloom.
- **CROWD**, long Smear, every copy its own take: Stadium, Gang Vocal, Many Hands, String
  Section, Unison Shout, Marching Band, School Choir, Echo Throng.
- **BROKEN**, Grain up, splices heard as grains and stutters: Shredded, Bitter Grains, Stutter
  Cloud, Glitch Choir, Torn Tape, Crushed Drums, Granular Haze, Faulty Chorus.
- **FX**, past where the knobs usually stop: Octave Ghost, Sub Drop, Vibrato Swarm, Siren Cloud,
  Infinite Fifths, Detuned Delay, Radio Ghosts, Black Hole.

On a drum loop over a sustained chord the bank sits within -2.3 and +1.4 dB of its median
level, which is 1.3 dB under the input: with the equal-power Mix law a program no longer pays
for being half wet. Programs that cut most of the input away carry an Output trim (FX Radio
Ghosts +8 dB, CHOIR Angel Air +2.5), the fully wet or octave-heavy ones a cut (FX Octave Ghost
-5 dB), and six of the loudest a further 0.5 to 1.5 dB so the law's extra 3 dB in the middle
stays under the set's -1 dBFS peak rule.

## Dice

Dice rolls a new patch from ranges chosen to sound like a good detune cloud, never the knobs'
full travel. Dice Mode picks what a press rolls:

- **Sound**: Voices (3 to 16, 8 most often), Detune 4–60 ct, Smear 1–40 ms, Spread 40–100 %,
  Grain up to 70 % (0 half the time), Interval (an octave down or up most often), Int Level
  15–70 % (off six times in ten), Tone -50 to +30 (0 half the time), Feedback up to 60 % (0 six
  times in ten), Damping 20–70 %, Low Cut 30–250 Hz.
- **Motion**: Drift up to 70 % (0 now and then), Drift Rate 0.05–1.2 Hz, Wobble up to 50 % (0
  half the time), Wobble Rate 0.1–3 Hz.
- **All** rolls both; **Nudge** moves every rolled knob by a tenth of its range at most and
  changes a choice one time in five, so the patch varies rather than changes (a part that was
  off, such as Int Level at 0, may come on at the bottom of its range).
- **Never rolled**: Output, Mix, the Viz parameters, Dice and Dice Mode. Detune past 60 ct,
  Grain past 70 %, Feedback past 60 % and long Smear stay with the programs. A program change
  leaves Dice Mode alone.

Measured on the drum-and-chord input, every roll of every mode sits within 0.4 dB of Init, and
40 All rolls at Mix 100 within -5.2 and +1.0 dB, peaks at most -0.39 dBFS (the wet alone, held
by its knee).

## CPU

Measured with the render harness on a desktop CPU, as a share of real time (medians of three
runs). The project's budget on this harness is 0.3 % for a typical program and 0.6 % for the
worst case, its stand-in for 8 % and 15 % of an MPC Live II core:

- Init (8 voices): **0.20 %**
- Heaviest program (BROKEN Granular Haze: 16 voices, Grain 65, Smear 40, Feedback 40): **0.43 %**
- Worst settings (16 voices, Detune, Drift and Wobble 100, the interval cloud an octave up at
  100 %, Feedback 100, Tone -60): **0.50 %** at Grain 0, **0.51 %** at Grain 100

The 24 voices (16, 4 interval, 4 loop) run as six four-lane vectors; a vector with no voice
heard is skipped, so Init pays for two, and the interval cloud and the loop cost nothing at 0.
The splice search runs on a copy decimated by four and only when a tap splices.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Swarm
python3 tools/verify_all.py Swarm
.venv/bin/python -I plugins/Swarm/tests/check.py              # all 105 checks
.venv/bin/python -I plugins/Swarm/tests/check.py --only clicks,smooth --keep /tmp/swarm
```

`tests/check.py` renders scenarios through `tools/render/render` and measures them. The bank
and Dice checks use `tests/fx_host.cpp`, compiled on demand, which plays a fixed input (a drum
loop over a sustained chord) and reads every parameter back. The latest results, all passing:

| Check | Result |
|---|---|
| Wet level at 2/4/8/16 voices, drums and a chord, Detune 0/15/60, Spread 0/100 | spread 0.07 to 0.90 dB (limit 1.5); wet vs dry -0.45 dB (drums), -0.02 (chord) |
| Mix at 0/25/50/75/100 on drums and a chord | worst 0.86 dB under Mix 0 (drums), 0.02 dB (chord), limit 1.5 |
| Pitch: 2 voices, one a side, 110 Hz to 1760 Hz, Detune 4 to 100 | every side exactly ±Detune/2 to 0.01 ct; envelope dip at most 0.001 dB |
| Smoothness: 8 voices on a sine, 110 Hz to 2.5 kHz, Detune 15/60/100, Grain 0 | power more than 1.5 Hz from the voices' pitches -53 to -82 dB (limit -45) |
| Grain 0/10/25/50/100 at 220 Hz and 1 kHz | -62/-58/-24/-13/-1 and -63/-51/-28/-16/-3 dB: grows at every step |
| Mono input at Spread 100 (correlation above 300 Hz) | 2 voices 0.003 to 0.006; 8 and 16 voices 0.57 to 0.63, the pans' own floor 0.57 to 0.60 |
| Mono input at Spread 0 | correlation 1, side -203 to -217 dB: exactly mono |
| Stereo input hard left, with and without Feedback and the interval cloud | right channel -222 to -225 dB: the image stays |
| Low Cut 400 and 800 Hz, sine two octaves below | 24.1 dB down; 100 Hz cut leaves 1 kHz untouched |
| Feedback 100, 30 s of noise, nine corners (16 voices unison and wide, bright, dark, Grain, interval, Smear, 2 voices) | peaks -3.0 to -15.6 dBFS, level at 25-30 s within 0.23 dB of 5-10 s, nothing below 20 Hz above -60 dBFS: bounded, no growth |
| The same, input stopped | 65 to 189 dB down by 25 s: every tail decays |
| Time to -40 dB after the input stops, Feedback 0/50/80/100 | 0.05 / 1.4 / 3.75 / 5.55 s |
| Clicks: Voices, Detune, Smear, Spread, Grain, Interval, Int Level, Tone through 0 and Low Cut moved on a 220 Hz sine and a smooth pad, blocks 32 and 512, once with Feedback 70; eight program changes | worst 1 ms frame above 9 kHz 1.1x to 3.0x its ±40 ms median, 60 dB or more below the signal (limit 4x); program changes 0 |
| Mix jumped across its law (100/50/0/25/75 in eleven steps), blocks 32 and 512 | 1.2x and 1.8x, 64 dB or more below the signal |
| Mix 0, a 220 Hz sine at -0.2 dBFS and the drum loop at -0.1 dBFS | the input itself: peak unchanged, every sample within 1.2e-7 (`tools/verify_all.py`'s dry check) |
| Viz at 3, 8 and 16 voices, Drift 0 | flat voices under the horizon, sharp ones over, an odd count's centre on it; silent voices frame 0 |
| Program recall, all 73 programs, dumped and set back by name | identical values, identical audio (max sample difference 0) |
| Program 0 | named Init, equal to the defaults |
| Names | 73, longest 21 characters, nine contiguous blocks |
| Distinct | every pair at least 3 parameters apart |
| All 73 programs on the fixed input (-1.5 dBFS peak), block 128; Init and one per block at 32 and 512 | no NaN/Inf, nothing silent, no DC; peaks within 3 dB of the input's, the most the equal-power law adds (worst +0.68 dBFS, CHOIR Fifth Voices) |
| The set's peak rule: all 73 on the harness's drum loop and pad, as `tools/verify_all.py` plays them | worst -1.11 dBFS (BROKEN Glitch Choir) and -4.22 (WASH Frozen Keys), rule -1 |
| Bank loudness | median 1.3 dB under the input; every program within -2.3 / +1.4 dB of it (window 9 dB) |
| CPU (above) | Init 0.20 %, heaviest program 0.43 %, worst settings 0.50 / 0.51 %, against 0.3 / 0.6 |
| Dice, 8 rolls per mode from Init | within -0.4..+0.4 dB of Init; peaks at most +0.19 dBFS on the -1.5 dBFS input (within 3 dB of it); each mode moves only its group; Output, Mix and Dice Mode never move; 8 distinct patches per mode |
| Nudge | largest knob step 0.20 of the range, from Init and from four programs outside the Dice's ranges (limit 0.25) |
| 40 All rolls at Mix 100 | -5.2..+1.0 dB vs Init, peaks at most -0.39 dBFS |
| A program change | keeps Dice Mode |
| A roll reaches the host | every changed parameter reported with its final value, at most 12 in one 1/30 s tick |
| `tools/verify_all.py Swarm` | validator 0 errors 0 warnings; host_sim 0 FAIL at blocks 32, 128 and 512; CPU default 0.196 %, worst 0.422 %; on the set's drum loop Init -1.4 LU and the bank's median -2.4 LU against the input, no program over -1 dBFS; dry check: Mix 0 is the input to 1.2e-7 |

Some of these measure differently than first planned, and the reasons are worth keeping:

- **Smoothness is power away from the pitches, not an envelope.** Everything a shifter does
  wrong (a splice's dip, a phase step, a tap's jitter) modulates the voice and moves power off
  its pitch. -45 dB as sidebands is an amplitude modulation of ±0.05 dB, where a 4 Hz flutter
  needs about ±0.2 dB to be heard.
- **Width is measured above 300 Hz**, and against the pans' own floor: equal-power pans that
  fill the middle cannot read below about 0.6 with 8 or more voices, whatever the signal.
- **The click test's inputs run 16 s**: a 14 s input ending under a 15 s render was itself the
  loudest "click" in the file.

## Known limits

- Below about 200 Hz a drum hit's copies sit only milliseconds apart, so they add partly in
  phase. Swarm corrects the level for this but cannot widen it: the bottom of the wet stays
  near mono. Low Cut, at 60 Hz by default, keeps the very bottom out of the cloud.
- Smear moves every tap, so turning it bends the pitch while it glides, by about a semitone at
  most. That is the sound of a delay time changing; it is limited, not removed.
- A splice is aligned by correlation, which needs something periodic to match. On noise and
  dense mixes at large detunes it falls back on the correlation-lifted crossfade, which is
  smooth but not phase-exact.
- Grain's unaligned splices are random, so two renders of a grainy program differ in detail.
  Recall is exact (the same patch plays the same sound from the same start).
- On a program change the input ring is kept, so after resuming from a long pause the first
  tens of milliseconds of the wet may replay what was playing before it.
- The plugin reports no tail length to the host, because it depends on Feedback.

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PsWm`, Knob FX mapping).
- `src/Swarm.cpp`: parameters, programs, Dice, the level estimate, the feedback loop and the
  per-sample signal flow (its header comment is the design).
- `src/swarm_dsp.h`: the rings, the analysis rings and the voice bank of aligned splicing
  pitch shifters, as four-lane vectors.
- `ui.json`: the fallback skin (SDK UI kit "lime").
- `skins/`: the generated skin, which wins when present. Four pages: SWARM (Voices, Detune,
  Spread | Drift, Drift Rate, Wobble, Wobble Rate), TEXTURE (Grain, Smear, Interval, Int Level |
  Feedback, Damping), OUTPUT (Low Cut, Tone, Output) and DICE, with Mix in a lone slot of its
  own on every page: a dry/wet knob is reached from wherever you are, so it never sits in a
  group. Two Q-Link columns a page, which is what leaves the lone slot inside the touch area.
  Declared in `ui/peacock_skin.py`,
  drawn by `ui/art_swarm.py` (a murmuration over a horizon: each voice a bird, above the line
  when sharp, below when flat, its level a glint on the water).
- `tests/check.py`: the sound checks above.
- `tests/fx_host.cpp`: a minimal host for the bank and Dice checks (fixed input, parameter
  dumps, timed sets and program changes, automation reports).

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands), including its biquad and
smoother, and Peacock's shared `peacock::analog` core, `peacock::Dice` and `peacock::VizValue`
(MIT). No third-party code beyond those.
