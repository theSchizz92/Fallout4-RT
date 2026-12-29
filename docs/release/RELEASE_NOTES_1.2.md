# f4rhi 1.2: release notes

28 December 2026. For what the project is and how to build it, see [`README.md`](../../README.md). The notes of the first
version are in [`RELEASE_NOTES_1.0.md`](RELEASE_NOTES_1.0.md); [`CHANGES.md`](../port/CHANGES.md) describes every change
in detail (section 1.4: what 1.2 added). There was no published version 1.1.

Like 1.0 this is **source only**: no game file, no executable, no third-party SDK file.

## New in 1.2

**Frame times**

- The ray-tracing scene is put together on other threads while the game sends its draws. The main thread's share of it fell
  from about 1 ms a frame to 0.3 ms or less.
- Where many people are near, the poses of those out of sight (they still cast shadows) no longer hold up the next frame. In
  the Financial District the slowest 1 % of frames went from 13.5 to 7.8 ms, the average from 7.4 to 6.4 ms (3840 x 2160,
  DLSS balanced; this change alone, off and on).
- Data read back while the city streams in is limited to about 1 ms a frame.
- The module never takes more than 16 GB of video memory, whatever the card has. `F4RHI_VRAM_MB` can lower that.

**Picture**

- **AMD FSR and Intel XeSS** beside DLSS: row "Upscaler". They run on cards of every maker. See
  [`upscalers.md`](../port/upscalers.md).
- **Colours.** Under ray tracing yellow had turned orange and red had gone deep, mostly in the shade. Four causes, four
  live rows: "True colours in shade", "Bounced light colour", "HDR colour match", "Distant colour strength".
- **Sunbeams in a thin ground fog** are the new default look; "Fog and sunbeams: Clear air" is the air of 1.0. The beams are
  free of the noise, blotches and flicker that the first form of the fog had. Colours and bounced light are the same in both.
- **Bounced sunlight** outdoors is stronger (2.3 times the measured amount; row "Bounced light strength"), distance fog thinner.
- No contour lines in dark haze any more.

**Repairs**

- The shadow of a turret, or of anything with a skeleton outside the view, no longer blinks.
- Large pieces (buildings, bridges) stay in the ray-tracing scene for a while after they leave the view: their shadows and
  the light they reflect no longer come and go.
- The main menu fills the screen under a render scale; it stood at two thirds size in a corner.
- Walls made of a single sheet no longer let the sun through to their backs.

**Menu:** our rows in Settings > Display are sorted, the most noticeable first.

**For testing and films:** a recorded walk that plays back the same way in both renderers, and a frame counter
(`F4RHI_PATH`, `F4RHI_COUNTER`; `CHANGES.md` 3.15). Off unless asked for.

## Measured

One recorded walk through downtown Boston at noon, the same 81 seconds in each version, one run each, all filmed. RTX 5090,
Ryzen 7 9800X3D, Windows 11, 3840 x 2160, the same game settings, clear weather, no frame generation.

| | Original renderer | 1.0 | 1.2 |
|---|---|---|---|
| Drawn at | 3840 x 2160, the game's TAA | 2560 x 1440, DLSS Quality | 2560 x 1440, DLSS Quality |
| Average | 14.48 ms | 7.50 ms | 7.37 ms |
| Median | 13.62 ms | 7.45 ms | 7.33 ms |
| Average of the slowest 1 % | 42.2 ms | 12.4 ms | 10.4 ms |
| Longest frame | 45.7 ms | 20.3 ms | 15.0 ms |
| Frames over 10 / 12 / 15 / 20 ms | 5,108 / 5,055 / 1,108 / 411 of 5,603 | 127 / 52 / 12 / 1 of 10,816 | 57 / 10 / 0 / 0 of 11,009 |

The original renderer ran through this module in its Direct3D 11 mode (`F4RHI_MODE=dx11`), with vertical sync as the game
sets it, so its frames wait for the display. On this PC the graphics card limits the average nearly everywhere on the walk;
the gain of 1.2 is in the slow frames.

## Coming from 1.0

1. Build both parts again: `f4rhi.dll`, and `Fallout4.exe` (one more function of the game was changed).
2. Copy both over the old ones. For FSR or XeSS also copy their files (`README.md`, "Install").
3. `f4rhi_shaders.bin` and `f4rhi_grass.bin` made for 1.0 stay valid.
4. **An `f4rhi.ini` from 1.0 keeps its choices**, fog rows included, so the picture may not be the one described here. Delete
   the file to get the defaults of 1.2.
5. The first run compiles pipelines again and stutters for it.

## Settings > Display

The module's rows come after the game's own. Rows marked "(restart)" take effect at the next start. Choices are saved
in `f4rhi.ini` beside `f4rhi.dll`; delete that file to return to the defaults. A dash marks a row that belongs to the one above.

| Row | Default | |
|---|---|---|
| Upscaler quality (restart) | Quality | Off / Quality / Balanced / Performance / Native; for whichever upscaler runs |
| - Upscaler (restart) | DLSS | DLSS / FSR / XeSS; one that cannot run is replaced by one that can |
| - Ray Reconstruction (restart) | On | NVIDIA's denoiser for the ray-traced light; needs DLSS |
| - True colours in shade (%) | 60 | keeps yellow yellow and red from going deep where light is bounced; lower is more vivid, 0 the look of 1.0 |
| DLSS frame generation (restart) | Off | Off / 2x; needs `nvngx_dlssg.dll` beside the others. More pictures shown, about 10 ms more delay; little to gain on a display of 165 Hz or less |
| Frame rate cap | Off | |
| NVIDIA Reflex (restart) | On | Off / On / On + Boost |
| Ray-traced sun shadows (restart) | On | the game's own shadow maps cost more than the rays do |
| - Soft sun shadows (restart) | On | |
| - Off-screen shadow distance | 10000 | how far away things behind you still cast shadows |
| Indirect light (restart) | On | |
| - Bounced light strength | 2.3 | sunlight that comes back from sunlit walls and ground into the shade outdoors; 1 is the measured amount |
| - Indoor light bounces | One | One / Many / Many, brighter; lifts dark interiors, about 0.4 to 0.8 ms |
| - Bounced light colour (%) | 55 | 100: true to the light, walls look redder and more orange; 0: the hues of the original game in the shade |
| Lamp shadows (restart) | On | |
| - Fill light brightness | 0.5 | the game's invisible fill lights under lamp shadows |
| - Pip-Boy light | Shadows | Game's own / Shadows / Flashlight; see "Known issues" |
| - Lamp fitting shadow length | 40 | |
| Ray-traced ambient occlusion (restart) | Off | |
| God rays (restart) | On | |
| - God ray strength | 20 | |
| - Fog and sunbeams | Soft beams | Soft beams / Clear air. Clear air: no ground fog, a little more distance fog, the sun's shafts alone; the rows Ground fog, Fog amount and Sunbeam colour then rest |
| - Ground fog | 0.25 | drifting fog near the ground, lit where the sun reaches it; at most 0.04 ms |
| - Sunbeam colour | Half amber | White / Half amber / Amber; the original's beams are amber toward the sun |
| First-person / Third-person / Hands and weapon FOV | the game's own | 70 to 130 degrees, each on its own |
| Reflections (restart) | **Off** | Off / On / Lite (metal) |
| Fog amount, Fog brightness | 0.04, 0.6 | the outdoor distance fog; 1 is the game's own |
| Water waves | On | waves that run in from the sea; needs the optional shader package |
| Grass distance | Game's own | Game's own / Far / Farthest; needs `f4rhi_grass.bin`, made once with `devtools\build_grass.ps1`; Far costs up to about 0.15 ms |
| Contact shadows (restart) | On | small shadows where things touch |
| Distant colour strength | 1.25 | colour of sunlit surfaces far away; 1 is the game's own |
| HDR colour match (%) | 100 | how far highlights under HDR keep the colour they have without it |
| Fast Pip-Boy (keeps DLSS scale) | Pip-Boy | this row and the three below repair screens under a render scale |
| Full-size VATS and screen effects | On | |
| Sun glare hidden by buildings | On | |
| Full-size loading screens | On | the main menu too |

HDR output and the remaining switches have no row: each is a line in `f4rhi.ini` or an environment variable
of the same name (`F4RHI_HDR=0`). [`release_defaults.md`](../port/release_defaults.md) lists the defaults, section 4 of
`CHANGES.md` every switch.

## Fixed since the first upload

- **A black patch over the Pip-Boy's screen** ([issue 5](https://github.com/theSchizz92/Fallout4-RT/issues/5)). Hands, guns and
  everything else within about two metres came out too dark as well. It showed with the game's own ambient occlusion on
  (`bSAOEnable=1` in `Fallout4Prefs.ini`, which every quality preset of the game sets) and NVIDIA's HBAO+ off. The fault was in our
  Direct3D 12 layer. Seen in the game in version 1.3, with the old and the new code: gone, at the same frame time. Here the same lines
  have been compiled and pass the layer's tests. To get it, build `f4rhi.dll` again; the executable stays as it is. With an older `f4rhi.dll`, `bSAOEnable=0` avoids it from the next start of the game.

## Known issues

- **FSR and XeSS were tried on an NVIDIA card only.** No AMD or Intel card has run this project, as far as we know. FSR 3.1 can
  leave a short trail behind smoke, fire and leaves in the wind.
- **Reflections are shelved.** The Lite setting leaves a speck pattern on dark, chipped-paint metal indoors. They
  are off by default; you can switch them on to look.
- **Dark surfaces under Ray Reconstruction**, dark metal indoors most of all, show single bright pixels for a frame
  and a slow warble. Known, not fixed.
- **Moving shadows from outside the view** move in steps of three frames (the shadow of somebody walking behind you).
- **Pip-Boy light: Shadows (the default) and Flashlight are lightly tested.** If the first-person hand comes out white,
  choose "Game's own" or set `F4RHI_PIPBOYLIGHT_FP=0`.
- An access violation can be logged when the game is quit while someone is speaking. It is in the original game's
  own shutdown order and is left as it is.
- Two lines of the offline reflection test (`refl_test`) fail.
- The Pip-Boy, VATS, the pause menu, scopes and workbenches are checked by no automatic test.
- The fallbacks for other hardware (no Direct3D 12, no DXR 1.1, not an NVIDIA card, no HDR display, two adapters)
  are in the code and have not been run on such hardware.

Section 5 of `CHANGES.md` has the full list.

## Going back

- **To the game as it was:** put your original `Fallout4.exe` back and delete `f4rhi.dll`.
- **To the original renderer, keeping the rebuilt executable:** delete `f4rhi.dll`. The executable is then the game
  on Direct3D 11.
- **To 1.0:** the `f4rhi.dll` and `Fallout4.exe` you built from it.
- **To the defaults of 1.2:** delete `f4rhi.ini`.
- `f4rhi.ini`, `f4rhi.log` and `f4rhi_pipelines.bin*` are the module's own files and can be deleted at any time.
