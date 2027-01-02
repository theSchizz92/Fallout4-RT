# System requirements

For players who want to know whether a PC can run the Direct3D 12 renderer in Fallout 4 (1.11.240 or 1.10.163,
ray-traced lighting, DLSS, FSR or XeSS, and HDR). State: version 1.4; the measurements are those of version 1.2.

**Please read first:** we have run the build on one PC only (GeForce RTX 5090, Ryzen 7 9800X3D, 32 GB, 3840 x 2160).
What the software needs is certain. Which cards are fast enough is an estimate from those measurements and published
card comparisons. We have tried nothing below an RTX 5090, and no AMD or Intel card; what is said about AMD cards comes from players.

## At a glance

| | Minimum | Recommended | 4K |
|---|---|---|---|
| Aim | 1920 x 1080, DLSS Quality, about 40 to 60 fps | 2560 x 1440, DLSS Quality, 60 fps and up | 3840 x 2160, DLSS Quality, 60 fps and up |
| Graphics card (NVIDIA) | GeForce RTX 2060 SUPER or RTX 3060 | GeForce RTX 4070 or RTX 5070 | GeForce RTX 5070 Ti or RTX 4080 |
| Video memory | 8 GB, without the high-resolution texture pack | 12 GB | 16 GB |
| Processor | 6 cores, 12 threads: Ryzen 5 3600 or Core i5-10400 | Ryzen 5 7600 or Core i5-13600K | Ryzen 7 7800X3D or similar |
| Memory | 16 GB | 32 GB | 32 GB |
| Windows | Windows 10 version 2004, 64-bit | Windows 11 | Windows 11 |
| Storage | SSD; 30 GB for the game, up to about 95 GB with all add-ons and the high-resolution texture pack | NVMe SSD | NVMe SSD |

All three columns assume ray tracing on. The frame rates and the choice of card and processor are estimates.

## What is needed for certain

| Feature | Needs | Without it |
|---|---|---|
| The game | Your own copy of Fallout 4 for PC, version 1.11.240 (what Steam installs) or 1.10.163 | Nothing runs |
| Direct3D 12 renderer | A card and driver with Direct3D 12 | The game runs on its original Direct3D 11 renderer, and says so once |
| Ray-traced shadows, lamps and indirect light | DirectX Raytracing 1.1: GeForce RTX, Radeon RX 6000 or newer, Intel Arc | The game's own lighting |
| DLSS and Ray Reconstruction | GeForce RTX, driver 537.20 or newer | FSR or XeSS where its file is there, otherwise the game's own anti-aliasing at full resolution; and the build's own noise filter |
| FSR | Any card that runs the Direct3D 12 renderer; AMD's two files | The next upscaler that can run |
| Ray Regeneration | Radeon RX 9000; AMD's third file, `amd_fidelityfx_denoiser_dx12.dll` | The build's own noise filter |
| XeSS | Shader model 6.4: GeForce RTX, Radeon RX 6000 or newer, Intel Arc; Intel's file | The next upscaler that can run |
| Reflex | GeForce card and driver | No effect |
| HDR | An HDR display with HDR switched on in Windows | Normal picture |

## AMD and Intel cards

They have what the renderer and the ray tracing ask for. Two are known to run it. A Radeon RX 7800 XT (Linux with Proton, 2560 x 1440 with FSR 4
Quality) takes 12 to 16 ms a frame in three places. A Radeon RX 9070 XT (Windows) gives 51 to 56 frames a second on a walk past Faneuil Hall at
3840 x 2160 with FSR Quality and metal reflections. We have none ourselves, and nobody has reported an Intel card. In place of DLSS there
is AMD's FSR (any card with Direct3D 12) and Intel's XeSS (shader model 6.4 or newer), chosen with the setting "Upscaler"
(options window, page "Performance") and tried here on a GeForce card only. If DLSS is the choice and the card has none, the build takes XeSS on an
Intel card and FSR on any other. Each needs its maker's file beside the game (`docs/port/upscalers.md`); without one,
every pixel is drawn at full resolution, which needs more power for the same frame rate.

The noise in the traced light is then removed by the build's own filter, as Ray Reconstruction is NVIDIA's. A Radeon RX 9000 can use AMD's
Ray Regeneration instead (off at first, `docs/port/fsr_rayregen.md`). As a first
guess, a Radeon RX 6700 XT (12 GB) for 1920 x 1080 with ray tracing. A slower card should do better with ray tracing
off.

## What was measured

At 3840 x 2160 with DLSS Quality (drawn at 2561 x 1440) and every default on, in downtown Boston at noon:

| | Measured |
|---|---|
| Frame time | 7.1 ms on average, about 140 fps |
| Work for the card in each frame | 6.7 ms |
| Video memory, with the high-resolution texture pack | 11.8 GB, 11.9 GB at most |
| Memory in use | 4.1 GB, with 16 GB reserved |
| Loading an outdoor area | 9 seconds |

Over a recorded walk of 81 seconds from Bunker Hill to Goodneighbor, same settings, noon, no frame generation, one run each:

| | Original renderer (all 3840 x 2160 pixels drawn) | Version 1.2 (DLSS Quality) |
|---|---|---|
| Average | 14.5 ms, 69 fps | 7.4 ms, 136 fps |
| Slowest 1 % of the frames, average | 42.2 ms, 24 fps | 10.4 ms, 96 fps |
| Longest frame | 45.7 ms | 15.0 ms |

At 1920 x 1080 with DLSS Quality (drawn at 1280 x 720), same place and settings as the first table:

| | With the high-resolution texture pack | Without it |
|---|---|---|
| Video memory, at most | 8.7 GB | 6.6 GB (Diamond City 6.8 GB, Concord museum 6.9 GB) |
| Work for the card in each frame | 3.1 ms | 3.1 to 3.3 ms |
| Frame rate | about 155 fps, held there by the limit below | the same |

- **8 GB cards: leave out the high-resolution texture pack** (the free "High Resolution Texture Pack" add-on). With it
  the game needs more than the card has, even at 1920 x 1080. These figures were read on a card with far more memory;
  the build has not been run on an 8 GB card, and Windows and other programs need part of the 8 GB too.
  Three places were measured; others may need more.
- **Frame rate limit:** Reflex holds the frame rate just under the display's refresh rate, 157 fps on the test PC's
  165 Hz display. The 1920 x 1080 runs reached that limit, so they do not show how fast the PC could go.
- **Video memory ceiling:** the build keeps the whole game under 94 % of the card's video memory, and under 16 GB on any card, by
  holding textures at a lower size farther away. The environment variable `F4RHI_VRAM_MB` lowers the ceiling, for example when another program needs memory.
- **Memory:** because the game reserves about 16 GB, leave the Windows page file on, above all with 16 GB.
- **First start:** the first run on a new card or driver prepares its shaders as it meets them and can stutter. Later
  runs do not repeat this.

## If it runs too slowly

In the options window (Settings > Display > "Ray tracing options"), in this order; the game has to be started again for each. If you switched
metal reflections on, switch them off first.

1. **DLSS quality** from Quality to Balanced or Performance (page "Performance"; with FSR or XeSS the row is called "Upscaler quality").
2. **Ray Reconstruction** off: frees about 0.7 GB of video memory at 4K. The build's own noise filter takes over.
3. **Indirect light** off: more than half of what the ray tracing costs outdoors. Shaded places look flatter.
4. **Ray-traced sun shadows** off: the game's own shadows return. This saves work on the card but costs the processor more.

## Sources for the estimates

- Card comparison: [Tom's Hardware GPU hierarchy](https://www.tomshardware.com/reviews/gpu-hierarchy,4388.html) and
  [best graphics cards](https://www.tomshardware.com/reviews/best-gpus,4380.html). Older cards and all processors are
  placed by general knowledge, not from a table.
- Cards with Ray Reconstruction: [NVIDIA](https://www.nvidia.com/en-us/geforce/news/dlss4-multi-frame-generation-ai-innovations).
- Fallout 4's original requirements (30 GB, 8 GB of memory):
  [TechSpot](https://www.techspot.com/news/62377-fallout-4-system-requirements.html).
