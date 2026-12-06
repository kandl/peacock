# Dust

A lo-fi sampler for the MPC, by Peacock. A converter you can set wrong on purpose: any word
length from 16 bits down to 1, any sample rate from 44.1 kHz down to 500 Hz, an anti-alias
filter you can fade away to let the images through, and a clock you can make unsteady. Then
a record to play it back from, with crackle, hiss and a warp.

Nothing here models a particular machine. The converter is built from the arithmetic that
every converter does, and the knobs expose the parts a real one hides.

## Controls

| Control | What it does |
|---|---|
| Output | Output level, -24..+12 dB. |
| Mix | Dry/wet. The dry signal is delayed to match the wet path sample for sample, so 50 % does not comb. |
| Bits | Word length, 16 down to 1, in tenths. The step is `2 / 2^Bits`, so fractions are real: 8.5 bits is a step between 8 and 9 bits, not a rounded one. |
| Rate | Sample and hold rate, 44.1 kHz down to 500 Hz. Anything above half of it comes back as an image unless the anti-alias filter is in. |
| Curve | Linear spaces the codes evenly. Mu-Law (mu 255) spends them near silence: quiet parts keep their detail and loud parts get coarse. |
| Drive | 0..24 dB into the converter. The level is compensated afterwards (measured below), so it buys grit, not volume. |
| Alias | 0 % keeps the anti-alias filter, 100 % removes it and lets the images through. In between is a crossfade. |
| Jitter | An unsteady clock: each hold period is stretched or squeezed by up to ±50 %. Fizz on the top end, not pitch. |
| Lowpass | The reconstruction filter after the converter, 500 Hz..20 kHz, 4 poles. Where the harshness goes to die. |
| Crackle | Clicks and pops from the record surface, decorrelated between the sides. -40 dBFS at 100 %. |
| Noise | Surface hiss, pink and band-limited to 140 Hz..6 kHz. -42 dBFS at 100 %. |
| Wobble | A warped record: 0.55 Hz swing plus a slow drift. 12.7 cents peak at 100 %. |
| Width | Mid/side on the wet signal. 0 % is mono, including the wear. |
| Dice | Rolls a new patch. A momentary button: it springs back after the roll (see Dice below). |
| Dice Mode | What a roll touches: All, Sound, Motion or Nudge. |

MPC Sample (Knob FX): knobs Bits, Rate, Mix; with SHIFT Crackle, Wobble, Drive.

## Programs

**Init** is the default program and the parameter defaults: a 10-bit converter at
22.05 kHz, Curve Linear, Alias 30 %, Lowpass 10 kHz, Drive 0, Jitter 0, no crackle, no
noise, no wobble, Width 100 %, Mix 100 %, Output 0 dB. Dust sounds like itself on load,
with no wear or motion to turn off first. The default before the bank was Dusty 12
(12 bits, 26 kHz, Drive 3, Alias 40 %, Lowpass 12 kHz); it is now SAMP Dusty 12.

80 programs in eight blocks. Each one is the defaults plus the few values that make it
(keyed overrides in `addPrograms()` in `src/Dust.cpp`), so no program can load a value into
the wrong parameter.

| Tag | Count | Programs |
|---|---|---|
| SAMP | 12 | Dusty 12, Crunch 8, Warm 40k, Twelve Bit Grit, Mu-Law Eight, Long Sample, Pitched Down, Floppy Disk, Hot Converter, Studio Rack, Grainy Keys, Dark Sampler |
| DRUM | 10 | Crunchy Kit, Hard Hats, Punch 12, Dirty Break, Mu Snap, Boom Lofi, Bitty Loop, Parallel Crush, Tight Mono, Sizzle Top |
| LOFI | 12 | Chill Keys, Study Beat, Rainy Day, Dusty Loop, Faded Memory, Warm Haze, Bedroom, Late Night, Soft Focus, Jazz Sample, Sleepy Pad, Thrift Sampler |
| VINYL | 10 | Vinyl Sampler, Clean Pressing, Worn Record, Warped LP, Dust Storm, Old 78, Surface Hiss, Crate Dig, Mono Pressing, Hot Cut |
| RADIO | 9 | Phone Line, Broken Radio, AM Band, Walkie Talkie, Intercom, Megaphone, Distant Station, Old Speaker, Voicemail |
| GAME | 8 | Game Console, Handheld, Arcade, Chip Voice, Home Computer, Cartridge, Pocket Synth, Boss Fight |
| CRUSH | 10 | Bit Shred, Rate Shred, Mu Grind, Jitter Smear, Half Crushed, Fuzz Converter, Robot, Broken DAC, Glitch Dust, One Bit |
| ALIAS | 8 | Aliased Air, Shimmer Fold, Metal Air, Ghost Images, Inharmonic, Glass, Fizz, Wide Fold |

The eight earlier programs keep their values under a tag: SAMP Dusty 12, SAMP Crunch 8,
SAMP Warm 40k, RADIO Phone Line, RADIO Broken Radio, GAME Game Console, VINYL Vinyl Sampler
and ALIAS Aliased Air. Mix stays at 100 % except where the dry is the point: DRUM Parallel
Crush (40 %), CRUSH Half Crushed (45 %) and the ALIAS block (35..80 %). Loading a program
leaves Dice Mode where it is.

Level (check `programs`; a drum loop plus a held Cmaj7 pad, input RMS -17.2 dBFS): the median
program sits 1.4 dB over the input. The bank spans 7.3 dB, from GAME Cartridge (4.4 dB under
the median; its Output of -4 dB keeps its 3-bit Mu-Law steps under full scale) to CRUSH Mu
Grind (2.9 dB over). Every program peaks under 0 dBFS, the hottest at -0.9 dBFS.

## Dice

Dice rolls a new patch from the current one. Dice Mode sets what a roll touches:

| Mode | Rolls |
|---|---|
| All | Sound and Motion together |
| Sound | Bits, Rate, Curve, Drive, Alias, Lowpass, Crackle, Noise, Width |
| Motion | Wobble, Jitter |
| Nudge | Every Sound and Motion parameter, a small step from where it is (a tenth of its rolled range; Curve is drawn again one nudge in five) |

Never rolled: Output, Mix, the three Viz parameters, Dice and Dice Mode.

The ranges stay in the useful lo-fi zone (`setupDice()` in `src/Dust.cpp`):

- Bits 6..14. Rate 6.5..40 kHz, spread evenly in octaves. Mu-Law one roll in four.
- Drive 0..12 dB, Alias 0..80 %, Lowpass 3..18 kHz, Width 50..100 %.
- Crackle 5..40 % and Noise 5..35 %, each off in three rolls of five. At most -52 dBFS RMS.
- Wobble 5..70 % (off half the time), Jitter 0..30 %.
- A roll never leaves Bits under 7 and Rate under 11.025 kHz at once. Together they leave
  little of the input, so `takeDice()` lifts the Rate to 11.025 kHz. A patch that was
  already that crushed before the roll stays as it was.

Measured from Init (check `dice`): 8 rolls per mode, each finite, under 0 dBFS, different
from the others, and moving only its mode's parameters. 200 rolls of All land -0.3..+3.1 dB
from Init's level on the same input (5th to 95th percentile 0.0..+2.9 dB). The hottest peak
is 0.2 dB under the input's. Bits came up under 7 in 17 rolls of 200 and Rate under 8 kHz in
25, never both hard at once. The largest Nudge step is 0.08 of a knob's travel.

Nudge clamps into the rolled range (`shared/peacock/dice.h`). From a program outside it, such
as CRUSH Rate Shred at 2.5 kHz or One Bit, the first nudge brings the value into range, which
is a larger step.

## Signal flow

Per channel:

```
in -> dry delay line (always written, so Mix can wake at any time)
   -> Drive
   -> anti-alias low pass at 0.45 x Rate (8th-order Butterworth, 4 ramped biquads)
      crossfaded out by Alias
   -> sample and hold at Rate (fractional phase accumulator; Jitter re-rolls each period)
   -> converter clip (soft knee from 0.9 to full scale)
   -> quantiser, step 2 / 2^Bits, Linear or Mu-Law companded
   -> reconstruction low pass (Lowpass, 4-pole Butterworth)
   -> Wobble (Hermite-interpolated modulated delay)
   -> Crackle + Noise
   -> Width (mid/side) -> Drive makeup -> mix with the aligned dry -> Output
```

The converter only does arithmetic on a hold: between holds it repeats the last code it made.
That is what a sample-and-hold is, and it is why the hold rate and the word length sound like
two different kinds of damage.

Every parameter moves on a per-sample ramp inside a 32-sample control block, and the biquads
interpolate their coefficients, so sweeping Rate or Lowpass live does not zipper.

## Measurements

All from this computer, 44.1 kHz, through `tools/render/render` (the bank and the Dice
through `tests/fx_host.cpp`, which plays one input file and reads every parameter back).
Reproduce with `.venv/bin/python -I plugins/Dust/tests/check.py`.

### Aliasing (5 kHz sine, Rate 6000; check `alias`)

| Alias | Tone at 5 kHz | Image at 1 kHz |
|---|---|---|
| 0 % | -74.5 dBFS | -60.7 dBFS |
| 100 % | -29.5 dBFS | -15.7 dBFS |

45 dB of rejection, and once the filter is gone the image is 13.8 dB **above** the tone that
made it. That is the hold's own `sinc` response: a zero-order hold at 6 kHz is 14.4 dB down at
5 kHz and 0.4 dB down at 1 kHz. The aliased copy is louder than the original. The filter is a
Butterworth cascade, so
at Rate / 2 it is only about 8 dB down: it holds back the deep images, not the ones that land
just under Nyquist.

The image lands where sampling says it should. A 300 Hz tone, sidebands at Rate ± 300:

| Rate | Measured image | Error |
|---|---|---|
| 3000 Hz | 2700 Hz | 0.009 % |
| 9000 Hz | 9300 Hz | 0.004 % |
| 20000 Hz | 19700 Hz | 0.001 % |

### Word length (full-scale 1 kHz sine, noise in 2..20 kHz; check `bits`)

| Bits | 4 | 6 | 8 | 10 | 12 | 14 | 16 |
|---|---|---|---|---|---|---|---|
| Floor | -33.0 | -42.5 | -54.6 | -66.8 | -78.7 | -90.8 | -102.4 dBFS |

-5.99 dB per bit fitted over 6..16 bits, against the 6.02 dB that theory asks for, and within
0.44 dB of the closed form at every setting from 6 bits up. At 4 bits the error is harmonic
distortion rather than white noise (nine codes is not enough to dither itself), so it sits
2.4 dB under the white-noise model, which is the expected direction.

Mu-Law moves the floor where it belongs (check `mulaw_quiet_floor_lower`): on a -40 dBFS
input at 8 bits the noise floor drops from -55.1 to -79.6 dBFS, 24.5 dB quieter. On a loud
input it is 10.6 dB noisier than Linear. That is the trade the curve makes.

### Drive compensation (drums, converter at 12 bit / 26 kHz, Alias 40 %; check `drive`)

| Drive | 0 | 3 | 6 | 9 | 12 | 15 | 18 | 21 | 24 dB |
|---|---|---|---|---|---|---|---|---|---|
| Level | -18.1 | -16.9 | -15.7 | -15.1 | -15.1 | -15.4 | -16.1 | -17.0 | -18.0 dBFS |

3.02 dB of spread over the whole knob. The makeup is **0.60 dB per dB of Drive**: the raw wet
level rises only 14.9 dB over the 24 dB of the knob, because the converter clip takes the rest,
and 0.60 is the single ratio that minimises the spread. It is independent of what the converter
is set to — 3.02 dB of spread at 8 bit / 8 kHz, 3.04 dB at 16 bit / 44.1 kHz.

### Wear and motion

| Knob | 100 % | 50 % | 25 % |
|---|---|---|---|
| Crackle | -39.9 | -50.3 | -60.7 dBFS |
| Noise | -42.0 | -51.0 | -60.0 dBFS |

Within 0.4 dB of the stated law (-40 dBFS and 35 dB per decade for Crackle, -42 dBFS and
30 dB per decade for Noise), measured at Drive 3, the default the law was set at. The Drive
makeup comes after the wear, so at Init (Drive 0) both read 1.8 dB louder. The two sides correlate 0.003, so wear widens the image rather
than sitting in the middle of it.

Wobble, as pitch deviation of a 1 kHz tone (peak / RMS cents): 0 at Wobble 0 (exactly — the
modulation is off, not merely small), 6.3 / 4.2 at 50, 12.7 / 8.4 at 100.

Width 0 gives a maximum L-R difference of 0 (bit-identical sides); at 100 it is 0.059.

### Extremes (block 128, 6 s of drums)

| Setting | Peak | DC | Non-finite |
|---|---|---|---|
| 1 bit, 500 Hz, Jitter 100 | -12.2 dBFS | 0.0002 | 0 |
| Everything up (1 bit, 500 Hz, Alias/Jitter/Crackle/Noise/Wobble 100, Drive 24) | +1.7 dBFS | 0.0054 | 0 |
| 16 bit, 44.1 kHz, Drive 24, Lowpass 20 k | -7.9 dBFS | 0.0009 | 0 |
| Mu-Law at 1 bit | -12.0 dBFS | 0.0025 | 0 |
| Live sweep of Bits, Rate, Lowpass, Drive across their full ranges | +0.8 dBFS | 0.0024 | 0 |

The one case above 0 dBFS is honest: at 1 bit the converter's output is a full-scale square
wave and the 4-pole reconstruction filter rings about 1 dB past it, and crackle and hiss at
100 % stack on top. There is no limiter after the quantiser, because a limiter there would
undo the thing the plugin is for. Every program stays under 0 dBFS (worst -0.9, check
`programs`). The cases above are measured on the converter Dusty 12 uses (12 bit, 26 kHz,
Drive 3, Alias 40 %, Lowpass 12 kHz) for whatever they do not set.

Sweeping four knobs while audio runs produces no discontinuity: the largest sample-to-sample
jump during the sweep is 1.001 x the largest jump in the same material rendered without one
(check `smooth_knob_moves`).

### CPU (this computer, block 128, 8 s of drums, best of three runs)

| Program | CPU |
|---|---|
| CRUSH Rate Shred (the cheapest) | 0.111 % |
| Init | 0.115 % |
| Everything up (1 bit, 500 Hz, all wear at 100) | 0.153 % |
| RADIO Phone Line | 0.182 % |
| DRUM Mu Snap | 0.190 % |
| RADIO Broken Radio | 0.207 % |
| RADIO Distant Station | 0.210 % |
| LOFI Bedroom (the dearest) | 0.222 % |

Budget (docs/DESIGN.md): 0.3 % typical, 0.6 % worst. `verify_all.py` reports 0.115 % at the
default and 0.217 % worst, and host_sim passes at blocks 32, 128 and 512 with no warnings.
These figures move a few percent between runs on a laptop; the order does not.

The eight dearest programs are all Mu-Law ones. The companding costs a logarithm and a power
per hold, so it is paid per hold rather than per sample, and a fast hold rate with Mu-Law is
the most a program can ask. The everything-up setting comes in under them: at a 500 Hz hold
rate the converter barely runs.

## Plugin-specific checks

`.venv/bin/python -I plugins/Dust/tests/check.py` runs 40 checks in seventeen groups:

1. `alias`: the image of a tone above Rate / 2 is at least 40 dB down at Alias 0 and present
   at Alias 100.
2. `rate`: the image lands at Rate - 300 Hz or Rate + 300 Hz, within 0.01 %.
3. `bits`: the noise floor falls 6 dB per bit, against the closed form rather than a fitted
   line.
4. `drive`: output level across the whole Drive range stays inside the documented
   compensation, at three converter settings.
5. `wear`: Crackle and Noise match their stated levels and slopes, and the sides decorrelate.
6. `wobble`: pitch deviation is exactly 0 at Wobble 0 and bounded at 50 and 100.
7. `width`: Width 0 is bit-identical between the sides.
8. `extremes`: nothing non-finite, no DC, bounded peaks at 1 bit, 500 Hz and Jitter 100.
9. `moves`: live knob sweeps produce no jump beyond the material's own.
10. `viz`: Viz Spin turns at 33 1/3 rpm, Viz Level follows the output, Viz Crush reads 0 on a
    transparent setting and 0.89 on a crushed one.
11. `names`: program 0 is Init, every other name is "TAG Name" in one of the eight tags, at
    most 24 characters, unique, with each tag in one block.
12. `program0`: Init holds exactly the parameter defaults.
13. `recall`: each program is dumped out of the plugin, set back by name, and played: the
    two renders match sample for sample. A program loaded over another leaves no value of
    that one behind.
14. `programs`: every program is finite, under 0 dBFS, not silent, with no DC, and within
    6 dB of the bank's median level. Init, the quietest, the loudest and three violent ones
    give the same output at blocks 32, 128 and 512.
15. `distinct`: every pair of programs differs in at least two parameters.
16. `dice`: 8 rolls per mode, as described under Dice, and a sweep of 200 rolls of All.
17. `cpu`: Init under 0.3 %, the dearest program under 0.6 %.

The checks quoted with the converter of Dusty 12 (`drive`, `wear`, `width`, `extremes`,
`viz`) name its values (`OLD_DEFAULTS` in check.py), so their numbers did not move when the
default became Init.

## Install

- MPC (Live II and others): MPC OS 3.10.1 or later. In Preferences -> Enhancements (Beta),
  turn on Enable Enhancements and External Plugin Support. Dust is listed under External
  Plugins.
- MPC Sample: firmware 1.4.0 or later. In MIDI Config, turn on Dev Enhancements (Beta) and
  Custom Plug-In Support. Dust runs as a Knob FX with the six controls above.

## Build

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Dust
python3 vendor/mpc-plugin-builder-sdk/tools/package.py plugins/Dust
```

The skin is generated, not hand-drawn (it needs `build/params.json`, so build first):

```
.venv/bin/python -I ui/peacock_skin.py Dust --validate
```

Measurements, from the repository root after a build:

```
.venv/bin/python -I plugins/Dust/tests/check.py
```

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PdSt`, Knob FX mapping).
- `src/Dust.cpp`: parameters, programs, control rate, the audio path and the viz meters.
- `src/dust_dsp.h`: the DSP blocks (quantiser, mu-law, sample and hold with jitter, ramped
  biquad cascades, Hermite delay, crackle and pink noise generators).
- `skins/`: the generated skin, drawn by `ui/art_dust.py`.
- `ui.json`: the SDK UI-kit fallback skin.
- `tests/check.py`: every measurement in this file.
- `tests/fx_host.cpp`: plays a fixed input through the native build, presses Dice at an exact
  sample and reads every parameter back (built by check.py).

## License

MIT.
