# Comet

A sound that moves around you, for Akai MPC standalone hardware, by Peacock.

Comet takes the input and flies it round the listener on a **path**: circling the head,
weaving a figure of eight over it, swinging past the front like a pendulum, flying past from
far away, or wandering slowly in three dimensions. On **headphones** it is binaural, from a
computed spherical head: the far ear hears the sound later and darker, a notch in the top end
climbs as the sound rises, and a sound behind is duller than one in front. On **speakers** it
pans. In both, **distance** is level, air and room, and movement towards or away from you
bends the pitch exactly as a passing car does (**Doppler**). The path runs free or one cycle
per bar, locked to the song.

It is built for a synth line circling slowly over a mix, a hi-hat that flies past on every bar
with its pitch bending, a pad that drifts in from far away, and a voice whispering at one ear.

## Requirements and install

- MPC OS **3.10.1 or later**, with external plugins enabled: Preferences → Enhancements (Beta)
  → turn on *Enable Enhancements* and *External Plugin Support*.
- Copy the folder `Peacock - VST - Comet` into a folder named `VST2 Plugins` at the root of a
  USB drive or SD card. Add Comet as an insert effect: it is listed under External Plugins.
- **MPC Sample**: Comet also runs there as a Knob FX (firmware **v1.4.0 or later**; MIDI Config
  → Dev Enhancements (Beta) → Custom Plug-In Support; copy the folder to `VST2 Plugins` on the
  microSD card in SD Card Access mode). It appears at the bottom of the FX Select list.
- The binaural cues are made for **headphones**. On speakers, set Mode to Speakers.

Third-party plugins can crash the MPC. Save your project before trying a new plugin.

## Signal flow

```
sources       the input's left and right, Spread apart on the path (Spread 0: one source)
per source    air (distance) > pinna notch (height) > back shelf (behind) > delay line
per ear       read the line at Doppler delay + the ear's delay round the head (ITD)
              > head-shadow shelf > the ear's gain (distance, ILD, loudness held even)
room          the sources' sound > 60 Hz high-pass > 8 early reflections > 4-line tail
wet           Tone(direct + Room × room)
out           dry + (soft clip(wet × Output) − dry) × Mix, the dry as late as the latency × Output
```

Every 32 samples Comet works out where each source is and ramps every delay, gain and filter
setting in a straight line to its new value across the next 32 samples, so nothing steps.

The soft clip is on the wet alone, before it meets the dry: transparent to -1.94 dBFS, then a
tanh shoulder that cannot pass -1.00 dBFS, so the wet cannot pass the set's peak rule whatever
the input, Dice roll or near source. The dry never goes through it: Mix 0 is the input times
Output, sample for sample, as late as the latency (16 samples at 44.1 kHz, 17 at 48 kHz, 29 at
96 kHz), at any level. Mixed, the programs' levels keep the sum under the rule on the set's drum
loop and pad.

### The head (Headphones)

No measured HRTF: a rigid sphere of 8.75 cm radius, computed (Brown and Duda's structural
model). Each ear gets:

- **Interaural time difference.** The extra path round the head to that ear, read from the
  delay line through an 8-tap windowed sinc, so the difference between the ears is
  Woodworth's (a / c)(θ + sin θ): 0.66 ms with the source at one ear.
- **Head shadow.** A shelf at 1.25 kHz that lifts the highs at the near ear (up to +8.4 dB)
  and cuts them at the far one (down to -17.6 dB), flat for a source straight ahead. Only its
  depth moves; its corner never does, so a moving source cannot zipper it.
- **Height.** A notch in the 4–15 kHz range that climbs an octave from 5.3 kHz at 45° below ear
  level to 10.6 kHz at 45° above, as the first pinna notch of measured heads does, 10 dB deep on
  the horizon and fading out towards straight up and straight down.
- **Behind.** A shelf 7 dB down above 3 kHz as the source goes behind you: the colour that
  tells 30° from 150°, which share the same time and level differences.
- **Even loudness.** The ears' gains are normalised by the power of their shelves and notch,
  computed for the plugin's exact digital filters over a loudness-weighted band, so a circling
  source does not swell at the sides or fade behind (see the ripple figures below).

### Speakers

An equal-power pan on the source's left-right position, with no time difference between the
channels (it smears on speakers), no head shadow and no notch. The back shelf, the distance
cues, the Doppler and the room stay. Switching Mode crossfades every cue over 150 ms.

### Distance and Doppler

- **Level** falls as distance does (6 dB per doubling), with a 0.5 m near-field limit, unity
  at 2 m: +9.3 dB at 0.5 m, -23.4 dB at 30 m.
- **Air** is a low-pass that closes with distance: 21.6 kHz at 2 m, 2.6 kHz at 30 m.
- **Doppler** comes from the delay line itself. The delay is the source's distance over the
  speed of sound, and each source's position is computed at the moment its sound left it, so
  the pitch you hear is f × c / (c + v) exactly, the formula for a moving source. The delay is
  counted from the path's nearest point, so the closest moment is on time and only the
  movement adds delay. **Doppler** scales it (0: none, 200 %: twice the physics).
- **Bounded.** The delay never moves faster than a quarter of a sample per sample, so the pitch
  never bends more than +5 or -3.9 semitones, whatever happens. A jump of position (a path
  switch, a relocation of the song, a Sync or Division change) glides over 350 ms in angle and
  log distance, the short way round: the source swings round your head to its new place, never
  through it.

### The paths

| Path | Where the source goes | Width | Distance |
|---|---|---|---|
| Circle | round the head, level | | radius |
| Figure 8 | round the right ear, over the head, round the left ear, over the head | front-back extent | lobe size; crosses 0.45 × Distance overhead |
| Swing | a pendulum in front: nearest and lowest at the centre, farther and higher at the ends | arc ±20° to ±120° | nearest point |
| Fly-by | a straight line from far left to far right, every cycle | length, 1.5 to 10 × Distance each side | closest approach |
| Wander | a slow, smooth random flight in azimuth, height and distance | how far it roams | centre distance |
| Manual | a fixed point: Azimuth, Elevation and Distance place it | | where |

Then **Tilt** tips the path's plane (the front rises, the back falls), **Azimuth** turns the
whole path round your head, **Elevation** lifts it, and **Drift** adds a slow random wander
(±60° around, ±20° up and down, ±half an octave of distance at 100 %), the set's instability
on any path.

A fly-by is silent for the first and last 2 % of its cycle and fades over 10 %, so the jump
back to the start is never heard. Its length is capped so its speed stays under a fifth of
the speed of sound (at Doppler 100 %): a fast division shortens the flight rather than
shrieking.

**Sync** on, with the transport playing, makes the path's phase the song position over the
**Division**: the same place at the same beat, at any block size, from any start point.
Stopped, it runs on at the host tempo. Sync off, **Rate** sets cycles per second. **Phase**
shifts where on the path the cycle starts. Wander is a function of the path's phase, so a
synced wander takes the same flight at the same bar every time; Drift runs on its own clock.

### Room and Tone

**Room** is a mono send of the sources' sound through a 60 Hz high-pass, eight early
reflections (1.5 to 54 ms after the direct sound, by Size), each favouring one ear, and a short
diffuse tail of four delay lines (0.25 s at Size 0 to 2 s at Size 100, damped above 5 kHz, a
soft clipper in every line). The send falls with distance far more slowly than the direct
sound, so a near source sits in front of the room and a far one inside it (+14 dB direct over
room at 1 m, -3.6 dB at 30 m). Room 0 is off. **Tone** tilts the wet round 900 Hz, ±3 dB each
side at the ends.

### Spread

Spread splits a stereo input into two sources, the left channel Spread/2 to the left of the
path and the right channel Spread/2 to the right, both on the path. At 0 they are one source
(the input's mono sum: identical output for a left-only or right-only input). A mono input
works at any Spread.

## Controls

| # | Control | Range | What it does |
|---|---|---|---|
| 0 | Output | -24..+12 dB | Master level |
| 1 | Mix | 0..100 % | Dry/wet |
| 2 | Mode | Headphones/Speakers | Binaural, or panned (see Signal flow) |
| 3 | Path | Circle, Figure 8, Swing, Fly-by, Wander, Manual | The shape of the flight |
| 4 | Sync | Off/On | On: one cycle per Division, locked to the bar |
| 5 | Rate | 0.02..8 Hz | Cycles per second (Sync Off), default 0.25 Hz |
| 6 | Division | 1/16 .. 16/1 | One cycle per division (Sync On), default 1/1 (one bar) |
| 7 | Phase | 0..360° | Where on the path the cycle starts |
| 8 | Distance | 0.5..30 m | The path's distance: radius, closest approach; default 2 m |
| 9 | Width | 0..100 % | The path's extent: swing arc, fly-by length, Figure 8 lobes, how far Wander roams |
| 10 | Tilt | -90..+90° | Tips the path's plane: the front rises, the back falls |
| 11 | Azimuth | -180..+180° | Turns the whole path (Manual: where it is); positive is right |
| 12 | Elevation | -90..+90° | Lifts the whole path (Manual: how high) |
| 13 | Spread | 0..180° | The angle between the input's left and right sources |
| 14 | Drift | 0..100 % | A slow random wander added to any path |
| 15 | Doppler | 0..200 % | How much movement bends the pitch; 100 % is physics |
| 16 | Room | 0..100 % | Early reflections and a short tail; off at 0 |
| 17 | Size | 0..100 % | The room: reflection spacing and decay |
| 18 | Tone | -100..+100 % | A tilt on the wet: darker (-) or brighter (+) |
| 19–22 | Viz A FR, BR, BL, FL | | Source A (the input's left) on the radar, one quadrant each (display only) |
| 23–26 | Viz B FR, BR, BL, FL | | Source B (the input's right), dark at Spread 0 (display only) |
| 27 | Viz Doppler | | The pitch shift heard: the meter under the radar (display only) |
| 28 | Viz Elev | | The sources' height (display only) |
| 29 | Dice | Off/On | Momentary: rolls a new patch (see Dice below) |
| 30 | Dice Mode | All/Sound/Motion/Nudge | What Dice rolls |

On the MPC the controls are on three pages of Q-Links: PATH (Path, Distance, Width, Tilt;
Sync, Rate or Division, Phase), SPACE (Azimuth, Elevation, Spread, Drift; Room, Size, Doppler,
Tone) and OUTPUT (Mode, Output), plus the DICE page, with Mix on its own on every page. The
screen is a radar seen from above: your head at the centre, rings at 1, 4, 16 and 64 m, and the
comet on its path, its tail blue while it approaches (pitch up) and red as it recedes.

### Settings worth knowing

- **Init circles your head once a bar at 2 m**, with a little room. Put it on a sustained
  sound first: a pad, a drone, a held chord. On drums, try a fly-by.
- **A hi-hat that flies past every bar**: Fly-by, 1/1, Distance 1.5–2 m, Width 60–70. Lower
  Distance and the pass is closer, louder and bends more.
- **Doppler 0** keeps the movement and removes the pitch bend, for a sound that must stay in
  tune (a lead, a vocal). Doppler 150–200 on a slow Swing is a tape-like wobble.
- **Spread 180** on a stereo input puts its two channels opposite each other on the path: on
  a Circle they chase each other round your head.
- **Manual with Drift** is a sound that hovers in one place and never quite holds still.
- **Distance is loud.** 0.5 m is +9 dB, 10 m -14 dB. The factory programs carry an Output trim
  for that; when you turn Distance yourself, follow it with Output.
- **Mode Speakers** for a mix that will play on speakers: the binaural time differences comb
  when two speakers play them.

## Knob FX (MPC Sample)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| Knobs | Path | Rate (Division) | Mix |
| SHIFT | Distance | Room | Spread |

Knob 2 is Division, labelled Rate: Sync is on by default, and with it on Division is what sets
the speed (Rate does nothing until Sync is off, which a Knob FX cannot reach).

## Programs

**Init** is program 0, what a fresh Comet loads: Headphones, Circle, one cycle per bar synced,
Distance 2 m, Width 50 %, Room 20 %, Size 40 %, Doppler 100 %, Mix 100 %.

64 programs in eight categories of eight, each named with its category tag:

- **ORBIT**, circles round the head at every height, size and speed: Slow Halo, Tight Ring,
  Tilted Ring, Overhead, Twin Moons, Wide Lap, Spin Cycle, Free Float.
- **FLYBY**, from far one side to far the other, every cycle, the pitch bending as it passes:
  Passing Car, Hat Jet, Low Overhead, Far Train, Pair Pass, Back Pass, Strafe, Drift Past.
- **SWING**, a pendulum past the front, the back or the side: Pendulum, Wide Arc, Metronome,
  Behind You, Side Sway, Rising Arc, Stereo Fan, Hammock.
- **WANDER**, a slow random flight in three dimensions: Firefly, Moth Lamp, Lost Signal, Ghost
  Room, Pollen, Unsteady, High Drift, Slow Tide.
- **NEAR**, inside arm's reach, where the head's shadow is strongest: Whisper Left, Ear Circle,
  Over Shoulder, Fly in Ear, Headband, Close Swing, Breath Front, Crown Hum.
- **FAR**, 8 to 10 m away, in the air and the room: Distant Orbit, Over the Hill, Thunderhead,
  Night Train, Behind the Hill, Radio Tower, Wide Figure, Echo Valley.
- **ROOM**, the same flights in rooms from a dead booth to a cathedral: Small Studio, Hall
  Orbit, Tiled Bath, Cathedral, Dead Booth, Warehouse, Car Park, Dark Chamber.
- **FX**, movement as an instrument: Pitch Wobble, Doppler Siren, Rotary, Drunk Bee, Glitch
  Swarm, Seasick, Haunted Half, Speaker Spin.

Four programs are made for speakers (FLYBY Far Train, ROOM Hall Orbit, FX Rotary, FX Speaker
Spin); the rest are binaural. On a drum loop over a sustained chord the bank's median sits
1.0 dB under the input and every program lies within -4.4 and +0.5 dB of the median (Init
+0.2), so a program change is never a jump in level. The NEAR programs carry -6.5 to -9.5 dB of Output and the FAR ones +7.5 to +12 dB,
to undo the distance law; the fly-bys sit lowest (-3 to -4.4 dB), since they spend most of
their cycle far away.

## Dice

Dice rolls a new patch from ranges chosen to sound like Comet at its best, never the knobs'
full travel. Dice Mode picks what a press rolls:

- **Sound**, where the source flies: Path (Circle most often, then Figure 8, Swing, Fly-by and
  Wander; never Manual), Distance 1–6 m, Width 20–90 %, Tilt ±35° (0 four times in ten),
  Elevation -10..+35° (0 half the time), Azimuth (ahead four times in nine, else ±45°, ±90°,
  180°), Spread 20–120° (0 a third of the time), Room 5–60 %, Size 10–90 %, Tone -40..+20 %,
  Doppler 60–160 % (100 half the time).
- **Motion**, how it moves: Sync (on two times in three), Division 1/4 to 8/1 (mostly 1/1 and
  2/1), Rate 0.05–1.2 Hz, Phase (0, 90, 180, 270°), Drift 0–60 % (0 four times in ten).
- **All** rolls both; **Nudge** moves every rolled knob by a tenth of its range at most and
  changes a choice one time in five, so the patch varies rather than changes.
- **Never rolled**: Output, Mix, Mode, the Viz parameters, Dice and Dice Mode. A program change
  leaves Dice Mode alone.

A Sound or All roll that lands on a Fly-by farther than 3 m is brought into 1–3 m: a fly-by
spends most of its cycle far away, and farther it is mostly silence.

Measured on the drum-and-chord input, Sound rolls land -4.2..+6.1 dB from Init, Motion
-1.2..+1.0, Nudge -5.6..+4.6, and 40 rolls of All -8.1..+8.1 dB across all five paths. The
spread is the distance law: a roll at 1 m is 5 dB louder than Init's 2 m, one at 6 m 9 dB
quieter. A near roll's peaks reach the wet's soft clip, -1.00 dBFS (a roll keeps Mix, and at
Init's Mix 100 the wet is what leaves).

## CPU

Measured with the render harness on a desktop CPU, as a share of real time. The project's
budget on this harness is 0.3 % for a typical program and 0.6 % for the worst case, its
stand-in for 8 % and 15 % of an MPC Live II core:

- Init: **0.23 %**
- All 65 programs: 0.22–0.25 % (FX Rotary the heaviest)
- Worst settings found (Spread 180, Room 100, Size 100, Fly-by at 8 Hz free, Drift 100,
  Doppler 200, Tone -100): **0.23 %**

Each figure is the lowest of several runs on a busy machine (single runs beside other builds
read up to 0.83 %). The load hardly moves with the settings: every sample is the same work
whatever the knobs say, two sources × two ears of an 8-tap sinc read, a few one-poles, and the
room, which runs even at Room 0 so it is never a step to turn up.

## Tests

```
python3 vendor/mpc-plugin-builder-sdk/tools/build.py plugins/Comet
python3 tools/verify_all.py Comet
.venv/bin/python -I plugins/Comet/tests/check.py                       # every check, about a minute
.venv/bin/python -I plugins/Comet/tests/check.py --only head,doppler --keep /tmp/comet
```

`tests/check.py` renders scenarios through `tools/render/render` and measures them. The bank,
Dice and level checks use `tests/fx_host.cpp`, compiled on demand, which plays a fixed input (a
drum loop over a sustained chord, 8 s at 120 bpm), can start the song mid-way or stopped, and
reads every parameter back. 66 checks, all passing; the results behind them:

| Check | Result |
|---|---|
| ITD by cross-correlation at 0 / 45 / 90 / 135°, against Woodworth (a / c)(θ + sin θ) | 0.000 / 0.388 / 0.660 / 0.391 ms against 0.000 / 0.381 / 0.656 / 0.381; worst error 0.010 ms |
| ILD R-L at 45° (and 135°), 0.5 / 1 / 2 / 4 / 8 kHz, against Brown and Duda's model | +2.5 / +5.8 / +10.2 / +14.1 / +16.8 dB against +2.4 / +5.6 / +10.0 / +14.1 / +16.7 (135° within 0.1 dB of 45°) |
| ILD R-L at 90° | +3.3 / +6.9 / +10.9 / +13.7 / +15.1 dB against +3.2 / +6.7 / +10.7 / +13.7 / +15.0; worst error over all angles 0.23 dB; 0° exactly 0 |
| The same against an exact rigid sphere (Rayleigh series) | 45°: +2.0 / +5.4 / +7.4 / +8.9 / +11.3 dB; 90°: +1.8 / +3.0 / +3.8 / +4.7 / +6.1 (see Known limits) |
| Low-frequency ITD (phase, 500 Hz) at 45 / 90° | 0.574 / 0.866 ms against the exact sphere's 0.555 / 0.772 |
| Pinna notch by elevation | -30° 5.93 kHz, 0° 7.48, +30° 9.41, +60° 11.71 kHz; 8.4 dB deep at 0° |
| Behind against in front, 5–10 kHz against 300–800 Hz | 3.8 dB darker |
| Doppler on a 1 kHz tone, Fly-by at 25 m/s (Distance 5, Width 100), Speakers | 932.4..1078.0 Hz; at the fastest approach 1077.9 Hz against f c / (c - v) = 1077.9 Hz (v 24.8 m/s); p99 error 0.82 cents |
| The same at 5.75 m/s, Doppler 100 and 200 %, Speakers | 1016.6 Hz against 1016.6 (v 5.6 m/s), 1033.7 against 1033.7 (v 11.2 m/s at 200 %); p99 error 0.65 and 0.52 cents |
| The same three, Headphones | identical extremes; p99 error 4.2 / 2.8 / 2.4 cents (each ear has its own path, see Known limits) |
| Doppler on jumps at Doppler 200 % (Distance 0.5 → 30 → 0.5 m, Azimuth 0 → 180°, Manual → Fly-by → Manual) | -2.11..+3.77 semitones, inside the bound -3.86..+4.98 |
| Synced period, 1/1 at 120 bpm / 1/2 at 90 / 1/8T at 120 | 2.000 / 1.333 / 0.1667 s, exactly the bar; phase within 0.45 / 0.25 / 0.40 ms of the song position |
| Started 1.5 bars into the song, stopped transport, free 0.5 Hz | first front pass at 1.000 s, as the bar says; period 2.000 s at the host tempo; 2.000 s |
| Loudness ripple over a circle at 2 m, a pink multisine, K-weighted, 24 positions standing and a 0.125 Hz circle in 20 bins | Headphones 0.48 dB standing, 0.45 dB moving; Speakers 0.25 / 0.25 dB |
| Mono sum over the circle | Headphones -3.18 dB at worst (105°), Speakers -3.07 dB (90°, the pan law), against the front |
| Distance law, 0.5 m to 30 m | +9.3 / +5.3 / 0.0 / -5.8 / -11.8 / -17.8 / -23.4 dB at 0.5 / 1 / 2 / 4 / 8 / 16 / 30 m, within 0.13 dB of the formula |
| Air | the top falls 6.9 dB against the lows at 30 m, monotonic |
| Direct-to-room, Room 50 | +14.0 dB at 1 m, +12.7, +8.8, +4.7, +0.3, -3.6 dB at 30 m |
| Room 0 | off: nothing after the direct sound (-240 dB) |
| Room 100, Size 100, 20 s of noise | peak -2.45 dBFS, no growth (-3.4 dB late against early), -188 dB 5 s after the input stops |
| Clicks on path, mode, place (Azimuth, Elevation, Distance 0.5 ↔ 30, Spread), motion (Division, Phase, Sync, Rate, Width, Tilt) and colour (Room, Size, Tone, Doppler, Mix, Drift, Output) moves, on a 220 Hz sine and a pad | nothing detectable (0.0x), largest sample step 0.58 of the signal's own slope; limit 4x |
| Clicks while each path runs undisturbed | nothing detectable (0.0x) |
| Clicks across program changes through every category, drums | worst 3.1x, 60 dB under the signal |
| Detector control: a 0.04 dB gain step and a one-sample -60 dBFS tick, injected | seen at 6.0x and 21.2x, at the right instant |
| Spread 0 / 180 | a left-only and a right-only input give identical output / sit -13.3 and +13.3 dB to their sides |
| Spread level, 0 to 180° | moves 1.49 dB on stereo noise, 1.42 dB on mono |
| Mono input | front balance 0 dB |
| Latency | 16 samples reported at 44.1 kHz, the dry and the wet's front both 16 late, both modes, Mix 0 and 100 (17 at 48 kHz and 29 at 96 kHz, measured with an impulse) |
| Mix 0, a 220 Hz sine at -0.2 dBFS and the drum loop at -0.1 dBFS | the input itself, 16 samples late: peak unchanged, every sample within 1.2e-7 (`tools/verify_all.py`'s dry check) |
| Program recall, all 65, dumped and set back by name | identical values, identical audio (max sample difference 0) |
| Program 0 | named Init, equal to the defaults, the brief's Init |
| Names | 65, longest 19 characters, eight contiguous category blocks of eight |
| Distinct | every pair at least 2 parameters apart |
| All 65 programs on the fixed input, block 128; one per category at blocks 32 and 512 | no NaN/Inf, peaks at or under -1 dBFS (the Mix 100 programs reach the wet's soft clip at -1.00; FX Haunted Half, half dry, -1.32), nothing silent, no DC |
| Bank loudness | median 1.0 dB under the input; every program within -4.4 (FLYBY Strafe) / +0.5 dB (SWING Behind You) of the median (window 6 dB) |
| Dice, 8 rolls per mode from Init | each mode moves only its group; Output, Mix, Mode and Dice Mode never move; Dice springs back; 8 distinct patches per mode; peaks at most -1.00 dBFS |
| Nudge | largest step 0.25 of a knob (Phase, a picked value) |
| 40 All rolls | -8.1..+8.1 dB vs Init (limit 10), all five paths reached |
| A program change | keeps Dice Mode |
| A roll reaches the host | every changed parameter reported with its final value, at most 12 per 1/30 s tick |
| CPU | see above |

`verify_all.py Comet`: validator 0 errors 0 warnings, host_sim clean at blocks 32, 128 and 512,
every program finite, under 0 dBFS, no DC; on the set's drum loop the bank sits 0.1 LU under the
input (Init 0.4 LU over) and no program passes -1 dBFS; its dry check finds Mix 0 the input
itself, 16 samples late, to 1.2e-7.

The click detector is Helix's (see its README): each 1 ms frame of the output above 9 kHz
against the 90th percentile of the frames within ±250 ms, on inputs with nothing above 400 Hz,
so a step in a delay, gain or filter shows as a frame far over its neighbours. A second measure
takes the largest sample-to-sample step against the largest the input itself can make.

Render demos with the harness: `tools/render/render plugins/Comet/build/native/comet.dylib
--in drums --set Path=Fly-by --set Division="4/1" --set Width=70 --seconds 8 --out
flyby.wav`, and listen on headphones.

## Known limits

- **A computed head, not yours.** No measured HRTF: the cues are a sphere's, a notch and a
  shelf. Left and right are firm, front and back rest on the 3.8 dB back shelf, and height on
  the notch alone, which some listeners hear weakly. The checks measure the cues, not what a
  listener perceives.
- **The ILD is Brown and Duda's.** Their one-pole shelf gives 2–10 dB more high-frequency level
  difference than an exact rigid sphere, most at 90°, where the sphere's bright spot lifts the
  far ear. The time differences are the sphere's.
- **Doppler on headphones is per ear.** Each ear's distance changes at its own rate as the
  source turns, so each ear hears its own shift: up to 4 cents (p99) from the formula, which is
  for the head's centre. On speakers it is within 1 cent.
- **Distance is loud or quiet on purpose.** 0.5 m is +9 dB and 30 m -23 dB. Programs carry an
  Output trim; FAR Radio Tower's is at the +12 dB limit, and it sits 1.3 dB quieter than Init.
- **A fly-by is mostly far away.** Over a cycle it is quieter than a circle at the same
  Distance, and silent for 4 % of it around the jump back.
- **Binaural on speakers combs.** In Headphones mode the time differences between the ears
  comb when two speakers play them; that is what Speakers mode is for. The mono sum stays
  within 3.2 dB of the front over a circle in both modes.
- **Tail length is not reported** (`tailSamples` 0): at Size 100 the room rings for about 2 s.
- **16 samples of latency at 44.1 kHz** (0.36 ms), 17 at 48 kHz and 29 at 96 kHz, reported to
  the host at each rate and matched on the dry path. The VST3 build forwards it.

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `PcMt`, Knob FX mapping).
- `src/Comet.cpp`: parameters, programs, Dice, the paths and the clock, the control-rate
  geometry (emission time, delays, ear gains, glides) and the per-sample signal flow.
- `src/comet_dsp.h`: positions and smooth noise, the head model and its loudness tables, the
  windowed-sinc delay line, the notch, the room and the soft clip.
- `ui.json`: the fallback skin (SDK UI kit). The generated skin in `skins/` wins when present;
  its scene is `ui/art_comet.py`.
- `tests/check.py`: the sound checks above.
- `tests/fx_host.cpp`: a minimal host for the bank, Dice and level checks (fixed input, song
  position or stopped transport, parameter dumps, timed sets and program changes, automation
  reports).

## Licence

MIT. Uses the MPC Plugin SDK framework (MIT, inMusic Brands) and Peacock's shared code (MIT):
`peacock::Dice`, `peacock::VizValue`, `peacock::vizParam` and `peacock::valueWithUnit`. The head
model follows Brown and Duda (1998) and Woodworth's ITD formula; the code is written for this
plugin. No third-party code beyond those.
