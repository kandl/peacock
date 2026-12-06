# Peacock plugins

Ten synths and eighteen effects for Akai MPC standalone hardware. They also build as VST3
for macOS and Windows, and sound the same in a DAW as on the MPC.

| Synths | |
|---|---|
| [Plume](#plume) | granular synth that plays any sample |
| [Orbit](#orbit) | four-operator FM synth |
| [Strata](#strata) | wavetable synth |
| [Mirage](#mirage) | analog polysynth that drifts, wobbles and detunes |
| [Flint](#flint) | drum synth: eight voices, four models each |
| [Loom](#loom) | sampler: drifting tape loops, frozen pads and mosaics from one sample |
| [Ember](#ember) | mono analog synth with sync, feedback and three filters |
| [Glass](#glass) | struck, plucked, bowed and blown objects that do not exist |
| [Felt](#felt) | synthesised piano: felt, tines, reeds and toy rods, worn by tape |
| [Aura](#aura) | additive synth whose partials drift, shimmer and bloom |

| Effects | |
|---|---|
| [Iris](#iris) | granular clouds from the live signal |
| [Halo](#halo) | shimmer reverb |
| [Ferro](#ferro) | tape machine |
| [Cryo](#cryo) | delay you can freeze and stutter |
| [Pulse](#pulse) | trance gate and tremolo |
| [Dust](#dust) | bitcrusher and old vinyl |
| [Helix](#helix) | frequency shifter in a feedback loop: endless sweeps, climbing echoes |
| [Veil](#veil) | chorus, ensemble and dimension |
| [Prism](#prism) | spectral freeze, blur and drift |
| [Flare](#flare) | distortion that moves and rings |
| [Tide](#tide) | two resonant filters that never sit still |
| [Patina](#patina) | a layer of texture the track plays |
| [Shard](#shard) | break edits, live and on the beat |
| [Swarm](#swarm) | sixteen detuned copies that beat and drift |
| [Relic](#relic) | a tape loop that wears away a little more on every pass |
| [Comet](#comet) | binaural flight round your head, with distance and Doppler |
| [Moire](#moire) | phaser and flanger: drifting sweeps, through-zero tape and an endless climb |
| [Ripple](#ripple) | spectral delay: every band echoes at its own time |

## In every plugin

- **Init and a factory bank.** Program 0 is Init, a plain starting point. The bank after it is
  sorted by tag (`PAD`, `BASS`, `ECHO`, ...): 128 programs in each synth (81 in Loom), 65 in
  Flint, 65 to 83 in each effect.
- **Dice.** Rolls a random patch from sensible ranges. Dice Mode picks what it touches: All, Sound,
  Motion (LFOs, modulation, patterns), or Nudge, which moves everything a little from where it
  is. It never changes the output level, the dry/wet mix or Freeze.
- **Held notes stay held.** The melodic synths have eight voices (Felt sixteen, Ember is
  mono). When all are busy, a new note does not cut a chord you are holding, unless you set
  Steal to let it.
- **Knob FX.** Every effect also runs on the MPC Sample, on its three knobs plus three more
  with SHIFT.

---

## Synths

### Plume

<img src="ui/previews/Plume-GRAIN.png" width="560" alt="Plume, GRAIN page">

**Granular synth.** Every note you play cuts a sample into small grains and sprays them back
out. Long, overlapping grains over a choir become a pad that drifts slowly through the vowels.
Short grains with a plucked shape turn the same sample into a rain of mallet hits. Run the
playhead backwards and it comes in like a reversed tide.

Plume has eight sounds of its own to work on (Aurora, Glass, Strings, Mallets, Breath, Drone,
Pulse, Metal) and loads any WAV: on the MPC from its drives, in a DAW from your disk or by
dropping the file on the plugin.

- **Scan** moves through the sample at any speed, forwards, backwards or not at all. Start,
  End and a loop region choose the part that plays.
- **Spray**, **Pitch Rnd** and **Reverse** scatter the grains in time, pitch and direction.
  **Shift** makes some of them jump by an interval you set.
- Four grain shapes: Smooth, Soft, Perc (plucked) and Gate (choppy).
- A low, band or high pass filter that follows the note's envelope, and an LFO on position,
  cutoff and grain size, free or in time with the tempo.
- **Drift** lets each voice's pitch and grain position wander slowly on their own, so even a
  frozen cloud keeps moving. At 0 (the default) Plume sounds exactly as before.

**128 programs** in PAD, CLOUD, VOX, KEYS, BASS, DRONE, PULSE and FX. Try PAD Frozen Strings,
CLOUD Mallet Rain, VOX Low Monks, KEYS Music Box, DRONE Shruti Box, FX Reverse Tide.

All parameters and programs: [plugins/Plume](plugins/Plume/README.md)

### Orbit

<img src="ui/previews/Orbit-ORBIT.png" width="560" alt="Orbit, ORBIT page">

**FM synth.** Four operators in eight algorithms. Electric pianos, bells, slap bass, brass and
plucked strings are all in the bank. Then there is the dirtier side: any operator can switch
from FM to **Ring**, which multiplies it by the operator feeding it (clangs, robot voices), or
to **Fold**, which runs it through a wavefolder (growl).

- Every operator has its own ratio, wave (sine, triangle, saw, square, half sine, noise),
  envelope and level.
- A filter per voice (24 or 12 dB low pass, band pass, high pass) that the mod envelope can
  sweep.
- Two LFOs, a mod envelope and an 8-slot mod matrix. Its Noise source runs at audio rate, so it
  roughens a pitch or a filter instead of stepping it.
- Poly, Mono or Legato, with glide.
- **Drift** lets every operator of every voice wander slightly in pitch on its own, so the
  tone breathes. At 0 (the default) Orbit sounds exactly as before.

**128 programs** in KEYS, BELL, PLUCK, BASS, LEAD, BRASS, PAD, PERC and FX. Try KEYS Tine Keys,
BELL Gamelan, PLUCK Koto, BASS Slap Pop, BRASS Section Stab, PERC FM Kick.

All parameters and programs: [plugins/Orbit](plugins/Orbit/README.md)

### Strata

<img src="ui/previews/Strata-OSC%201.png" width="560" alt="Strata, OSC 1 page">

**Wavetable synth.** Three oscillators reading sixteen wavetables. Position sweeps through a
table without steps: Basic goes from sine to square, Vowel says A, E, I, O, U, Organ steps
through drawbar settings, Bell moves from the hum of a bell to its strike. **Warp** bends the
wave further before it plays (Bend, Sync, Mirror, Crush). The tables are computed when the
plugin loads, so there are no sample files.

- Up to four detuned copies per oscillator, a sub oscillator, and stereo noise from dark to
  bright.
- Osc 3 can frequency-modulate Osc 1 and 2, or ring-modulate Osc 1.
- Drive into a filter (low pass 24 or 12 dB, band pass, high pass, notch) with its own envelope.
- Two LFOs, a mod envelope and an 8-slot mod matrix, where Noise and Osc 3 work at audio rate.
- Poly, Mono or Legato, with glide.

**128 programs** in BASS, LEAD, PAD, KEYS, PLK, BELL, SEQ and FX; the SEQ ones move in time with
the tempo. Try BASS Detune Tread, BASS Acid Slide, LEAD Sync Lead, PAD Choir Ahh, SEQ Dub Wobble,
FX Dive Bomb.

All parameters and programs: [plugins/Strata](plugins/Strata/README.md)

### Mirage

<img src="ui/previews/Mirage-MIRAGE.png" width="560" alt="Mirage, MIRAGE page">

**Analog polysynth.** Every note plays on one to four voice cards, the way an old polysynth
stacks its cards on a key. Each card is a little off in its own way, each oscillator wanders,
one tape wobbles them all and a BBD ensemble widens the sum. With all of that at zero it is a
plain, playable two-oscillator synth. Turn it up and a chord beats, slides and drifts out of
tune like an old instrument. The first page, MIRAGE, puts the instability on the Q-Links, and
the panel shows each voice as a band of heat shimmer with a glint where its pitch has wandered.

- **Drift** lets each oscillator of each card wander on its own. **Vintage** gives every card
  its own tuning, cutoff, envelope speed and pulse width, a little off, for good.
- **Wobble** is one tape for every card, free or in time with the tempo. **Flutter** adds a
  faster, uneven wander.
- Two oscillators with saw and pulse at once, hard sync and Poly Mod, a sub and noise, a high
  pass, then a Ladder (24 or 12 dB) or an SVF filter that morphs from low pass to notch to high
  pass.
- **Ensemble**: I, II, I+II, or Drift, three slow lines that never line up the same way twice.
- Unison up to four cards a note, two LFOs, two envelopes and an 8-slot mod matrix. Poly, Mono,
  Legato or Poly 2, with glide.

**128 programs** in PAD, DRIFT, KEYS, POLY, BRASS, STRING, BASS, LEAD, PLUCK, TAPE and FX. Try
PAD Dusk Choir, DRIFT Melting Clock, KEYS Worn Piano, STRING Cello Haze, BASS Wobble Bass, TAPE
Home Video.

All parameters and programs: [plugins/Mirage](plugins/Mirage/README.md)

### Flint

<img src="ui/previews/Flint-KICK.png" width="560" alt="Flint, KICK page">

**Drum synth.** Eight voices, Kick, Snare, Clap, closed and open hat, low and high tom and Perc,
on notes 36 to 43. Each voice is a small synth with four models: analog circuits, FM, physical
models (a struck membrane, a wooden bar, a plate, glass) and sculpted noise. One kit can put an
analog kick beside a log drum and an FM zap. Nothing is sampled.

- Every voice has Model, Tune, Decay, Tone, Level, Pan and one control of its own: Punch on
  the kick, Snap on the snare, Spread on the clap, Metal on the hats, Bend on the toms, Ring on
  Perc.
- **Vary** changes every strike a little, so sixteen hats in a row are not sixteen copies.
- **Drift** lets the whole kit wander slowly out of tune.
- **Drive** and **Tone** on the output, and the closed hat chokes the open one.
- **Routing** on Split gives the hats, the toms and Perc outputs of their own (3-4, 5-6, 7-8),
  so each group gets its own mixer channel.

**65 programs** in ANALOG, IDM, GLITCH, EARTH, METAL, DUB, MICRO and CINEMA, each a full kit.
Try IDM Brittle Code, GLITCH Spark Gap, EARTH Log Drum Circle, METAL Gamelan Steel, MICRO Glass
Dust, CINEMA Titan Impact.

All parameters and programs: [plugins/Flint](plugins/Flint/README.md)

### Loom

<img src="ui/previews/Loom-TAPE.png" width="560" alt="Loom, TAPE page">

**Sampler.** One sample, woven three ways. **Tape** plays it as a tape loop for each note you
hold, each loop a little longer or shorter than the next, so a held chord drifts in and out of
phase and never repeats. Turn up Overdub, Wear and Age and the chord decays into its own echo,
darker and hissier every pass. **Smear** freezes the sample into a still pad, up to a hundred
times slower than it was recorded. **Mosaic** rebuilds it from its own fragments, chosen by how
alike they sound, from a gentle re-weave to a fractured collage.

Loom plays Plume's eight sounds and loads any WAV: on the MPC from its drives, in a DAW from
your disk or by dropping the file on the plugin.

- Tape is varispeed: an octave up plays the loop in half the time. **Phase** sets how far the
  loops of a chord drift apart. **Overdub** feeds every pass back into the loop. **Wear**
  darkens and drives it a little more each time. **Age** leaves dropouts that come back on
  every pass. **Wow**, **Flutter** and **Reverse** as on a tape machine.
- **Stretch** sets how slowly Smear moves through the sample, **Blur** runs its moments into
  each other, **Shimmer** lifts some of it an octave. The pad is rendered in the background, so
  a change crossfades instead of stopping the sound.
- **Match** sets how different each fragment of the Mosaic is from the one it stands in for.
  **Fragment** sets their size, cut on a grid or at the sample's onsets. **Shuffle** and
  **Wander** keep it moving.
- **Drift** lets each note's pitch wander. A filter that follows the note's envelope, and an LFO
  on pitch, cutoff and position, free or in time with the tempo.
- Eight voices, Poly, Mono, Legato or Poly 2, with glide. Switching the engine under a held chord
  crossfades every voice.

**81 programs** in TAPE, HAZE, SMEAR, PAD, MOSAIC, TEXTURE, KEYS and FX. Try TAPE Drifting
Choir, HAZE Disintegration, SMEAR Frozen Choir, MOSAIC Fractured Pulse, TEXTURE Rain on Glass,
FX Reverse Choir.

All parameters and programs: [plugins/Loom](plugins/Loom/README.md)

### Ember

<img src="ui/previews/Ember-OSC.png" width="560" alt="Ember, OSC page">

**Mono analog synth.** One voice, played like the classic mono synths: basses, acid lines,
leads, growls. Three oscillators morph from sine through triangle and saw to pulse. Osc 2 can
sync to Osc 1, and Osc 3 is a third voice or a modulator, down to LFO speed. The output can
feed back into the mixer, one sample later through a soft clip: it thickens, then growls, then
barks. Everything up to the amp runs at twice the sample rate.

- **Drift** lets each oscillator wander on its own, with the cutoff and the pulse widths.
  **Detune** pulls Osc 2 and 3 apart. **Wobble** is one slow swing of pitch for all three, worn
  tape or a warped record, never quite the same twice.
- **Sync 2>1** with **Env>Pitch 2** is the classic sync sweep: the note stays put, the timbre
  tears open. Osc 2 alone with a fast Env>Pitch 2 makes toms, kicks and zaps.
- Osc 3 moves the pitch and the wave of Osc 1 and 2, frequency-modulates Osc 1 and sweeps the
  cutoff, at audio rate, or seven octaves down with **Osc3 Lo**.
- Three filters from the shared analog core: **Ladder** (Mirage's), **SVF** and **Scream** (two
  one-poles with diode-clipped feedback), with Drive.
- **Accent**: a note at or above Accent Vel is louder and opens the filter with a pulse that
  builds up over quick notes, so a run of accents sweeps higher than one alone. With Legato and
  Glide Auto an overlapping key slides.
  The ACID programs are made for it: play them from pads with velocity.
- One LFO on pitch, cutoff and pulse width, free or in time with the tempo, and the mod wheel to
  vibrato or cutoff.

**128 programs** in BASS, SUB, ACID, LEAD, SYNC, DRONE, GROWL, PERC and FX. Try BASS Coal Bass,
ACID Classic Line, LEAD Wobbly Lead, SYNC Classic Sweep, DRONE Embers Glow, GROWL Hellfire.

All parameters and programs: [plugins/Ember](plugins/Ember/README.md)

### Glass

<img src="ui/previews/Glass-GLASS.png" width="560" alt="Glass, GLASS page">

**Physical-modelling synth.** Objects that do not exist, struck, plucked, bowed and blown. Each
of eight voices is sixteen partials, tuned and damped by a **Material** that morphs from skin
through wood, stone, glass and metal to bell. A turn of the knob slides a marimba bar into a
slab of stone or a plate into a bell, and the note stays in tune. Nothing is sampled. The panel
draws a quartz crystal whose six bands light with the partials, so a wooden thump lights the
base and a steel strike the tip.

- **Exciter**: Strike (a mallet that can bounce, or press into the object for a dead stroke),
  Pluck, Bow (friction, worked out sample by sample) or Blow (a breath). **Hardness**,
  **Pressure** and **Noise** do what suits each one. The mod wheel and aftertouch press the bow
  or the breath harder.
- **Inharm** pulls the partials towards harmonics or pushes them further apart. **Position** is
  where the object is played, from the edge to the centre.
- **Decay** is how long it rings, 50 ms to 30 s. **Damping** sets how much sooner the upper
  partials die, **Damper** what happens when you let go.
- **Drift** sends every partial out of tune on its own path. **Beat** splits each one into a
  close pair that beats, a little differently left and right. **Sag** starts the pitch off and
  lets it settle as the note rings.
- **Tube**: a pipe closed at one end that rings at odd harmonics with the body. With Blow it
  makes bottles and flutes.
- A filter, and an LFO per voice into Position, Material and Pitch, free or in time with the
  tempo. Poly, Mono, Legato or Poly 2, with glide. No reverb of its own: put Halo after it.

**128 programs** in MALLET, BELL, BOWL, BOWED, GLASS, WOOD, METAL, BREATH, PAD and FX. Try
MALLET Kalimba Drift, BELL Church Fog, BOWL Singing Bowl, BOWED Musical Saw, BREATH Bottle
Choir, PAD Breathing Glass.

All parameters and programs: [plugins/Glass](plugins/Glass/README.md)

### Felt

<img src="ui/previews/Felt-FELT.png" width="560" alt="Felt, FELT page">

**Synthesised piano.** Pianos that have lived a life. Each note is sixteen partials struck by a
felt hammer, in four instruments: an upright with cloth on its hammers, a tine piano through its
pickup, a reed piano and a toy piano's metal rods. Every key is a little out of tune with its
neighbours and stays that way. The strings of a key beat against each other, the pitch drifts,
and the tape it was recorded to wows, flutters, loses its top and drops out. Nothing is sampled.
The panel draws the string plate of an upright with its front off: each group of strings lights
with its stretch of the keyboard, and a hammer leans in while it sounds.

- **Model**: Felt, Tine, Reed or Toy. **Hardness** is the hammer, from soft felt to a hard tip.
  Velocity changes the colour as well as the level, as a real hammer does.
- **Bark** drives the tine or the reed into its pickup: the tine's bark, the reed's grit. A
  harder strike drives it too, and the mod wheel and pressure add more.
- **Decay** is how long a note rings, 200 ms to 30 s, and **Damper** what happens when you let
  go. **Body** is the soundboard, **Mechanics** the key's thump, the felt's noise and the
  damper's thud. **Stretch** moves the partials from harmonic, through the instrument's own
  spacing at 50 %, to twice as far out.
- **String Beat** is the two or three strings of a key, a few cents apart, beating. **Detune** puts
  each key out by its own amount, the same every time, and **Seed** picks another keyboard.
  **Drift** lets the pitch wander.
- **Wow**, **Flutter** and **Age** are the tape: a slow swing of pitch, a fast wobble, and the
  lost top, hiss and dropouts of an old reel. **Tone** tilts the sound darker or brighter.
- **Tremolo**, free or in time with the tempo, and **Trem Pan** to turn it into an auto-pan.
  Sixteen voices, Poly, Mono, Legato or Poly 2, with glide and the sustain pedal. No reverb of
  its own: put Halo after it.

**128 programs** in FELT, KEYS, TINE, REED, TOY, WORN, DREAM, PAD, LOFI and FX. Try FELT Night
Practice, TINE Cabinet, REED Tape Reed, TOY Wind Up, WORN Lost Reel, DREAM Slow Bloom.

All parameters and programs: [plugins/Felt](plugins/Felt/README.md)

### Aura

<img src="ui/previews/Aura-SPECTRUM.png" width="560" alt="Aura, SPECTRUM page">

**Additive synth.** Sound built one sine at a time. Each of eight voices is twenty-four sine
partials, and their levels come from two spectra at once: a saw against drawbars, a bell against
a comb, a seeded random scatter. **Morph** moves from one to the other partial by partial, so a
sweep is the spectrum changing, not two sounds crossfading. Then each partial moves by itself.
It drifts on its own path, twinkles at its own rate, arrives late and fades at its own speed, so
a held pad never repeats itself exactly. Nothing is sampled. The panel draws an aurora:
sixteen curtains of light, the low partials on the left, each brightening with its band, and the
filter's peak moving along a ruler above them.

- Eleven spectra: Saw, Square, Organ, Bell, Glass, Odd, Even, Sub, Comb, Hollow and Random, with
  32 **Seeds** for Random. **Tilt** makes the series darker or brighter, **Odd/Even** takes one
  family of partials out, and **Partials** thins it from 24 to 4.
- **Stretch** pulls the partials off the harmonic series. At +100 % the second partial sits 300
  cents above the octave and a chord rings like struck metal. At -100 % the series closes into a
  cluster. The pitch stays in tune.
- **Cutoff**, **Emphasis** and **Low Cut** are a filter drawn onto the partials' levels: 24 dB per
  octave, and a peak of up to 15.6 dB on the corner. Nothing in Aura resonates or
  self-oscillates, so the Emphasis is a loud band you can sweep, not a scream.
- **Drift** sends each partial up to 50 cents out of tune on its own path. **Shimmer** makes the
  top of the spectrum twinkle. **Bloom** brings the partials in one after another over up to
  6 s, low to high or high to low. **Damping** fades the upper partials first, as a struck object
  does. **Detune** gives every partial a close twin that beats against it, a little differently
  left and right.
- A mod envelope into the Cutoff, the Emphasis and the Morph, and an LFO per voice into Morph,
  Cutoff and Pitch, free or in time with the tempo. The mod wheel and pressure open the Cutoff.
  Poly, Mono, Legato or Poly 2, with glide. No reverb of its own: put Halo after it.

**128 programs** in PAD, ORGAN, BELL, CHIME, DRONE, KEYS, BASS, LEAD, TEXTURE and FX. Try PAD
Slow Bloom, ORGAN Beating Pipes, BELL Blooming Bell, CHIME Late Sparkle, DRONE Moving Filter,
TEXTURE Fading Stars.

All parameters and programs: [plugins/Aura](plugins/Aura/README.md)

---

## Effects

### Iris

<img src="ui/previews/Iris-CLOUD.png" width="560" alt="Iris, CLOUD page">

**Granular effect.** Iris keeps the last eight seconds of the track and plays them back as a
cloud of short grains: delayed, re-pitched, reversed, spread across the stereo field and fed
back into itself. Gentle settings give a soft, smeared double of the track. Pushed further it
does octave shimmer, stutters and backwards swells.

- **Freeze** holds the buffer, so the cloud keeps playing after the track stops.
- **Sync** puts the grains on the tempo grid (1/32 to 1/4) for chops and rolls.
- **Pitch** up to two octaves either way, plus random pitch and random interval jumps per grain.
- **Feedback** sends the grains back in, so repeats build on each other. **Tone** makes the
  cloud darker or thinner.

**82 programs** in CLOUD, ECHO, PITCH, SYNC, REVERSE, GLITCH, WASH and FREEZE. Try ECHO Tape
Ghost, PITCH Octave Haze, SYNC Stutter 1/16, REVERSE Inhale, GLITCH Skipping Disc. The FREEZE
programs load unfrozen: play into one, then press Freeze.

MPC Sample knobs: Size, Pitch, Mix; with SHIFT Spray, Feedback, Freeze.

All parameters and programs: [plugins/Iris](plugins/Iris/README.md)

### Halo

<img src="ui/previews/Halo-HALO.png" width="560" alt="Halo, HALO page">

**Shimmer reverb.** Two pitch shifters sit inside the reverb tail, so every time the sound
goes round it climbs another octave or fifth, until the damping takes it away. A voice can
also go down, and the two can go up and down at once. With Shimmer at zero it is a plain hall
or room.

- Intervals: octave, fifth, fourth, octave and a fifth, two octaves, up or down. **Detune**
  turns the tail into a chorus instead.
- **Step** times the climbs to the tempo (1/16 to 1/2), so the shimmer rises in rhythm.
- **Freeze** holds whatever is ringing for as long as you like.
- **Ducking** keeps the tail down while you play and lets it bloom in the gaps.
- Decay from 0.3 to 30 seconds.

**79 programs** in SHIM, DUAL, STEP, DARK, WASH, FREEZE, HALL and ROOM. Try SHIM Cathedral
Fifths, DUAL Up and Down, STEP Stairway, DARK Abyss, FREEZE Choir Hold, ROOM Drum Booth.

MPC Sample knobs: Decay, Shimmer, Mix; with SHIFT Size, A/B Mix, Freeze.

All parameters and programs: [plugins/Halo](plugins/Halo/README.md)

### Ferro

<img src="ui/previews/Ferro-TAPE.png" width="560" alt="Ferro, TAPE page">

**Tape machine.** Five machines: 30, 15 and 7.5 IPS reel to reel, a cassette deck and a worn
VHS deck. A little drive glues a bus or rounds off drums. Push it and the highs saturate first
and the top gets softer, the way tape does. Wow, flutter, hiss and age take it the rest of
the way to a worn cassette.

- **Drive** up to +30 dB. With **Auto Gain** on it changes the colour, not the level.
- **Bias**: under-biased is brighter and grittier, over-biased darker and softer.
- **Head Bump**: the low-end lift each machine has, from none to double.
- **Wow**, **Flutter**, **Hiss** (VHS adds its head-switching buzz) and **Age** (dropouts that
  take the highs first, crinkle).
- **Mix** is phase-matched, so parallel tape does not comb.

**80 programs** in BUS, DRUM, BASS, KEYS, VOX, LOFI, WARP and WORN. Try BUS Studio Glue, DRUM
Boom Bap, VOX Old Radio, LOFI VHS Rental, WARP Seasick, WORN Attic Reel.

MPC Sample knobs: Drive, Wow, Age; with SHIFT Tone, Machine, Mix.

All parameters and programs: [plugins/Ferro](plugins/Ferro/README.md)

### Cryo

<img src="ui/previews/Cryo-ECHO.png" width="560" alt="Cryo, ECHO page">

**Freeze delay.** A tempo delay in three colours, Clean, Tape and Lo-Fi, with ping-pong and
diffusion. Press **Freeze** and it grabs what it was about to repeat and loops it. While it is
frozen, **Slice** cuts the loop down to 1/2 ... 1/16 for stutters and rolls, and **Speed**
plays it at half or double speed, or backwards. It is made to be played live: every switch
crossfades, nothing clicks.

- **Pitch** shifts every repeat by up to an octave, so echoes climb or sink.
- **Reverse** plays each repeat backwards.
- **Tone** makes each repeat darker or thinner than the one before.
- At 100 % feedback the repeats hold without running away.

**83 programs** in ECHO, SLAP, PING, PITCH, REVERSE, LOFI, DUB, WASH and FREEZE. Try DUB
Steppers, PING Tape Ping, PITCH Rising Repeats, REVERSE Swell Pad, LOFI Telephone Echo, FREEZE
Roll 1/16 (play into it, then press Freeze).

MPC Sample knobs: Division, Feedback, Freeze; with SHIFT Slice, Pitch, Mix.

All parameters and programs: [plugins/Cryo](plugins/Cryo/README.md)

### Pulse

<img src="ui/previews/Pulse-PULSE.png" width="560" alt="Pulse, PULSE page">

**Trance gate and tremolo.** A pattern of up to 32 steps chops the track in time with the
tempo. Each step has its own level, so a pattern is a rhythm and an accent shape in one.
**Shape** goes from a smooth tremolo to a hard gate.

- **Duck** mode is a sidechain pump without a sidechain.
- **Filter** makes closed steps go dark instead of silent.
- **Swing**, and **Dynamics**, which lets the input level decide how deep it chops.
- Four stereo modes: Mono, Spread, Ping-Pong and Auto-Pan.
- Thirteen patterns to start from (Trance, Offbeat, Gallop, Euclid 5 and 7, Random and more):
  pick one, press **Write**, then change single steps by hand.

**82 programs** in GATE, TREM, PUMP, PAN, FILT, GROOVE and FX, each with its own steps. Try GATE
Trance Gate, PUMP Sidechain Pump, PAN Ping-Pong Chop, FILT Wah Tremolo, GROOVE Son Clave, FX
Morse Code.

MPC Sample knobs: Depth, Rate, Shape; with SHIFT Gate Len, Swing, Mode.

All parameters and programs: [plugins/Pulse](plugins/Pulse/README.md)

### Dust

<img src="ui/previews/Dust-DUST.png" width="560" alt="Dust, DUST page">

**Lo-fi sampler.** A converter you can set up wrong on purpose, followed by a record to play
the result from. It does not copy any particular old sampler; the knobs give you the parts a
real converter hides.

- **Bits** from 16 down to 1, in tenths, so 8.5 bits really is between 8 and 9.
- **Rate** from 44.1 kHz down to 500 Hz. **Alias** fades out the anti-alias filter and lets the
  metallic images through.
- **Mu-Law** keeps the quiet parts detailed and makes the loud parts coarse.
- **Drive** into the converter adds grit, not volume. **Jitter** makes the clock unsteady, for
  fizz on top.
- Then the record: **Crackle**, **Noise** (surface hiss) and **Wobble** (a warped disc).

**80 programs** in SAMP, DRUM, LOFI, VINYL, RADIO, GAME, CRUSH and ALIAS. Try SAMP Dusty 12,
DRUM Boom Lofi, LOFI Rainy Day, VINYL Old 78, RADIO AM Band, GAME Arcade.

MPC Sample knobs: Bits, Rate, Mix; with SHIFT Crackle, Wobble, Drive.

All parameters and programs: [plugins/Dust](plugins/Dust/README.md)

### Helix

<img src="ui/previews/Helix-HELIX.png" width="560" alt="Helix, HELIX page">

**Spiral frequency shifter.** A frequency shifter inside a short feedback delay. Every pass
round the loop shifts the sound again, so its resonances keep sliding the same way and never
come back. With a short delay that is a barber-pole sweep that rises or falls forever. With a
long one the echoes climb a little higher on every repeat. Turn Shift up to a few hundred Hz
and it stops sounding like pitch and rings like struck metal.

- **Shift** from 0.01 to 2000 Hz, up or down.
- **Sync** makes one full sweep last a bar, a beat or another division of the tempo.
- **Delay** from 0.5 ms (a comb, like a flanger) to 1 s (echoes).
- **Stereo** offsets the right channel for width. A shift under 1 Hz with no feedback is a slow
  stereo detune.

**80 programs** in SWEEP, SYNC, ECHO, METAL, DETUNE, JET and FX. Try SWEEP Endless Rise, SYNC
Bar Rise, ECHO Spiral Echoes, METAL Bell Tower, JET Jet Stream, FX Bottomless Pit.

MPC Sample knobs: Shift, Feedback, Mix; with SHIFT Delay, Direction, Tone.

All parameters and programs: [plugins/Helix](plugins/Helix/README.md)

### Veil

<img src="ui/previews/Veil-VEIL.png" width="560" alt="Veil, VEIL page">

**Chorus.** Up to six slightly delayed, moving copies of the sound, in three modes:

- **Chorus** is the classic wide sway.
- **Ensemble** adds a fast second wobble to every voice, the shimmer of an old string machine.
  Three voices and a little Drift sound like a choir.
- **Dimension** pairs the voices left against right and moves them in opposite directions at a
  small depth. You hardly hear it wobble; the sound just gets wider.

- **Drift** keeps the voices from locking together.
- **Character**: Clean, Warm, or BBD with the dark top and faint hiss of an old chorus pedal.
- **Low Cut** keeps the chorus out of the bass, so kicks and bass lines stay solid.
- **Feedback** with a short delay turns it into a flanger.
- Changing mode, voices or character while the sound plays morphs over 40 ms instead of
  clicking.

**81 programs** in CHORUS, ENSEMBLE, DIM, DOUBLE, FLANGE, VIBRATO, VINTAGE and FX. Try ENSEMBLE
String Machine, DIM Bus Glue, DOUBLE Vocal Thickener, FLANGE Jet Sweep, VIBRATO Tape Wobble,
VINTAGE Old Pedal.

MPC Sample knobs: Depth, Rate, Mix; with SHIFT Mode, Voices, Width.

All parameters and programs: [plugins/Veil](plugins/Veil/README.md)

### Prism

<img src="ui/previews/Prism-PRISM.png" width="560" alt="Prism, PRISM page">

**Spectral freeze.** Prism takes the sound apart into its partials and puts it back together
changed. **Freeze** holds a moment as a chord that stays alive instead of buzzing. **Blur**
smears the sound in time, from a soft echo to a 30 second haze. **Drift** sends every partial
out of tune on its own slow path, so one note turns into a chorus of itself.

- **Retrig** captures a new frozen chord on every beat or bar while Freeze is on. Pressed in
  silence, Freeze waits for the next sound and holds that.
- **Pitch** moves the partials and keeps them harmonic. **Shift** moves them all by the same
  number of Hz and turns them to metal. **Stretch** spreads them apart or squeezes them
  together.
- **Thin** keeps only the strongest partials, a glassy skeleton of the sound. **Tilt** makes it
  darker or brighter at the same loudness.
- **Swell** makes blurred partials fade in. **Feedback** sends the result round again, so with
  Pitch +12 it climbs an octave on every pass.
- Prism runs 58 ms late and reports it to the host.

**65 programs** in BLUR, FREEZE, DRIFT, GLASS, SHIFT, GHOST and FX. Try BLUR Night Fog, FREEZE
Bar Chords, DRIFT Partial Chorus, GLASS Crystal Keys, SHIFT Robot Choir, GHOST Distant Choir.
FREEZE Press To Hold loads unfrozen: play into it, then press Freeze.

MPC Sample knobs: Blur, Drift, Mix; with SHIFT Freeze, Pitch, Stretch.

All parameters and programs: [plugins/Prism](plugins/Prism/README.md)

### Flare

<img src="ui/previews/Flare-FLARE.png" width="560" alt="Flare, FLARE page">

**Creative distortion.** Six circuits, each modelled on its own terms: a tube whose supply
sags, a gated fuzz that sputters as a note dies away, a wavefolder, an octave rectifier, Shred
(a quantiser whose steps follow the signal's own level) and Slew (an op-amp too slow to keep
up). All run 4x oversampled. With **Auto Gain** on, Drive changes the colour, not the level.

- **Bias** and **Character** do what suits each circuit: the tube's operating point and sag,
  the fuzz's gate, the shape of the folds, half or full wave, Shred's bits, Slew's speed.
- **Band** sends only the lows or only the highs through the circuit and leaves the rest clean.
  **Emphasis** makes the highs or the lows distort first.
- An **LFO** (free or locked to the bar) and an **envelope follower** each have a depth into
  Drive, Bias, Character and Tone, so the distortion can swell with the bar or bite harder on
  every hit.
- **Feedback** runs a loop round the circuit, 1 to 50 ms long or tuned to a note. It rings,
  barks and sings, and never runs away.
- Flare runs 11 samples late and reports it to the host. The dry is delayed to line up with
  the wet, so Mix 50 % does not comb.

**69 programs** in WARM, FUZZ, FOLD, OCTAVE, SHRED, MOTION, RING, BUS and FX. Try WARM Valve
Glow, FUZZ Zipper Sputter, OCTAVE Ghost Octave, MOTION Bar Swell, RING Singing D, BUS Drum
Crunch.

MPC Sample knobs: Drive, Tone, Mix; with SHIFT Circuit, Bias, Character.

All parameters and programs: [plugins/Flare](plugins/Flare/README.md)

### Tide

<img src="ui/previews/Tide-TIDE.png" width="560" alt="Tide, TIDE page">

**Moving filter.** Two resonant filters that never sit still. They are the synths' own
filters, so Tide's ladder is Mirage's ladder. Each filter is a ladder (24 or 12 dB), an SVF,
a Scream low pass that growls when driven and howls at high resonance, or a tuned comb. The
two run in series, in parallel or one per side. Three sources move them: an **LFO** locked to
the bar, an **envelope follower** that opens the filter with every hit or closes it, and a
slow random **drift**.

- **Morph** takes each filter from low pass through band pass to high pass (the SVF through a
  notch). On the comb it sets the colour.
- Each source has its own depth into Cutoff A, Cutoff B and Resonance. A negative follower
  depth makes the kick close the filter and the pad open again behind it.
- **Spread** pulls the left and right sides apart, up to an octave and half an LFO cycle, so a
  sweep walks across the stereo field.
- **Drive** pushes both filters harder without changing the level.

**73 programs** in SWEEP, PING, BREATH, DUCK, STEREO, DRIFT, SCREAM and FX. Try SWEEP Slow
Tide, PING Glass Comb, BREATH Opening Pad, DUCK Kick Hollow, STEREO Twin Tides, SCREAM Acid
Shriek.

MPC Sample knobs: Cutoff A, Resonance A, Mix; with SHIFT LFO>Cut A, Env>Cut A, Type A.

All parameters and programs: [plugins/Tide](plugins/Tide/README.md)

### Patina

<img src="ui/previews/Patina-PATINA.png" width="560" alt="Patina, PATINA page">

**Texture layer.** Whatever plays through Patina plays a layer of texture with it: rain, a
brook, fire, sand, glass, vinyl, tape hiss, radio, a motor, a clock, a drone, a singing bowl,
or a WAV of your own. A hat gets a splash of water. A piano gets a bed of cassette hiss that
breathes with it. Overlapping grains read the texture from moving places, so it never loops
audibly.

- **Mode**: Follow (the texture rises and falls with the input), Hit (every transient throws
  its own burst) or Free (a steady bed).
- **Match** gives the texture the input's tone: rain under a pad takes the chord's colour, wind
  under a voice its vowels.
- **Drift** lets the texture's pitch, filters and position wander. **Duck** pulls it down
  while the input is loud.
- **Pitch**, **Scatter** and **Grain** retune the texture and chop it from whole gestures into
  a spray of grains. **Input Mute** keeps only the texture, still played by the input.
- Twenty textures of its own, all synthesised, and any WAV: on the MPC from its drives, in a
  DAW from your disk or by dropping the file on the plugin. The file is saved with the project.

**65 programs** in DRUM, KEYS, VOX, PAD, LOFI, FOLEY, MACHINE and FX. Try DRUM Rain Splash, KEYS
Cassette Bed, VOX Rain Choir, PAD Singing Bowl, LOFI Worn Cassette, FX Rain Vocoder.

MPC Sample knobs: Amount, Fall, Texture; with SHIFT Pitch, High Cut, Match.

All parameters and programs: [plugins/Patina](plugins/Patina/README.md)

### Shard

<img src="ui/previews/Shard-MUTATE.png" width="560" alt="Shard, MUTATE page">

**Beat repeater.** Shard makes the edits a producer makes by hand on a drum break,
live and on the beat. On every grid step it may replace the step with an edit of what just
played: a ratchet of the hit, the step before played again or backwards, a slice from up to
four beats back, a tape stop or spin-up, or a slice dissolving into grains. **Freeze** holds a
slice as a loop. The same **Seed** edits the same steps every time the sequence plays.

- **Mutation** is how often a step is edited, **Repeats** how many times the slice repeats in
  it, **Grid** how long a step is (1/4 to 1/32).
- **Reverse**, **Scatter**, **Stop** and **Smear** set the chance of each kind of edit.
- **Pitch** steps or glides the repeats up or down. **Decay**, **Gate** and **Filter** shape
  them across the step. **Drift** pushes them a little off the grid and out of tune.
- It edits only while the sequence plays. Stopped, it passes the input through.

**78 programs** in FILLS, ROLL, REVERSE, PITCH, TAPE, SCATTER, SMEAR, GLITCH and FREEZE. Try
FILLS Ghost Notes, ROLL Rising Roll, REVERSE Swell Beats, TAPE Brake, SMEAR Grain Wash, GLITCH
Skipping Disc. The FREEZE programs set up the loop: play into one, then press Freeze.

MPC Sample knobs: Mutation, Mix, Repeats; with SHIFT Grid, Reverse, Pitch.

All parameters and programs: [plugins/Shard](plugins/Shard/README.md)

### Swarm

<img src="ui/previews/Swarm-SWARM.png" width="560" alt="Swarm, SWARM page">

**Detune cloud.** Up to sixteen copies of the sound, each truly pitch-shifted a few cents sharp
or flat and held there, so they beat against each other the way detuned oscillators do. It is
not a chorus: Veil's copies wobble around the original pitch, Swarm's sit off it for good, and
each one drifts on its own slow path. A few cents and a few milliseconds thicken a vocal or a
pad. A hundred cents over sixteen voices is a supersaw wall from one oscillator. Drift and
Wobble turned up make it a seasick choir. The panel draws a murmuration over a horizon: each
voice a bird, above the line when sharp, below it when flat.

- **Voices** sets how many copies, 2 to 16. **Detune** is their total spread, **Smear** how far
  apart in time they sit, **Spread** how far apart in the stereo field.
- **Drift** lets every copy wander on its own, up to about 50 cents. **Wobble** sways the whole
  cloud together against the dry, like a warped tape.
- **Interval** adds a smaller cloud an octave, a fifth or a fourth away, at its own level.
- **Feedback** sends the cloud round a loop that detunes again on every pass, so a tail spreads
  into a slowly beating wash. **Damping** darkens each pass. It never runs away.
- **Grain** takes the shifting from smooth to audible grains and stutters.
- The cloud is as loud as the input at any number of voices. A mono sound comes out wide, a
  stereo one keeps its image. **Low Cut** keeps the cloud out of the bass.

**73 programs** in THICKEN, SUPERSAW, WIDEN, SEASICK, CHOIR, WASH, CROWD, BROKEN and FX. Try
THICKEN Silk Pad, SUPERSAW Seven Saws, SEASICK Melted Pad, CHOIR Octave Choir, WASH Beating
Haze, BROKEN Stutter Cloud.

MPC Sample knobs: Detune, Drift, Mix; with SHIFT Voices, Smear, Feedback.

All parameters and programs: [plugins/Swarm](plugins/Swarm/README.md)

### Relic

<img src="ui/previews/Relic-LOOP.png" width="560" alt="Relic, LOOP page">

**Decaying tape loop.** Relic records what you play onto a loop of tape and lets the loop wear
a little more on every pass. The highs dull. Dropouts flake off at fixed places on the tape and
deepen until the sound there is gone. Saturation compounds, hiss rises as the tape ages, and
wow and flutter move the transport. Play a phrase, let Relic keep it, and play over it while it
turns into a ghost of itself. Loom's Tape engine does this to a sample you load. Relic does it
to what you play.

- **Record**: Always is a long echo that keeps overdubbing, with **Feedback** setting how much
  of each pass survives. Capture waits for the input, records one loop and lets it age. Hold
  stops recording and keeps the loop ageing.
- **Length** follows the tempo, from 1/16 to 16/1 (16 bars). With Sync off, **Time** sets 0.05
  to 45 s.
- **Wear** is the macro. It scales **Darken**, **Dropouts**, **Saturation** and **Hiss**, and
  sets how fast the tape ages. **Restore** gives the loop fresh tape, but what has already worn
  into the sound stays.
- **Speed** is varispeed: the loop drops an octave at 50 % and rises an octave at 200 %.
  **Wow** and **Flutter** change the tape's speed too, so they bend the pitch the way a worn
  machine does.
- **Reverse** plays the loop backwards. **Smear** blurs the transients a little more on every
  pass.
- At 100 % Feedback the loop never runs away: a soft clip in the loop keeps it under 0 dBFS. A
  program change clears the tape.

**65 programs** in ECHO, LOOP, DECAY, GHOST, CASSETTE, DYING, REVERSE and FX. Try ECHO Dark Dub,
LOOP Captured Phrase, DECAY Disintegration, GHOST Memory Pad, CASSETTE Pocket Deck, DYING Running
Down. Eight programs load in Capture mode: play into one, and it keeps the first loop and lets
it age.

MPC Sample knobs: Wear, Feedback, Mix; with SHIFT Length, Speed, Wow.

All parameters and programs: [plugins/Relic](plugins/Relic/README.md)

### Comet

<img src="ui/previews/Comet-PATH.png" width="560" alt="Comet, PATH page">

**Spatial mover.** Comet flies the sound round your head on a path: a circle, a figure of eight
over the head, a pendulum swing in front, a fly-by from far left to far right, or a slow random
wander in three dimensions. On headphones it is binaural. The far ear hears the sound later and
darker, a notch in the top end climbs as the sound rises, and a sound behind is duller than one
in front. On speakers it pans. In both, distance is level, air and room, and a sound moving
towards you or away bends in pitch as a passing car does. The panel is a radar seen from above,
the comet's tail blue while it approaches and red as it recedes.

- **Sync** locks one cycle of the path to a **Division**, 1/16 to 16/1, so the sound is at
  the same place on the same beat. With Sync off, **Rate** sets 0.02 to 8 cycles a second.
- **Distance**, 0.5 to 30 m, is the radius or the closest approach. **Width** is the path's
  size: the swing's arc, the fly-by's length, how far the wander roams.
- **Tilt**, **Azimuth** and **Elevation** tip, turn and lift the whole path. The Manual path
  holds the sound at one place.
- **Drift** adds a slow random wander to any path. **Spread** splits a stereo input into two
  sources, apart on the path.
- **Doppler** scales the pitch bend: 0 keeps a lead in tune, 200 % is twice the physics.
  **Room** and **Size** put the flight in a space, from a dead booth to a cathedral.
- Distance is loud on purpose: 0.5 m is 9 dB louder than 2 m, and 30 m is 23 dB quieter. The
  programs carry an Output trim for it. When you turn Distance yourself, follow it with Output.
- Comet runs 16 samples late at 44.1 kHz, 17 at 48 kHz and 29 at 96 kHz, and reports it to the
  host.

**65 programs** in ORBIT, FLYBY, SWING, WANDER, NEAR, FAR, ROOM and FX. Try ORBIT Slow Halo,
FLYBY Hat Jet, SWING Pendulum, WANDER Firefly, NEAR Whisper Left, ROOM Cathedral. Four programs
are made for speakers: FLYBY Far Train, ROOM Hall Orbit, FX Rotary and FX Speaker Spin. The
rest want headphones.

MPC Sample knobs: Path, Division, Mix; with SHIFT Distance, Room, Spread.

All parameters and programs: [plugins/Comet](plugins/Comet/README.md)

### Moire

<img src="ui/previews/Moire-MOIRE.png" width="560" alt="Moire, MOIRE page">

**Phaser and flanger.** Four ways of letting a sound interfere with itself, on one set of knobs.
**Phaser** is one to eight notches. **Flanger** is a comb from a delay of 0.1 to 20 ms. **Tape**
is a through-zero flange: two heads, and as the moving one passes the fixed one the comb sweeps
out of the band and the wet cancels out. **Barber** is three phasers a third of a cycle apart
on one climb, so the notches rise forever and never come back down. The panel draws two rulings
of fine lines over each other, one moved by the sweep, so the bands you see beat for the same
reason the sound does.

- One sweep moves whichever mode sounds, and three sources add into it: an **LFO**, free or
  locked to the bar, an **envelope follower** that pushes the notches up with each hit or pulls
  them down, and a slow random **Drift** with a **Wobble** on top. With Drift at 0, one cycle of
  the sweep lands within 0.015 octave of the cycle before. At 70 % the two are 0.4 octave apart.
- **Notches** is a knob, not a switch. Turn it while the sound plays and the notches fade in and
  out without a click. **Centre** places them and **Spread** fans them apart.
- **Feedback** is signed. Positive sharpens the peaks between the notches, negative moves the
  whole comb by half a space. It never runs away. **Tone** dulls or thins the wet inside the
  loop, so the repeats wear more on every pass.
- **Stereo** runs the right side's LFO up to half a cycle behind the left. **Saw Dn** as the
  LFO shape turns Barber's climb into an endless fall.
- No latency, so Mix never combs the dry against itself. A notch takes energy out, so at Mix 50
  Moire plays about 3 dB under its input.

**73 programs** in PHASE, FLANGE, TAPE, JET, BARBER, ENV, DRIFT, LOFI and FX. Try PHASE Slow
Keys, TAPE Through Zero, JET Jet Stream, BARBER Endless Rise, ENV Snare Phase, DRIFT Unsteady
Keys.

MPC Sample knobs: Depth, Rate, Mix; with SHIFT Feedback, Mode, Centre.

All parameters and programs: [plugins/Moire](plugins/Moire/README.md)

### Ripple

<img src="ui/previews/Ripple-RIPPLE.png" width="560" alt="Ripple, RIPPLE page">

**Spectral delay.** Ripple splits every repeat into 24 bands and lets each band echo at its own
time, so one hit falls apart. **Tilt** makes it a falling or rising streak of pitches,
**Scatter** a seeded spray of sparks, and **Steps** an arpeggio of its own partials, each stripe
of the spectrum one step of the grid later. The panel draws a line per band with a pulse where
that band's echo lands, so a falling Tilt is a diagonal and Steps a staircase.

- **Time**, or **Division** with Sync on, sets the base delay. A band with no offset repeats
  exactly on it, so synced echoes stay on the grid however often they go round.
- **Spread** sets how much later the other bands come, up to one more base delay. A negative
  Spread turns the pattern over: a rising streak instead of a falling one.
- **Drift** sends every band's delay wandering on its own path, up to 8 ms plus a tenth of the
  base delay, so the pattern breathes and never quite repeats. **Width** gives the right side a
  pattern of its own: the tilt mirrored, the steps reversed, another seed.
- Every pass can **Climb** in pitch with its partials kept harmonic: an octave or a fifth
  shimmer, or at a quarter of a semitone a slow detuning spiral. **Damping** dulls the highs on
  each pass, or below 0 thins the lows. **Smear** turns crisp echoes into a wash.
- **Freeze** holds the pattern going round, every band at its own period. Pressed in silence, it
  waits for the first echo and holds that.
- At 100 % Feedback the loop gain is 0.95, through a soft clip, so the loop never runs away.
- No latency. The analysis needs 29 ms, which Ripple takes out of the delay instead of adding
  to the dry. That is why Time starts at 30 ms. At Mix 0 the output is the input, sample for
  sample.

**73 programs** in CHIRP, SCATTER, STEPS, CLIMB, SMEAR, FREEZE, DRUM, DRIFT and FX. Try CHIRP
Dark Dive, SCATTER Glass Rain, STEPS Four Stairs, CLIMB Octave Shimmer, SMEAR Tape Ghost, DRIFT
Seasick Bands. The five FREEZE Ready programs are set up to be frozen: play into one, then press
Freeze. The three FREEZE Waiting programs load frozen and hold the first thing that comes round.

MPC Sample knobs: Division, Spread, Mix; with SHIFT Feedback, Shape, Climb. Knob 1 is labelled
Time.

All parameters and programs: [plugins/Ripple](plugins/Ripple/README.md)

---

## Installing

For now you build them yourself: see [docs/BUILDING.md](docs/BUILDING.md).

### On the MPC

Runs on MPC X, Live, Live II, Live III, One, One+, Key 61, Key 37, XL and Force with MPC OS
3.10.1 or later. Turn on **Preferences → Enhancements (Beta) → Enable Enhancements** and
**External Plugin Support**.

1. Copy the plugin folders from `dist/` into a folder named exactly `VST2 Plugins` at the root
   of a USB drive or SD card.
2. Restart the MPC. It only looks for plugins when it starts.
3. The synths are under **External Plugins** in the plugin browser, the effects in an insert
   slot.

If a plugin shows no page tabs, use the same folder from `dist-safe/`: the same plugin with
the SDK's plain look.

Flint has eight outputs. With Routing on Split, choose the plugin track's outputs in the MPC's
mixer to give the hats, the toms and Perc channels of their own.

**MPC Sample:** effects only, firmware 1.4.0 or later, with **MIDI Config → Dev Enhancements
(Beta) → Custom Plug-In Support** turned on. Copy the folders to `VST2 Plugins` on its microSD
card (SD Card Access mode).

### In a DAW

VST3 for macOS 11 or later (Apple silicon and Intel) and Windows 10/11 (x64). `build_vst3.py
--install` puts them in `~/Library/Audio/Plug-Ins/VST3` on a Mac and in
`C:\Program Files\Common Files\VST3` on Windows.

<img src="docs/images/desktop-strata.png" width="560" alt="Strata in a DAW">

Each plugin opens on the same pages as on the MPC, with the program menu, Dice and a zoom at
the top. Drag or scroll a knob to move it, double-click to reset it, right-click to type a
value.

- Plume, Patina and Loom browse your disk for WAVs and take a file dropped on their window.
- Flint has three more stereo outputs, Out 3-4, Out 5-6 and Out 7-8. Turn them on in the DAW
  and set Routing to Split. A pair the DAW leaves off plays on the main output.
- Prism reports 2560 samples (58 ms) of latency and Tide one sample. Flare reports 11 samples
  at 44.1 and 48 kHz and 12 at 88.2 and 96 kHz. Comet reports 16 samples at 44.1 kHz, 17 at
  48 kHz and 29 at 96 kHz. A DAW that compensates keeps them in time with the other tracks.

## Licence

All DSP and artwork are original, under the MIT licence ([LICENSE](LICENSE)). The fonts in
`ui/fonts/` are under the SIL Open Font Licence. The MPC SDK and the VST3 SDK are not part of
this repository; the bootstrap fetches them under their own licences.

MPC and Akai Professional are trademarks of inMusic Brands, Inc. VST is a trademark of
Steinberg Media Technologies GmbH. Ableton Live is a trademark of Ableton AG. Peacock is not
affiliated with any of them.
