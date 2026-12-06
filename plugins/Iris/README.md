# Iris

A live granular effect for Akai MPC standalone hardware, by Peacock. Iris keeps the last 8
seconds of the track in memory and plays it back as a cloud of short grains: delayed,
pitched, reversed, scattered across the stereo field and fed back into itself. Freeze holds
the buffer so the cloud keeps playing after the track stops; Sync lines the grains up with
the MPC's tempo.

Effect plugin: runs on MPC X, Live, Live II, One, One+, Key 61, Key 37, Force, Live III and XL
with MPC OS 3.10.1 or later (Preferences > Enhancements (Beta) > Enable Enhancements and
External Plugin Support). It also runs on the MPC Sample as Knob FX (firmware 1.4.0 or later;
MIDI Config > Dev Enhancements (Beta) > Custom Plug-In Support), installed through the MPC
Sample's microSD card.

## How it sounds

```
input (stereo) -> capture buffer (8 s, written unless Freeze)
grain cloud: one grain every 1/Density s (+-30 % random), or one per Sync division
  -> each grain reads Delay +- Spray behind the newest audio, pitched by Pitch + Pitch Rnd
     (+ Shift Int with probability Shift Amt), reversed with probability Reverse, panned by
     Spread, shaped by Window, level normalised by the expected overlap
  -> Tone (tilt around 700 Hz: negative darkens, positive thins)
  -> Feedback (soft clipped) back into the capture buffer
dry / wet equal-power Mix -> Output -> safety soft clip above -0.9 dBFS
```

- **Never reads the future**: a pitched-up grain is started far enough back that its read
  head can never overtake the newest audio, so Pitch +24 with long grains plays audio from a
  few seconds ago instead of glitching.
- **Freeze**: writing fades out over 20 ms and the buffer becomes a loop that grains may read
  anywhere in. The fade leaves a smooth seam, and turning Freeze off fades writing back in.
  Freeze waits until the buffer holds at least half a second of audio.
- **Sync** (1/32, 1/16, 1/8T, 1/8, 1/4): one grain on every grid line, locked to the song
  position while the MPC plays and free-running at its tempo when stopped. Density is
  ignored then.
- **Pitch**: grains pitched up read a filtered half- or quarter-rate copy of the buffer, so
  octave-up clouds stay clean. Up to +-24 semitones, plus Shift Int on top (capped at 2
  octaves up and 4 down).
- **Window**: Smooth (Hann), Soft (Tukey, more body), Perc (plucked), Gate (choppy).

## Knob FX (MPC Sample)

| Knob | Normal | With SHIFT |
|---|---|---|
| 1 | Size | Spray |
| 2 | Pitch | Feedback |
| 3 | Mix | Freeze |

## Programs

82 programs. Program 0 is **Init**, the defaults and the sound Iris makes when loaded: a plain
cloud a quarter second behind the track (Delay 250 ms, Size 90 ms, Density 18 Hz, Spray 120
ms, Spread 50 %, Mix 50 %) with every extra at zero: no pitch, no Pitch Rnd, Shift or
Reverse, no Feedback, Tone flat, Sync Free, Smooth window. The rest come in eight categories;
each name starts with its category.

| Category | # | Programs |
|---|---|---|
| CLOUD | 10 | Cloud, Soft Focus, Mist, Thin Air, Velvet, Wide Halo, Dense Fog, Light Drizzle, Smear, Chorus Cloud |
| ECHO | 10 | Grain Echo, Tape Ghost, Slapback Grain, Dub Haze, Long Return, Stereo Scatter, Broken Tape, Rubber Echo, Faded Memory, Bright Repeats |
| PITCH | 10 | Octave Haze, Octave Up, Sub Octave, Fifth Choir, Shimmer Rise, Sparkle, Low Fifth, Detune Swarm, Deep Drop, Major Third |
| SYNC | 10 | Stutter 1/16, Gate 1/8, Triplet Skip, Quarter Chops, 1/32 Roll, Octave Steps, Reverse 1/8, Scatter 1/16, Fifth Pulse, Dub Chop |
| REVERSE | 10 | Reverse Swarm, Backwards Echo, Half Reverse, Reverse Octave, Inhale, Mirror Shards, Sub Reverse, Ghost Reverse, Reverse Fifths, Tape Rewind |
| GLITCH | 11 | Glitch Rain, Pitch Dust, Bit Shards, Stutter Storm, Crackle, Random Octaves, Hiccup, Chirps, Skipping Disc, Broken Radio, Pitch Jumble |
| WASH | 10 | Endless Wash, Cathedral Grain, Dark Matter, Silver Lining, Slow Tide, Choir Wash, Warm Bath, Drift Field, Undertow, Glass Horizon |
| FREEZE | 10 | Frozen Bloom, Ice Pad, Frozen Octaves, Held Breath, Still Life, Crystal Hold, Frozen Rhythm, Deep Freeze, Reverse Hold, Snow Globe |

The FREEZE programs are made to be frozen and load unfrozen (a frozen load would hold
silence): play into one, then press Freeze. A program sets every parameter up to Window and
leaves Dice Mode alone, so browsing keeps the mode you chose.

## Dice

**Dice** rolls a new patch inside ranges chosen to sound like a cloud, never across a whole
knob. **Dice Mode** picks what a press rolls:

- **Sound**: the grain engine. Delay 40 ms..1.5 s, Size 25..500 ms, Density 4..60 Hz, Pitch
  (0 four times in ten, else +-12, +-7 or +-5), Shift Int, Feedback 5..60 % (0 one time in three),
  Sync (Free half the time, else 1/32..1/4), Tone -50..+30 % (flat one time in three), Window.
- **Motion**: how each grain is scattered. Spray 10..900 ms, Pitch Rnd 3..80 ct, Shift Amt
  10..60 %, Reverse 10..100 %, Spread 20..100 %; Pitch Rnd, Shift Amt and Reverse stay at 0
  more than half the time.
- **All**: both. **Nudge**: a variation of what is there: every knob moves a small step (a
  tenth of its Dice range either way; a knob resting at 0 mostly stays there) and a choice
  changes one time in five. A knob a program set outside the Dice range takes the same small
  step back towards it.
- **Never rolled**: Output, Mix, Freeze, the Viz values, Dice and Dice Mode. A roll changes the
  sound, not how loud the track is or whether the buffer holds.

After a roll Iris keeps at least half a grain sounding at any moment (a sparse roll gets longer
grains) and keeps the re-pitched share of Feedback at 45 % or less, so pitched repeats fade
within a few passes; a Nudge whose fix would move a knob more than a fifth of its travel is
drawn again. Spray never rolls to 0: grains on a grid with no scatter repeat in phase
through Feedback and come out up to 9 dB louder. A project saved with Dice on loads without
rolling.

## Parameters

Output, Mix, Delay, Size, Density, Spray, Pitch, Pitch Rnd, Shift Int, Shift Amt, Reverse,
Spread, Feedback, Freeze, Sync, Tone, Window, then two read-only visualiser values (Viz Grains:
active grains / 24, Viz Level: wet peak) that animated skins bind to, then Dice (a button that
springs back) and Dice Mode (All, Sound, Motion, Nudge). Exact ranges and ids are in
`docs/DESIGN.md`.

## CPU

Measured with the desktop render harness (Apple M-series, 44.1 kHz, 128-frame blocks; the
MPC's Cortex-A17 is very roughly 25x slower):

| Case | Desktop load |
|---|---|
| Init, drum loop | 0.09 % |
| Heaviest program (CLOUD Dense Fog: 90 grains a second, 250 ms long) | 0.26 % |
| Density 120, Size 1000 ms (32 grains, the most there can be), Feedback 100 % | 0.32 % (0.35 % at 32-frame blocks) |

## Build and test

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Iris
vendor/mpc-plugin-builder-sdk/.sdk-tools/host_sim plugins/Iris/build/native/iris.dylib test
tools/render/render plugins/Iris/build/native/iris.dylib --program 0 --in drums --out iris.wav
.venv/bin/python -I plugins/Iris/tests/check.py            # all checks, about 10 seconds
```

`tests/check.py` plays a fixed input (a 120 bpm drum loop over a held Cmaj7 pad, peaking at
-6 dBFS) through `tests/fx_host.cpp`, a small VST2 host that sets and reads parameters by their
exact normalized values. It checks that program 0 is Init and equals the defaults; that every
program recalls the same values and samples whether loaded or set by name; that every program
is finite, under 0 dBFS, free of DC, with an audible wet signal and an output within 4 dB of
the bank median; that no two programs differ in fewer than two parameters; the CPU of the
costliest programs; and the Dice: each mode moves only its group and never a kept parameter,
the button springs back, every roll sounds within 10 dB of Init on the same input, and the
fixes above hold.

## Licence

MIT. All DSP is original to this project (grain engine in `shared/peacock/grain.h`). The SDK
framework is used under its own licence.
