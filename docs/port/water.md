# Water, waves, fog and sunbeams

State: version 1.3 (unchanged since 1.2). In the play configuration: the depth colour of water (`F4RHI_WATER=1`, with the game's own highlight: `_GLINT=0`, `_GUIDES=0`),
waves, the distance fog and the ground fog with its sunbeams. "Default" in the tables is what the code does with nothing set and
`F4RHI_DEFAULTS=0`; `release_defaults.md` lists what a normal start gets. The water parts need the optional shader package.

## 1. What the game does

Ordinary water is six pixel shaders (technique 21e, 25e with ripples, 1e, 5e, and 10204, 10004 for distant water), drawn after the
composite over a copy of the picture. In each the sun gives two terms: a Phong lobe of the power and strength of the water type
(typically 1,000 and 9), and a "sparkle", `pow(n.(-0.099, -0.099, 0.99), p)`, which stands round a fixed direction and does not know
where the sun is. Neither is shadowed. The bed shows through with one scalar for depth. Fog is mixed in at the end.

## 2. The edit (`devtools\shaders\fwd.py`, `edit_water`)

Statements are matched whole; a shader that does not have exactly these is left alone (ten others are). The highlight and the sparkle
become one call, `F4WaterSun`; the light from the bed goes through `F4WaterBed`; the normal, the view vector and the length of the
way through the water are kept for them on the way. The fog's sun tint, which the older edit also darkened, is not touched. The code is
`rhi\fwd\fwd_water.hlsli`; the bindings are those of `rt_forward.md` (register space 1).

- **Glint:** one GGX lobe with Schlick's Fresnel term for water (0.02). Its width comes from the water type's Phong power (Blinn 4p),
  widened by the change of the normal across a pixel, so that ripples too small to see widen the lobe instead of flashing. Its peak is
  capped. A ray toward the sun is traced only where the lobe is worth seeing. The game's strength of 9 is near what the lobe gives
  looking straight down (about 10); at low angles it is far stronger, which is the glitter the game lacks.
- **Depth:** light from the bed times the hue of the type's shallow colour to the power of the way through the water, measured in the
  type's own depth range.

## 3. Ray Reconstruction (`F4RHI_WATER_GUIDES`, on with `F4RHI_WATER`)

The G-buffer under water describes the bed. For pixels with the material ids 2 and 3 the guides now give a level surface, roughness
0.17 (alpha 0.03) and F0 0.02; the diffuse albedo stays the bed's, which is what shows through.

## 4. Switches

| Switch | Default | |
|---|---|---|
| `F4RHI_WATER` | 0 | live; needs `F4RHI_DXIL_RT=1` and a package built with `fwd.py write --families Water` |
| `F4RHI_WATER_GLINT` / `_PEAK` / `_DEPTH` / `_ALPHA` | 1 / 24 / 0.5 / 0.03 | strength, cap in sun colours, light lost by depth, least width |
| `F4RHI_WATER_GUIDES` | 1 | the denoiser's guides |

Building the package: `fwd.py write --families Water`, `compile`, `static`, `package.py build --fwd fwd/dxil --out ...`, in a work folder of
its own (`write` deletes what it did not select).

## 5. Checks

- Round trip: with the edit compiled out, 60 of 60 cases equal the original shader on the card and on WARP; signatures and bindings equal.

## The bed seen through ripples (`F4RHI_WATER_BEND`, default 1)

The game shifts the refracted picture by ripple x 1/16 of the screen, whatever the depth: weed just under the surface swims
like the bed of a lake. With `F4RHI_WATER=1` the shift follows the way through the water (`F4WaterBend`): path / 4 x ripple,
seen from the eye's distance, with the shorter of two paths (at the pixel and where the shifted ray lands). Never more than the
game's. River bank, 12 pictures 0.1 s and more apart: pixels that change by more than 12 of 255 from one to the next, bank
20.3 % before, 3.2 % after; weed 9.9 % before, 1.7 % after. Thin dark lines in the weed are gaps in its own texture: they stay
in place. Frame time there 7.40 and 7.49 ms (one run each, inside the spread).

## Waves (`F4RHI_WAVES`, on in the play configuration) and algae mats

The water is a flat sheet with scrolling ripples. `rhi\fwd\fwd_waves.hlsli` gives the four near-water pixel shaders a moving
surface: the line of sight is followed on from the sheet to a sum of waves that hangs below it, so crests hide troughs. The depth
colour, ripples, bend and reflection then start from the point that was found. The geometry, the depth buffer and the motion
vectors are untouched: nothing rises above the sheet, and swimming or floating objects do not follow the waves.

- Waves run at the speed of deep-water waves of their length. They shrink where the water is less than three heights deep, and
  fade out from 5,000 to 11,000 units.
- Direction: open water by `F4RHI_WAVES_HEADING`; the Commonwealth's rivers from the sea upstream, along the centre lines in
  `rhi\fwd\fwd_river.hlsli` (only in world space 0000003C). The two are blended 5,000 to 9,000 units from a centre line.
- The clock is the application timer, so the waves stop when the game is paused.
- Algae: a floating mat is two flat shapes, a film 0.6 to 3 units under the water, cut out along an oily pattern, and twigs just
  over it, which hid the water and so could not be moved by its shader. With waves on `AlgaeMat` (`rhi\f4rhi.cpp`, told by the
  material's name) keeps both 4 units lower and lowers the film's cut-out threshold from 28 to 3. The water shader then looks up
  whatever lies under it where the wave has carried it from, and draws what lies 1 to 9 units deep over the finished water, lit
  by the wave's slope. The last units of a bank match too and look clear there. Fast waves blur the twigs a little: the
  mats have no motion vectors.

| Switch | Default | |
|---|---|---|
| `F4RHI_WAVES` | 0 | 1: waves and mats on top (live). Needs what `F4RHI_WATER` needs. |
| `F4RHI_WAVES_HEIGHT` | 36 | units, crest to trough |
| `F4RHI_WAVES_LENGTH` | 700 | units, the longest wave |
| `F4RHI_WAVES_HEADING` | 200 | degrees, counterclockwise from east: where open water runs to |

`F4RHI_WATER_GLINT=0` keeps the game's own highlight and sparkle together with the depth colour.

## Distance fog (`F4RHI_FOG_BRIGHT`, 0.6 in the play configuration; `F4RHI_FOG_FAR`, 0.04)

Every shader takes the outdoor fog from rows 41 to 46 of the per-frame constant buffer, and both switches change them on the way
to the card, so all surfaces agree. `F4RHI_FOG_BRIGHT` multiplies the fog's four colours (near and far, low and high): the fog is as
thick as the weather makes it, and darker than the sky behind it, so that hills and buildings stand out instead of bleaching.
`F4RHI_FOG_FAR` moves the far end out (thinner fog). Both are live: the rows "Fog brightness" and "Fog amount" on the options window's page "Air and water".
The bright haze round a low sun is not part of these colours and stays.

Both are for the outdoors. Indoors the fog is thick as the game has it, and lit by the light that reaches it: `F4RHI_FOGLIGHT`, [`rt_fog.md`](rt_fog.md).

## Ground fog (`F4RHI_AIR`, 0.25 in the play configuration; row "Ground fog", 0 to 3)

A second, separate fog that lies near the ground, drifts, and is lit by the sun only where the sun reaches it. The distance fog
above is unchanged by it. It needs God rays, because it is carried by the same trace: the eight points along each shaft ray also
sum up a haze density (green) and its sunlit share (blue), and the pass that adds the shafts blends the haze over the picture.

- **Shape:** above the world's water level the density falls to about a third with every 1,400 units, with a thin remainder that reaches
  higher, times two octaves of slowly moving noise. Rays end at the water, so the riverbed does not show through.
- **Thickness:** 1 is what the weather's own fog hides at 10,000 units. A foggy weather therefore gives a thick ground fog and a clear
  one a thin veil.
- **Colour:** the weather's own fog rows; the sunlit part takes the sun's colour.
- **When:** also in overcast weather and at night, when there are no shafts. Off indoors and under water.
- **Cost:** 0.02 to 0.04 ms a frame at 3840 x 2160 on an RTX 5090, switched on and off within one run.
- Tuning, environment only: `F4RHI_AIR_HEIGHT`, `_SUN`, `_SHADE`, `_GLOW`, `_WIND`, `_LEAST`, `_SKY`.

**2026-12-27, evening out the haze and the bounced light.** Ground fog 0.25 (was 0.5), distance fog 0.04
(was 0.12), bounced sunlight 2.3 times (`F4RHI_GI_SUNSCALE`), its colour 55 %. Seen at seconds 2, 14 and 26 of the recorded walk: the grey veil over shaded
fronts goes, bricks and signs keep their colours. Tried and dropped: less sky light in the shade (0.55: muddy), bounce colour 85 % (kerbs and shop fronts turn red).
No cost (7.3 to 7.6 ms with either). The sunlit share makes up for thin fog down to 0.4 only, so the beams at 0.25 have 62 % of their old strength: of the strengths filmed on the same walk (62, 100 and 150 %) the nearest to the original game.

**Two styles in one row** (`F4RHI_FOG_STYLE`, live; row "Fog and sunbeams"). 0, "Soft beams": as set by the rows of this chapter. 1, "Clear air": the
outdoor air of version 1.0: no ground fog, distance fog 0.12 (brightness 0.6 and shaft strength 20 are the same in both). Bounced light and its
colours do not depend on it. `F4RHI_AIR` and `F4RHI_FOG_FAR` keep their values and rest meanwhile.

**2026-12-27, less fog, the same beams, deeper shade.** (0.5 was replaced the same day, see above.)

- **0.5 is the new play value.** Below 1 the sunlit share is raised by as much as the fog is thinned (down to 0.4), so the beams
  keep their strength while the veil over the rest goes. Setting `F4RHI_AIR_SUN` by hand turns that off.
- **Fog in the shade** has half the brightness it had (`_SHADE` 0.15, was 0.3). Beams are not touched.
- **Beam colour** (`F4RHI_AIR_WARM`, live; row "Sunbeam colour": White, Half amber, Amber; 0.5 in the play configuration): the
  original game's air scatters red forward three times as far as blue at noon, so its shafts are amber toward the sun and white
  elsewhere. The sunlit haze takes that hue at the same angle, its brightness unchanged. At 0 it has the sun's own white.
- Cost of all three: none that shows (7.2 / 7.2 / 7.3 ms at one spot, switched within one run).

**2026-12-27, made visible.** As first built it hardly showed on a clear day. What changed:

- **Least thickness** (`_LEAST`, 0.6 hidden at 10,000 units): a clear day's own fog is nothing over the length of a street.
- **Colour:** mostly the weather's far fog colour (the near one is almost black on a clear day); on a clear day nearly grey, as
  the original game's street haze measures (red 112, green 116, blue 119). Weather with thick fog of its own keeps its colour.
- **Beams:** sunlit haze is brighter than shaded haze by more (`_SUN`, `_SHADE`).
- **Sky and distance** (`_SKY`): the sky keeps its blue and clouds, and far buildings level off toward it (they stood out white).
- **Stripes and blocks:** the filter's window moves with the pixel (5 x 5 with partial edges, each of the 16 offsets always with
  the same share), the offsets move every frame (`F4RHI_GODRAYS_JITTER`), the traced target has 16-bit channels. 16 samples a
  ray instead of 8 looked the same and cost 0.2 to 0.4 ms.
- **Blotches in the beams** (seen under the overhead highway at the start of the recorded walk): a beam through a gap or a row of
  hanging vines is finer than eight samples a ray, so each frame's result was noise, and Ray Reconstruction drew the noise out into
  blotches and scratches that crawled. The traced values are now averaged over 16 frames before the haze is drawn
  (`F4RHI_GODRAYS_KEEP`, 0 = off): each traced pixel looks up where it was a frame ago (the point half way along its ray), takes only
  history whose ray was within about 10 % as long, limits it to what its neighbours show now, and starts from the average of its
  neighbours where there is none. Over 48 frames standing still, mean deviation 0.95 -> 0.42 levels of 255, pixels that swing by more
  than 6 levels 13.0 % -> 0.1 %. Cost: not measurable (7.54 and 7.55 ms without, 7.39 and 7.54 ms with).
- **Flicker of everything seen through a beam** (under the highway, in gaps and on surfaces all down a street, also standing still):
  two faults of that average, both put right by `F4RHI_GODRAYS_LONE` (on; 0 = as before, live).
  - *The limit.* The history was held to the neighbours' mean +- 1.25 of their spread. In a frame whose few samples all pass beside
    a narrow beam the 25 neighbours agree that there is none: spread 0, and the average was thrown away in that one frame and came
    back over the next 16, four or five times a second. The limit now lets through what one frame's samples can be off by
    (0.2 of the lit share, three standard deviations of 64 samples).
  - *Things that stand alone at their distance* (a lamp post, a wire, a gap down the street): one traced ray or none in the
    neighbourhood, changing with the camera's movement within a pixel. Alone, it was its own mean and its own limit, so what one ray
    met was shown as it was: the thing flashed for one frame. The fewer there are like it, the more it now takes from its
    surroundings and from what was at that place before; history at its own distance is also looked for one traced pixel further.
  - Over 96 frames standing still, patches that change level within one frame: under the highway 31 -> 2, far street 35 -> 0;
    one-frame flashes there 24 -> 0. Turning onto the street, jumps over 4 levels 57 -> 34, the largest 28 -> 9.
  - `F4RHI_GODRAYS_EDGES` (on): a traced block that holds a near and a far surface takes one or the other in a fixed pattern
    instead of whatever its first pixel shows. No measured gain by itself.
- **Four samples a ray instead of eight** where the frames are averaged (`F4RHI_GODRAYS_STEPS` sets it by hand). God ray pass at four
  places of the walk 0.14 to 0.23 -> 0.08 to 0.12 ms, whole frame about 0.08 ms less. Pixels swinging by more than 6 levels under the
  highway: 8 samples 0.0 %, 4 0.6 %, 3 1.8 %, 2 1.6 %; with 3 and 2 dark lumps are back while moving.
- **Contour lines in dark haze** (`F4RHI_DITHER`, on; 0 = off): smooth haze in deep shade spans a few of the 255 steps of the picture
  and showed them as lines, at another place in each channel. The pass that takes Ray Reconstruction's result back to display
  values adds noise of less than one step before the rounding. 0.01 ms. With HDR output only the noise for the 11-bit target is
  added. Without Ray Reconstruction there is no such pass and no such noise.
- **No sun:** a frame without shaft light traces no rays; the haze then has the weather's light alone.

## The pipeline cache after a change of the shader package

`f4rhi_pipelines.bin.dxil.rt` belongs to one package. When it is empty, `PipelineCache::Inherit` takes the descriptions and shaders
(not the driver's blobs) from `f4rhi_pipelines.bin.dxil`, compiles them on the start's threads and stores them: 1,527 pipelines in 1.4 s.