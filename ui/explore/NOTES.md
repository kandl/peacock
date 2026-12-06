# Peacock skin directions: Plume GRAIN page

Three competing looks for the Peacock skins, each rendered as real MPC assets plus a
1280 x 800 mockup composed only from those PNGs. Pick one before the full skin system is built.

```
.venv/bin/python -I ui/explore/render_mockups.py            # all three, about 60 s
.venv/bin/python -I ui/explore/render_mockups.py --only B   # one direction
```

Per direction, `ui/explore/<A|B|C>/` holds:

| File | Size | MPC widget | Bound to |
|---|---|---|---|
| `bg.png` | 1280 x 628 | Image Regular, `0 0 1280 628` | |
| `knob_uni.png`, `knob_bi.png` | 120 x 15240, 127 frames | Knob FilmStrip | each control |
| `btn_win_<shape>_<on/off>.png` | 70 x 66 | Button, radio group of 4 | `Window` |
| `wave_src.png` | 640 x 1680, 12 frames | Image FilmStrip | `Source` (one waveform per source) |
| `viz_pos.png` | 640 x 8960, 64 frames | Image FilmStrip | `Viz Pos` |
| `viz_grains.png` | 340 x 10880, 32 frames | Image FilmStrip | `Viz Grains` |
| `viz_level.png` | 304 x 896, 32 frames | Image FilmStrip | `Viz Level` |
| `mockup.png` | 1280 x 800 | composed the way the MPC paints | |
| `knob_preview.png` | | frames 0, 25, 50, 75, 100 % at 2x | |
| `manifest.json` | | bounds, bindings, TextStyleData JSON, qlinkBoundsData, decoded MB | |

`compare.png` stacks the three mockups at half size, each beside a 1:1 crop.

## Shared page layout

All three directions use the same layout, so the comparison is about style alone.

- Two Q-Link groups, each a column of four, which matches the Live II's column of four knobs.
  GRAIN is Position, Scan, Size and Density: where grains are read and how often.
  SCATTER is Spray, Pitch Rnd, Reverse and Spread: how far grains wander.
  `qlinkBoundsData`: `12 6 270 616`, `286 6 270 616`.
- Every control and button sits left of x 1025, so the Q-Link sidebar can never cover one.
  Only the visualisation extends past that line.
- The visualisation panel holds the wordmark, the source waveform with its playhead, and the
  grain cloud. It also holds the `Window` radio group (four shape icons), the output meter and
  the `Source` selector (a Value label that opens a MenuOverlay).
- Values shown: Position 42.0 %, Scan -50.0 % (bipolar strip), Size 180 ms, Density 36.0 Hz,
  Spray 240 ms, Pitch Rnd 25 ct, Reverse 30.0 %, Spread 75.0 %. Window is Soft and Source is Aurora.
- Two focus marks are drawn. The light-grey rectangle round GRAIN is the MPC's own Q-Link group
  highlight. Its real colour belongs to the host, so it is simulated. The tinted rectangle on
  Position is our `Focus` widget, whose colour we do control.

MPC label heights below are the `font.height` written in TUI.json. The MPC uses JUCE, where
height means ascent plus descent, not em size. Titillium Web's ascent plus descent is 1.53 em,
so a height-42 value label renders with a 27 px em. The simulator applies this conversion,
which keeps the mockups honest about text size.

## A. Iridescent glass

Deep navy under three frosted-glass panels. Out-of-focus peacock colours glow behind the glass,
and faint feather barbs swirl round the grain cloud. Every value arc runs along one iridescent
ramp, so its hue also tells you roughly where the value sits.

Palette (ARGB):

| Role | Colour |
|---|---|
| Navy top / bottom | `ff070c22` / `ff03060f` |
| Knob ink / highlight | `ff0c1636` / `ff1d2c5c` |
| Iridescent ramp | cobalt `ff2f6bff` → teal `ff19d3c5` → emerald `ff1fd08a` → gold `ffe8b74a` → violet `ff9a6bff` |
| Captions | `ff7f90bf` |
| Name label | `ffa3b4dc` |
| Value label | `fff3f7ff` |
| Focus widget | fill `0f19d3c5`, outline `9919d3c5` |

Fonts:

- MPC labels. Name: Titillium Web SemiBold, height 24, Upper Case. Value: Titillium Web Light,
  height 42. Source: Titillium Web Light, height 46.
- Baked into PNGs. Wordmark `PLUME`: Michroma 40, tracking 9, iridescent fill with bloom.
  Brand line and captions: Michroma 9-13, tracking 3-6. Button captions: Space Grotesk Medium 11.

Knob anatomy, 120 px frame:

1. A recessed groove ring, radius 46.
2. A 7 px value arc on that ring, coloured by angle along the iridescent ramp, with a 4 px bloom.
3. A white bead with a coloured glow at the arc's end. This is what you read from arm's length.
4. A glass body, radius 36, shaded navy from top to bottom, with a thin-film iridescent rim and a
   top-left specular highlight.
5. A small pointer lamp inside the body.
6. The bipolar strip adds a white centre tick at 12 o'clock.

The knob's drop shadow is baked into the background, which keeps the strip light.

Signature visuals: a glass lens holding a two-arm spiral of grains that fills and brightens with
`Viz Grains`, with an iridescent fresnel rim. The waveform is filled with the ramp, and the
playhead is a white line with teal bloom.

Carrying it to the other plugins (the ramp shifts per plugin, the glass stays):

- **Iris:** the lens becomes a camera iris whose glass blades open with grain activity, round the
  live input drawn as a ring, and the frozen state washes the glass gold.
- **Halo:** a stack of concentric iridescent rings rises in hue with each shimmer octave and grows
  brighter with the tail level.
- **Ferro:** two glass reels with iridescent spokes (an `animated` film strip) sit above a VU arc
  whose bloom turns from gold to magenta as saturation climbs.
- **Cryo:** the panels frost over when Freeze is on, and the frozen loop shows as a ring of
  ice-blue glass slices with the playhead crossing them.

## B. Neon vector HUD

Near-black with a 16 px dot grid and faint scanlines. All line work is 1 px vector: corner
brackets, rulers and reticles. White carries information and one hot accent carries state.
Every element states a real fact, such as `POLY 8`, `44.1 KHZ`, Q-Link slot numbers 01 to 04,
or the meter scale.

Palette (ARGB):

| Role | Colour |
|---|---|
| Void | `ff040507` |
| Lift | `ff0b0e13` |
| Line | `ffffffff` at 14-75 % alpha |
| Accent ("ignition") | `ffff5a1f` |
| Accent head | `ffffb08a` |
| Dim | `ff6c7684` |
| Name label | `ff8f99a8` |
| Value label | `ffffffff` |
| Focus widget | fill `14ff5a1f`, outline `ccff5a1f` |

Fonts:

- MPC labels. Name: Roboto Bold, height 19, Upper Case. Value: Roboto Light, height 40.
  Source: Roboto Light, height 44.
- Baked into PNGs. Wordmark: Orbitron Bold 34, tracking 8, with two accent bars.
  Captions: Rajdhani SemiBold 15-17, tracking 3. Micro text: Share Tech Mono 10-13.

Knob anatomy, 120 px frame:

1. An outer tick ring of 28 ticks, every ninth one major.
2. A segmented arc of 36 segments with 2 px gaps. Lit segments are accent with a 3.5 px glow. The
   leading segment burns white-hot, and a partly reached segment lights partially, so all
   127 frames move smoothly.
3. A 1 px inner reticle ring.
4. A white needle pointer and a centre pip.
5. The bipolar strip adds a white centre tick and lights segments outward from 12 o'clock.

Reticle corner marks round each knob are baked into the background.

Signature visuals: a radar scope with grain blips (accent squares and white crosses) and an outer
segmented ring that gauges `Viz Grains`. The waveform is drawn as 2 px sample bars under a
0-100 % ruler. The playhead is an accent line with arrowheads.

Carrying it to the other plugins (one hot accent per plugin: Plume `ffff5a1f`, Iris `ff9b5cff`,
Halo `ff3de8ff`, Ferro `ffffb000`, Cryo `ff5aa8ff`):

- **Iris:** a camera-aperture reticle whose segmented blades open with grain density, with a
  ruler-framed input scope.
- **Halo:** a decay plot on a log grid, with octave markers climbing the frequency axis as
  shimmer builds.
- **Ferro:** twin reel reticles with tick spokes beside a vector needle VU, and a wow/flutter
  readout drawn as a wobbling crosshair.
- **Cryo:** a segmented loop ring that shows the slices, with the frozen segments filled in
  accent and the play slice white-hot.

## C. Bioluminescent organic

The abyss at night. Soft fbm nebulae, about 500 drifting plankton motes, and feather barbs
spiralling out from the grain cloud, which is drawn as a peacock eye. Groups sit in soft pools
with a faint luminous edge and have no hard panels. Text is lower case and calm.

Palette (ARGB):

| Role | Colour |
|---|---|
| Abyss / deep | `ff01040a` / `ff04111c` |
| Biolume ramp | cyan `ff2ef2e0` → aqua `ff3aa8ff` → violet `ffa06bff` |
| Ocellus gold | `ffe2b866` |
| Pupil | `ff050a1e` |
| Name label | `ff72c3bb` |
| Value label | `ffe8fffb` |
| Focus widget | fill `0c2ef2e0`, outline `802ef2e0` |

Fonts:

- MPC labels. Name: Titillium Web Regular, height 24, Original case. Value: Titillium Web Light,
  height 42. Source: Titillium Web Light, height 46.
- Baked into PNGs. Wordmark `plume`: Exo 2 ExtraLight 54, tracking 6, with a two-layer glow.
  Captions: Exo 2 Regular 14-15, tracking 5. Button captions: Exo 2 Medium 12.

Knob anatomy, 120 px frame:

1. A ring of 40 feather barbs, each tapered and of slightly different length. Barbs up to the
   value glow along the biolume ramp. Unlit barbs stay at 10 %.
2. An eye at the centre: a dark pupil inside cyan and gold iris rings. The eye brightens as the
   value rises, so the control "wakes up".
3. A glowing droplet that marks the value.
4. The bipolar strip adds a centre barb and lights barbs outward from 12 o'clock.

Signature visuals: the grain cloud is a peacock ocellus built from about 800 spores. More spores
light and the rings glow brighter as `Viz Grains` rises, and the outer violet ring is made of
radial barb streaks. The waveform floats free as light, and the playhead is a soft beam with a
bead.

Carrying it to the other plugins (same creatures, different organisms):

- **Iris:** a living eye whose pupil dilates with grain activity and whose iris spores gather
  into a still crystal when frozen.
- **Halo:** a jellyfish bell of light whose trailing tentacles lengthen with decay and shimmer
  upward as the octave rises.
- **Ferro:** tape as a glowing kelp ribbon that undulates with wow and flutter and warms from
  cyan to amber with drive.
- **Cryo:** plankton freeze into hexagonal ice crystals when Freeze engages, and the loop shows
  as a ring of frozen spores.

## Recommendation: A, Iridescent glass, with two details borrowed from B

- **It is the brand.** Peacock iridescence is the one image the name promises. A is the only
  direction where the colour itself is the logo, and the ramp gives each of the five plugins its
  own key without a new design language.
- **It reads best at arm's length after B.** Each knob has a single white bead on a thick arc,
  and the arc's hue is a second cue for where the value sits. Values are near-white Light
  type on dark glass.
- **It costs nothing on the MPC.** Frost, bloom and the colour field are all baked into one
  background PNG. Nothing needs host scaling or runtime blending.
- **It looks like a premium product rather than a genre.** B is the crispest and most legible,
  but the vector HUD is the default "futuristic plugin" look and does not say Peacock. C is the
  most memorable and the calmest, but its knob arc is softer to read from a distance. Its noisy
  background also sits behind every label, which risks looking muddy on the Live II's panel.
- **Borrow from B:** the Q-Link slot numerals 01 to 04 in each group, and a fine tick ring on
  the knobs. Both add precision without changing A's character.
- **Second choice: C.** Pick it if the lead wants maximum distinctiveness and accepts some
  legibility cost.

## MPC rendering constraints that matter

- **Decoded memory.** About 58 MB per page once PNGs are decoded to ARGB. The biggest items are
  the 64-frame playhead strip (`viz_pos.png`, 640 x 140 per frame, 21.9 MB), the grain cloud
  (14.1 MB) and the two knob strips (7 MB each). PNG files are small (the playhead is 160 KB), but
  the MPC holds pixels, not files. To cut memory: use 48 playhead frames, or replace the
  full-height line with a 28 px scrubber under the waveform (about 9 MB). Measure on hardware
  before building all five plugins.
- **The Q-Link group highlight's colour is the host's.** It is simulated as light grey. If the
  real one is MPC red (`ffe81f40`, the default for `Focus`), it will sit on top of every
  direction as a foreign colour. My guess is that B hides it best, since its accent is close in
  hue, and C shows it most. Check on hardware. `qlinkBoundsData` decides where it is drawn, never
  how.
- **Label height is ascent plus descent.** Design label sizes against the JUCE height, not the
  em size. The simulator warns when a label overflows its box, and none does here.
- **Viz parameters update about 30 times per second and are quantised by frame count.** 64
  playhead frames means a 10 px step on a 640 px waveform. That is fine for scanning and visible
  at very slow Scan values.
- **Nexa is not available to us.** It is commercial, so it cannot be downloaded or baked, and
  the mockups use only Titillium Web and Roboto for host-rendered text.
- **Waveform per source.** `wave_src.png` is bound to `Source` (12 frames). The factory frames
  here are synthesised stand-ins. The real skin build should render them from
  `Content/Sources/*.wav`. User slots show a flat line, because the skin cannot know a
  user's file.
- **Strip heights.** Knob strips are 15240 px tall. The SDK kit's own strips are 11430 px, which
  already exceeds the common 8192 px GPU texture limit, so the MPC probably draws strips in
  software (inferred, not measured). Check a 15240 px strip once on hardware.

## Fonts

OFL families from github.com/google/fonts are in `ui/fonts/<family>/`, each with its `OFL.txt`:
Titillium Web, Roboto (variable), Michroma, Orbitron (variable), Rajdhani, Exo 2 (variable),
Space Grotesk (variable) and Share Tech Mono.
