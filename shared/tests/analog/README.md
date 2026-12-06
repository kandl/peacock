# The analog core: `shared/peacock/analog.h`

One oscillator and filter core shared by Mirage (eight-voice polysynth), Ember (mono synth)
and Tide (filter effect), so a Ladder sounds the same in all three. Header-only, namespace
`peacock::analog`, every piece a template on `float`, `f4` or `f8` (one voice per lane).

```bash
.venv/bin/python -I shared/tests/analog/run.py        # build, render, measure: about 10 s
.venv/bin/python -I shared/tests/analog/run.py cpu    # only the timings
```

`run.py` builds `probe.cpp` (which includes only the header) with the plugins' flags
(`-std=c++17 -O2 -Wall -Wextra`, plus `-Werror`), compiles it for the MPC's arm32
(`cortex_a17`) and arm64 targets with the SDK's zig, renders into a temporary folder, prints
the tables below and exits non-zero if a check fails.

## API

```cpp
using namespace peacock::analog;                    // T = float, f4 or f8
Osc<T> o;  o.reset();  o.setPhase(lane, 0.0f);      // optional phase reset on note on
Mix<T> m;  m.saw = 1; m.pulse = 0.5; m.tri, m.sine, m.sub;  // levels, mixed in one call
T y  = o.next(hz / sr, pw, m);                      // inc 0..0.45 per sample; pw 0.02..0.98
T y2 = slave.next(hz2 / sr, pw, m2, o);             // hard sync to o (process o first)
                                                    // linear FM: inc * (1 + index * mod), inc >= 0
Ladder<T> f; f.prepare(sr); f.reset(); f.setCompensation(0..1);
auto l = f.process(x, cutoffHz, res, drive);        // l.lp24, l.lp12, l.bp, l.hp
Svf<T> s;    auto v = s.process(x, cutoffHz, res, drive);   // v.lp, v.bp, v.hp, v.morph(0..1)
Scream<T> k; auto w = k.process(x, cutoffHz, res, drive);   // w.lp
HighPass<T> h; h.setCutoff(hz); T z = h.process(x); // per block cutoff, no resonance
Oversampler2x<T> os; T y1 = os.down(a, b); os.up(x, a, b);  // 2x <-> 1x, 13.5 samples late
Drift<T> d; d.seed(lane, voiceSeed); d.setRate(0.3f, sr / 16); T w = d.next();  // -1..1
Env<T> e;  e.set(aMs, dMs, sus, rMs, sr); e.gate(lane, on); T a = e.next();
fastTanh(x), fastExp2(x), rcp(x), sinTurns(phase), knee(x, limit), onePoleG(fc / sr)
```

- `cutoffHz` is per sample (audio-rate FM works), clamped to 5 Hz .. 0.45 x sr, prewarped.
- `res` 0..1. Ladder self-oscillates from 0.87, Scream from 0.91, Svf never (Q 50 at 1).
- `drive` 0..1 is input gain x1..x16 into the filter's nonlinearity, with makeup x1..x0.25.
- `Osc` output is 2 samples late (`Osc<T>::kLatency`): the 4-point BLEP needs two samples
  either side of a step, and that also corrects steps it cannot predict (sync, FM).

## Measurements (M1 Max, 44.1 kHz)

### Aliasing: worst alias in 20 Hz..16 kHz, dB under the fundamental

| Wave | 220 Hz | 1 kHz | 2.5 kHz | 4.5 kHz | uncorrected at 1 kHz | at 4.5 kHz |
|---|---|---|---|---|---|---|
| saw | -69.7 | -59.3 | -53.7 | -52.8 | -29.6 | -16.5 |
| square | -70.4 | -59.3 | -61.6 | -52.8 | -29.6 | -16.7 |
| pulse 25 % | -68.1 | -59.0 | -61.6 | -52.8 | -26.9 | -16.5 |
| tri | -112.6 | -88.6 | -83.9 | -69.7 | -58.9 | -33.5 |

Aim was -60 dB at 1 kHz and -40 dB at 4.5 kHz: 1 kHz is 0.7 dB short, 4.5 kHz beats it by
13 dB. The kernel (4-point cubic B-spline polyBLEP) is what sets these. Its cost is a softer
top: steps lose 3 dB at 10 kHz and 7.9 dB at 16 kHz at 44.1 kHz (computed from the kernel;
0.7 dB at 10 kHz at 88.2 kHz). A 2-point polyBLEP would be brighter but alias at -44 dB and
-35 dB.

### Hard sync: a saw synced to a master, ratio 1..8 in steps of 0.25 (29 ratios)

| Master | corrected: worst | median | uncorrected: worst | median |
|---|---|---|---|---|
| 220 Hz | -51.1 | -57.5 | -21.8 | -28.2 |
| 880 Hz | -38.2 | -50.4 | -11.9 | -17.2 |

Alias in dB under the strongest harmonic of the master. The uncorrected reference resets at
the exact fractional position but adds no BLEP. The 880 Hz worst case is ratio 8 (a 7 kHz
slave, beyond the 5 kHz the oscillator is clean to). The sweep is measured at fixed ratios:
a synced output is periodic at the master, so each ratio's inharmonic content is the alias.

### Filters

Cutoff accuracy at resonance 0, measured / set - 1 in % (the frequency where each response
crosses its level at the cutoff: -12 dB for four poles, -6 dB for two, -3 dB for one):

| Filter | 50 | 100 | 200 | 500 | 1000 | 2000 | 5000 | 8000 | 12000 |
|---|---|---|---|---|---|---|---|---|---|
| ladder24 | -0.05 | -0.04 | -0.02 | +0.01 | +0.03 | +0.02 | -0.05 | +0.02 | +0.00 |
| ladder12 | -0.05 | -0.04 | -0.02 | +0.01 | +0.03 | +0.02 | -0.05 | +0.02 | +0.00 |
| svf lp | -0.01 | -0.01 | -0.01 | -0.01 | -0.01 | -0.01 | -0.01 | -0.01 | -0.00 |
| scream | +0.09 | +0.02 | +0.01 | +0.05 | +0.08 | +0.08 | -0.01 | +0.06 | +0.04 |
| highpass | -0.03 | -0.02 | -0.01 | +0.02 | +0.05 | +0.04 | -0.04 | +0.03 | +0.01 |

Ladder self-oscillation at resonance 1, no input (no tuning table: the extrapolated
saturation gain keeps it in tune):

| Cutoff | drive 0: cents | level dBFS | THD dB | rise ms | drive 0.5: cents | drive 1: cents | level dBFS |
|---|---|---|---|---|---|---|---|
| 32.7 Hz (C1) | +0.3 | -12.4 | -55 | 1907 | +0.3 | +0.3 | -24.4 |
| 65.4 Hz | -0.8 | -12.2 | -55 | 958 | -0.8 | -0.8 | -24.3 |
| 130.8 Hz | -0.6 | -12.3 | -55 | 480 | -0.6 | -0.6 | -24.3 |
| 261.6 Hz | -0.3 | -12.3 | -55 | 241 | -0.3 | -0.3 | -24.3 |
| 523.3 Hz | +0.2 | -12.4 | -55 | 120 | +0.2 | +0.2 | -24.4 |
| 1046.5 Hz (C6) | +1.7 | -12.8 | -56 | 59 | +1.7 | +1.7 | -24.9 |
| 2093.0 Hz | +8.3 | -14.4 | -57 | 29 | +8.3 | +8.3 | -26.5 |

"Rise" is from silence to half the final level, starting from the ladder's -120 dB noise
floor; any input excites it at once.

Levels: passband gain of a 100 Hz sine at 0.25 (cutoff 2 kHz), and a 110 Hz saw at 0.5
(cutoff 1 kHz):

| Filter | 100 Hz gain dB | saw RMS dBFS | saw peak dBFS |
|---|---|---|---|
| ladder24 res 0 | -0.08 | -11.94 | -7.34 |
| ladder24 res 0.5 | -10.35 | -20.22 | -10.68 |
| ladder24 res 0.5, compensation 1 | 0.01 | -10.42 | -1.94 |
| ladder24 res 1 | -15.33 | -12.27 | -6.11 |
| ladder24 res 1, compensation 1 | -0.34 | -8.58 | -0.64 |
| svf lp res 0 | -0.03 | -11.53 | -6.72 |
| svf lp res 1 | 0.01 | -7.33 | 2.18 |
| scream res 0 | -0.10 | -11.65 | -7.08 |
| scream res 1 | -1.36 | -5.36 | 0.79 |

Stability: 60 s per filter, 8 lanes, white noise plus a full-scale square (so up to 2) in,
cutoff 20 Hz..20 kHz, resonance, drive (and compensation, morph) re-rolled every 32 samples,
the cutoff also swept at 50 Hz..3 kHz by up to 3 octaves:

| Filter | finite | peak | worst 1 s DC | last 1 s DC |
|---|---|---|---|---|
| ladder lp24 | yes | 4.12 | 0.074 | 0.028 |
| ladder hp24 | yes | 16.27 | 0.037 | 0.009 |
| svf morph | yes | 9.31 | 0.042 | 0.016 |
| scream | yes | 4.78 | 0.079 | 0.065 |
| highpass | yes | 5.84 | 0.050 | 0.028 |

The DC is what one second of a low square leaves in a mean, not a drift: it does not grow.
The hp24 peak is the tap's resonant gain at drive x16, bounded by the tanh (|u| <= 2).

### Lanes

The 8-lane path against 8 scalar runs with the same per-lane inputs, 1 s, every piece
(oscillator with sync and FM, the three filters, high-pass, oversampler, drift, envelope):
identical samples, difference 0.

### CPU (ns per output sample, best of 7; the instance budget is 68 ns)

| Case | ns / sample | % of real time |
|---|---|---|
| a: 8 voices on f8, 2 osc (saw + pulse) + Ladder | 36.3 | 0.160 % |
| a': the same, osc 2 hard-synced | 41.3 | 0.182 % |
| b: 8 voices, 2 osc + Svf | 38.3 | 0.169 % |
| b: 8 voices, 2 osc + Scream | 39.1 | 0.173 % |
| c: Ember, 3 osc + Ladder at 88.2 kHz + down | 35.8 | 0.158 % |

| Piece alone | 8 lanes (f8) | 1 lane (float) |
|---|---|---|
| Osc, saw + pulse | 5.5 | 3.5 |
| Osc pair: master saw + pulse, slave all five waves synced | 15.8 | 4.8 |
| Ladder | 11.9 | 11.5 |
| Svf | 13.9 | 13.8 |
| Scream | 16.1 | 16.0 |
| HighPass | 5.4 | 5.4 |
| Oversampler2x down | 11.6 | 4.8 |
| Drift, per call | 8.8 | 3.7 |
| Env, per sample | 12.5 | 9.6 |

Each figure varies about ±2 ns between runs; it reads high while the computer is busy.

## What a synth needs to know

- **Budget.** Case (a) takes 36 ns of Mirage's 68: about half, not well under half. What
  is left (envelopes, LFOs, matrix, mixing) must be control rate. The filters are bound by
  their per-sample feedback chain, so 8 lanes cost about what 1 lane does. Use 8 lanes
  where you can, and expect no saving from fewer voices.
- **Oscillator steps cost.** Two 8-lane `Osc` (saw + pulse) cost 9.5 ns when no lane meets a
  step. A chord from C3 to B4 adds 7 ns, because a step (wrap, pulse edge, triangle peak,
  sync reset) in any lane runs the correction for all eight. At level 0 the sine, the
  triangle's corners and the pulse's falling edge are skipped, so a saw-only pair costs 12.5
  ns on that chord against 16.6 for saw + pulse. A synced slave with all five waves costs
  about twice a saw + pulse `Osc`.
- **Cheapest filter** per sample: the Ladder (12 ns for 8 lanes), then Svf (14), then Scream
  (16). The HighPass is 5 ns.
- **Envelopes and drift at control rate.** `Env` per sample on 8 lanes is 12 ns. Run it every
  16 samples with `set(..., sr / 16)` and interpolate, as Orbit does. `Drift` is meant for
  control rate: a few cents of pitch, a few percent of cutoff.
- **Drive** keeps a driven signal's level, so a self-oscillating Ladder is 12 dB quieter at
  full drive. **Compensation** brings the bass back (-15 dB at res 1 without it). Its
  louder input also drives the tanh harder.
- **Self-oscillation from silence** builds up over about 60 cycles (0.5 s at C3, 2 s at C1).
  A note with any oscillator level starts it at once.
- **Ember at 2x**: `prepare(2 * sr)` the filter, pass `hz / (2 * sr)` to the oscillators,
  call twice and `down()` the pair. At 88.2 kHz aliasing falls far below these figures. The
  half-band costs 4.8 ns and adds 13.5 samples of latency.
- **Not measured on the MPC.** The CPU figures are from this M1 Max. The project's rule of
  thumb is 25x for the Cortex-A17, which puts (a) near 4 % of a core. The arm32 build
  compiles, but no figure comes from the hardware.
