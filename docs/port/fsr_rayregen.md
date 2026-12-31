# AMD FSR Ray Regeneration (`F4RHI_RAYREGEN`)

AMD's Ray Regeneration is a trained network that turns a few noisy rays a pixel into clean light. Here it can take the
place of this project's own filters for the traced light: sun shadows, bounced light, and the lamps' light and highlights. Off by default.
Written for Ray Regeneration 1.2.1 (FidelityFX SDK 2.4.0). The first version, for the reflections, came from StarMrGamer
([pull request 9](https://github.com/theSchizz92/Fallout4-RT/pull/9)); the rest is built on it.

**State.** It runs on a Radeon RX 9070 XT under Windows; one player has tested six builds and sent logs and videos. We have no such card.
What we could check without one is under "Tested". Work on it goes on in versions 1.4.x.

## Switching it on

1. A Radeon RX 9000 card and a driver that has Ray Regeneration. AMD supports no others. The library is asked at the
   start. On a card that cannot run it the row in the options window is not there; if only a file is missing, the row says so.
2. Build with the FidelityFX SDK 2.4.0: `rhi\build.ps1 -Fsr <SDK>\Kits\FidelityFX`. Without its folder `denoisers\include`
   everything still builds, and the option does nothing.
3. Copy from `rhi\out` to the game folder, beside `Fallout4.exe`: `f4rhi.dll`, `amd_fidelityfx_loader_dx12.dll`,
   `amd_fidelityfx_upscaler_dx12.dll`, `amd_fidelityfx_denoiser_dx12.dll`.
4. In the game press F10. Page "Performance": Upscaler "AMD FSR", then start the game again. On the same page, Ray Regeneration:
   "Without lamps" or "All". It changes at once, so both pictures can be compared from one spot.
5. `f4rhi.log` then has a line `Ray Regeneration: sun: yes; gi: yes; ...`, or says why not. The line `denoisers for this card` says what the card can run.

## What it does and what our own filter keeps

| Light | With "Without lamps" | With "All" |
|---|---|---|
| Sun shadows | AMD | AMD |
| Bounced light | our own filter gives the light, AMD the fine detail on it | the same |
| - on grass, twigs and other thin things | our own filter: AMD's leaves them as raw as they came | the same |
| - on metal, with "Metal surfaces" on or off (off: since 1.4.4-test2) | our own filter: AMD's leaves soft blotches and dots, and dark metal shows them | the same |
| - on outlines and along the picture's border | our own filter (against the sky since 1.4.0, before other surfaces since 1.4.4-test1) | the same |
| Reflections on metal, a ray for every pixel | our own filter: about a quarter of the cost | the same |
| Lamps | our own filter | AMD; may pulse |

## Where it sits in the frame

    rays, one a pixel  ->  Ray Regeneration  ->  the game's own composite  ->  fog, water, glass  ->  FSR  ->  bloom, tone map, interface

Ray Regeneration only cleans light. It neither upscales nor composes: its results go where our own filters' results go,
into the game's lighting, and the finished picture is then upscaled. It works at the rendered size, so its cost follows
the upscaler's mode.

It cannot run together with DLSS Ray Reconstruction, which denoises and upscales the whole picture in one step. Where
that is on, Ray Regeneration stays off.

## What is handed over

| Our pass | AMD's signal | Grid | What it is |
|---|---|---|---|
| Sun shadows | dominant light visibility | every rendered pixel | how far a ray towards a random point of the sun's disc went; 65504: it met nothing |
| Bounced light | indirect diffuse | one pixel of 2 x 2 | the light of one ray over the hemisphere, without the surface's own colour, and the ray's length |
| Reflections | indirect specular | one pixel of 2 x 2 | the light of one ray drawn from the surface's lobe, without its reflectance, and the ray's length |
| Lamps | direct diffuse, direct specular | every rendered pixel | the raw estimate from the lamps chosen for the pixel, divided by the surface's colour and by its reflectance |

Three calls a frame: the sun; bounced light, with the reflections if they are traced on the same grid; the lamps. AMD's network wants every signal of a call in
every call, and two in one call are cheaper than two calls. A signal that was not traced in a frame is handed over as darkness.

All rays use white noise and nothing is accumulated or blurred before the hand-over, as AMD's guide asks. With our own
filters the passes use blue noise and several frames; the switch is made per pass (`rtp::Settings::outside`).

The guides, in AMD's terms: view depth in metres; motion vectors without jitter, with the change of depth;
octahedral normals; linear roughness; diffuse and specular albedo; jitter in pixels; the camera's step; view and
projection matrices of this frame and the last. Metal is marked as a material of its own. The game has no metal channel, so `F4RHI_METAL=1` marks the materials as they
are read. With that option off, a card that can run Ray Regeneration gets a mark that only the filters read (`kQuiet`, `materials/metal.inl`): metal keeps the
game's look, and its bounced light still comes from our own filter. A player's report on 1.4.4-test1 showed that this was missing: all our tests had the option on.

**The sky** lies at a depth past the last one AMD's library filters, so behind everything, and is handed over with the light of the pixel
beside it. Up to the sixth test build its depth was 0. That is outside the library's range too, but in front of everything, and outlines
against the sky came back as raw single rays: thin beams dark, with bright dots crawling along them.

**What is done with AMD's bounced light.** On the RX 9070 XT it comes back with dots: single bright rays on plain walls, raw outlines, a raw last column of
the picture. It may also lose light, and it wanders in brightness. So our own filter runs beside it (`rt_denoise.hlsl`: `level_blocks`, `level`, `level_steady`):

1. AMD's picture is scaled to our filter's brightness, in patches of 8 x 8 pixels that blend into each other.
2. No pixel may be further from ours than 1.35 times the darkest and the brightest our filter has on that surface around it.
3. What is left of the difference is AMD's detail. It is averaged over the last 32 frames along the motion and put on our filter's light.

A light that changes is seen at once, because it is in our filter's picture. The detail stays and the noise goes.

**What is done with AMD's sun.** Where the 25 rays around a pixel that hit the same surface all say "lit" or all say "shadow", that is the answer. Where they
disagree, AMD's answer stays, within what their share allows.

**The sun's rays.** AMD wants to know how far off the thing in the way is, since that sets how soft a shadow's edge is. Finding the nearest thing took three times as long on the RX 9070 XT
as finding any. Since 1.4.4-test1 a ray stops at the first thing it finds, and only between light and shadow a second, short ray looks for the nearest.

## Switches

| Switch | Values | Default |
|---|---|---|
| `F4RHI_RAYREGEN` | 0; `nolamps`: all but the lamps; 1: all. In the options window, at once | 0 |
| `F4RHI_RAYREGEN_SIGNALS` | any of `sun`, `gi`, `reflections`, `lamps` with commas between: only these, metal's reflections too if named | unset |
| `F4RHI_RAYREGEN_LEVEL` | 0: the bounced light's brightness as AMD's library gives it (it wanders, so the ground pulses) | 1 |
| `F4RHI_RAYREGEN_METAL` | 0: metal's bounced light from AMD's library too | 1 |
| `F4RHI_RAYREGEN_SUNRAYS` | `nearest`: every ray to the sun looks for the nearest thing in the way, as up to 1.4.3 (slower) | unset |
| `F4RHI_RAYREGEN_STABILITY` | 0 to 1, AMD's "stability bias": sharper to steadier | 1, AMD's own |
| `F4RHI_RAYREGEN_VALIDATE` | 1: AMD's checks of every call, its complaints in the log (slower) | 0 |
| `F4RHI_RTREFLECT_DENOISE=rayregen` | the reflections alone, as in pull request 9 | unset |

They can stand in `f4rhi.ini` beside the game or in the environment. All but the last three are read again while the game runs.

A signal keeps our own filter when its pass is off, with `F4RHI_GI=restir` (its samples depend on each other, which AMD's network is
not made for), and after any failure; the log names the reason.

## Cost

Measured on a player's Radeon RX 9070 XT with 1.4.0, FSR Quality, the same walk, from the log's lines `gpu time`, in ms a frame:

| | 2560 x 1440 | | 3840 x 2160 | |
|---|---|---|---|---|
| | Ray Regeneration | our own filter | Ray Regeneration | our own filter |
| Sun: rays | - | - | 1.20 | 0.43 |
| Sun: cleaning | 0.13 | 0.75 | 0.15 | 1.73 |
| Bounced light: cleaning | 0.58, and our own beside it | 0.34 to 0.42 | 1.12, and our own beside it (1.09) | 0.96 |
| What AMD's library reads and gives back | 0.17 | - | 0.60 | - |
| Lamps ("All" only) | 2.2 | about 0.5 | not measured | 1.12 |
| All our passes together, "Without lamps" | not measured | not measured | 12.07 | 11.16 |

So "Without lamps" cost 0.9 ms more than Off at 3840 x 2160, and the sun's rays were most of that. 1.4.4-test1 makes those rays cheaper. We could measure that on an RTX 5090 only,
where the difference is small: 0.44 ms against 0.52. What it brings on a Radeon is not measured yet.

## Tested

Without an AMD card. In place of AMD's library the tests load a stand-in (`rhi/rt/test/ffx_mock.cpp`), which is called the same way and which

- checks every call against AMD's header and guide: structures, signals, sizes, formats, frame numbers, matrices, the camera's step;
- looks at every pixel of the inputs: do depth, matrices and camera step lead to the place the motion vector names, do the normals
  fit the depth, is every value in its range;
- cleans the signals with a simple filter from nothing but those inputs, so that the result can be compared with a reference;
- can be told to show the faults seen on the real card: brightness that wanders, light that is lost, blotches, raw outlines, a raw last column, single bright rays.

`rhi/rt/test/build_rayregen.ps1 -Fsr <kit> -Run` builds and runs all of it. The results:

| | |
|---|---|
| Motion vectors against depth, matrices and camera | within 0.03 pixels |
| Raw sun shadow, raw bounced light, against many rays | within 0.3 % and 1 % of the reference's brightness |
| Cleaned sun shadow, cleaned bounced light | within 1 % and 2 % of the reference's brightness |
| Outlines against the sky, handed back raw by the stand-in | bounced light 2 % off; without the repair 66 % |
| Outlines before other surfaces, the same | bounced light 4 % off; without the repair 80 % |
| Single bright rays, the same | 116 bright dots in a million pixels, our own filter 103; without the repair 21,000 |
| Change of the bounced light from frame to frame, camera still | 0.22 %; our own filter on the same rays 0.17 %; without the repair 10 % |
| Up to 60 % of the light lost by the stand-in | as bright as with our own filter, to 0.2 % |
| The game at Faneuil Hall, walking, with these faults | 6 bright dots in a picture; with our own filters 3 to 6; 1.4.1 with the same faults 375 |
| Resource states (a watcher beside every dispatch and barrier) | no texture in a wrong state |
| AMD's real library on an NVIDIA card | refuses, and our own filters stay on |

What none of this tells: how AMD's network likes this game's picture. That takes the card.

## If you want to help

A report as an issue is welcome. Most useful:

- `f4rhi.log`, copied before the game is started again (it contains folder names: read it first), and the driver version;
- a video at a high bit rate of the same walk with Off and with "Without lamps", both taken without leaving the game in between;
- resolution and upscaler mode.

If something looks wrong, one line in `f4rhi.ini` often shows where it comes from: `F4RHI_RAYREGEN_SIGNALS=sun` or `F4RHI_RAYREGEN_SIGNALS=gi`.

## Files

`rhi/rt/rt_rayregen.h`, `.cpp` (the module), `rt_rayregen.hlsl` (reflections by themselves), `rt_rayregen_suite.hlsl` (everything else),
`rt_rayregen_game.inl` (the game's side); tests: `rhi/rt/test/ffx_mock.*`, `state_watch.h`, `rt_test_rayregen.inl`,
`lights_test_rayregen.inl`, `refl_test.cpp` with `RT_RAYREGEN=1` or `2`.
