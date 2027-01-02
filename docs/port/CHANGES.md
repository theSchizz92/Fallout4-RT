# What this project changed

This document describes every change made by this project to Fallout 4 (PC, version 1.10.163): what was changed,
how, and why. It is written for readers who know graphics programming but not this code base. It was written on
2026-12-25 from the repository at commit `8c85eaf2`, from the design documents in `docs/port/`, the checks in
`BASELINE_CHECKS.md` (cited by ID, for example **R4** or **P10**) and the commit history (493 commits between
2026-12-23 and 2026-12-25). It was brought up to version 1.2 and then to **version 1.3**: [section 1.4](#14-what-version-12-added) and
[section 1.5](#15-what-version-13-added) list what each added, and the sections they name describe it.

Some documents cited below are the project's working log and are not part of the published tree
(BASELINE_CHECKS.md with its check IDs, HANDOFF.md, HANDOFF_STATE.md, ingame_testing.md, hitches.md, main_thread_cost.md, dlss_rr.md, options_menu.md and
other design documents that `docs/port/` does not hold). The citations are kept so that statements stay traceable inside the project.

Conventions used throughout:

- **Game functions are cited by name and address** in the 1.10.163 image, for example
  `DrawWorld::DeferredLightsImpl` 0x1428529b0. The same address marks the function in the source tree (`// @f4 0x...`).
- **Each feature carries one of three states**, taken from `docs/port/HANDOFF_STATE.md` (2026-12-25 17:40):
  - *in the play configuration*: switched on in the configuration the game is played with;
  - *built, switched off*: in the code, off by default, not used in play;
  - *abandoned*: withdrawn; the code may remain.
- **Every switch is an environment variable named `F4RHI_*`.** "Default" in the switch tables below always means what
  the code does when the switch is not set and `F4RHI_DEFAULTS=0`: every feature off. Since the release branch the DLL
  starts in the play configuration instead when nothing is set (the values of section 4.1 are built in; the
  environment and `f4rhi.ini` still override them). `docs/port/release_defaults.md` describes that.
- **Figures state their conditions.** In-game figures of 2026-12-25 are at 3840 x 2160 with every play feature on.
  Most in-game figures of 2026-12-24 are at 2560 x 1440 in a window and show direction only; each is marked.
  A figure from one launch is called a single launch.
- **Where two sources disagree, the newer dated one is used** and the disagreement is noted. Many design documents
  open with "nothing here has run in the game"; the dated notes in `BASELINE_CHECKS.md` and `HANDOFF_STATE.md` are
  newer and record the runs.

Contents: [1 Overview](#1-overview) · [2 Architecture](#2-architecture) · [3 Changes by area](#3-changes-by-area) ·
[4 Switches](#4-switches) · [5 Known issues and open work](#5-known-issues-and-open-work) ·
[6 Third-party components and what a builder must obtain](#6-third-party-components-and-what-a-builder-must-obtain)

---

## 1. Overview

### 1.1 What the project is

The starting point is a decompilation of Fallout 4 for PC, version 1.10.163: C++ source, rebuilt function by
function, that compiles to the game's own machine code. On top of it this project did three things:

1. **Replaced the renderer's Direct3D 11 back end by Direct3D 12**, in a separate module, `f4rhi.dll` (source under
   `rhi/`). The game's roughly 580 Direct3D 11 call sites were left as they are; the module implements the Direct3D 11
   interfaces the game uses and carries each call out in Direct3D 12 ("native mode").
2. **Added ray-traced lighting** on that device: sun shadows, one bounce of indirect light, shadows for every lamp,
   reflections on glossy metal, sun shafts, all through inline ray queries (DXR 1.1) against a scene built from the
   game's own meshes.
3. **Added DLSS super resolution with Ray Reconstruction, HDR output and NVIDIA Reflex**, plus the fixes those needed
   in menus and loading screens, hitch and load-time work, and a window for the new settings, opened from the game's own
   Settings > Display menu.

Close to 60 game functions were changed (table in [2.4](#24-game-functions-changed)). Each change looks an export of
`f4rhi.dll` up at run time and does nothing when it is missing, so **with the DLL deleted the executable behaves as
the original Direct3D 11 game**.

The repository contains only this project's own code, tools and documents and its changes to the decompiled source.
It contains no game files, no built executables, no shader bytecode or recovered shader source, and no third-party
SDK ([section 6](#6-third-party-components-and-what-a-builder-must-obtain)).

### 1.2 Headline results

Test machine: RTX 5090, Ryzen 7 9800X3D, 4K HDR display. The display and driver hold presents to about 161 a second
(6.21 ms).

| Result | Figure | Conditions |
|---|---|---|
| Frame time on a running route at a low sun, **release 1.0** | **6.97 ms average**, median 6.76, 99th percentile 10.6; **149.6 presents a second** median, 125.1 at the tenth percentile; 3 frames over 25 ms, none over 50 ms, in 25,087 frames | 3840 x 2160, the play configuration as released (reflections off, HDR highlight headroom on), **DLSS balanced** (the game renders 2227 x 1255) with Ray Reconstruction, HDR10; about 175 s through downtown Boston at hour 18.8; quiet machine; **one launch**, 2026-12-25. The last development build ("d") on the same route: 7.00 ms, 149.1 presents a second, 11.4 GB of video memory |
| Release 1.0 started with nothing set | 9.56 ms average, median 9.51 | Mass Fusion lobby, standing, 10 s, one launch, 2026-12-25; the built-in **DLSS quality** (the game renders 2561 x 1440). The same place at DLSS balanced: 7.95 ms |
| The same route, the build before ("c"), **lite reflections on** | 7.27 ms average, median 7.05, 99th percentile 11.3; 142.1 presents a second median, 118 at the tenth percentile; 3 frames over 25 ms, none over 50 ms, in 24,319 frames; 11.6 GB | As above but with lite reflections on and without the highlight headroom; one launch, 2026-12-25. The difference between the two rows is the reflection pass (0.25 to 0.55 ms) |
| Standing views, build c's configuration (lite reflections on) | Faneuil Hall 8.13 to 8.73 ms (nine launches); Mass Fusion lobby 7.90 to 7.95; Valentine's office 6.35; Goodneighbor gate at hour 22 6.86; Sanctuary at hour 18 7.39 | Single launches, 2026-12-25, DLSS balanced |
| Video memory | 11.4 GB on the route (11.6 with lite reflections); 9.8 to 12.4 GB across play | Whole card, DXGI local segment (**P11**) |
| Ray-traced sun shadows against the game's shadow maps | **8.0 ms against 17.4 ms** at Faneuil Hall at 17:00; 7.9 against 9.05 at noon | **2560 x 1440**, 2026-12-24; ray-traced with the game's cascades left out and the caster feed on (**P5**) |
| Hitches on a short route (load, Faneuil Hall, 60 steps west, Concord museum) | Frames over 25 / 50 / 100 ms from 84-98 / 7-10 / 1-4 to 4-9 / 0-1 / 0; worst frame from 105-162 ms to 44-75 ms | 3840 x 2160, DLSS quality, three launches a row, 2026-12-24 to 2026-12-25 (**P10**) |
| Load of the downtown cell | 14 s instead of 175 s | 2560 x 1440, 2026-12-24 (**P8**, **P9**); the cause was in the game's loading-screen loop at high frame rates |
| Sun shafts | 1.92 ms to 0.20 ms median GPU time | 3840 x 2160, low-sun route, 2026-12-25 |

**Against the original renderer** (2026-12-26 to 28): one recorded walk ([3.15](#315-comparison-films-a-recorded-walk-and-a-frame-counter))
from Bunker Hill to Goodneighbor at noon in clear weather, the same 81 seconds in each, 3840 x 2160, the same game settings,
SDR, no frame generation, one run each, a film being recorded in all three:

| | Original renderer | 1.0 | 1.2 |
|---|---|---|---|
| Drawn at | 3840 x 2160, the game's TAA | 2560 x 1440, DLSS Quality | 2560 x 1440, DLSS Quality |
| Average / median | 14.48 / 13.62 ms | 7.50 / 7.45 ms | 7.37 / 7.33 ms |
| Average of the slowest 1 % / longest | 42.2 / 45.7 ms | 12.4 / 20.3 ms | 10.4 / 15.0 ms |
| Frames over 10 / 12 / 15 / 20 ms | 5,108 / 5,055 / 1,108 / 411 of 5,603 | 127 / 52 / 12 / 1 of 10,816 | 57 / 10 / 0 / 0 of 11,009 |

"Original renderer" is this module in its Direct3D 11 mode (`F4RHI_MODE=dx11`), with vertical sync as the game sets it. The table says
what a player gets and is not a comparison of equal work: the original draws two and a quarter times as many pixels. The one like-for-like
comparison of plain native mode against Direct3D 11 without any new feature (**A6**, 2560 x 1440) found native mode about 2.3 ms slower at
the heaviest exterior ([3.1](#31-renderer-port-to-direct3d-12)). The gain comes from what the port made possible: leaving the game's shadow
cascades out altogether, and drawing fewer pixels.

### 1.3 State of each feature

| Feature | State | Switch |
|---|---|---|
| Direct3D 12 native mode, draw packets, on-disk pipeline cache | in the play configuration | `F4RHI_MODE=native` |
| Game shaders rebuilt with dxc (DXIL package) | in the play configuration | `F4RHI_DXIL=1` |
| GGX replacement light shaders | in the play configuration | `F4RHI_GGX=1` |
| Ray-traced sun shadows, soft; cascades left out; caster feed | in the play configuration | `F4RHI_SHADOWS`, `_SOFTSHADOWS`, `_SUNCASCADES=95`, `_CASTERS` |
| Moved objects kept in the ray scene; distant LOD blocks and trees as sun-shadow casters | in the play configuration | `F4RHI_MOVEKEEP=1`, `_LODCASTERS=1`, `_LODCASTERS_TREES=1` |
| Contact shadows (depth-buffer march) | in the play configuration | `F4RHI_CONTACTSHADOWS=1` |
| One-bounce indirect light | in the play configuration | `F4RHI_GI=1` |
| Lamp shadows; fill lights dimmed to a half | in the play configuration | `F4RHI_LIGHTSHADOWS=1`, `_LIGHTFILL=2`, `_LIGHTFILL_SCALE=0.5` |
| Metal told apart from paint, rust and wood | built, off by default, a row in the options window ([3.2](#metal-told-apart-from-paint-rust-and-wood-f4rhi_metal)) | `F4RHI_METAL=1` |
| Ray-traced reflections on metal, raw rays to Ray Reconstruction | built, off by default, a row in the options window ([3.7](#37-reflections)) | `F4RHI_RTREFLECT=metal`, `_RTREFLECT_RAYS` |
| Lite reflections on glossy metal | built, adopted, then shelved; replaced by the metal profile ([3.7](#37-reflections)) | `F4RHI_RTREFLECT=lite` |
| HDR highlights kept through Ray Reconstruction | in the play configuration ([3.10](#310-dlss-ray-reconstruction-hdr-reflex)) | `F4RHI_DLSS_RR_HEADROOM=1` |
| Traced sun shafts, packed and strided | in the play configuration | `F4RHI_GODRAYS=1` and four more |
| FSR and XeSS in DLSS' place | built (each needs its SDK at build time and its file to run), chosen in the menu; tried on an NVIDIA card only ([3.10](#310-dlss-ray-reconstruction-hdr-reflex)) | `F4RHI_UPSCALER=fsr`, `xess` |
| AMD's Ray Regeneration in place of our own filters | built, off by default, a row in the options window; tried by a player on a Radeon RX 9070 XT, by us only against a stand-in for AMD's library ([3.10](#310-dlss-ray-reconstruction-hdr-reflex)) | `F4RHI_RAYREGEN=nolamps`, `1` |
| Ground fog with sunbeams; colour rows; bounced-light strength | in the play configuration | `F4RHI_AIR=0.25`, `_FOG_STYLE`, `_DLSS_RR_HUE`, `_GI_COLOUR`, `_GI_SUNSCALE`, `_HDR_COLOUR`, `_FAR_COLOUR` |
| Scene walk, registrations and poses off the main thread | in the play configuration | `F4RHI_SCENEEARLY`, `_SCENEDEFER`, `_FEEDLATE` (1 unless set to 0) |
| Frame counter | off by default; since 1.3 a row in the options window ([3.15](#315-comparison-films-a-recorded-walk-and-a-frame-counter)) | `F4RHI_COUNTER` |
| Recorded walk for comparison films | built, switched off | `F4RHI_PATH` |
| DLSS, Ray Reconstruction, HDR10, Reflex | in the play configuration | `F4RHI_DLSS` (`quality` built in; `balanced` in the development runs), `_DLSS_RR`, `_HDR`, `_REFLEX` |
| Render-scale fixes: loading screens, Pip-Boy, effects after DLSS, sun glare, pause menu | in the play configuration | `F4RHI_LOADSCALE`, `_PIPBOYSCALE`, `_POSTSCALE`, `_FLARESCALE`, `_MENUSCALE` |
| Hitch and load work: structure pool, read batching, helper threads, release budget, heap pool, load hold, precise frame delta, visibility-query switches | in the play configuration | see [3.12](#312-performance-hitches-and-loading) |
| Rows in the game's Settings > Display | in the play configuration: three, or all of them when the window is off | `F4RHI_OPTIONS_INGAME=1` |
| Options window, opened from Settings > Display or with F10 | built, on by default, run in the game in one short session ([3.13](#313-in-game-display-options)) | `F4RHI_OPTIONS_WINDOW` |
| Pip-Boy light with shadows, or as a flashlight | shadows in the play configuration; flashlight selectable in the menu ([3.6](#36-lamp-shadows-fill-lights-and-other-local-lights)) | `F4RHI_PIPBOYLIGHT_MODE` |
| Fallout Classic, the game from above with fights in turns (`rhi/classic/`) | built, switched off; its documents and its shader package belong to the branch `fallout-classic` | `F4RHI_CLASSIC` |
| Emissive shapes as lights | built, switched off | `F4RHI_EMISSIVE_LIGHTS` |
| Full reflection profile; water reflections | built, switched off | `F4RHI_RTREFLECT=1`, `_RTREFLECT_WATER` |
| ReSTIR GI; radiance cache for further bounces; half-grid GI under Ray Reconstruction | built, switched off | `F4RHI_GI=restir`, `_GI_BOUNCES`, `_RR_GIHALF` |
| NRD denoisers | built (optional at build time), switched off | `F4RHI_RTDENOISE=nrd` |
| Light through thin surfaces; glass in the ray scene; ray-traced ambient occlusion | built, switched off | `F4RHI_RTTRANSMIT`, `_RTGLASS`, `_AO` |
| Forward-lit surfaces (effects, water) under the traced sun | built, switched off | `F4RHI_DXIL_RT` |
| Upscaler before bloom, tone map and depth of field | built, off by default; the live row "Upscale before effects" ([3.10](#310-dlss-ray-reconstruction-hdr-reflex)) | `F4RHI_DLSS_HDR` |
| Motion-vector corrections | built, switched off | `F4RHI_MV` |
| Frame generation | built, switched off; a row in the menu | `F4RHI_FG` |
| Feedback occlusion culling | built, switched off | `F4RHI_CULL` |
| Worker-thread command recording | built, switched off | `F4RHI_GEO_WORKERS` |
| Pipeline precompile from a data scan | on when there is a plan file (the setup makes it) | `F4RHI_PSOPLAN` |
| Speculative and asynchronous pipelines | built, switched off | `F4RHI_PSOSPEC`, `_PSOASYNC` |
| Frame-rate corrections for cloth, slow motion, movement factors, input, streaming budget | built, switched off | `F4RHI_FRAMETIME` bits 1 to 6 |
| First-person body shadow | abandoned | `F4RHI_PLAYERSHADOW` |
| Direct3D 11 on 12 translation | abandoned (kept for comparison) | `F4RHI_MODE=on12` |

### 1.4 What version 1.2 added

Version 1.0 is of 2026-12-26, version 1.2 of 2026-12-28; a 1.1 was not published. `docs\release\RELEASE_NOTES_1.2.md` is the short form.

| Change | Switch | Where |
|---|---|---|
| The walk of the instance table and the look at registered objects run on helper threads; poses of people no view shows are made after the scene build | `F4RHI_SCENEEARLY`, `F4RHI_SCENEDEFER`, `F4RHI_FEEDLATE` | [3.12](#312-performance-hitches-and-loading), "The scene's work off the main thread" |
| A destroyed geometry waits only for a reader that reads that very geometry | none | 3.12, same place |
| Read-backs of meshes end after 1 ms a frame; their staging buffers are used again | `F4RHI_READMS` | 3.12, same place |
| A ceiling for all video memory: the card's, never above 16 GB | `F4RHI_VRAM_MB` | 3.12, same place |
| FSR and XeSS beside DLSS | `F4RHI_UPSCALER` | [3.10](#310-dlss-ray-reconstruction-hdr-reflex); `upscalers.md` |
| AMD's Ray Regeneration for the traced light | `F4RHI_RAYREGEN` | [3.10](#310-dlss-ray-reconstruction-hdr-reflex); `fsr_rayregen.md` |
| 32 jitter phases with Ray Reconstruction below full size (18 at quality before) | `F4RHI_DLSSPHASES` | 3.10 |
| Yellow no longer turns orange, red no longer goes deep | `F4RHI_DLSS_RR_HUE`, `F4RHI_GI_COLOUR`, `F4RHI_HDR_COLOUR`, `F4RHI_FAR_COLOUR` | [3.2](#32-shaders-from-fxc-bytecode-to-dxc), "Colours that shifted" |
| Walls of a single sheet keep the sun off their backs | `F4RHI_BACKSUN` | same place |
| Ground fog on by default, sunbeams in it averaged over 16 frames, no flicker, no contour lines; "Clear air" as the other choice | `F4RHI_AIR`, `F4RHI_FOG_STYLE`, `F4RHI_AIR_WARM`, `F4RHI_GODRAYS_KEEP`, `_LONE`, `_EDGES`, `F4RHI_DITHER` | [3.8](#38-god-rays); `water.md` |
| Bounced sunlight outdoors 2.3 times | `F4RHI_GI_SUNSCALE` | section 4.2 |
| Shadows of skinned objects outside the view no longer blink | `F4RHI_SKINFEED` | [3.4](#34-sun-shadows) |
| Large pieces stay in the scene for 900 frames after a view last drew them | `F4RHI_SCENEHOLD` | section 4.2 |
| Main menu at the output size under a render scale | `F4RHI_LOADSCALE` | [3.11](#311-menus-and-screens-under-a-render-scale) |
| Menu rows in order of how noticeable they are | none | [3.13](#313-in-game-display-options) |
| Recorded walk, frame counter; profiler readers (`devtools\prof_raw.py`, `prof_jobs.py`) | `F4RHI_PATH`, `F4RHI_COUNTER`, `F4RHI_PROFILE_RAW`, `F4RHI_GAME_JOBLOG` | [3.15](#315-comparison-films-a-recorded-walk-and-a-frame-counter), 3.12 |
| Built and left off: the job that hands loaded files to the world gets less time a frame at high frame rates; cells attached in steps | `F4RHI_GAME_POSTLOAD`, `F4RHI_GAME_CELLSTEPS` | section 4.2 |

One game function was changed for it (`Main::Swap`, [2.4](#24-game-functions-changed)); everything else is in the module.

### 1.5 What version 1.3 added

`docs\release\RELEASE_NOTES_1.3.md` is the short form.

| Change | Switch | Where |
|---|---|---|
| Metal told apart from paint, rust and wood, and drawn as metal; off by default | `F4RHI_METAL` | [3.2](#metal-told-apart-from-paint-rust-and-wood-f4rhi_metal); `materials.md` |
| Ray-traced reflections on metal: raw rays to Ray Reconstruction, a ray for every pixel; off by default | `F4RHI_RTREFLECT=metal`, `F4RHI_RTREFLECT_RAYS`, `_LIMIT`, `_HIT` | [3.7](#37-reflections); `rt_reflections.md` section 9 |
| Ray Reconstruction is told how far each reflection ray went | `F4RHI_RTREFLECT_HIT` | [3.10](#310-dlss-ray-reconstruction-hdr-reflex) |
| The options window; on by default, run in the game in one short session | `F4RHI_OPTIONS_WINDOW` | [3.13](#313-in-game-display-options) |
| The frame counter has a row, can be switched while playing and is drawn under HDR output; off by default | `F4RHI_COUNTER` | [3.15](#315-comparison-films-a-recorded-walk-and-a-frame-counter) |
| The code of Fallout Classic is part of the module, switched off | `F4RHI_CLASSIC` | the branch `fallout-classic`, `docs/classic/` |
| All rays of a shader share one ray query: two to three times as fast on an RX 7800 XT, no change on an RTX 5090 (by StarMrGamer, pull request 4) | build option `RT_ONE_QUERY` | [3.5](#one-ray-query-for-all-rays-of-a-shader-rt_one_query); `rhi/rt/one_query.ps1` |
| The build scripts find the Windows SDK on any drive | `F4_WINDOWS_SDK` (environment, optional) | `devtools/find_sdk.ps1`, `devtools/shaders/sdk.py` |

No game function was changed for it: the executable of 1.2 is the executable of 1.3.

### 1.6 What version 1.4 added

`docs\release\RELEASE_NOTES_1.4.md` is the short form.

| Change | Switch | Where |
|---|---|---|
| AMD's Ray Regeneration for the traced light: a first form was in 1.2, untested. Now tried by a player on an RX 9070 XT: metal, tangles and outlines against the sky keep our own filter, the brightness is ours, one setting with three choices, offered only where it runs; off by default | `F4RHI_RAYREGEN`, `_LEVEL`, `_METAL`, `_SIGNALS` | [3.10](#310-dlss-ray-reconstruction-hdr-reflex); `fsr_rayregen.md` |
| No rays into a scene that has not been built: the sun shafts no longer stop an AMD card while a save loads | none | [3.8](#38-god-rays) |
| Our own filters: no light lost on open ground and under trees, tangles filtered too, a ray for every pixel of metal without Ray Reconstruction, white spots shared out among their neighbours | `F4RHI_GI_SPOTS` | [3.5](#35-indirect-light-gi), [3.7](#37-reflections) |
| The top level of the ray scene is built for fast tracing | `F4RHI_TLASTRACE` | [3.3](#33-the-ray-tracing-scene) |
| Seven animation bugs of the original game repaired | `F4RHI_STUCKFIX`, `_WALKFIX`, `_RELOADFIX`, `_SPRINTCAM`, `_TPOSEFIX`, `_LANDFIX`, `_TWICEFIX` | [3.13](#313-in-game-display-options) |
| Less waiting on the processor: Alt+Tab and controllers, objects looked up by number, moving objects in the shadow tiles (by StarMrGamer, pull request 7) | `F4RHI_INPUTPOLL`, `F4RHI_IDLOOKUP`, `F4RHI_SHADOWOVERLAP` | [3.12](#312-performance-hitches-and-loading) |
| A frame's constants are changed in ordinary memory and copied over once (by StarMrGamer, pull request 10) | none | 3.12 |
| Build and tests on Linux (by StarMrGamer, pull request 8; not run by us) | none | `devtools/linux/README.md` |
| The choice "On" of Reflections (every glossy surface) is gone: it is noisy, and metal takes its place | none | [3.7](#37-reflections) |
| The options window shows only what the card can use | `F4RHI_UPSCALER_TEST` (tests) | 3.13; `rhi/options/cards.h` |
| A version number in the log's first line and in the options window | none | `rhi/version.h` |

Pull request 7 is in the game's own files (`src`, `include`, `build`), so it needs a new executable. Everything else is in the module and works with the
executable of 1.2.

**1.4.1** added:

| Change | Switch | Where |
|---|---|---|
| The renderer starts in the unchanged `Fallout4.exe` 1.10.163: a loader (`X3DAudio1_7.dll`, which passes every call on to Windows' own) starts `f4rhi.dll`, and that places 109 hooks in memory once the game has unpacked itself. A place that does not look as expected switches its group off and is named in the log. From Afterglow | none | `rhi/loader`, `rhi/hooks` (`sites.txt` lists the places) |
| A setup: a window that finds the game, checks its version, makes the shader package and the pipeline plan on the player's PC and copies the files; "Remove" takes away what it copied | none | `rhi/setup`; `package.ps1` puts the download together |
| The shader package without `fxc`: the same file, byte for byte | `pipeline.py compile --dxc-only` | `devtools/shaders` |
| The first start prepares every pipeline of the plan behind a bar; the lighting's replaced shaders, the menus' shaders and what recorded play has used are in it; what the driver loads slowly is kept ready | `F4RHI_PSOPLAN` | [3.12](#312-performance-hitches-and-loading); `pso_precompile.md` |
| The log is written by a thread of its own: up to 1.8 ms less in single frames | none | `rhi/f4rhi.cpp` |

With the unchanged executable pull request 7 is missing, and nothing else.

**1.4.2** added:

| Change | Switch | Where |
|---|---|---|
| The setup works when its folder and Windows' temporary folder are on different drives (issue 20); it blames the game's shader archive only when that is what cannot be read | none | `devtools/shaders/extract.py`, `package.py`; `rhi/setup/setup.ps1` |

**1.4.3** added:

| Change | Switch | Where |
|---|---|---|
| Runs beside High FPS Physics Fix, a plugin of the script extender (issue 21). Of our 109 places it changes two before us, `PresentBarrier` and `LockpickMouse`. The first now has a group of its own, so that the renderer starts without it; when the plugin is found, the group `frametime` (17 places) is left out | `F4RHI_HOOKS_OFF` | `rhi/hooks/patches.cpp`, `sites.inc`, `sites.txt` |
| The setup tells a shader archive of another game version (186 blocks instead of 185) from a damaged one, and no longer advises Steam's "Verify" | none | `devtools/shaders/extract.py` (code 4), `rhi/setup/setup.ps1` |

**1.4.4** added:

| Change | Switch | Where |
|---|---|---|
| A weapon's bare metal reflects as strongly as its own maps say, 60 % at most ([`materials.md`](materials.md), "Weapons") | `F4RHI_METAL_GUNS` | `rhi/materials/metalrules.h`, `rhi/lighting/metal.hlsli` |
| A button that builds the grass file in the game, with a panel (3.8) | none | `rhi/grass/far_grass.inl`, `rhi/options/options_window.inl` |
| `iPresentInterval=1` means every refresh of the display, not 60 pictures a second (issue 31): the game divides the refresh rate by 60 and rounds up (`CreateD3DAndSwapChain` 0x141d17460). 2 and more stay as the game has them | `F4RHI_SYNC` | `rhi/f4rhi.cpp`, `EveryRefresh` |
| First-person camera on a door sill (3.13) | `F4RHI_DOORSTEP` | `rhi/camera/doorstep.inl` |
| Ray Regeneration: our own filter gives the bounced light, AMD's its detail; metal is marked with "Metal surfaces" off too ([`fsr_rayregen.md`](fsr_rayregen.md)) | `F4RHI_RAYREGEN_SUNRAYS` | `rhi/rt/rt_denoise.hlsl`, `rhi/rt/rt_rayregen_game.inl`, `rhi/materials/metal.inl` |
| A shader resource view of levels the texture does not have is refused, as Direct3D 11 does (pull request 22, warny) | none | `rhi/native/n11_device.h`; test `S13c` |
| The setup's search for the game survives a library on a drive that is gone (issue 34) | none | `rhi/setup/setup.ps1` |

**1.4.5** added:

| Change | Switch | Where |
|---|---|---|
| The wait for the frame rate comes before the game reads the mouse and the gamepad: 13.4 to 0.6 ms from the mouse to drawing. No row in the menus | `F4RHI_FRESH` | [3.10](#the-newest-input-in-the-picture-f4rhi_fresh-always-on-no-row-in-the-menus); `rhi/fg/fresh.inl` |
| A copy between textures of different formats is left out and a box is cut at the edges, as Direct3D 11 does. Direct3D 12 refuses the whole command list instead ("a command list did not close: 0x80070057") and the device is lost. The character creator copies its face mask (`Textures\Interface\CharacterGen\*HeadMask.dds`) into an 8-bit texture, so a mod's mask in another format ended the game there (issue 36). Seen in the game with a mask of four channels: the log names the copy that was left out, and the creator opens | none | `rhi/native/n11_draw.h` (`CopyFits`); test `S19k` |
| Our own light filter in half the time; no sun rays in rooms whose sun is black (pull requests 24, 28, 29, 30, StarMrGamer); half the rays as a choice (27) | `F4RHI_RTSKIPFLAT`, `F4RHI_RTSUNSKIP`, `F4RHI_GI_CHECKER` | [3.5](#35-indirect-light-gi); `rhi/rt/rt_denoise.hlsl` |
| Our own light filter: no bright dots where a surface has just come into view (issue 37) | `F4RHI_GI_YOUNG` | 3.5, "What has just come into view"; `rt_test -young` |
| DLSS mode, upscaler, Ray Reconstruction and frame generation change while the game runs | `F4RHI_DLSS`, `F4RHI_UPSCALER`, `F4RHI_DLSS_RR`, `F4RHI_FG` | [3.10](#310-dlss-ray-reconstruction-hdr-reflex); `UpscalerLive` in `rhi/f4rhi.cpp` |
| Clearer pictures under an upscaler: texture levels, and sharpening that rises in motion | `F4RHI_TEX_DETAIL`, `F4RHI_SHARPEN` | 3.10; `rhi/dlss/dlss_hdr.inl` |
| Distant stand-ins: the distance is measured to their real bound, and is a choice | `F4RHI_LODCASTERS_RANGE` | [3.4](#34-sun-shadows); `rhi/sun/lodcasters.inl` |
| The flashlight's size, and far less light around its beam | `F4RHI_PIPBOYLIGHT_WIDTH`, `F4RHI_PIPBOYLIGHT_SPILL` | [`rt_pipboy.md`](rt_pipboy.md) |
| The game's extra light on characters is off in the play configuration (pull request 32, Westbrooke117) | `F4RHI_CHARLIGHT` | `rhi/options/options.h` |
| A choice of the FSR version (pull request 26, StarMrGamer) | `F4RHI_FSR_VERSION` | [`upscalers.md`](upscalers.md) |
| The scan for the pipeline plan opens files by their real names (issue 38, Linux) | none | `devtools/psoscan` |

**After 1.4.5** (released with 2.0.0, January 2027):

| Change | Switch | Where |
|---|---|---|
| Reflections of the sky in puddles and metal, and the sun's glow in distance fog, no longer depend on the upscaler's mode: a fault of the game's own shaders below full resolution | none (`F4RHI_COMPOSITEVIEW`, a diagnostic) | [3.2](#reflections-and-fog-that-changed-with-the-upscalers-mode) |
| HDR brightness in percent, changed while the game runs | `F4RHI_HDR_BRIGHTNESS` | [3.10](#310-dlss-ray-reconstruction-hdr-reflex); `HdrOutPaper` in `rhi/hdr/hdr_out.inl` |
| The world behind workbenches and the pause menu is upscaled and its traced light filtered | `F4RHI_MENUAA` | [3.11](#311-menus-and-screens-under-a-render-scale) |
| The picture without the HUD reaches frame generation and the HDR interface clamp when the game runs unchanged with hooks (the hook handed on a wrong parameter, so neither was ever given one) | none | `DrawWorldAndUi` in `rhi/hooks/patches.cpp` |
| A loop of the game's that waits for the card while the work is still in an open list ends: loading a save with torn-off limbs near the player stood still in 1.11.240 (not seen in 1.10.163, which has the same loop) | none | `Context::WaitsForNothing` in `rhi/native/n11_context.h`; test `S12d` |
| Heat above fires and other effects that bend the picture stay in their place with "Upscale before effects" on: their target was the one that was not brought to the output's size | `F4RHI_DLSS_HDR_STRETCH` bit 16 (on) | `RefractionDrawn` in `rhi/dlss/dlss_hdr.inl`; `stage_test` |

**2.0** (2.0.0, January 2027, branch `f4rhi-2.0`): the renderer and the setup run in Fallout 4 1.11.240 as well, the version Steam installs, and in 1.10.163 as before.

| Change | Switch | Where |
|---|---|---|
| One `f4rhi.dll` for both versions: it reads the game's time stamp and takes the addresses, hook places, constants and replacement shaders of that version. Based in part on Afterglow's work for 1.11.240 (MIT) | none | `rhi/game.h`, `rhi/game_table.inc`, `rhi/hooks/sites_240.txt`, `rhi/lighting/ggx_originals.tsv` |
| The setup accepts both versions (2,013 and 2,016 shaders) and refuses every other one before it changes anything | none | `$known` in `rhi/setup/setup.ps1` |
| Steam changed the game's version after the setup ran: a message says that the setup has to run again | none | `f4rhi_shaders.bin` in `rhi/f4rhi.cpp` |
| Runs with the script extender of both versions (0.7.9 and 0.6.23). Tried in 1.11.240 with these plugins: High FPS Physics Fix 0.8.23, Addictol with its crash logger, Mod Configuration Menu, Bullet Counted Reload, Classic Holstered Weapons, Crafting Highlight Fix, Sprint Stuttering Fix, Sprint Speed Controller, Motion Vector Fixes, True First Person and the frame generation mod (`AAAFrameGeneration.dll`), which has no effect beside ours | none | `rhi/hooks/patches.cpp` |
| The mod "Upscaling" (`Upscaling.dll`) changes the resolution as our own DLSS, FSR and XeSS do; with both, only the upper left part of the picture was seen. A message names the mod, and the game starts without the renderer until it is turned off | none | `Plugin` in `rhi/hooks/patches.cpp` |
| The world fills the whole picture in 1.11.240: that version asks for 2559 x 1439 pixels where it means 2560 x 1440, which left a wrong column at the right edge and a wrong row at the bottom while an upscaler was on. The traced reflections count the same size | none | `WholeView` in `rhi/native/n11_context.h`, `scaleOf` in `rhi/rt/rt_reflect_game.inl` |
| The grass file is built and used in 1.11.240 as well; a file from 1.10.163 goes on working | none | `rhi/grass/far_grass.inl` |
| "Grass distance" no longer leaves its fade distance in the game's setting `fGrassStartFadeDistance`, which the game writes into `Fallout4Prefs.ini`; the number of an earlier build there is put back to 7000 | none | `Reach`, `Heal` in `rhi/grass/far_grass.inl` |
| The setup says so when `Fallout4 - Shaders.ba2` is not in the folder at all, as in a folder with only one part of a download | none | `Install-All` in `rhi/setup/setup.ps1` |
| `f4rhi.dll` loads beside another mod's `d3d11.dll` (issue 40): `D3D11On12CreateDevice`, needed by the comparison mode `on12` only, is asked for at run time instead of in the import table. The log names a `d3d11.dll`, `dxgi.dll` or `d3d12.dll` that is not Windows' own, and the loader shows a message when `f4rhi.dll` cannot be loaded | none | `rhi/f4rhi.cpp`, `F4RHI_HookGame` in `rhi/hooks/patches.cpp`, `rhi/loader/loader.cpp` |
| The log names the places that other plugins changed after us | none | `F4RHI_HookCheck` in `rhi/f4rhi.cpp` |

Measured at 3840x2160, DLSS Quality, Ray Reconstruction, without frame generation, nine places: 8.59 ms a frame in 1.11.240 against 8.46 ms in 1.10.163. Classic mode stays with 1.10.163.

---

**2.0.1** (January 2027): fixes to 2.0.0.

- The shaders of the sharpening and its neighbours (`dlss\dlss_hdr.inl`) are compiled with the build instead of at the game's start. Wine and Proton bring a compiler of their own, and a player on Linux had
  black speckles all over the picture with sharpening on (issue 46). On Windows nothing changes. Not tested on Linux.
- `hitch\standstill.inl` (`F4RHI_STANDSTILL`, on): when no new picture comes for 10 seconds, the log says where the game's threads stand, as module and offset, and how far the card is. At most three
  times a run. Before, the log of a game that hangs ended without a word (issue 47).
- Our own filter for the indirect light (FSR, XeSS, or DLSS without Ray Reconstruction): squares and dots on dark walls are gone (issue 37, `rt\rt_denoise.hlsl`). Rare bright rays are shared out over
  25 pixels first; the test "has the light changed here?" then saw the same ray in all 25 and took it for light that had certainly come on. It asks the rays as they were traced now, as does the noise
  estimate; where the blocks of 24 x 24 pixels are certain of a change the history is caught up with in some 16 frames; and the filter has a fifth round. Against a reference picture (`rt_test -young`),
  two dark rooms: error once settled 0.074 and 0.065, now 0.054 and 0.050; after 8 frames 0.140 and 0.128, now 0.096 and 0.088; brightness 1.02 of the reference, now 0.98. Cost: 0.06 ms at
  3840x2160 drawn in full on an RTX 5090, about a third of that at FSR Quality. Nothing changes with Ray Reconstruction, which does not use this filter.

## 2. Architecture

### 2.1 Two binaries and a C boundary

| Part | Built with | Contains |
|---|---|---|
| `Fallout4.exe` | Visual C++ 2012 (the compiler that reproduces the original code) from `src/`, `include/`, `build/units/` | The decompiled game with 57 functions changed ([2.4](#24-game-functions-changed)) |
| `f4rhi.dll` | Visual Studio 2022 from `rhi/` (`rhi/build.ps1`) | Everything new: the Direct3D 12 layer, the ray-tracing scene and passes, DLSS, HDR, Reflex, options |

The game's compiler cannot include Direct3D 12, DXGI 1.4 or NGX headers, so no such header is used in game source
(**A1**). Only C types and COM pointers cross the boundary. Every changed game function follows one pattern: it
looks an export up once and keeps its original body as the fallback.

```cpp
if (void* hrhi = GetModuleHandleA("f4rhi.dll"))
    s_pFlags = reinterpret_cast<F4RHI_FrameTimeFlags_t*>(GetProcAddress(hrhi, "F4RHI_FrameTimeFlags"));
s_bLooked = true;                                   // src/f4global/f4g_140cbfe30.cpp
```

With the DLL absent, or an older DLL without the export, the function behaves as the original (**G6**).

The entry point is `BSGraphics::CreateD3DAndSwapChain` 0x141d17460: it loads `f4rhi.dll` and, when the export
`F4RHI_CreateDeviceAndSwapChain` exists, calls it in place of `D3D11CreateDeviceAndSwapChain` (same signature). What
the game receives back depends on the mode.

### 2.2 Modes

| `F4RHI_MODE` | What the game's Direct3D 11 calls reach | Use |
|---|---|---|
| unset | Microsoft's Direct3D 11 device, with a Direct3D 12 device of ours beside it sharing textures ("two devices") | The code's default; the first stage of the port |
| `dx11` | Microsoft's Direct3D 11 device only | Reference |
| `on12` | Microsoft's D3D11On12 translation over our Direct3D 12 device | Abandoned first attempt, kept for comparison |
| **`native`** | **`rhi/native`: our own implementation of `ID3D11Device`, `ID3D11DeviceContext` and `IDXGISwapChain` on Direct3D 12. There is no Direct3D 11 device.** | **The play configuration; every later feature needs it** |

The code's default is still two devices; native mode is chosen by the launcher. Everything in section 3 from 3.3 on
runs on the native layer's own device and queue.

### 2.3 The options system and its precedence

More than 400 `F4RHI_*` switches exist; most are tuning and diagnostics. The 63 that a player might set are also rows of
one table in `rhi/options/options.h` (name, label, group, type, live or restart, range, built-in default). Every read
of a table switch goes through `f4opt::Env`, a drop-in for `GetEnvironmentVariableA`, which answers in this order:

1. for a *live* option only: a value set this session through the menu;
2. the **environment variable**;
3. **`f4rhi.ini`** beside the DLL (the project's own file, `NAME=value` lines with the same names; never one of the
   game's ini files);
4. nothing, so the caller's **built-in default** applies.

In short: **environment, then `f4rhi.ini`, then default**. Consequences worth knowing:

- A variable set by a launcher wins over a choice saved from the menu. The play configuration therefore keeps the
  menu-controlled switches in `f4rhi.ini` and only the others in the launcher ([4.1](#41-the-play-configuration)).
- `F4RHI_INI=0` makes the file neither read nor written (for test runs that must not pick up saved choices).
- Switches outside the table are read from the environment only. Several play-configuration switches are in that
  group (`F4RHI_MODE`, `F4RHI_DXIL`, `F4RHI_MOVEKEEP`, `F4RHI_MENUSCALE`, `F4RHI_FRAMETIME` and others). During development a
  launcher set them; since 1.0 they are built in (`release_defaults.md`).

The in-game rows are described in [3.13](#313-in-game-display-options).

### 2.4 Game functions changed

Every game-side change since the `baseline` tag (the untouched decompiled source): 57 functions in 54 files under
`src/`, one row each, with the export it calls. Six small headers were added under `include/` (`f4rhi_frametime.h`,
`f4rhi_dlss_hdr.h`, `f4rhi_menu_scale.h`, `f4rhi_flare_scale.h`, `f4rhi_mv.h`, `f4rhi_umbra.h`) and eight unit lists
under `build/units/` gained the addresses of the imports. Names in parentheses are roles read from context where the
source has no proper name.

In the source every change carries a comment that starts `// F4RHI:` and says what it does, which export or switch it
serves, why the game needed it, and that the original behaviour stands without the DLL or the export. Searching `src/`
for `F4RHI` finds all of them; the address in the table is the `// @f4 0x...` marker of the function. Files are given
relative to `src/`. "FT bit n" is a bit of the `F4RHI_FrameTimeFlags` answer (switch `F4RHI_FRAMETIME`); "MV bit" a
bit of `F4RHI_MvFlags` (switch `F4RHI_MV`).

| Game function | Address | File | Export called | Purpose | Section |
|---|---|---|---|---|---|
| `BSGraphics::CreateD3DAndSwapChain` | 0x141d17460 | `f4staging/f4blk_141d10000_7_f2.cpp` | `F4RHI_CreateDeviceAndSwapChain` | Loads the DLL; device and swap chain come from it | 3.1 |
| `FUN_141d0b670` (end of frame, present) | 0x141d0b670 | `f4staging/f4blk_141d00000_b_o2.cpp` | `F4RHI_Frame`, `F4RHI_LoadFlags` | Per-frame call before Present; present barrier not raised (`F4RHI_LOAD`) | 3.1, 3.12 |
| `BSGraphics::Renderer::ProcessCommandBuffer` | 0x141d13a10 | `f4staging/f4blk_141d10000_3_o2.cpp` | `F4RHI_GeoBegin`, `F4RHI_GeoDraw`, `F4RHI_GeoEnd` | Draw packets in native mode (`F4RHI_GEO`) | 3.1 |
| `DrawWorld::MainAccum` | 0x14284f350 | `f4staging/f4blk_142840000_f_f4_mbstalignedheaparrayallocator-bstarray.cpp` | `F4RHI_CullBatch`, `F4RHI_CullEnd` | Feedback occlusion culling (`F4RHI_CULL`) | 3.1 |
| `BSShaderAccumulator::RegisterObject_Standard` | 0x14282d000 | `f4staging/f4blk_142820000_d_o2.cpp` | `F4RHI_Geometry` | Geometry reported for the ray scene | 3.3 |
| `FUN_14282d800` (shadow-view register) | 0x14282d800 | `f4staging/f4blk_142820000_d_o2.cpp` | `F4RHI_Geometry` | Off-screen casters reported | 3.3 |
| `BSPackedCombinedGeomDataExtra::BuildMergeInstancedTriShapeData` | 0x1428444a0 | `f4staging/f4blk_142840000_4_f4_mnipoint3copy-nipoint3ops.cpp` | `F4RHI_MergeShape` | Merge-instanced shapes' vertex data shown before it is freed | 3.3 |
| `BSGeometry::BSGeometry` | 0x141bb0bc0 | `f4staging/f4blk_141bb0000_0_o2.cpp` | `F4RHI_GeometryLife` | Caster feed hears of geometry made (`F4RHI_CASTERS`) | 3.3 |
| `FUN_141bb1640` (`BSGeometry`, second constructor) | 0x141bb1640 | `f4staging/f4blk_141bb0000_1_o2.cpp` | `F4RHI_GeometryLife` | The same | 3.3 |
| `BSGeometry::~BSGeometry` | 0x141bb0ca0 | `f4staging/f4blk_141bb0000_0_f4.cpp` | `F4RHI_GeometryLife` | Caster feed hears of geometry destroyed | 3.3 |
| `InitGlobals` (at `BGSTerrainManager::Update`) | 0x1407c7070 | `f4staging/f4blk_1407c0000_7_o2.cpp` | `F4RHI_LodDistances` | LOD distance table handed over (`F4RHI_LODDIST`) | 3.3 |
| `DrawWorld::DeferredLightsImpl` | 0x1428529b0 | `f4staging/f4blk_142850000_2_f5_mnipoint3-nipoint4.cpp` | `F4RHI_SunShadows`, `F4RHI_SunGodrays`, `F4RHI_Ambient`, `F4RHI_LocalLights`, `F4RHI_LightShadows`, `F4RHI_CullMark` | Traced sun mask, cascade plan, shafts, indirect light, lamps | 3.4 to 3.8 |
| `DrawWorld::Render_PreUI` | 0x142857480 | `f4staging/f4blk_142850000_7_o2_mnipoint3.cpp` | `F4RHI_SunGodrays`, `F4RHI_DlssHdr` | Shafts applied; DLSS before post-processing, stage 0 | 3.8, 3.10 |
| `ImageSpaceEffectTemporalAA::Render` | 0x142874940 | `f4staging/f4blk_142870000_4_f4.cpp` | `F4RHI_DlssGame` | DLSS in place of the temporal anti-aliasing | 3.10 |
| `BSGraphics::State::UpdateTemporalData` | 0x141d22a10 | `f4staging/f4blk_141d20000_2_o2.cpp` | `F4RHI_Jitter` | Jitter sequence under upscaling | 3.10 |
| `DrawWorld::Imagespace` | 0x142857110 | `f4staging/f4blk_142850000_7_f4.cpp` | `F4RHI_DlssHdr` | DLSS before post-processing, stages 1 and 2 | 3.10 |
| `FUN_140d3e270` (pause blur) | 0x140d3e270 | `f4staging/f4blk_140d30000_e_o2.cpp` | `F4RHI_DlssHdr` | The same around the pause menu's blur | 3.10 |
| `BSDFPrePassShader::SetupGeometry` | 0x142863c20 | `f4global/f4g_142863c20.cpp` | `F4RHI_MvFlags` | MV bit 1: last frame's wind time for trees and grass | 3.10 |
| `BSBatchRenderer::RegisterPassGeometryGroup` | 0x1428809b0 | `f4staging/f4blk_142880000_0_f5_mnipoint2.cpp` | `F4RHI_MvFlags` | MV bit 1, the same for grouped passes | 3.10 |
| `BSWaterShader::SetupGeometry` | 0x14288d100 | `f4staging/f4blk_142880000_d_o2_mnipoint4.cpp` | none (no DLL call) | Lamps on water: their places and colours are written (the game never did) | [water_lamps.md](water_lamps.md) |
| `BSDistantObjectInstanceRenderer::Render` | 0x1428306c0 | `f4staging/f4blk_142830000_0_o2.cpp` | `F4RHI_MvFlags` | MV bit 2: previous world transform of distant objects | 3.10 |
| `DrawWorld::MainRenderSetup` | 0x1428503f0 | `f4staging/f4blk_142850000_0_o2.cpp` | `F4RHI_MvFlags` | MV bit 4: motion target cleared | 3.10 |
| `Main::DrawWorld_And_UI` | 0x140d3cbe0 | `f4staging/f4blk_140d30000_c_f4.cpp` | `F4RHI_FgHudless` | Mark between world and menus: picture without the HUD (frame generation, HDR interface clamp) | 3.10 |
| `Main::OnIdle` | 0x140d38e60 | `f4staging/f4blk_140d30000_8_o2.cpp` | `F4RHI_ReflexMark`, `F4RHI_Umbra` | Reflex markers; visibility query launched early (`F4RHI_UMBRA_EARLY`) | 3.10, 3.12 |
| `JobListManager::ServingThread::DisplayLoadingScreen` | 0x140cbfe30 | `f4global/f4g_140cbfe30.cpp` | `F4RHI_FrameTimeFlags`, `F4RHI_LoadScale` | FT bits 6 and 8-15: loading-screen sleep; loading screen at output size (`F4RHI_LOADSCALE`) | 3.11, 3.12 |
| `Main::Swap` | 0x140d38700 | `f4staging/f4blk_140d30000_8_o2.cpp` | `F4RHI_LoadScale` | Main menu and start-up films at the output size (`F4RHI_LOADSCALE`) |
| `Interface3D::Renderer::RenderPrepassesAndMenus` | 0x140ae8110 | `f4staging/f4blk_140ae0000_8_f4.cpp` | `F4RHI_PipboyScale` | Pip-Boy's own screen drawn at ratio 1 (`F4RHI_PIPBOYSCALE`) | 3.11 |
| `RenderTargetManager::FUN_141d31b90` (dynamic-resolution step) | 0x141d31b90 | `f4staging/f4blk_141d30000_1_f2.cpp` | `F4RHI_PipboyScale` | Render scale kept with the Pip-Boy open | 3.11 |
| `BSImagespaceShaderLensFlareVisibility::Render` | 0x14281a180 | `f4staging/f4blk_142810000_a_o2.cpp` | `F4RHI_FlareScale` | Sun-glare visibility under a render scale (`F4RHI_FLARESCALE`) | 3.11 |
| `SendDisplayOptions` (`FUN_140bc2040`) | 0x140bc2040 | `f4staging/f4blk_140bc0000_2_f2.cpp` | `F4RHI_OptionsMenuRow` | Rows appended to Settings > Display (`F4RHI_OPTIONS_INGAME`) | 3.13 |
| `StartMenuBase::OnSettingsValueChange` | 0x140bc3910 | `f4staging/f4blk_140bc0000_3_f2.cpp` | `F4RHI_OptionsMenuChange` | Changes of those rows routed to the DLL | 3.13 |
| `JobListManager::SetLoading` (`FUN_140cbcea0`) | 0x140cbcea0 | `f4staging/f4blk_140cb0000_c_o2.cpp` | `F4RHI_LoadReady` | Loading screen held until the ray scene is built (`F4RHI_LOADHOLD`) | 3.12 |
| `BSTimer::Update` | 0x141b138d0 | `f4staging/f4blk_141b10000_3_f2.cpp` | `F4RHI_FrameTimeFlags` | FT bit 0: precise frame delta | 3.12 |
| `GameVM::UpdateTime` | 0x141371fd0 | `f4staging/f4blk_141370000_1_f4.cpp` | `F4RHI_FrameTimeFlags` | FT bit 0: Papyrus clock keeps the fraction of a millisecond | 3.12 |
| `bhkWorld::InitializeClothJobs` | 0x141d6f7b0 | `f4staging/f4blk_141d60000_f_f4_mnipoint3a.cpp` | `F4RHI_FrameTimeFlags` | FT bit 1: cloth stepped from an accumulator | 3.12 |
| `BSClothExtraData::GetTimingData` | 0x141da7980 | `f4staging/f4blk_141da0000_7_o2.cpp` | `F4RHI_FrameTimeFlags` | FT bit 1: cloth cost counted on a frame without a step | 3.12 |
| `BSTimer::UpdateGlobalTimeMultiplier` | 0x141b13a20 | `f4staging/f4blk_141b10000_3_f2.cpp` | `F4RHI_FrameTimeFlags` | FT bit 2: slow-motion ramp per time | 3.12 |
| `NavMeshMovement::Move` | 0x140dc85a0 | `f4staging/f4blk_140dc0000_8_f5_mhkmaskalign-hkmasktocmpfdat142d3f0a0-nipoint3a-nipoint3copy-nipoint3ops.cpp` | `F4RHI_FrameTimeFlags` | FT bit 3: slope-alignment blend per time | 3.12 |
| `MovementHandlerAgentPlayerControls::UpdateSmallDelta` | 0x140283b00 | `f4staging/f4blk_140280000_3_f5_mnipoint3a.cpp` | `F4RHI_FrameTimeFlags` | FT bit 3: run-to-walk delay halved per time | 3.12 |
| `ActorTransformSink::ProcessEvent` | 0x140dbd750 | `f4global/f4g_140dbd750.cpp` | `F4RHI_FrameTimeFlags` | FT bit 3: movement dead zone scaled to the frame | 3.12 |
| `FirstPersonState::UpdateSittingRotation` | 0x141244610 | `f4staging/f4blk_141240000_4_f2.cpp` | `F4RHI_FrameTimeFlags` | FT bit 3: seated look scaled to the frame | 3.12 |
| `ThirdPersonState::HandleFreeRotationInput` | 0x1412538e0 | `f4staging/f4blk_141250000_3_o2.cpp` | `F4RHI_FrameTimeFlags` | FT bit 3: stick zoom per time | 3.12 |
| `PowerArmorGeometry::UpdateRadsMeter` | 0x14127b2b0 | `f4staging/f4blk_141270000_b_f2.cpp` | `F4RHI_FrameTimeFlags` | FT bit 3: radiation dial smoothing per time | 3.12 |
| Lock-pick `OnMouseMoveEvent` | 0x14129c9f0 | `f4staging/f4blk_141290000_c_o2.cpp` | `F4RHI_FrameTimeFlags` | FT bit 4: mouse input not scaled by frame length | 3.12 |
| `Workshop::UpdateItemZRot` | 0x140218210 | `f4staging/f4blk_140210000_8_o2.cpp` | `F4RHI_FrameTimeFlags` | FT bit 4: rotation step scaled to the frame | 3.12 |
| `IOManager::UpdateQueue` | 0x141ca37d0 | `f4staging/f4blk_141ca0000_3_f4.cpp` | `F4RHI_FrameTimeFlags` | FT bit 5: streaming post-process budget scaled | 3.12 |
| `MultiCellVisibilityData::LaunchQuery` | 0x1427ae2f0 | `f4staging/f4blk_1427a0000_e_f4.cpp` | `F4RHI_Umbra` | Visibility query in more tiles (`F4RHI_UMBRA_JOBS`) | 3.12 |
| `MultiCellVisibilityData::DoQuery` | 0x1427ae4b0 | `f4staging/f4blk_1427a0000_e_f4_mbsscraparray-bstarray.cpp` | `F4RHI_Umbra` | Shadow half skipped (`F4RHI_UMBRA_NOSHADOW`); merge of the tiles; timing marks | 3.12 |
| `FUN_1427b5a90` (tile job) | 0x1427b5a90 | `f4staging/f4blk_1427b0000_5_o2.cpp` | `F4RHI_Umbra` | A tile of as many as were launched; timing marks | 3.12 |
| `BSGraphics::LoadTextureData` | 0x141d37190 | `f4staging/f4blk_141d30000_7_o2.cpp` | `F4RHI_GameTexPace` | Texture upgrades paced (`F4RHI_GAME_TEXPACE`, off) | 3.12 |
| `Renderer::TextureDegrade` (`FUN_141d36590`) | 0x141d36590 | `f4staging/f4blk_141d30000_6_o2.cpp` | `F4RHI_GameTexPace` | Texture downgrades paced (the same switch) | 3.12 |
| `FUN_141d4b580` (deferred texture swaps) | 0x141d4b580 | `f4staging/f4blk_141d40000_b_o2.cpp` | `F4RHI_GameTexSwaps` | Swaps a frame (`F4RHI_GAME_TEXSWAPS`, off) | 3.12 |
| `IOManager::LoadQueuedPriority` | 0x141ca3a10 | `f4staging/f4blk_141ca0000_3_o2.cpp` | `F4RHI_GameLoadPoll` | 50 ms sleep in slices (`F4RHI_GAME_LOADPOLL`, off) | 3.12 |
| `PreloadState::ReadMipsToTexture` | 0x141caf2c0 | `f4staging/f4blk_141ca0000_f_o2.cpp` | `F4RHI_TexInflate` | Texture chunks unpacked by the DLL (`F4RHI_TEX_THREADS`) | 3.12 |
| `BSTextureStreamer::Manager::ThreadProc` | 0x141cba640 | `f4staging/f4blk_141cb0000_a_f4_mbsfixedstring.cpp` | `F4RHI_TexAhead`, `F4RHI_TexAheadDone` | Finished reads announced (the same switch) | 3.12 |
| `BSTextureStreamer::LocalHeap` (constructor, `Allocate`, `Deallocate`) | 0x141cb26c0, 0x141cb4380, 0x141cb60b0 | `f4staging/f4blk_141cb0000_2_o2.cpp`, `_4_o2.cpp`, `_6_o2.cpp` | none | The streamer's read buffer 128 MB, not 32 MB | 3.12 |
| `TES::HandleQueuedLoadedAreaShift` | 0x1400f5d60 | `f4staging/f4blk_1400f0000_5_f2_mnipoint2.cpp` | `F4RHI_GameShift` | Timing probe only (`F4RHI_GAME_SHIFTLOG`) | 3.12 |

Not in the table because the release branch took it out again: an isometric-camera prototype in
`ThirdPersonState::Update` 0x141251020; that function is the upstream one.

---

## 3. Changes by area

### 3.1 Renderer port to Direct3D 12

**State: in the play configuration** (`F4RHI_MODE=native`; draw packets on by default in that mode). Checks **A1** to
**A7**; documents `d3d11_surface.md`, `renderer_layer.md`, `native_geometry.md`, `native_threads.md`,
`native_culling.md`.

#### What the game's renderer does (findings the port rests on)

A data-flow pass over the executable found 581 typed Direct3D call sites (454 on the context, 127 on the device),
plus Scaleform, HBAO+ and NVIDIA's god-ray library. The interface the game needs is 23 device methods, 52 context
methods and 8 swap-chain methods (**A2**). Behaviour that shaped the layer:

- No deferred context is ever created. All threads share the immediate context under one critical section the main
  thread holds for the frame.
- Resource creation is free-threaded (its own thread) and is only excluded against Present by a flag, the
  "present barrier" ([3.12](#312-performance-hitches-and-loading)).
- Constant buffers are chosen by size from a pool of 856 dynamic buffers, always mapped with discard, and the bind is
  skipped when the pointer has not changed.
- Vertex and index data live in shared 128 MiB buffers bound with byte offsets.
- Most world geometry is drawn by replaying prebuilt per-geometry command blobs.
- The game does nothing about a lost device.

#### First attempt: D3D11On12 (abandoned)

- **What:** the game was given Microsoft's D3D11On12 device over a Direct3D 12 device, presenting through a
  flip-model swap chain behind a proxy.
- **Why dropped (A6, 2026-12-23, 3840 x 2160, played by hand, same save and area):** Direct3D 11 sat at the display
  cap in every gameplay window (6.2 to 6.6 ms average, 1 % low 7.3 to 8.3 ms). Through D3D11On12, gameplay windows
  averaged 8.9 and 14.8 ms with 1 % lows of 29.6 and 36.4 ms. The runs were not a fixed path, and Direct3D 11 was
  capped, so its headroom is unknown.
- **Kept from it:** a flip-model swap chain cannot present after a switch to exclusive fullscreen (the first run was
  a black screen), so fullscreen is emulated as a borderless window. `F4RHI_MODE=on12` still selects this path.

#### Two-device mode (the code default; superseded in play)

- **What:** the game keeps rasterising on Direct3D 11; a Direct3D 12 device on the same adapter does the new work,
  exchanging frames through shared textures ordered by a shared fence. `F4RHI_Frame` is called from the game's
  end-of-frame function 0x141d0b670 just before Present.
- **Detail:** a depth-stencil texture cannot be created shareable, so a small Direct3D 11 pass writes depth into a
  shared R32 float texture.
- **Measured (A6, 2026-12-23, 3840 x 2160):** 6.2 to 7.0 ms average against 6.2 to 6.6 on Direct3D 11 alone, with the
  second device idle. The first ray-tracing work (through 2026-12-23) ran in this mode.

#### Native mode: the layer (`rhi/native`, functions prefixed `N11_`)

- **What:** `n11::DeviceCom` implements `ID3D11Device`, `n11::Context` implements `ID3D11DeviceContext`,
  `n11::SwapChain` implements `IDXGISwapChain`, with resources, views, state objects, shaders, input layouts and
  queries behind them. The game's compiled shader-model-5 bytecode is handed to Direct3D 12 pipelines as it is.
- **Why this design (A3):** the alternative was rewriting about 580 call sites in decompiled code. Implementing the
  interface leaves game code unchanged and keeps the Direct3D 11 path as a fallback.
- **How, in outline:**
  - One graphics root signature. Shader declarations are parsed from the bytecode.
  - Resource states are tracked per command list with fix-up barriers at submit.
  - Destruction is deferred until the GPU has passed the frame that used the object.
  - **Pipelines** are created at first use from a key (shaders, layout, blend, raster, depth-stencil, target formats)
    and **kept on disk** in `f4rhi_pipelines.bin` beside the executable (`F4RHI_PSOCACHE`, default on). The file
    stores each pipeline's description and each shader once, so on the next start the pipelines are created ahead on
    background threads. In the game: "259 pipelines created ahead in 15 ms (0 could not be)", 4 more later (**A3**,
    2026-12-24). The first cut had no disk cache; with it, pipeline creation on a second run fell from about 3.6 s to
    0.08 s in all.
  - **Constant buffers:** each discard-map is redirected into per-context upload memory and bound by address as a
    root constant-buffer view. A buffer smaller than the shader declares must read zeros past its end, as on
    Direct3D 11; the game relies on it ("a constant buffer of 16 bytes is bound where the shader declares 96"). The
    first version copied such buffers at every draw, which read write-combined upload memory back and cost 0.45 ms a
    frame; now a buffer seen to be too short gets memory of the declared length at its next map.
  - **Fullscreen** is a borderless window; the swap chain stays windowed.
- **One level of a texture read while another is written (2026-12-28):** the layer took "a shader reads what the same
  dispatch writes" by the whole texture; Direct3D 11 takes it by level and slice. The game's own ambient occlusion
  (`bSAOEnable:Display`, on in every quality preset) builds its depth pyramid by reading one level and writing the next
  two, so its coarse levels came out as 0, "right at the camera". Everything within about two metres was darkened: the
  Pip-Boy's glass went black in a soft oval, menu glow included, with a clean rim. Now taken by level and slice, for
  dispatches and for the pixel shader's unordered-access views. Not seen before because every test machine had this
  setting at 0 (HBAO+ in its place, which was not affected). Test `S06e` in `rhi/native_test.cpp` fails with the old
  check and passes with the new one; the suite passes, 113 of 113, in both modes. In the game (one launch, the check
  switched back and forth, setting at 1 from the start): the glass is nearly black and hands and gun are too dark with
  the old check, both are right with the new one, at the same frame time (7.6 ms at Red Rocket, 3840 x 2160). The
  reporter of [issue 5](https://github.com/theSchizz92/Fallout4-RT/issues/5) saw it go with the setting at 0. The game
  reads the setting once for this effect, when it starts.
- **Lifecycle (A7):** minimising lost the device (the game asked for buffers of the minimised window's size); the
  layer now keeps the size in use. Window size changes, borderless fullscreen and minimise/restore ran in the game
  without device loss. Not tested: alt-tab, device removal in the game. The Direct3D debug layer was not available on
  the machine (**A4** open); the layer has its own liveness checks and command history under `F4RHI_D3D12_DEBUG=1`.

#### Draw packets

- **Problem:** `Renderer::ProcessCommandBuffer` 0x141d13a10 replays the prebuilt command blobs and was on the main
  thread's stack in 38 % of samples. A blob draw costs 9 or more Direct3D 11 calls, each of which made the layer
  re-derive Direct3D 12 state.
- **What:** three exports, `F4RHI_GeoBegin`, `F4RHI_GeoDraw`, `F4RHI_GeoEnd` (`rhi/native/f4geo.h`, `n11_geo.h`).
  The game function hands each command over as one fixed-size packet (textures, resources, up to 10 index ranges)
  and the layer records it straight into the command list: constants into upload slabs bound by address, view tables
  cached by content. `GeoBegin` returning 0 makes the caller run its original loop. `F4RHI_GEO=0` forces the
  original loop; default on in native mode.
- **Measured (2026-12-24, 2560 x 1440, Diamond City, frames rendered but not presented):** original loop 7.24 to
  7.29 ms average; packets 6.17 to 6.19 ms; after a second stage in the layer 5.98 to 6.02 ms. Across seven cells
  packets were faster everywhere they applied (for example Faneuil Hall 9.66 against 10.76 ms) and pictures matched.
- **Not built, and why:** the depth pre-pass and the immediate draw path as packets. Each was bounded by about 3 % of
  the frame; expected gains were 0.06 to 0.2 ms.

#### Where native mode stands against Direct3D 11 (A6)

The notes disagree in direction and the newer one is used here. Early on 2026-12-24 an unattended run at Diamond
City gave native 7.4 ms against Direct3D 11 at 15.5 to 15.7 ms. A later comparison the same day, presented, at
2560 x 1440, gave Direct3D 11 at the display cap at Diamond City and 8.82 ms average (median 7.51) at Faneuil Hall,
against native with packets at 10.43 ms, later 9.12 to 9.27 ms after fixes: **"Native is still about 2.3 ms slower
than Direct3D 11 at the heaviest exterior found; A6 stays failed there."** Picture parity (**A5**) was measured only
loosely (captures differ by a mean of 3.6 of 255). No later like-for-like run exists.

#### Worker-thread recording (built, switched off)

- **What:** `F4RHI_GEO_WORKERS=<n>` (default 0). The calling thread resolves each packet and writes a compact record;
  worker threads record their own command lists per chunk; one `ExecuteCommandLists` in call order.
- **Measured:** in a benchmark with long runs, 15 to 30 % less calling-thread time on the RTX 5090 with two workers.
  In the game (2560 x 1440): at most 0.2 ms (2 %) at Faneuil Hall and nothing at Diamond City, because the calling
  thread still resolves every packet and copies its constants.
- **Why off:** the small gain, and a device loss at a cell change with two workers and ray-traced shadows whose
  cause was not found. (An earlier device loss, a recorder's view-table cache keyed by a recycled descriptor block,
  was found and fixed.)

#### Command allocators used again (`F4RHI_ALLOCSPARES`; on)

- **Found with:** `F4RHI_PROFILE=1` in the Cambridge city view (3840 x 2160, play configuration, DLSS quality), then the
  step timers of the new log line `native: ... submits, ms a frame`. Submits cost the frame's thread 1.26 ms; handing
  the lists to the queue was only 0.17 ms of it.
- **Cause:** the immediate context kept 8 spare command allocators with about two dozen in flight, so nearly every one
  was destroyed when the GPU was through with it and made anew for the next list. Lists recorded on deferred contexts
  brought a new allocator and a new list each time, both destroyed after one run.
- **Change:** 48 spares (`F4RHI_ALLOCSPARES`), a queue of their own for the small lists of transitions, and a shared
  store (at most 32 of each) from which deferred contexts take finished allocators and lists.
- **Measured:** submits 1.26 to 0.31 ms; the view 9.21 and 9.37 ms before, 7.93 and 7.83 ms after (1 % low 12.8 and 11.7
  to 10.9 and 10.5 ms). The GPU is busy for 7.2 ms there, so little more can come from the processor in that view.

#### Submission thread (`F4RHI_SUBMITTHREAD=1`; built, switched off)

`rhi/submit_thread.h` hands lists, signals and waits to the queue in order on a thread of its own. It works (112 of 112
layer scenarios, three places and a cell change in the game) and takes 0.15 ms off the submits, but recording draws
meanwhile grows from 1.5 to 1.9 ms: 8.15 and 8.26 ms with it against 7.93 and 7.83 without. Left off.

#### Precombined meshes, previs and culling (D6 to D8)

- **Measured (D6, 2560 x 1440):** with the game's precombined meshes and precomputed visibility both off, draws at
  Faneuil Hall rise from 13,660 to 53,758 and the frame from 11.6 to 25.4 ms. The project therefore keeps both on,
  as the game ships.
- **Prototype:** GPU culling against a depth pyramid (`rhi/proto/culling`). Two-phase culling missed nothing at
  0.09 to 0.10 ms of GPU time; one-phase culling against last frame's pyramid missed 12 to 23 visible objects and
  was rejected for drawing.
- **Feedback occlusion culling (`F4RHI_CULL`, built, switched off):** `DrawWorld::MainAccum` 0x14284f350 shows each
  culling group to the DLL, which answers from a depth pyramid with a "certificate" of how far the camera may move
  before a hidden object could show. In the game it hid 13 % of objects and took 5 % off the frame, only with
  precombines and previs off; with them on it does nothing. Not a default.

#### Tests

`rhi/native_test.cpp` runs each scenario on real Direct3D 11 and on the layer and compares the result: **112
scenarios**, run by `rhi/test_native.ps1` once plain and once with two recording workers. `rhi/native_bench.cpp`
replays a game-like frame of 12,000 draws.

### 3.2 Shaders: from fxc bytecode to dxc

**State: DXIL package in the play configuration** (`F4RHI_DXIL=1`); **GGX in the play configuration**
(`F4RHI_GGX=1`); forward-lit surfaces under the traced sun built, switched off. Checks **S1** to **S4**, **L1** to
**L7**, **R8**; documents `shaders_dxc.md`, `shaders_dxc_stage1.md`, `shader_names.md`, `lighting_ggx.md`,
`rt_forward.md`. All in-game figures in this section are 2560 x 1440, 2026-12-24.

#### What is in the repository and what is not

The repository holds the tools (`devtools/shaders/`), the layer code that loads a package, the project's own
replacement shaders (`rhi/lighting/`, `rhi/fwd/`, `rhi/mv/`) and tables of names and hashes. **Everything derived
from the game's shaders is generated on the builder's machine under `.local/` (ignored by Git) and never
distributed:** the extracted bytecode, the recovered HLSL, the rebuilt DXIL, and the package `f4rhi_shaders.bin`.
The extraction and packaging tools refuse an output folder inside the repository that Git does not ignore.

#### The game's shaders and the tool chain

- The game's shader package holds 3,932 compiled shaders (1,335 vertex, 69 hull, 69 domain, 2,354 pixel, 105
  compute), all shader model 5.0, 2,027 distinct. The bytecode is stripped: no reflection data, no names, no HLSL.
- `extract.py` walks the package as the game's loader does. `decompile.py` turns bytecode into HLSL one statement per
  instruction, with registers and signatures kept. **2,027 of 2,027 are recovered and compile with both fxc and
  dxc** (**S2**).
- `verify.py` with a Direct3D 12 harness compares each rebuild against the original, statically (signatures and
  bindings) and by running both on the same random inputs on two adapters (RTX 5090 and the software adapter).
  - Static (**S3**): the dxc build is identical for 2,013 of 2,027. The 14 that differ are all hull and domain
    shaders, where dxc packs patch constants differently.
  - Execution: over all input sets the dxc build matches for 2,025 of 2,027 on the software adapter and 1,987 of
    2,027 on the RTX 5090. The remaining classes are understood (implicit gradients inside a branch, which Direct3D
    leaves undefined; non-finite inputs).
- **Why the package is built with `-Od`:** last-bit differences in `SV_Position` risk z-fighting between passes that
  draw the same geometry with different shaders. The NVIDIA driver fuses a multiply-add in the old bytecode but, for
  DXIL, only when fast-math flags are present, and dxc's optimiser reorders arithmetic when they are. Vertex shaders
  that differ from the original (NVIDIA / software adapter): `-Od` 0 / 0; `-O1` 9 / 3; `-O3` 20 / 14. The GPU cost of
  unoptimised DXIL was not isolated; frame times in the game are equal within noise.

#### The DXIL package in the layer

- **What:** `f4rhi_shaders.bin` pairs each original shader (by hash, length and checksum) with its dxc rebuild:
  2,013 entries. Hull and domain shaders are left out, so tessellated pipelines stay on the originals.
- **How:** read once at device creation (`rhi/native/n11_dxil.h`). The layer never parses DXIL; binding facts stay
  the original's. A replacement is attached only if its binding masks lie within the original's.
- **All stages or none:** Direct3D 12 refuses a pipeline that mixes old bytecode and DXIL stages. The layer uses
  DXIL only when every bound stage has a replacement, and falls back to the originals for the whole pipeline if
  creation is refused.
- **Why it matters:** not speed. It makes the game's own shaders editable and able to use shader-model-6 features
  (ray queries in forward shaders, the motion-vector edits below).
- **In the game (S4):** with all families replaced, 3,794 shaders, 294 to 298 pipelines on DXIL, none refused; frame
  times unchanged (Faneuil Hall 9.08 ms against 9.06 to 9.18 without); pictures within run-to-run difference.
- Switches: `F4RHI_DXIL` (default off), `F4RHI_DXIL_PACKAGE`, and `F4RHI_DXIL_FAMILY` / `_RANGE` / `_PSO` for
  bisecting.

#### GGX lighting

- **Problem:** the game lights with Blinn-Phong with a fixed reflectance of 0.2 for every material. Measured offline
  it reflects 0.69 to 1.21 of the incoming light (it both loses and creates energy) and is not reciprocal.
- **What:** the project's own HLSL for the deferred light passes (`rhi/lighting/`): GGX distribution, Smith
  height-correlated visibility, Schlick Fresnel, and a diffuse term coupled to the lobe's albedo so energy is
  conserved. It keeps the game's G-buffer decoding, attenuation, shadow lookups and special cases (hair, skin).
- **Material mapping (L2):** roughness `alpha = max(sqrt(2/(p+2)), 0.03)` with `p = 2^(10 gloss + 1)`, which gives
  the same highlight peak as the game's lobe; `F0 = 0.2 x specular strength`. The G-buffer has no metalness and no
  specular colour, so real metal reflectance cannot be recovered.
- **How shaders are replaced:** `rhi/lighting/ggx_hook.cpp` patches the device's `CreatePixelShader` and
  `CreateComputeShader` entries and recognises the game's light shaders by a hash of their bytecode. 189 builds
  replace 318 shader ids (sun, ambient, point, spot, shadow-mapped variants, tiled compute, and the composite shaders
  with a cube-map term). No game source is changed. The replacements are shader-model-5 bytecode on purpose, because
  of the no-mixing rule above.
- **Tests:** 1,065 offline checks. A parity build of the same source (the game's model selected) matches the game's
  bytecode to 1.4e-6. White furnace 0.9976 to 1.0067 against the game's 0.685 to 1.211.
- **In the game (L7):** "189 of 189 expected shaders seen; 318 replacements created, 0 refused". No cost seen
  (Faneuil Hall 9.26 against 9.30 ms). Sunlit rough surfaces are lighter; glossy cube-mapped metal turns from pale
  sky-blue to dark, because the default set weights the cube map about ten times lower head-on than the game does.
- **Switch:** `F4RHI_GGX` 0 / 1 / 2 (default 0). Value 2 is a comparison mode that steps between the game's shaders
  and each set by key. Alternative sets (the game's diffuse model, the game's cube-map weight, multiple scattering)
  can be built and named in `F4RHI_GGX_PACKS`. Which set suits the game best was left to the eye and no decision is
  recorded; the play configuration uses the default set.
- **Distant surfaces under the sun** (`DF_FAR_SPREAD` in `rhi/lighting/df_light.hlsl`): the stand-in buildings have
  perfectly flat roofs, which turned white all at once at the mirror angle, and sunlit hills looked snow-covered in the
  afternoon. From 7,000 to 11,000 units the sun's lobe is widened (0.09 added to alpha squared). Nearer surfaces are
  unchanged. No cost seen (7.46 against 7.53 ms). A set built with `-Defines DF_FAR_SPREAD=0` gives the look before.
- **Colour and contrast of distant surfaces** (`DF_FAR_SATURATION` 1.25, `DF_FAR_CONTRAST` 1.2, `DF_FAR_AMBIENT` 0.85,
  same file and distances): richer wall colours and less even fill light on the stand-ins, together with thinner fog
  (`F4RHI_FOG_FAR` 0.12), which was the larger cause of the grey distance. No cost seen (7.94 against 7.89 ms).
- **A sharper shared texture for the stand-ins is not worth making:** a texel of the 4096 x 2048 sheet covers about 6
  units on average and a 3840-wide picture about 5 units a pixel where the stand-ins begin. Halving the sheet in the
  game softened window frames and lattices a little and left most of the picture as it was.
- `F4RHI_FAR_COLOUR` (0.5 to 1.5, default 1.25, live) sets that saturation while the game runs; 1 is the game's own.
#### Colours that shifted: yellow to orange, red to deep red (in the play configuration)
Seen in play after 1.0. Four causes, each with a live setting:
- **Ray Reconstruction's colour conversion** (`F4RHI_DLSS_RR_HUE`, 60 %): the largest. Each channel was taken to linear light
  by itself, which made noisy bounced light come out in the surface's strongest channel. Now 60 % of the way goes by one factor for
  all three, undone exactly afterwards.
- **The colour of bounced light** (`F4RHI_GI_COLOUR`, 55 % in play): white or tinted by its surroundings where the original has the
  sky's blue. `docs/port/rt_next.md` 9.5.
- **HDR highlights** (`F4RHI_HDR_COLOUR`, 100 %): the extended curve skipped the original's shift of bright oranges to
  yellow. `docs/port/hdr_output.md` 3.3.
- **Distant surfaces** (`F4RHI_FAR_COLOUR`, 1.25): deliberately richer; kept.
A fifth, smaller one was an error and has no menu row: walls made of one sheet let the sun through to their backs
(`F4RHI_BACKSUN=2` restores it). No cost measured (7.94 -> 7.99 ms in the street, 6.48 -> 6.47 ms indoors).
#### Reflections and fog that changed with the upscaler's mode
- **Problem:** the composite shaders of 1.10.163 (family `DFComposite`) work out the direction a pixel is seen in from its place in the
  whole target (`uv * 2 - 1`), also when the world is drawn into a part of it. Below full resolution every such direction is wrong, the
  more the further right and down: cube maps are read in the wrong place (puddles, bare metal, wet ground mirror another part of the
  sky), the angle the reflection's strength follows is wrong, and the sun's glow in the distance fog lies in the wrong direction and is
  too strong. The game's light shaders do it right. Fallout 4 1.11.240 has it corrected in the same shaders.
- **Repair:** the place is taken from the part that is drawn: one multiplication by 1 / ratio, which the module hands over in b11
  (`N11_SetTuning` 10 and 11; a target that is drawn whole gets a second copy without them). The fog-only and plain variants of the family
  are replaced for it too: 211 light shaders in all where there were 193.
- **Measured** (foggy weather at the Red Rocket, 3840 x 2160, brightness of a distant pillar, 0 to 255): before 57 at full resolution, 76
  at Balanced, 81 at Performance; after 57 in all three. A puddle in Sanctuary at Balanced is the one of the full-resolution picture.
  Frame time 8.13 before and 8.12 ms after (Sanctuary), 8.04 and 8.00 ms (fog).
- **Checks:** `composite_test`: 62 variants against the game's originals at full resolution, 3,047,424 values, largest difference 2.7e-6.
  `F4RHI_COMPOSITEVIEW=0` shows the game's own arithmetic (live).
#### Metal told apart from paint, rust and wood (`F4RHI_METAL`)

- **Problem:** the G-buffer has no channel for metal, so steel is lit like painted wood: a flat body colour and a weak white highlight.
- **What:** each material file is judged once as the game reads it, from what the file itself says (its reflection image, its template, its name, a short
  list of corrections); mods' files are judged the same way. The answer travels in the albedo target's alpha, and the composite decides per pixel what is bare metal:
  less body colour, stronger reflections in the metal's own colour. Document `materials.md`.
- **State:** off by default, a row in the options window ("Metal surfaces", after a restart). Tried in the game. Its traced reflections: [3.7](#37-reflections).

#### Forward-lit surfaces under the traced sun (built, switched off)

- **Finding:** in the original, no blended surface in the main view samples the sun's shadow map, so smoke or glass
  inside a dark shed is lit by the sun.
- **What:** `devtools/shaders/fwd.py` edits the recovered HLSL of 274 Effect and Water pixel shaders so the sun term
  is multiplied by one inline ray query toward the sun. The layer adds three root parameters for the acceleration
  structure (`F4RHI_DXIL_RT=1`).
- **In the game (R8):** runs with no measurable cost and no fault, but no test view had a blended surface half in
  shadow, so the effect itself was not seen. Left off until someone has seen it do its job.

### 3.3 The ray-tracing scene

**State: in the play configuration.** Checks **R1** to **R3**, **R9**, **R4** (notes of 2026-12-25); documents
`rt_next.md`, `main_thread_cost.md` section 9; code in `rhi/f4rhi.cpp`, `rhi/sun/casters.inl`,
`rhi/sun/lodcasters.inl`.

Every traced pass uses inline ray queries against one top-level structure rebuilt every frame, in camera-relative
space, over bottom-level structures of the game's own meshes.

#### How geometry reaches the scene

- **Hook:** `BSShaderAccumulator::RegisterObject_Standard` 0x14282d000 reports every geometry the main view
  registers through `F4RHI_Geometry`. The shadow-view register function 0x14282d800 is hooked too, because the main
  view registers only what the camera sees.
- **Static meshes:** positions and indices are copied once per mesh. Only geometry that writes depth in the
  pre-pass is admitted, which keeps water, effect meshes and particles out.
- **Skinned meshes (R2):** skinned on the CPU the way the game's software skinner does, then the structure is refit
  (rebuilt every 120 poses). A mesh whose bone matrices are bit-identical to the last pose is skipped; in a street
  scene that is about 450 of 640, since most "skinned" meshes are trees and wires. Before that test and the refit,
  the shadow pass took 93 ms a frame.
- **GPU read-backs:** clothing and armour keep no CPU copy, so their vertices are read back from the GPU buffer
  once.
- **Merge-instanced shapes** (ground clutter): flattened inside
  `BSPackedCombinedGeomDataExtra::BuildMergeInstancedTriShapeData` 0x1428444a0, the one place their data exists.
- **Alpha-tested cut-outs (R8):** flagged non-opaque; the ray loop reads alpha from an atlas of small copies of the
  game's textures and compares with the object's threshold. `F4RHI_CUTOUTS=0` turns it off.
- **Vertex alpha in that test (`F4RHI_CUTOUT_VALPHA`, on):** the skirts of rubble piles fade out through the alpha of
  their vertices, which the game multiplies into the texture's alpha before its test. The rays ignored it, so an
  invisible skirt was solid and the ground under it went black near the camera. Shapes with vertex colours (shader flag
  37) and without the tree flag (61, where the channel holds sway data) now carry the three corners' alpha.
- **Coordinate pools:** 96 MB and 192 MB (were 32 and 64). City cells need up to 52 and 101 MB; a mesh without room in
  them stayed solid to rays for as long as it was loaded. The two together take 192 MB more video memory.
- **Skinned poses (`F4RHI_POSEFRESH`, on):** a pose is taken once per frame of the game, not once per scene build. The
  build happens in the middle of a frame, so a body registered after it kept the old pose for the next build and
  shadowed itself with where it had been: black patches on running characters.
- **Instance masks:** glass 0x04, the player's body 0x10, distant LOD stand-ins 0x20 (met by sun shadow rays only),
  the player for the Pip-Boy light 0x40.
- **Registration without a lock (R9):** 6,800 registrations a frame from four threads all took one mutex (12 % of
  main-thread samples in the lock). Each thread now appends to its own buffer and the frame thread applies them
  once.
- **Persistence:** an instance is kept a few frames after it was last shown, longer if static and near; a hook in
  `BSGeometry::~BSGeometry` 0x141bb0ca0 removes it at once when the game destroys the object.

Lessons recorded on the way: the game draws the world into depth 0.01 to 1, so distances rebuilt from depth were
exactly 1 % too long and every sun-facing surface shadowed itself; instance records must be written to upload memory
whole (writing bit fields in place read it back and cost 3.9 ms a frame).

#### The caster feed (`F4RHI_CASTERS=1`, `F4RHI_CASTER_RANGE`)

- **Problem:** once the game's shadow cascades are left out ([3.4](#34-sun-shadows)), nothing tells the DLL about
  objects outside the view. At Faneuil Hall the scene held 1,140 instances instead of 6,558 and no building behind
  the camera cast a shadow.
- **What:** the three `BSGeometry` constructor and destructor hooks (0x141bb0bc0, 0x141bb1640, 0x141bb0ca0) announce
  every geometry made and destroyed (`F4RHI_GeometryLife`). The DLL keeps a table of live geometries, decides once
  per object whether it is a shadow caster (the game's own "cast shadows" shader flag, not a decal, not LOD), checks
  that it is attached to the world scene graph and not culled, and registers those within range.
- **Measured (2026-12-24, 2560 x 1440, Faneuil Hall):** 52,887 geometries alive, 17,571 casters; of 16,616 instances
  only a shadow view used to show, the feed knows 15,196.
- Default range 10,000 units; the play configuration uses 16,000 (+2,290 instances and +80 MB at one far view, no
  frame time outside the spread).

#### Moved objects kept (`F4RHI_MOVEKEEP=1`)

- **Problem:** a shadow flicker on sunlit ground at Faneuil Hall. Rigid objects that really move (a hanging cage, its
  chain, weapons) left the scene whenever their transform changed and came back when the feed next looked; their
  shadow went with them. 2,600 to 2,900 such departures per 600 frames at the test spot.
- **What:** such an instance stays, with the new transform read from the object.
- **Result (2026-12-25, 3840 x 2160):** departures to 0; no cost on the route (133.2 against 133.1 presents a
  second). Value 2 (stricter rules) is built and off.

#### Skinned casters outside the view (`F4RHI_SKINFEED`, on)

- **Problem:** the shadow of a turret blinked. A turret is a skinned mesh, and so is a person. While it is outside the
  camera's view only the caster feed puts it into the ray scene, in turns, every third frame; the scene keeps a skinned
  mesh for four. Two faults made the pauses longer than that:
  1. The feed took its own registration of three frames before for one made by a view, passed the mesh over and came back
     after six: out of the scene for two frames in every six.
  2. A turn fell on fixed frames. The feed's own thread does not get to run in every frame, and the turn of such a frame was
     lost until the next one. Outside the view that is a gap now and then; for a mesh in the view the feed gives the mark
     that it writes depth, and without a turn for eight frames it was left out as well.
- **What:** a registration the feed made itself no longer counts as a view's, and a lost turn is made up in the next frame
  the feed runs. `F4RHI_SKINFEED=0`: both as before.
- **Result (2026-12-26, 3840 x 2160, Bunker Hill, a turret whose shadow falls into the picture, 60 consecutive frames):**
  - behind the camera: out of the ray scene in 22 of 67 frames before, in none after; pixels of its shadow that change by
    more than 3 levels from one frame to the next 30.8 % before, 0.002 % after (the shadow of a static copy of the same shape
    beside it: 0.000 % both times);
  - at the edge of the view, three series of 67 frames: none of the 23 skinned meshes near the camera left out. Without the
    second part of the change three or four of them were, in each series.
- **Cost:** about 0.03 ms a frame, measured with the first part of the change only. Diamond City market, three directions, two
  runs each way: 8.74 / 7.99 / 8.21 ms before, 8.78 / 8.03 / 8.23 ms after (runs of one build differ by up to 0.07 ms); the
  GPU's scene build 0.27 to 0.30 ms; about 107 skinned meshes a frame instead of 81.
- **Left:** a mesh outside the view is posed again every third frame, so the shadow of one that moves there moves in steps
  of three frames.
- `burst NAME N [X Y W H]` in the console list (a diagnostic) writes N consecutive frames of a rectangle and, for each, what
  the ray scene and the lamp list held; `step AHEAD RIGHT UP` moves the player relative to where they look.

#### The camera matrix before its reading is decided

- **Problem:** the two ways to read the game's view-projection matrix agree while the camera looks exactly along a world
  axis, as after `coc` (facing north). Until a frame told them apart they won in turn, and the sun's shadows of the whole
  picture differed in every frame.
- **What:** while both fit, the reading every log so far has settled on ("transposed") is used.
- **Result (2026-12-26, Bunker Hill after `coc`, 11:00):** pixels changing by more than 3 levels a frame 30.8 % before,
  0.03 % after. No switch.

#### Shapes hidden by a node above them (`F4RHI_KEEPABOVE`, on)

- **Problem:** in an interior entered from outdoors, parts of a room stayed black under the Pip-Boy flashlight and the
  lamps. An instance is kept after no view registers it any more (above, "Persistence"), and the check that decides
  whether to keep it looked only at the object's own hidden flag. Indoors the game hides the outdoor cells at a node
  high above them, and the distant land is not marked hidden at all; so the outdoor world stayed in the ray scene,
  standing through the rooms and stopping rays.
- **What:** the check walks up to the scene root. The scene starts empty in every new space (an interior entered, or
  outdoors again): what nothing has registered since leaves, and the views and the caster feed bring back what is there.
  Within a space an instance is dropped when a node above it is hidden, or when it hangs off the distant-land root while
  the player is indoors. It runs when an instance has just lost its views and every
  64th frame after (every eighth in the 240 frames after a change of space; every eighth always cost 0.3 ms at a city view). The caster feed treats the distant-land root the same way.
- **Seen (2026-12-26, 3840 x 2160, Monsignor Plaza):** black areas in the flashlight's beam at five views before, none
  after.
- The log counts both cases ("ray view: left as hidden by a node above ...").

#### Clear triangles of cut-outs left out (`F4RHI_CUTOUT_CULL`, on)

- A triangle whose three corners' vertex alpha all lie under the alpha test's threshold can never stop a ray, but every
  ray that met one ran the cut-out test. Such triangles are folded to points before the mesh's structure is built: about
  50,700 of the 698,000 triangles of meshes with vertex alpha at one city view. The lamp pass also skips the texture read where the corners alone decide.

#### The view-projection reading (no switch, commit `376245c2`)

- **Problem:** a shadow the size of the street that came and went when the camera looked exactly along a world axis.
- **Cause:** `ClipToWorld` decided on every call whether the game's view-projection matrix was stored as is or
  transposed, by testing which reading sends the screen centre along the view direction. With the camera exactly
  along an axis at pitch 0, both readings agree to seven digits and the wrong one won on most frames, so every traced
  pass started its rays from wrong places.
- **Fix:** the reading is kept once one frame has told the two apart. After it: 60 of 60 pictures lit and steady.
  Twenty-two launches went into finding it; ruled out on the way were the sun direction, large instances entering and
  leaving, cut-outs, skinned instances and the moved instances above.

#### Distant LOD as shadow casters (`F4RHI_LODCASTERS=1`, `F4RHI_LODCASTERS_TREES=1`)

- **Problem:** beyond the loaded cells only the game's low-detail stand-in blocks exist, and the scene refused them,
  so distant buildings were flat lit.
- **What:** each shown object-LOD shape within 24,000 units gets one structure and one instance with a mask that
  only sun shadow rays meet (indirect and reflection rays never see a stand-in). Only the index ranges of segments
  the game currently shows are built, so a stand-in and the real model never both cast.
- **A cost found in the game:** as first delivered it added 2.3 ms a frame, all CPU, from three `VirtualQuery`
  probes guarding reads of game memory. They were removed; the reads stay inside structured exception handling.
- **Result (2026-12-25, 3840 x 2160):** far blocks shade the ground and each other; 13 shapes, 121,768 triangles,
  7.2 MB; route 133.3 against 132.7 presents a second.
- **Trees:** distant trees are alpha-tested cards baked into the same blocks, which first cast as solid sheets.
  `F4RHI_LODCASTERS_TREES=1` cuts them out with a copy of the LOD atlas (16 MB). No cost at Sanctuary (7.39 against
  7.39 ms).
- **Tried and not adopted:** value 2 (terrain LOD too: shows nothing more); `F4RHI_LODDIST=1.5` (the game's LOD
  switch distances pushed out through `F4RHI_LodDistances` from 0x1407c7070: +0.05 to +0.10 ms, no visible gain).

- **How far (`F4RHI_LODCASTERS_RANGE`, live, the row "Distant shadows").** Off, 350 m (24,000 units, the default), 700 m, 1400 m or Maximum. Until 2026-12-31 the distance was
  measured to a bound that is not one: for these shapes the game keeps the block's corner with a radius of 4, 8 or 16 units, so a block that begins 7,500 units away
  counted as 31,700 and most trees and houses just past the loaded cells cast nothing at 24,000. It is now measured to the mesh's own bound. When the triangle bound is
  reached the nearest shapes come first (before: the first found). Seen in the game on a saved game by the quarry north-east of Concord, sun at 8:00 (each shape is a block of
  several cells' houses or trees):

  | Distance | Shapes in the scene | of them trees | Memory | Frame |
  |---|---|---|---|---|
  | Off | 0 | 0 | 0 | 7.65 ms |
  | 350 m | 31 | 16 | 16 MB | 7.69 ms |
  | 700 m | 83 | 41 | 43 MB | 7.74 ms |
  | Maximum | 190 (26 past the triangle bound) | 95 | 89 MB | 7.78 ms |

#### Structure pool, build rate, read batching

See [3.12](#312-performance-hitches-and-loading): these are hitch fixes to the scene's upkeep.

### 3.4 Sun shadows

**State: in the play configuration** (`F4RHI_SHADOWS=1`, `F4RHI_SOFTSHADOWS=1`, `F4RHI_SUNCASCADES=95`). Checks
**R4**, **R6**, **P5**; documents `rt_next.md`, `rt_scale.md`, `main_thread_cost.md` section 9.

#### The traced mask

- **What:** `DrawWorld::DeferredLightsImpl` 0x1428529b0 draws the sun with its unshadowed technique and calls
  `F4RHI_SunShadows`, which multiplies a traced visibility mask into the game's diffuse and specular light targets
  before ambient light is added, so everything downstream (composite, tone mapping, anti-aliasing) is unchanged.
- **Soft shadows:** one ray a pixel into the sun's disc (0.27 degrees), blue noise, started along the surface normal
  (`rhi/rt/rt_shadow.hlsl`). Penumbrae widen with distance from the caster. Surfaces facing away from the sun trace
  from their sunward side so the game's back-light on leaves survives.
- **Denoising:** under Ray Reconstruction (the play configuration) the raw one-sample trace is handed over. Without
  it, the project's own denoiser runs: temporal reprojection with the game's motion vectors, a neighbourhood clamp,
  then a variance-steered a-trous filter (`rhi/rt/rt_denoise.hlsl`).
- **Under a render scale:** bump-mapped normals change with sub-pixel jitter, which broke the denoiser's normal test
  (frame-to-frame change 0.0702 against 0.0062 without jitter). Fixed by taking normals from depth for the test and
  a 3 x 3 history search (0.0046). Passes are dispatched over the rendered rectangle only.
- **First measurement (2026-12-23, 2560 x 1440):** 93 % of pixels within 12 of 255 of the game's shadow-mapped frame.

#### Leaving the game's cascades out (`F4RHI_SUNCASCADES`)

- **Problem:** with traced sun shadows on, the game still accumulated and drew every shadow cascade and the result
  went unused. At Faneuil Hall the cascades' draws were 22 % of main-thread samples and their accumulation 25 %.
  Ray-traced shadows with the cascades still drawn cost 26.2 ms against 17.4 ms for the game's own shadows.
- **What:** `DeferredLightsImpl` asks the DLL once a frame for a plan, a bit mask:

  | Bit | Meaning |
  |---|---|
  | 1 | Cascades are not drawn |
  | 2 | Not accumulated either |
  | 4 | The sun's god-ray volume may go |
  | 8 | Accumulated every fourth frame all the same (keeps the ray scene fed without the caster feed) |
  | 16 | The answer also stands on frames with focused shadow lights (an actor close by) |
  | 64 | Never accumulated while the caster feed runs |

- **Why 95:** plan 7 (bits 1, 2, 4) loses every off-screen caster. Plan 15 keeps the scene fed but has one slow frame
  in four. Plan 95 (all of the above, with the caster feed of [3.3](#33-the-ray-tracing-scene)) is the only one with
  a 1 % low under 10 ms.
- **Measured (P5, 2026-12-24, 2560 x 1440, Faneuil Hall, average / 1 % low):**

  | Configuration | 17:00 | Noon |
  |---|---|---|
  | The game's own shadow maps | 17.42 / 20.34 ms | 9.05 / 9.90 ms |
  | Ray-traced, cascades still drawn (plan 0) | 26.16 / 29.38 | 12.96 / 14.71 |
  | Plan 15 | 10.04 / 19.93 | 7.34 / 11.33 |
  | **Plan 95 with the caster feed** | **8.01 / 9.57** | **7.87 / 10.09** |

  Draws a frame fall from 25,176 to 1,281 at 17:00.
- **Consequence:** the game's sun shafts are extruded from the cascades and go with them; they are replaced by
  traced shafts ([3.8](#38-god-rays)).

#### The tiled-lighting hold (no switch needed; `F4RHI_TILEDHOLD`, default on; commit `76fd53a7`)

- **Problem:** "washed out, then normal after moving". By camera facing, the picture at Faneuil Hall went flat and
  bluish (mean brightness 47 to 50 of 255 at facing 76 to 84 degrees, 85 to 88 at facing 85 to 90).
- **Cause:** the game has a tiled compute path that shades ambient and unshadowed lights itself when enough lights
  are in view. The DLL cleared its per-frame flag, but the game's light culling set it again later in the frame, and
  that path bypassed the traced indirect light and lamp shadows.
- **Fix:** the game's setting is held at 0. Every earlier picture with many lights in view is void.

#### First-person body shadow (abandoned)

`F4RHI_PLAYERSHADOW` made the hidden third-person body cast a traced shadow in first person. In play it did
not show the right animation in first person, and it was undone. It is off by default, has
no menu row, and the code is kept in `rhi/sun/casters.inl`.

### 3.5 Indirect light (GI)

**State: one-bounce pass in the play configuration** (`F4RHI_GI=1`); ReSTIR GI, the radiance cache, half-grid GI
under Ray Reconstruction and NRD are **built, switched off**. Checks **R10**, **R6**; documents `rt_next.md`,
`rt_restir_gi.md`, `rt_bounces.md`, `rt_nrd.md`, `rt_transmission.md`.

#### The one-bounce pass

- **What:** one cosine-weighted ray per traced pixel (`rhi/rt/rt_gi.hlsl`). At the hit the pass computes:
  - the surface colour, from a 256 x 256 table holding the mean colour of each diffuse texture;
  - the surface's own glow, from the game's material;
  - sunlight, through a shadow ray;
  - one local light, drawn by weight from a grid of the game's lights, with one shadow ray;
  - further bounces from last frame's indirect light where the hit was on screen.

  A miss returns the game's directional ambient, so open ground equals the original.
- **How it enters the picture:** through `F4RHI_Ambient`, called from `DeferredLightsImpl`. The traced light replaces
  the game's ambient term in the diffuse target; ambient specular is scaled to match.
- **Resolution:** half the rendered resolution with the project's own denoiser; under Ray Reconstruction every pixel
  is traced and handed over raw.
- **Measured (2026-12-24, 2560 x 1440, own denoiser):** Diamond City at noon 6.35 ms off against 8.88 on; Faneuil
  Hall 9.31 against 12.99; interiors unchanged at the display cap. The change is small and plausible: the sides of
  buildings away from the sun and ground under overhangs darker, warm light beside a sunlit floor.
- **Measured at 3840 x 2160 (2026-12-25, GPU time of the trace under Ray Reconstruction):** 1.08 ms on the route,
  2.7 ms in the Concord museum. There is no clean with/without frame-time row at 3840 x 2160.

#### More bounces indoors (`F4RHI_GI_INDOORS`; built, off, a live menu row)

- **What:** the radiance cache of the table below, used in interiors only and only when asked. 0 "One" is the pass
  above. 1 "Many" adds the light of further bounces on top of the ambient share a hit gets anyway. 2 "Many, brighter"
  takes the full ambient share and doubles the cache's light (`F4RHI_GI_INDOORS_BRIGHT`).
- **Why it adds:** further bounces in place of the ambient share are truer and made unlit rooms darker (mean 10.1 to
  1.7 of 255 in one dark view), the opposite of what was asked for.
- **Measured (2026-12-26, 3840 x 2160, Monsignor Plaza, one launch):** frame 6.5 to 6.9 ms from "One" to "Many"; with
  the flashlight on 7.0 to 7.4. Mean brightness One / Many / Many, brighter: 16.2 / 19 / 35.5 and 10.1 / 12.7 / 28.5.
- **State:** off by default; the darker look was preferred. The cache is emptied on entering another interior. It
  takes 24 MB whenever indirect light is on.

#### One ray query for all rays of a shader (`RT_ONE_QUERY`)

- **By** StarMrGamer (pull request 4).
- **Problem:** the trace functions of `rt_common.hlsli` are inlined at every call, so the indirect trace held 13 `RayQuery` objects although its
  rays never overlap. Mesa's Vulkan driver for AMD gives each query a stack of its own.
- **What:** with `RT_ONE_QUERY` they share one. The builds define it for the eight shaders that trace (`rhi/rt/one_query.ps1`): the indirect trace,
  sun shadows, lamps, both reflection traces, ReSTIR's two and the radiance cache. "First hit is enough" is a flag of the trace now, not of the type.
- **Measured by the author** (RX 7800 XT, Linux, Proton, 2560 x 1440 with FSR 4 Quality, version 1.2, mean of two runs): indirect trace 8.0 to 2.5 ms
  in Boston, 8.2 to 2.6 in Sanctuary, 15.7 to 5.5 in Mass Fusion; the frame 18.4 to 13.0, 17.9 to 12.1 and 27.9 to 16.0 ms.
- **Measured here** (RTX 5090): every ray pass of `rt_test` within 1 % at 2560 x 1440 in 3840 x 2160 (two runs each); 51 of 51 test pictures the same
  byte for byte. On the walk through Boston: indirect trace 1.277 and 1.278 ms, frame 7.94 and 7.92 ms (one lap each).

#### Our own light filter in half the time (pull requests 24, 27, 28, 29 and 30 by StarMrGamer)

For everybody who plays without Ray Reconstruction: AMD, Intel, and NVIDIA with it switched off. Under Ray Reconstruction this filter does not run and none of
the shaders that do have changed; only the sun's rays of the third row are saved there too.

| What | Change | From |
|---|---|---|
| Sun's shadows | The pixels around are read once for a group (`temporal_sun`), and fully lit or fully dark pixels are passed through (`F4RHI_RTSKIPFLAT`, now 1) | 24 |
| Bounced light and lamps | The filter's wider rounds take 3 x 3 taps in place of 5 x 5 | 30 |
| Rooms whose sun is black | No sun shadows are traced there (`F4RHI_RTSUNSKIP`, 1) | 29 |
| Lamps | What the lamps' pass kept from before a break is not used again after it | 28 |
| `F4RHI_GI_CHECKER=1` | Half the rays for the bounced light, off by default: it settles on the same picture, but changes about twice as much from frame to frame | 27 |

All light passes together, `rt_test -time`, the interior with 64 lamps:

| Card | Before | Now | With half the rays |
|---|---|---|---|
| RTX 5090, 2560 x 1440 in 3840 x 2160 | 1.34 ms | 0.74 ms | 0.71 ms |
| Radeon graphics of a Ryzen 7 9800X3D, 960 x 540 | 26.1 ms | 15.2 ms | 13.3 ms |

Against the 256-ray reference: shadows 0.0003 off (0.0006 before), bounced light 0.0331 (the same) once settled and 0.0369 (0.0360) after eight frames.
Two parts were rebuilt on the way in: the shared reads made the bounced light's step slower on both cards, so only the sun has them; and the half-rays code
made the plain trace a fifth slower on the RTX 5090, so it is a shader of its own.

In the game (RTX 5090, 3840 x 2160, FSR Quality, 1.4.4 against this, standing still; milliseconds a frame):

| Place | The three filters | All our passes | Frame |
|---|---|---|---|
| Museum of Freedom | 1.57 -> 0.87 | 4.94 -> 4.22 | 7.32 -> 6.55 |
| Dugout Inn (black sun) | 1.56 -> 0.63 | 3.48 -> 2.32 | 6.35, held by the frame limit |
| Faneuil Hall, 10:00, clear | 1.55 -> 0.84 | 4.25 -> 3.55 | 6.72 -> 6.36 (the limit is 6.35) |

The pictures are the same but for the fires' flicker and the dust in the air. With half the rays the trace at Faneuil Hall goes from 0.43 to 0.32 ms. **Not seen in the game on a
Radeon yet.**

#### What has just come into view (`F4RHI_GI_YOUNG`, 12; our own filter only)

- **Problem** (issue 37): bright dots in dark rooms where a surface has just come into view, at the edge of the picture in a turn or from behind a door. Such a
  pixel has no past, so the filter judges it by the spread of the 25 around it. Where little light gets in, most of the first rays find none, and 25 that found
  none have no spread: the filter took the pixel for certainly black and kept it apart from the few that had found a lamp. Those few stayed as dots.
- **What:** for its first 12 frames a pixel also looks at 16 further out, up to 13 pixels away, and its spread counts 64 times. Brightness then stops
  nothing at first, only the surfaces do. 0 switches it off; it can be changed while the game runs. ReSTIR (not in the menus) does it for 8 frames.
- **Measured** (`rt_test -young`, RTX 5090, 1920 x 1080, against the settled picture; the first frame's error):

| Room | Before | Now |
|---|---|---|
| A lamp behind a door | 0.543 | 0.254 |
| Daylight through an opening | 0.516 | 0.236 |
| A lit room | 0.093 | 0.047 |

  The grain goes from 0.243 to 0.062. Once settled, both are the same within 2 %. The filter takes 0.43 ms with and without it while everything has been seen (2560 x 1440), and
  0.46 ms in a frame in which everything is new.
- **In the game** (RTX 5090, FSR Quality, 3840 x 2160): no side effects in the Museum of Freedom, the Dugout Inn, the Speakeasy and at Faneuil Hall. The dots themselves do not show in those
  well-lit places either way. Not seen on a Radeon yet.

#### The game's extra light on characters (`F4RHI_CHARLIGHT`; 0 in the play configuration, the live menu row "NPC self-lighting"; pull request 32 by Westbrooke117)

- **Problem:** people seem to glow in dark rooms. `DrawWorld::DeferredLightsImpl` 0x1428529b0 adds one more light over the whole screen where
  the stencil marks an actor (`DFLight` technique 0x4000000, "character light", console `cl`): a rim from fixed directions, with no shadow. Its colour is
  the ambient light's brought to length 1, and its strength never falls below a fixed floor, so the darker the room the more it stands out.
- **What:** at 0 the game's own switch for it (0x146721bd0, what `cl off` clears) is held off and the game leaves the pass out, with ray
  tracing on or off. No shader, no hook and no change to the shader package. At 1 the game's light is as it was.
- **Offline** (the game's own shader drawn through `f4rhi.dll` over a room lit as the game lights it without ray tracing, with the ambient
  colours of real interiors): it made the light on an actor 5.0 times as much with the lamp out, 2.1 times by a lamp, 1.1 times in the sun.
- **To know:** the rim is gone in bright places too. The console's `cl on` has no effect while the option is 0, and `cl off`
  (some players have it in `sStartingConsoleCommand`) none while it is set to 1.

#### Tried and left out

| What | Result | Why it is out |
|---|---|---|
| `F4RHI_GI=restir` (ReSTIR GI: reservoirs at half resolution, temporal and spatial reuse) | Offline error about half the old pass's in lit interiors (for example 0.016 against 0.036) | Under Ray Reconstruction: dark mottled blotches while standing still, because its half-grid result reaches the model after one upsample only. Not offered in the menu |
| `F4RHI_GI_BOUNCES` / `F4RHI_GI_CACHE` (a world-space radiance cache: a spatial hash of cells at surfaces) | Offline: worth 8 to 16 bounces at +0.11 to +0.34 ms; an anchor visibility ray stops leaks through thin walls | Everywhere: in the game about 0.8 ms dearer, and measured unable to replace removed fill lights. Now offered for interiors only (above) ([3.6](#36-lamp-shadows-fill-lights-and-other-local-lights)) |
| `F4RHI_RR_GIHALF=1` (GI on a half grid under Ray Reconstruction) | Museum 10.0 to 8.1 ms | Bright specks on dark indoor surfaces |
| `F4RHI_RR_GIHALF=2` (the same with an outlier clamp) | The largest saving found that night: route 132.7 to 143.9 presents a second | Specks still show in the museum at full size |
| `F4RHI_GI_EMISSIVE=16` (glowing surfaces lit 16 times stronger at hits) | Mass Fusion hall brighter at no cost | The first-person arm turns red from the weapon's glowing tubes |
| `F4RHI_GI_LIT=1` (last frame's lit picture at on-screen hits) | No visible difference | Nothing seen from it |
| `F4RHI_RTDENOISE=nrd` (NVIDIA NRD: SIGMA for the sun, ReLAX for GI; `rhi/build.ps1 -Nrd`) | Offline at 3840 x 2160: SIGMA 0.4 to 0.7 ms against 1.6 to 2.6 ms for the own shadow denoiser, with no ghost behind a moved occluder | Never run in the game; Ray Reconstruction was chosen instead |
| `F4RHI_RTTRANSMIT` (leaves and thin sheets let part of the light through) | 25 offline checks pass | Never run in the game |
| `F4RHI_RTGLASS=1` (blended glass tints shadow rays) | Runs in the game without fault | No window with the sun behind it was in a test view |
| `F4RHI_AO=1` (ray-traced ambient occlusion, the first lighting feature built) | 2026-12-23: about 2 ms more outdoors at 2560 x 1440 | Superseded by GI, which stands in for it |

### 3.6 Lamp shadows, fill lights and other local lights

**State: lamp pass in the play configuration** (`F4RHI_LIGHTSHADOWS=1`, `F4RHI_LIGHTFILL=2`,
`F4RHI_LIGHTFILL_SCALE=0.5`, `F4RHI_LIGHTSHADOWS_SHADE=40`). The Pip-Boy light with shadows is in it
too (`F4RHI_PIPBOYLIGHT_MODE=1`). Emissive lights are **built, switched off**. Check **R11**; documents `rt_lights.md`, `rt_emissive.md`, `rt_pipboy.md`.

#### The lamp pass

- **Problem:** in the original most lamps cast no shadow at all; a few have a shadow map.
- **What:** with the switch on the game no longer draws its local lights (point, hemisphere, spot, box). The DLL
  lights every pixel from all of them in one pass, with the game's own lamp maths, and shadows that light with one
  ray a pixel. Every lamp casts a shadow.
- **How, game side:** `DrawWorld::DeferredLightsImpl` 0x1428529b0 calls `F4RHI_LightShadows` at three stages: before
  its light loop (the plan), per light (taken or declined), and after the loops (the pass runs and adds its result to
  the game's diffuse and specular light targets). A declined light is drawn by the game as always, so none is lost.
  Declined: lights with a projected texture, more than 1,000 lights a frame, lights beyond 8,000 units.
- **How, the pass (`rhi/rt/rt_lights.hlsl`):**
  - The lights go into a grid over the view.
  - For each pixel the exact unshadowed diffuse and specular are summed over the lights of its cell (up to 32 by
    default, at most 128).
  - One light is picked in proportion to its contribution and gets one shadow ray.
  - The ray yields the *share* of unshadowed light that arrives. Only that share is noisy; the unshadowed part
    carries falloff, cones, highlights and normal-map detail exactly.
- **Denoising:** under Ray Reconstruction the one-ray estimates are handed over raw. Without it: temporal
  accumulation and three a-trous steps at half resolution, then a bilateral resolve.
- **Lamps are points**, so shadow edges are hard. This is the intended visible change.
- **Faults found and fixed:**
  - *Arms and weapon black in first person:* the first version read the first-person projection from a field the
    game never writes. It is now read from the renderer's shadow state.
  - *Every light classed a fixture:* see below.
  - *Device loss standing in the Concord museum* (about 200 lamps): the light list and grid buffers were rewritten on
    the CPU while the GPU read them; a torn pair of grid offsets gave a per-light loop that never ended. Fixed by
    taking the buffers in turn from three sets and clamping every count in the shaders. After it: stands of 244, 244
    and 604 s clean, against losses after 20 and 52 s.
- **Measured:**
  - Offline, DLSS quality at 3840 x 2160, own denoiser: 0.85 / 1.30 / 1.33 ms for 20 / 200 / 1,000 lamps.
  - In the game at 3840 x 2160 under Ray Reconstruction: trace 1.06 ms in the museum, 0.57 ms in the Mass Fusion
    lobby.
  - Look against the game's own lamp shader with no occluder: 0.036 % difference.
- `F4RHI_LIGHTSHADOWS_MAPS` (default 0) can stop the game rendering the shadow maps the pass no longer needs; no
  in-game result is recorded for it.

#### Light classes and fill lights

- **Problem:** the game lights rooms with visible lamps and with *fill lights*: lights with no fixture that fake
  bounced light. Once every light casts a traced shadow, a fill throws shadows from nowhere. The engine has no "fill"
  mark.
- **What:** a classifier (`rhi/rt/rt_lightclass.h`) sorts each light into fixture, effect, fill or unknown from what
  the engine knows: whether its owner is an actor or projectile, whether its form has a model, flicker, lens flare
  or a shadow map, and whether a glowing shape of the traced scene lies near it. A bare light with none of those is a
  fill.
- **A bug worth recording:** the first in-game census classed every light a fixture, because the "projected texture"
  test read a pointer that is set on every light form. Until that was fixed, the fill switch did nothing.
- **Counts in the game (3840 x 2160):** fills are 10 of 23 lights in Valentine's office, 91 of 147 in the Vault 111
  cryo room, 174 of 199 in the Concord museum, 71 of 128 in Mass Fusion.
- **Modes (`F4RHI_LIGHTFILL`):** 0 as any light; 1 lit, not shadowed; 2 dimmed by `F4RHI_LIGHTFILL_SCALE`; 3
  removed (the built-in default); 4 shadowed softly.
- **Why "dimmed to a half" (2026-12-25, Ray Reconstruction and HDR on, 3840 x 2160):**

  | Mode | Valentine's office, mean of 255 | Mass Fusion hall, mean | Mass Fusion, pixels under 5 |
  |---|---|---|---|
  | 0 (as any light) | 71.2 | 38.8 | 8.6 % |
  | 2 at 0.5 | 57.8 | 33.2 | 11.0 % |
  | 2 at 0.25 | 49.2 | 28.2 | 15.9 % |
  | 3 (removed) | 33.9 | 20.9 | 39 % |

  With fills at full strength the room reads as lit from nowhere (in the office, 64 % of the local light on screen
  comes from 12 fills). With fills removed most of the room is black, and further GI bounces do not replace them
  (the near half of the office measures 12.2 with one bounce and 12.2 to 12.4 with two or all). Mode 2 was chosen
  at 0.5.
- **Bulb inside its shade (`F4RHI_LIGHTSHADOWS_SHADE`):** the game puts a light at the bulb, inside the lamp's mesh.
  A fixture found by a nearby glowing shape stops its rays past that shape, up to this many units (built-in 64; 40
  in play).

#### Emissive shapes as lights (`F4RHI_EMISSIVE_LIGHTS=1`; built, switched off)

- **What:** a glowing sign, screen or panel with no game light beside it becomes one to four lights in the lamp
  pass's list (`rhi/rt/rt_emissive.h`), at most 32 a frame.
- **In the game (2026-12-25, single launches):** Mass Fusion lobby: 32 lights made, a planter and a floor patch lit
  that were dark, +0.3 ms (8.27 against 7.95 ms). Valentine's office and Goodneighbor: no visible change, no cost.
- **Why off:** it works, there is little to see, and it costs 0.3 ms where it acts. Whether it stays off is open.

#### The Pip-Boy light (in the play configuration: shadows)

The row "Pip-Boy light" is at "Shadows" by default; "Game's own" and "Flashlight" can be chosen while playing.
The first version failed its first run in the game; the version in this tree is the rework (`rt_pipboy.md`, section 7).

- **Problem:** the player's own light (Pip-Boy or power-armour headlamp, created by
  `PlayerCharacter::ShowPipboyLight` 0x140eb9410) casts no shadow in the game. Every such light form has a projected
  texture, so the lamp pass declined it.
- **What:** `F4RHI_PIPBOYLIGHT_MODE` (a live options row): 0 the game's own; 1 the light is taken by the lamp pass
  and casts shadows; 2 a flashlight (a cone ahead: full inside 22 degrees, edge at 35, reach doubled). Needs lamp
  shadows. No game source is changed.
- **How:** in first person the light sits at a fixed offset from the camera instead of the animated arm, so shadows
  do not sway. The player's own instances carry a mask bit this light's rays leave out. A light within 50 units of
  the eye counts as first person. Taking the light loses its projected pattern.
- **Why it was reworked:** the first version lit the first-person hand and weapon from the new place 12.8 units from
  the eye, which turned them white, and added about 0.2 ms to the lamp pass. Now those pixels are lit by the light
  where and as the game has it (`F4RHI_PIPBOYLIGHT_FP=1`), every other pixel from the pass's place, and the player's
  rigid pieces (weapon, armour) are marked when the scene is built on worker threads, which the first version missed.
- **Offline:** 25 of 25 checks of the lamp test's Pip-Boy part pass.
- **In the game** (2026-12-25, 3840 x 2160, play configuration, Mass Fusion lobby, one launch a row, light off then on):

  | Light | Frame | Lamp trace | Seen |
  |---|---|---|---|
  | Power-armour headlamp, shadows | 7.95 to 8.14 ms | 0.60 to 0.67 ms | Hand and weapon as the game lights them; third person good |
  | Round light, shadows (test switch) | 7.95 to 8.26 ms | 0.60 to 0.80 ms | Steady; first-person hand bright white |
  | Flashlight (test switch) | 7.96 to 8.35 ms | 0.60 to 0.87 ms | Steady; clean cone, floor lit at the feet; first-person hand bright white |

  The test character wears power armour, so the last two rows treat its headlamp as the Pip-Boy's light
  (`F4RHI_PIPBOYLIGHT_TEST=sphere`). That puts the light at the helmet and not at the wrist, which may be why the hand
  is white.
- **Its size** (`F4RHI_PIPBOYLIGHT_WIDTH`, the live row "Flashlight size (%)", 25 to 250): the circle on a wall grows by that much, its brightness
  stays. Its cost is the same at every size (Mass Fusion lobby, 3840 x 2160, DLSS Balanced, RTX 5090: lamp trace 0.744 ms at 25, 0.748 at 100,
  0.758 at 250; 0.437 with the light off).
- **Its glow** (`F4RHI_PIPBOYLIGHT_SPILL`, 0.005 since 1.4.5, 0.06 before): a dim light over everything ahead, there so that the
  floor at the feet is not black. With the flashlight's fourfold strength 0.06 was a quarter of the whole Pip-Boy light on every wall nearby: in a
  dark corridor of the Dugout Inn the sides of the picture went from 19 (light off) to 82 of 255. With 0.005 it
  is 26, and in the Mass Fusion lobby 15.8 against 15.5 with the light off (48.9 before). At exactly 0 the surroundings get darker than with the light
  off (13.7 and 11.8), because the exposure follows the beam.
- **Not seen:** the size with a real power armour headlamp (the log shows its cone handed over at 54 degrees for 200, 35 for 100). A mining helmet put on by
  a console command lights nothing ahead in any mode, the game's own included: its lamp points 135 degrees off the view on such a character.
- **Open:** the hand under the real light (`F4RHI_PIPBOYLIGHT_FP=0` gives it none of the light); whether the lost
  pattern matters; the flashlight's strength; the round light's cost, above the 0.1 ms aimed at.

### 3.7 Reflections

**State: the metal profile (`F4RHI_RTREFLECT=metal`) is the one to use; off by default, a choice of the row "Reflections" (Off / Lite /
Metal).** The rest of this section is the way there. The lite profile was built, adopted into
the play configuration and then taken out again because of a speck pattern on dark metal (see "Shelved" below). All
of it stays in the code. The full profile and water are **built, switched off**. Check **R12**; document `rt_reflections.md` (last section).

#### The metal profile (`F4RHI_RTREFLECT=metal`, needs `F4RHI_METAL=1`)

- **What:** surfaces whose material is metal, as whole parts, get reflection rays, one for every pixel. The raw rays go to Ray Reconstruction
  with the distance each went; the pass has no filter or history of its own. Without Ray Reconstruction (since 1.4) the pass's own filter cleans them.
- **Why it works where lite did not:** lite handed over one filtered ray for 16 pixels. Ray Reconstruction keeps spots of that size as detail,
  which was the blinking pattern on dark metal.
- **How many rays** (`F4RHI_RTREFLECT_RAYS` = 4 / 2 / 1, live, menu row "Metal reflection rays"): one pixel in 4, in 2, or every one (default since 28 Dec 2026: fewer left fine dark grain on bright metal), which is steadiest
  while the view turns. At 1 in 4 a lone bright ray is held to twice its brightest neighbour (`F4RHI_RTREFLECT_LIMIT`).
- **In the game (2026-12-28, 3840 x 2160, HDR, every play feature on, DLSS balanced):** every pixel +1.06 ms in the Mass Fusion lobby, +0.89 ms in ArcJet, +0.27 ms at the
  Red Rocket station; 1 in 2 +0.74 ms, 1 in 4 +0.55 ms (lobby). Flicker standing 0.004 % against 0.192 % with lite's arrangement. `rt_reflections.md` section 9.

#### The full profile (`F4RHI_RTREFLECT=1`; built, not offered since 1.4: the value counts as `metal`)

- **What:** `rhi/rt/rt_reflect.hlsl`. For pixels with gloss of 0.3 or more: one GGX-distributed ray per 2 x 2
  pixels. A hit the camera can see takes last frame's lit picture; any other hit is lit by the pass; a miss takes
  the sky. Temporal history, a-trous filtering sized by the lobe, bilateral upsampling. The result is added to the
  specular light target and the game's cube-map term is faded by the share taken over.
- **Offline (3840 x 2160 targets, DLSS quality):** 0.23 to 0.65 ms.
- **Why not used:** it was never tuned in the game, it changes surfaces the game leaves matt, and it hands Ray
  Reconstruction half-resolution rays, so it is noisy. 1.3 offered it as "On".

#### The lite profile

- **Asked for as:** a simple, cheap specular reflection on surfaces like metal.
- **What:** the same pass with other defaults:
  - only materials the game already gave a cube map, with gloss of 0.40 or more;
  - one ray per 4 x 4 pixels, rays 4,096 units long;
  - a miss leaves the game's cube map in place;
  - the pass keeps its own accumulation and filter even under Ray Reconstruction.
- **Why its own filter under Ray Reconstruction:** an offline test fed a stand-in reflection term to the real model
  five ways. Noise shared by one pixel or by 2 x 2 pixels is removed (frame-to-frame change 0.04 to 0.06 grey
  levels); noise shared by 4 x 4 pixels is passed through as flicker (7.6 to 8.2). One ray per 16 pixels must
  therefore be filtered before the model sees it.
- **In the game (2026-12-25, 3840 x 2160, every play feature on, DLSS quality):** GPU time 0.19 ms on the Faneuil
  street, 0.26 to 0.33 ms in the Mass Fusion lobby; whole frame +0.3 to +0.55 ms standing; route 129.5 against 133.3
  presents a second. Dark metal walls and pipes indoors take a clean soft sheen; outdoors the difference is hard to
  find. Adopted at that point; shelved later the same day (below).
- **Rejected:** one ray per 2 x 2 handed raw to Ray Reconstruction: no cheaper and less steady.

#### Shelved: specks on dark metal (`F4RHI_RTREFLECT_STEADY`, `F4RHI_RTREFLECT_SOFTGATE`; built, switched off)

- **Report:** with lite on, dark metal in the Mass Fusion lobby looked speckled on an HDR display at DLSS balanced;
  with reflections off the same view was steady.
- **What was found** (Mass Fusion arrival view, 3840 x 2160, DLSS balanced, Ray Reconstruction):
  1. **The per-pixel gloss gate.** Whether a pixel is traced is decided by its own gloss (0.40 in lite). On
     chipped-paint metal the mask flips chip by chip: a **static** pattern of lit chips and dark flecks. A measure of
     change between frames does not count it.
  2. **History refused on a lobe-width change.** The temporal pass drops last frame's pixel when its GGX alpha
     differs by more than 25 %. The pixel a 4 x 4 block is traced from moves with the projection jitter, and on a
     chipped mask so does alpha: those pixels restart from one ray every few frames and blink. The colour clamp does
     the same on a camera that stands still.
  3. **One-ray noise in a dark room.** A hit the camera does not see is lit with one randomly drawn lamp and one sun
     sample; in a room of 128 lamps one ray in many returns a very bright value among dark neighbours, and the filter
     spreads it into a soft dot that lives as long as the history.
- **Switches left in the code, both default off:**
  - `F4RHI_RTREFLECT_SOFTGATE=1`: the resolve gates by the gloss filtered over the surface around the pixel and
    fades the term with the weight found. Resolve 0.047 to 0.083 ms.
  - `F4RHI_RTREFLECT_STEADY=1`: a one-ray sample is at most twice the brightest of its eight neighbours; history is
    kept across a lobe-width change; with nothing moving the colour clamp is wider and does not shorten the history.
    No measurable cost.
  - `F4RHI_RTREFLECT_HISTORY` now goes up to 128; 64 alone changed nothing (the history was being refused, not too
    short).
- **Measured** (twelve pictures standing; share of blurred dark pixels changing by more than 2 grey levels from one
  picture to the next, right wall): reflections off 0.16 %; lite as played 2.14 %; lite with both switches 0.22 %;
  the same at one ray per 2 x 2 pixels 0.08 %.
- **Result:** the blinking is gone by these numbers, and the picture was still rejected by eye: what remains is the
  static pattern of item 1, a sheen broken into soft patches that follow the paint chips. Reflections were taken out
  of the play configuration; frame time on the route fell by the cost of the pass ([1.2](#12-headline-results)).
- **Not tried:**
  - a decision per surface instead of per pixel (trace a material when most of it is glossy and give its chips a
    rough lobe, or do not trace chipped-paint materials at all);
  - lighting hits the camera does not see without a stochastic shadow ray (ambient and indirect light only, or the
    cube map);
  - one ray a pixel with the two switches.

#### Ground left to the cube map (no switch needed; commit `b69d4e79`)

- **Report:** black, colourless spots on the ground: fine from a distance, black shapes up close.
- **Likely causes, ranked from the code and offline tests:** the traced term on cube-mapped ground (puddles, wet
  cracks) is several times darker than the sunlit cube term it replaces; non-number ray colours spreading through the
  filter; contact shadows self-shadowing bump-mapped ground at a low angle.
- **What changed:**
  - With lite, ground is not traced and keeps its cube map. Ground is told from object tops by four short probe rays
    around an up-facing pixel: two or more landing on up-facing surface at the same height means ground. Car roofs,
    tables and machine tops are still traced. (`F4RHI_RTREFLECT_GROUND=1` gives the earlier behaviour.)
  - A hit in the reflector's own plane counts as a miss.
  - Non-number ray colours and history are dropped.
  - The contact-shadow march takes its slope allowance from the depth buffer as well as the normal.
- **In the game (DLSS balanced, nine launches):** no black shapes and no measurable cost. The shapes seen while playing
  were never reproduced in a test picture, so whether they are gone is not confirmed.

#### Open and rejected

- **Rusty car wrecks are not reflective.** Their bodies stay untraced at the default gloss gate, at a gate of 0.3,
  and with the cube-map condition removed; those settings only add walls, slab edges and speckles on ground debris.
  A rule for vehicle bodies is needed, not a lower gate.
- **Two lines of the offline reflection test fail on the saved build.** A change that fixes both made a third line
  fail in the lite run; it was merged and reverted the same hour and has not been run in the game.
- **Water (`F4RHI_RTREFLECT_WATER=1`):** one mirror ray per 4 x 4 pixels on water surfaces. In the game the far
  bank mirrors correctly at no cost, but objects standing in front of the water leave blocky dark smears. Not
  adopted.

### 3.8 God rays

**State: in the play configuration** (`F4RHI_GODRAYS=1`, `F4RHI_GODRAYS_SCALE=20`, `_PACK=1`, `_WARM=1`, `_DARK=1`,
`_STRIDE=4`). Check **P5**, notes under **P10**; code `rhi/sun/godrays.inl`.

- **Problem:** the game's sun shafts come from an NVIDIA library that extrudes a volume from the shadow cascades'
  depth. With the cascades left out there is no volume.
- **What:** the DLL marches view rays through the ray scene: 8 samples a ray, each a visibility ray toward the sun,
  on a quarter of the pixels with a depth-aware filter; single scattering with the game's own medium and light
  values. `DeferredLightsImpl` hands over the parameters (`F4RHI_SunGodrays`); `DrawWorld::Render_PreUI`
  0x142857480 applies the result to the scene colour.
- **Rejected alternatives:** keeping one coarse cascade for the library (gives back most of the saving);
  rasterising sun-view depth from the DLL.
- **Strength:** at scale 20 the picture mean matched the game's own shafts in one view (Sanctuary toward a low sun,
  2560 x 1440: 119.4 against 120.2). One place, one weather.
- **Cost work (2026-12-25, 3840 x 2160, low-sun route, median GPU time of the pass):**

  | Step | What it does | Pass | Route |
  |---|---|---|---|
  | Baseline | | 1.92 ms | 109.7 presents a second, 9.23 ms average |
  | `_PACK=1` | The traced pixels, one in four, are packed side by side so ray queries run with full lanes. Same picture by construction (offline: 0 of 8,294,400 pixels differ) | | |
  | `_WARM=1` | The pass's pipeline and shader are made on their own threads (a 22.8 ms first frame gone) | | |
  | `_DARK=1` | A frame with no shaft light draws nothing | 0.50 ms | 127.1, 8.23 ms |
  | `_STRIDE=4` | One pixel in 16 traced, filter twice as wide | 0.20 ms | 134.9, 7.75 ms |

- **What stride 4 costs in looks:** nine hazy picture pairs were within 1.6 levels with no banding. Not yet seen: a
  hard shaft edge crossing haze.
- **Rejected:** `F4RHI_GODRAYS_OPAQUE=1` (cut-outs stop shaft rays like solids): saves 0.03 ms and darkens the air
  behind grass and bare tree crowns.
- **A scene that is not there yet (1.4):** in the first frames after loading the ray scene has no structure. The shafts traced all the same, into an empty
  address, and a Radeon RX 9070 XT stopped responding (device removed, 0x887a0006). An NVIDIA card gives back a miss. No pass traces before the scene has been
  built once. Two players with that card confirm it.
- **A compute shader on cards that are not NVIDIA's (1.4, `F4RHI_GODRAYS_CS`):** the shafts were the only rays traced from a pixel shader. The same code now runs as a
  compute shader there, as in our other passes; the picture is the same. NVIDIA cards keep the pixel shader.

#### Ground fog (`F4RHI_AIR`)

**State: in the play configuration at 0.25, live row "Ground fog" (0 to 3); the row "Fog and sunbeams" switches
between it ("Soft beams") and the clear air of version 1.0 ("Clear air").** The shaft trace also carries a height fog with the
thickness and colours of the current weather, drifting and lit by the sun only where the sun reaches it. Cost at most 0.03 ms a
frame by day at 3840 x 2160. Needs God rays. Details: `water.md`, "Ground fog".

#### Grass distance (`F4RHI_GRASS_FAR`)

**State: built, off by default, live row "Grass distance" (Game's own / Far / Farthest).** Code
`rhi/grass/far_grass.inl`.

- **Problem:** the game grows grass only on the 5 x 5 cells it has loaded, about 146 m in each direction. A longer fade distance
  alone changes nothing, because the loaded area is already full. Loading more cells would run their scripts, wake their
  characters and be written into saves.
- **What:** the grass of the whole map is recorded once into `f4rhi_grass.bin`. In play the DLL adds the recorded blades of the
  surrounding cells to the game's own grass batches. No cell is requested or loaded, so no script, character or save is involved.
  Far reaches three cells from the player's, Farthest four; the game's own grass reaches two.
- **Making the file in the game** (since 31 December 2026): options window (F10), page "Air and water", row "Grass file", button "Build". It asks once more, goes to the main menu,
  travels over the map by itself with a progress panel on the screen (percent, minutes left, Esc twice cancels) and comes back to the main menu; "Grass distance" then goes on if it was off. No key reaches the
  game meanwhile and no save is made. The new file is written beside the old one and replaces it only when it is whole. Code: `Job` in `rhi/grass/far_grass.inl`, the row and the panel in
  `rhi/options/options_window.inl`. State: built; row and panel tested without the game (`rhi/options/test`); one whole build in the game, started from the main menu (11 min, 4,550 cells, no save written); cancelling and a start from inside a save not tried in the game.
- **Making the file from outside:** `devtools/build_grass.ps1 -Folder <game folder>`, once; it serves every distance. Behind it,
  `F4RHI_GRASS_BUILD=x0,y0,x1,y1[,World]` walks the map in blocks of 5 x 5 cells and appends
  each block's blades. The playable Commonwealth with a margin is `-36,-36,33,28` (182 blocks, about 2.5 s each); the map's border is
  switched off in memory for the run, since it would send the player back. **Never save the game in such a run.** The file is made from
  the builder's own game data and must not be passed on. Without it the row does nothing.
- **Cost of Far**, 3840 x 2160, mean frame time, game's own against Far. One run, switched back and forth three times at each place:
  open country at ground level 7.60 / 7.65 ms, from a height 7.34 / 7.45 ms. A second run, once each: Faneuil Hall square 8.41 / 8.25
  and 8.33 / 8.40 ms, open country 7.60 / 7.74 and 7.42 / 7.47 ms. So nothing measurable in the city and 0.05 to 0.14 ms in the
  open. On the processor at most 0.03 ms a frame. Farthest was measured once only, 8.10 against 7.82 ms.
- **The file** for the Commonwealth: 4,550 cells, 6.9 million blades, 215 MB, recorded in about 10 minutes, no patch missed. It is
  mapped, not read into memory as a whole.
- **Looks:** in side-by-side pictures the difference was hard to find, because the added blades are over 146 m away. It is a choice for
  the player, not a default.
- **Limits:** the Commonwealth only; blades do not follow changes made to the land in play.

### 3.9 Contact shadows

**State: in the play configuration** (`F4RHI_CONTACTSHADOWS=1`). Check **R4**.

- **Problem:** shadow rays start a small distance off the surface to avoid self-intersection, so anything nearer
  than that offset casts nothing.
- **What:** a march of 8 steps through the depth buffer over the ray's start offset, in the sun's and the lamps'
  traces (`ContactShadow` in `rhi/rt/rt_common.hlsli`).
- **In the game (2026-12-25, 3840 x 2160, standing):** Faneuil Hall 8.44 against 8.46 ms, museum 9.94 against 9.98,
  Valentine's office 6.82 against 6.83.
- **Later correction:** on bump-mapped floor at a low angle the march wrongly darkened 0.52 % of lit pixels; it now
  also takes its slope allowance from the depth buffer (0 of 52,839 pixels).
- **Naming:** the options table labels a different switch, `F4RHI_AO` (ray-traced ambient occlusion, off), "Contact
  shadows". `F4RHI_CONTACTSHADOWS` has no options row. See [5.2](#52-known-faults).

### 3.10 DLSS, Ray Reconstruction, HDR, Reflex

**State: in the play configuration** (`F4RHI_DLSS=balanced`, `F4RHI_DLSS_RR=1`, `F4RHI_HDR=1`, `F4RHI_REFLEX=1`).
DLSS before post-processing, motion-vector corrections and frame generation are **built, switched off**. Checks
**D1** to **D5**, **HO1**, **F1** to **F9**; documents `dlss_hdr.md`, `dlss_rr.md`, `hdr_output.md`,
`motion_vectors.md`, `rt_scale.md`, `frame_generation.md`.

#### DLSS super resolution

- **Where it sits:** `ImageSpaceEffectTemporalAA::Render` 0x142874940 calls `F4RHI_DlssGame`. DLSS runs after the
  game's temporal anti-aliasing pass and writes over its output. Skipping the game's pass, or running DLSS in menus
  or loading screens, each crashed or stalled the game, so the game's pass still draws.
- **Render scale:** the engine has a dormant dynamic-resolution feature. All full-screen targets stay at output
  size and the scene is drawn into the top-left rectangle of size x ratio. The DLL holds the ratio for the chosen
  mode. The game never upscales that rectangle on PC, which is the root of every fault in
  [3.11](#311-menus-and-screens-under-a-render-scale).
- **Sizes at 3840 x 2160:** quality 2561 x 1440 (the game keeps ratios in steps of 1/1024); balanced 2227 x 1255;
  performance 1920 x 1080; `dlaa` at full size.
- **The 4K rewrite (commit `8698b73e`).** At 3840 x 2160 quality mode was found warbling around moving things
  and aliased. Four faults:
  1. Motion vectors are one per rendered pixel; DLSS had not been told so.
  2. The game's jitter sequence has 8 phases; upscaling wants 8 x (output/render)^2. `F4RHI_Jitter`, called from
     `BSGraphics::State::UpdateTemporalData` 0x141d22a10, substitutes a longer sequence (18 phases at quality).
  3. There was no texture mip bias. The layer now adds log2(render/output) to samplers.
     (Since 1.4.5 up to one level more for the world's textures: "Clearer pictures under an upscaler" below.)
  4. The render size: the ratio written is now the next 1/1024 step at or above the size DLSS asks for.

  History is also reset on camera cuts.
- **The upscaler's settings change while the game runs (1.4.5).** `F4RHI_DLSS` (off, the three modes, DLAA), `F4RHI_UPSCALER`, `F4RHI_DLSS_RR` and `F4RHI_FG`
  were read once at the start; they are live rows now, in our window, in Settings > Display, in play, in the pause menu and in the main menu. `UpscalerLive`
  (`f4rhi.cpp`) takes a change over a quarter of a second after the last one, so stepping through a row loads only what it stops at, from `F4RHI_Frame` on the
  game's main thread: the frame is drawn and not yet presented, and no list of ours is open. It waits for the card, gives back what is no longer used, starts
  what was not started yet (NGX once a run; Ray Reconstruction and frame generation at their first use), and has the render size and the mip bias read again.
  The layer writes all samplers anew for another mip bias (`Device::SetBias`). With the scale gone (off, DLAA) the game's own dynamic-resolution fields are put
  back as they were found (ratios 1, flags 1 0 1 1). Frame generation is really stopped: its thread ends, its memory is given back and the layer presents again.

  The longest frame of a switch, RTX 5090, 3840 x 2160:
  | switch | longest frame |
  | --- | --- |
  | DLSS mode (Ray Reconstruction on) | 38 to 46 ms |
  | Ray Reconstruction off / on | 122 ms / 71 ms |
  | frame generation on / off | 86 to 201 ms / 66 to 68 ms |
  | DLSS for the first time in a run that began with it off | about 2 s, once: NGX starts |

  Frame times after a switch are those of a run that began that way: Balanced 7.49 ms at the start and 7.57 ms after quality, performance, DLAA and off; off
  8.95 ms at the start and 8.94 ms after five switches. Our own light filters keep their textures once they were used (350 to 700 MB at 3840 x 2160, measured over 22 switches in a row, no growth with further switches) until the
  game ends, as they did for the numpad switch. Checked with HDR on and off, over a change of cell with frame generation on, FSR 3.1.6 and XeSS 2.0.2.

  Frame generation measured the time its own loading took as the game's pace and spaced its pictures by it for two seconds afterwards (60 frames in 2.6 s). A
  single frame three times as long as the pace is no longer counted, nor is the time a feature takes to be made: 60 frames in 0.7 s. This helps after every
  long frame, not only after a switch.
- **Clearer pictures under an upscaler (1.4.5).** Two live rows. "Texture sharpness (%)" (`F4RHI_TEX_DETAIL`): NVIDIA's programming guide (3.5)
  recommends a mip bias of log2(render/output) - 1; the layer had only the first part, the least sharp the guide allows. 100 adds the 1, on
  the anisotropic samplers, which the game reads the world's textures with; the samplers are written again and their tables started anew, so it works at
  once. "Sharpening (%)" (`F4RHI_SHARPEN`): the game's own anti-aliasing ended in a sharpening step, which was lost when the upscaler took its
  place; a contrast-adaptive one of our own now follows the upscaler, before the HUD is drawn, in both orders ("Upscale before effects" on or off).
  Measured at Faneuil Hall by day (3840 x 2160, RTX 5090, fixed weather, standing; fine detail = mean second difference between neighbouring pixels, 16 frames):
  | | fine detail | change from frame to frame | frame |
  | --- | --- | --- | --- |
  | DLSS Balanced, as before | 3.08 | 0.60 | 7.39 ms |
  | textures 100 | 3.65 | 0.71 | 7.44 ms |
  | sharpening 50 | 3.61 | 0.90 | 7.45 ms |
  | both | 4.48 | 0.84 | 7.46 ms |
  | DLSS Quality, as before | 3.01 | 0.60 | 8.89 ms |

  (Fires burn in the picture: part of the change is theirs.) The same place with HDR10 output and "Upscale before effects" on: fine detail 3.12 to 4.64 with
  both, 6.59 with sharpening at 100; median frame 7.84 to 8.03 ms.

  **More where the picture moves (`F4RHI_SHARPEN_MOVE`, percent, 100).** An upscaler takes a moving pixel from between those of its last frame, and leaves and
  twigs lose about a third of their fine detail by it. The sharpening therefore rises with a pixel's movement, up to double at half a pixel a frame (0.19 of a neighbour's
  share at most), from a map a quarter of the output's width and height made from the game's motion target. The map counts only while the camera moves (leaves in
  the wind and pixels nothing wrote a motion to stay as they are) and fades over a quarter of a second, the time the upscaler needs to find the detail again.
  Bushes and trees at the Red Rocket station, a sideways walk of 100 units a second, DLSS Balanced with Ray Reconstruction (model F), HDR order, fine detail of single frames:
  | | standing | walking |
  | --- | --- | --- |
  | sharpening 0 | 47.1 | 33.2 |
  | sharpening 50, the same everywhere | 60.3 | 41.7 |
  | 100 % more in motion (the default) | 59.8 | 52.3 |
  | 200 % more in motion | 59.5 | 54.5 |
  | DLSS Quality, the same everywhere | 63.9 | 46.2 |
  | DLSS Quality, 100 % more in motion | 63.8 | 57.4 |
  | Ray Reconstruction off, the same everywhere | 79.0 | 50.5 |

  Ray Reconstruction is not the cause: without it the walk costs as much (36 % against 31 %), and part of the higher figure is a dotted grain. Nor is the
  motion data: compared pixel by pixel with the camera's own motion from depth (`dlssdump NAME` now also writes motion and depth as they are), 96 to 99 % of the
  picture lies within 1/50 of a pixel, walking and standing. What is wrong is small: swaying leaves have no motion of their own (up to 0.1 pixel a frame), and one
  distant tree at a time has up to a pixel of false motion. `F4RHI_MV=1` puts both right and changed no figure, neither here nor in a storm; it stays off
  (and is now read while the game runs). "Upscale before effects" on is the sharper order: 59.8 and 52.7 against 55.8 and 49.3 with it off.

  The same walk and a turn on the spot (15 degrees a second), all at Balanced, fine detail in motion:
  | | standing | in motion before | in motion with it |
  | --- | --- | --- | --- |
  | DLSS, HDR10 output, walk | 64.1 | 44.1 | 58.6 |
  | DLSS, turn at the Red Rocket station | | 32.1 | 40.7 |
  | DLSS, HDR10, turn at Faneuil Hall | 16.3 | 12.0 | 16.6 |
  | FSR 3.1.6, walk | 48.2 | 37.9 | 48.7 |
  | XeSS 2.0.2, walk | 37.4 | 26.8 | 34.8 |

  Frame time, switched off and on in turns while standing (the pass runs either way of moving): 7.24 / 7.19 and 7.12 / 7.14 ms at Red Rocket, 8.24 / 8.25 and
  8.27 / 8.25 ms at Faneuil Hall (medians): nothing measurable. Looked at in crops at 2 and 4 times: no outlines. Shimmer in motion has not been judged by an eye.

  The distance at which textures lose size (`F4RHI_TEX_RANGE`) is not the cause: at the open Red Rocket station, 1.5, 2 and 3 times the
  distance changed the fine detail by less than the run's own noise, for 0.3 to 1.3 GB more; at Faneuil Hall 3 times it takes the
  memory from 10.6 GB to this renderer's 16 GB limit within seconds. Anisotropic filtering runs at what the game's launcher sets (16 x, 64 samplers).
- **A CPU-side fix:** DLSS shared a command allocator with the tracing passes and waited for the GPU; on its own ring
  of allocators its CPU cost fell from 2.45-2.58 ms to 0.26-0.30 ms.

#### FSR and XeSS in its place (`F4RHI_UPSCALER=fsr`, `xess`; version 1.2)

- **What:** AMD's FSR or Intel's XeSS runs where DLSS would, in the mode `F4RHI_DLSS` names, from the same inputs (`rhi/upscale/`). The traced
  light then goes through this project's own denoiser. One that cannot run is replaced by one that can, and the log says why.
- **Measured** (3840 x 2160 from 2560 x 1440, a street in the morning, one launch each): 8.50 ms with DLSS and Ray Reconstruction, 6.36 with
  FSR 3.1.6, 6.38 to 6.53 with XeSS 2.0.2; the last two at the test display's frame limit.
- **Not tried by us:** any AMD or Intel card, and so FSR's machine-learning model. StarMrGamer runs version 1.2 with FSR 4 on a Radeon RX 7800 XT
  under Linux (pull request 4). Document `upscalers.md`.

#### AMD's Ray Regeneration (`F4RHI_RAYREGEN=nolamps`, `1`; off)

- **What:** AMD's network cleans the traced light in place of this project's own filters: sun shadows, bounced light, reflections, and the lamps'
  light and highlights (`nolamps`: without the last). It gets raw rays, one a pixel, and gives back light for the game's own composite; the
  upscaler runs afterwards. The reflections came from StarMrGamer (pull request 9), the rest is built on them (`rhi/rt/rt_rayregen*`).
- **Needs** a Radeon RX 9000 and AMD's denoiser file beside the game. Without them, or under Ray Reconstruction, our own filters stay on.
- **Metal, tangles and outlines** keep our own filter: AMD's left blotches on metal, grain in grass, and dark edges with crawling bright dots where something thin
  stands in front of the sky. The bounced light's brightness is taken from our own filter as well (`F4RHI_RAYREGEN_LEVEL`), because AMD's wandered and
  the ground pulsed.
- **The sky** is handed over as lying behind everything (its depth was 0, in front of everything), with the light of the pixel beside it.
- **Cost** on a player's RX 9070 XT: 6.5 ms a frame for all our passes without the lamps against 6.3 ms with our own filters at 2560 x 1440 with FSR
  Quality; at 3840 x 2160 about 5 ms more a frame, reason unknown. By AMD's figures about 2 ms without the lamps and 8 ms with them at 2560 x 1440 rendered.
- **Checked** against a stand-in for AMD's library that tests every input pixel by the rules of its guide, and by one player in six test builds. **Not seen by
  us:** AMD's own network, which does not start on an NVIDIA card. The outlines have not been seen on a Radeon since their repair. Document `fsr_rayregen.md`.

#### Ray Reconstruction (`F4RHI_DLSS_RR=1`)

- **What:** one NVIDIA model denoises the ray-traced light and upscales, replacing both the project's denoisers and
  super resolution (`rhi/dlss/f4rr.cpp`). Every traced pass hands over one raw sample a pixel, with white noise in
  place of blue noise.
- **Guides, derived from the game's G-buffer:** diffuse albedo; specular albedo from gloss and specular strength (the
  mapping of [3.2](#32-shaders-from-fxc-bytecode-to-dxc)); world normals with roughness; depth; motion; with reflections on metal the specular
  hit distance as well ([3.7](#37-reflections)).
- **Colour space:** the hook is after tone mapping. Fed tone-mapped colour directly the model's error was 24 grey
  levels against 0.6, so colour is taken to a linear stand-in and back around the model (error 1.2).
- **Offline (2560 x 1440 to 3840 x 2160, error against a converged reference):** own denoiser with super resolution
  0.92; Ray Reconstruction 0.62; with the camera moving 1.23 against 0.62.
- **In the game (2026-12-25 03:00, 3840 x 2160, DLSS quality, Faneuil Hall, one location):** the project's own
  passes 5.67 to 4.38 ms; whole frame about 1.5 ms more (8.0-8.3 to 9.7 ms). Adopted by the project's decision.
- **Open:** the picture is brighter than with the own denoiser (whole-frame mean 64 to 73 at Faneuil Hall; cause
  not established). Distant low mist cards shimmer for single frames (suspected: blended cards reach the model
  without depth or motion of their own). Pinpricks and a slow warble on dark surfaces (below).

#### The HDR ceiling under Ray Reconstruction (`F4RHI_DLSS_RR_HEADROOM=1`; in the play configuration)

- **Problem:** with HDR output and Ray Reconstruction both on, nothing in the picture went above paper white. The
  round trip to linear light and back around the model (above) clipped the signal at 0.996, which under HDR output
  is 198 nits at a paper white of 200.
- **Found by:** floating-point captures of the frame before encoding (`F4RHI_HDR_SHOTFLOAT=1`): no pixel above
  paper white with Ray Reconstruction on.
- **What:** `rhi/dlss/rr_guides.hlsl`, the two passes of the round trip. The signal is divided by a headroom
  h = (peak / paper white)^(1 / 2.2) before the clip, and the linear value multiplied by h^2.2; the way back is the
  inverse. On a display of 1,480 nits h is 2.48 and signal up to 1,467 nits is kept.
- **When it acts:** only in the Ray Reconstruction call, only when HDR output is on and the display's peak is above
  paper white, and only on the round-trip path. Without HDR output, without Ray Reconstruction, or with
  `F4RHI_DLSS_HDR=1` or `F4RHI_DLSS_RR_RAW=1`, the frame is what it was (`rhi/f4rhi.cpp` `RrNative`;
  `rhi/dlss/f4rr.cpp`).
- **Measured (2026-12-25, 3840 x 2160, DLSS balanced, reflections off, floating-point captures, single launches):**
  - Highlights: in the interior test view (Mass Fusion lobby) about 17,500 pixels above 300 nits, about 200 above
    1,000, the brightest 1,460 nits. Before: none above 198.
  - The picture below paper white is unchanged within 1 to 2 %: mean of luminance capped at 150 nits 9.19 to 9.09,
    8.75 to 8.55, 5.34 to 5.33 and 9.70 to 9.62 nits in four matched views; median 0.3 nits both ways.
  - Cost: none measurable (7.95 ms without, 7.94 ms with, standing).
  - In motion (steps, turns, a pan across a noon street): the count of pixels above 300 and above 1,000 nits in the
    last moving picture matches the settled one within a few per cent; no trail or halo behind lamps, signs or the
    sky. The street was only looked at with the switch on.
- **State:** adopted; a built-in default of the release (`docs/port/release_defaults.md`).

#### Pinpricks and warble on dark surfaces (known issue; `F4RHI_DLSS_RR_FIREFLY`, `_KNEE`, `_DUMP`; built, switched off)

- **Seen:** single pixels that light for one frame on dark geometry, and a slow warble of dark surfaces, most
  visible on dark metal indoors.
- **Cause, as far as established:** `F4RHI_DLSS_RR_DUMP=1` writes the model's inputs and output of one frame.
  Twelve dumps of the interior test view showed the pinpricks in the model's own output, and a colour input that is
  not clean: about 230 pixels a frame are far brighter than every neighbour, 87 % of them on dark surfaces. These
  are one-ray estimates on surfaces that are almost wholly in shadow, where one ray in a hundred carries the whole
  unshadowed light; the round-trip curve then makes such a pixel up to 113 times paper grey and the model cannot
  average it away. Which traced pass writes them (lamps or indirect light) was not separated.
- **Tried, both left in the code and off:**
  - `F4RHI_DLSS_RR_FIREFLY=<k>`: a pixel of the model's input brighter than k times the brightest of its eight
    neighbours is brought down to that. With k = 2 the pinpricks go (3.5 to 0.0 a frame in half the view) and the
    change between pictures on dark surfaces falls to a fifth, at no cost. But it **darkens**: the whole picture by
    4 %, the dark half (pixels under 50 of 255) by 12 %, because the light of the removed samples is dropped.
    Rejected for that.
  - `F4RHI_DLSS_RR_KNEE=<0..1>`: a gentler curve in the round trip. No valid measurement exists.
- **Open:** a limiter that hands the removed light to the neighbours; the knee on its own; which pass is the
  source.

#### DLSS before post-processing (`F4RHI_DLSS_HDR=1`; off by default, the row "Upscale before effects")

The anti-aliasing slot is after bloom, tone mapping and depth of field, so DLSS sees tone-mapped colour. This switch
evaluates DLSS on the linear HDR scene colour at the end of `DrawWorld::Render_PreUI` 0x142857480 and runs the
game's post-processing at output size (`DrawWorld::Imagespace` 0x142857110, pause blur 0x140d3e270). Offline it
halves the error against a converged reference. In the game it costs 0.1 to 0.4 ms a frame at 4K, the picture is steadier and
skies lose their contour lines; dark rooms look darker, because today's order lifts black. Parts of it are reused by the
menu fixes of 3.11. Since 28 December the effects behind the upscaler work in 16-bit textures that stand in for the
game's targets 1 and 2 (no contour lines), and the switch works while playing (`docs/port/dlss_hdr.md`, sections 11 and 12).
FSR and XeSS run in the same place.

#### Motion vectors (`F4RHI_MV`; built, switched off)

An audit by shader family found what the game's motion target lacks: a wrong previous wind time for trees and grass,
distant objects with no previous transform, particles, water and tree billboards writing nothing, and a target that
is never cleared. Corrections exist behind `F4RHI_MvFlags` (four game functions, table in 2.4) and a scripted shader
edit. None has been run in the game (**D1** open).

#### HDR output (`F4RHI_HDR=1`)

- **What:** an HDR10 swap chain (10-bit, ST.2084, BT.2020); `scrgb` selects a 16-bit float chain. No game source is
  changed. Windows' display settings are never changed; without an HDR display it falls back with a log line.
- **How:**
  - The back buffer the game draws to becomes 16-bit float holding the game's own gamma-2.2 signal unclipped, with
    1.0 as interface white. The interface therefore blends with the game's own arithmetic and no interface shader is
    touched.
  - The game's two tone-map shaders and its colour-grading shader are recognised by a hash of their bytecode and
    replaced. Below a shoulder the replacement runs the same instructions as the game; above it the game's curve is
    extended to the display's peak.
  - An encoding pass at Present scales by paper white (`F4RHI_HDR_PAPERWHITE`, 200 nits), clamps at peak
    (`F4RHI_HDR_PEAK`, the display's report) and encodes.
  - "HDR brightness (%)" (`F4RHI_HDR_BRIGHTNESS`, 100; live, no cost) scales paper white and interface white together. The
    replaced shaders get the peak over it from b11, so highlights still end at the display's peak. Read back from the
    finished signal at 3840 x 2160: white asked for at 100, 220 and 400 nits was 100.2, 220.7 and 401.5.
- **Switching it off:** the row "HDR output" on the page Picture (restart), `F4RHI_HDR=0` in `f4rhi.ini`, or HDR off in Windows.
- **Tests:** 125 of 125 offline checks. With peak set equal to paper white the replacement is identical to the game's
  bytecode on 65,536 pixels.
- **In the game (HO1, 2026-12-25):** 3 of 3 shaders replaced, 6,600 presents encoded with none failed, no cost seen.
  The look on the display is a person's check.
- **Note:** the design document recommends pairing HDR with DLSS before post-processing, because DLSS in the
  anti-aliasing slot receives values above 1. The play configuration runs HDR without it; under Ray Reconstruction
  that arrangement clipped every highlight until `F4RHI_DLSS_RR_HEADROOM` (above).

#### Reflex (`F4RHI_REFLEX=1`)

- **What:** NVIDIA Reflex through NvAPI (`rhi/fg/f4reflex.cpp`). `Main::OnIdle` 0x140d38e60 calls `F4RHI_ReflexMark`
  at three points: the start of the frame (the sleep point), after the job lists are woken, and before the swap.
- **Measured (2026-12-25, 3840 x 2160, low-sun route):** 131.1 against 132.7 presents a second; PC latency 13.0 ms;
  no NvAPI failures. Latency without it was not measured at this resolution. At 2560 x 1440 it changed latency
  little (7.8 to 7.6 ms) because the card was nearly idle.
- It holds the frame rate just under the display's refresh (157.4 a second at 165 Hz). A cap at the sleep point costs
  no latency; the project's own cap before Present (`F4RHI_FPSCAP`) costs a whole frame.

#### Frame generation (`F4RHI_FG`; built, switched off)

DLSS frame generation through NGX directly, with the project's own presenting thread (`rhi/fg/f4fg.cpp`);
`Main::DrawWorld_And_UI` 0x140d3cbe0 supplies a picture without the HUD. In the game (2560 x 1440) it ran without a
failed frame and game speed stayed right. It is off because the display's ceiling of about 161 presents a second
means doubling holds the renderer to 80.5 rendered frames wherever it would render faster, and it adds 11 to 12 ms of
latency. At 3840 x 2160 with DLSS balanced: 79 rendered and 157 shown a second, evenly paced (6.35 ms, deviation
0.24 ms), against 125 to 130 without; about 10 ms more delay. In single pictures taken while turning (console `fgshot
NAME`), generated ones show thin grass, wires and the HUD as cleanly as the rendered ones beside them; nobody has judged
it in play. The menu row offers Off and 2x (restart).

#### The newest input in the picture (`F4RHI_FRESH`, always on, no row in the menus)

A delay between the mouse and the picture that no latency figure shows, because every figure begins at the frame's start (`rhi\fg\fresh.inl`).
The game reads the mouse and the gamepad, moves the player and sets the camera at the END of a frame, in the last of its job lists
(0x140cbe5a0 calls 0x140cbe2c0), at about the time the frame is presented; the next frame draws that camera. The wait that Reflex or
frame generation puts at the next frame's start therefore comes after the input was read and before it is drawn. Mouse movement was older
still: Windows' messages are taken at the top of the main loop, one frame before.

With the switch on, that job is held at its door; the main thread presents, takes the wait there (in place of its call of 0x140cbcfa0, which waits for
the lists' end), takes the mouse's messages once more and lets the job go on. The next frame then begins without a wait. The order of the
game's own work is unchanged. A job held for more than 50 ms goes on by itself; three times in a row switch the repair off for the session.

Measured outdoors on a saved game, 2026-12-31 (4K, DLSS Quality, RTX 5090), from reading the input to the start of drawing: mouse 13.4 ms, gamepad 5.0 ms
without it; 0.6 ms for both with it, and 0.7 ms with twofold frame generation. Frame time 9.37 and 9.38 ms. Without it, twofold frame generation
adds a longer wait and a longer frame (12.7 ms): about 20 ms for the mouse by calculation, not measured. Any value but 0 switches it on.
In play with twofold frame generation the log gives 0.6 ms at about 79 rendered pictures a second, without a failed picture, and the game feels clearly more responsive than before.

The log also gives, every 600 pictures, the card's time for making the generated pictures (1.3 to 1.5 ms at 4K on an RTX 5090, 2026-12-31) and the time from
a picture's Present to the display (`rhi\fg\onscreen.h`).

### 3.11 Menus and screens under a render scale

**State: all five in the play configuration.** Check **D3**; document `dlss_hdr.md` section 9; code
`rhi/dlss/load_scale.inl`, `rhi/dlss/menu_scale.inl`.

Each fault below has the same root: the game draws into the top-left rectangle of its targets under a render scale,
and code that the game never ran under a scale assumes the whole target.

| Fault seen | Cause | Fix | Switch (default off) | Confirmed by |
|---|---|---|---|---|
| Loading screens drawn in the top-left two thirds | The loading thread never clears the "dynamic viewport" flag and nothing upscales | `DisplayLoadingScreen` 0x140cbfe30 brackets the menu's render with `F4RHI_LoadScale`: ratio 1 during it, restored after | `F4RHI_LOADSCALE=1` | Test pictures |
| Main menu text and buttons at two thirds size, toward the top left (its film filled the screen) | `Main::Swap` draws a frame without a world straight into the back buffer with the render scale still on, and nothing upscales it | `Main::Swap` 0x140d38700 brackets that branch with `F4RHI_LoadScale` stages 3 and 2, as the loading screen does (`F4RHI_LOADSCALE`). Test: `F4RHI_MENUSHOTS=1`, two pictures of the menu, off and on. The film itself is 1920x1080 in the game's files |
| The game slows down with the Pip-Boy open | The game forces the ratio to 1.0 while the Pip-Boy is open, so the world and every traced pass run at output size | `FUN_141d31b90` asks `F4RHI_PipboyScale` and keeps the scale; only the Pip-Boy's own 3D pass (`RenderPrepassesAndMenus` 0x140ae8110) is bracketed at ratio 1 | `F4RHI_PIPBOYSCALE=1` | Not yet confirmed by a person |
| VATS drawn in a quarter of the screen | An effect drawn after DLSS takes the output-size picture but the render-scale viewport | After such an evaluate the DLL stretches depth and holds ratio 1 until the effects end (DLL only) | `F4RHI_POSTSCALE=1` | Not yet confirmed by a person |
| Sun glare visible through buildings | The lens flare's visibility test (0x14281a180) reads depth at unscaled screen positions | Positions are multiplied by the ratio at upload (`F4RHI_FlareScale`) | `F4RHI_FLARESCALE=1` | Picture pair (glare through a wall gone) |
| A patch of water flashes bright pink or green for a frame | The game writes the lamps' places and colours only for shaders with constant 15; no water shader has it, so the lamp pass read leftovers (0x14288d3e8; in the game as shipped) | Asks for constant 16; lamps that do not light water are written black | none | River view: 10 of 108 pictures before, 0 of 60 after |
| Pause menu in the top-left quarter | The pause menu is a held frame: anti-aliasing is inactive, DLSS is never called, and the render-size picture stays in the corner | When no upscaler wrote the frame and the ratio is below 1, the rectangle is stretched over the whole destination (DLL only) | `F4RHI_MENUSCALE=1` | Seen in a picture from play |
| Speckled, stair-stepped world behind a workbench's menu and behind the pause menu | Both menus leave the game's anti-aliasing out (`TaaDisableCounter`) while the world goes on being drawn and traced. The upscaler sits in that step, and with Ray Reconstruction it is also what cleans the traced light | `ImageSpaceEffectTemporalAA::IsActive` 0x142874910 is answered by the DLL: with an upscaler the counter does not count, and the camera keeps its sub-pixel offsets (DLL only) | `F4RHI_MENUAA=1` | Weapons workbench, 3840 x 2160, Quality, with and without in the same launch: DLSS with Ray Reconstruction 7.1 against 6.4 ms a frame, speckle gone; FSR 3.1: edges smooth. Pause menu: one picture with it. Not seen: turning the item by hand, the other benches |

Notes:

- The pause-menu fix took two attempts. The first assumed the pause blur path and did not engage in the game; a
  diagnostic (`F4RHI_MENUSCALE_LOG=1`) showed the menu is a held frame of `Main::DrawWorld_And_UI`.
- No test sends input to the game, so the Pip-Boy, the map, the workshop menu and VATS have not been seen by any
  test. Launches with all five switches on showed no cost standing or on the route (132.7 against 132.7 presents a
  second).

### 3.12 Performance, hitches and loading

**State: see the table at the end of this section.** Checks **P1** to **P12**; documents `hitches.md`,
`resource_creation.md`, `pso_precompile.md`, `load_time.md`, `frame_time.md`, `umbra_query.md`,
`main_thread_cost.md`, `gpu_cost_4k.md`.

#### Measurement tools (all off by default, in the DLL)

| Tool | What it gives |
|---|---|
| `F4RHI_HITCH=<ms>` | One log line per main-thread frame over the threshold, split into exclusive buckets (draws, pipeline creation, buffer and texture creation, releases, waits, ray-scene work); the remainder is time in the game. A sampler names where the main thread waited |
| `F4RHI_FRAMELIST=1` | Every main-thread frame length to a file. The "frames over 25 / 50 / 100 ms" counts come from it, not from averages |
| `gpu time:` log line | GPU time of each of the DLL's passes from timestamp queries, every 600 frames |
| `F4RHI_GPUPROF=1` | GPU time of every pass of the game's frame (its table of 768 passes gives up idle entries when full; before 2026-12-27 a world load filled it and the rest showed as "not classified") |
| `video memory:` log line | Use, peak and budget from DXGI every 600 frames |
| `F4RHI_PROFILE=1` | Sampling profiler of the main thread by game function |
| `F4RHI_LOADPROF=1` | Per second of a load: who held the renderer lock, how long the present barrier was up, creations per thread |

#### Hitches after a cell change

- **Problem (P9, P10):** with the ray-traced set, the frames after a load or cell change were long: 24 frames of 200
  to 300 ms, one of 0.3 to 1.5 s, at 2560 x 1440. At 3840 x 2160 the first long-route rows had 216 to 270 frames
  over 25 ms and worst frames of 324 to 360 ms.
- **Causes and fixes, in the order found:**

  | Cause | Fix | Switch |
  |---|---|---|
  | One committed resource per bottom-level structure, about 12,300 a cell change | Structures placed in 64 MB buffers | `F4RHI_BLASPOOL=1` |
  | Up to 512 new structures a frame | At most 64 a frame; a cell is complete in about 2 s either way | `F4RHI_BLASRATE=64` |
  | Each mesh read-back was a copy, a submit and a GPU wait | A frame's copies recorded first, mapped afterwards: one wait a frame | `F4RHI_READBATCH=1` |
  | The scene's free list was sorted whole at every free (frames of 54 to 86 ms after a cell change) | A freed range is inserted at its place | none (`bb196d44`) |
  | A GPU wait before each of the DLL's command lists (3.7 to 6.8 ms each in a play session's log) | A ring of command allocators | none |
  | Scene and structure work on the main thread | Helper threads for the feed's reads and the instance walk, a time budget for new structures (nearest first), buffers used in turn | `F4RHI_SMOOTH=1` |
  | Thousands of objects destroyed in one frame (8,838 in a 520 ms frame) | Destruction inside a budget of 1 ms a frame | `F4RHI_RELEASEMS=1` |
  | One committed resource per texture and buffer the game creates (offline: 395 µs a buffer) | Buffers and sampled textures placed in a pool of shared heaps, pre-grown by a worker | `F4RHI_PLACED=2` |
  | The ray scene not yet built when the loading screen ends | The loading screen stays up to 5 s longer while the scene builds. `JobListManager::SetLoading` 0x140cbcea0 asks `F4RHI_LoadReady` | `F4RHI_LOADHOLD=5` |

- **Faults found on the way:**
  - *A hang in the helper pool:* a pass was published with three separate stores, so a helper arriving between them
    could drop a chunk or run one twice. The pass number, chunk count and next chunk are now one atomic word taken by
    compare-and-swap.
  - *The first load hold latched the scene off for the run:* it built before any world frame had set the scene up.
  - *Device loss in the Concord museum:* described in [3.6](#36-lamp-shadows-fill-lights-and-other-local-lights).
- **Result (P10, 3840 x 2160, DLSS quality, short route, frames over 25 / 50 / 100 ms and worst frame):**

  | Date | Configuration | Frames over 25 / 50 / 100 ms | Worst |
  |---|---|---|---|
  | 12-24 late | Before (one launch) | 112 / 13 / 5 | 520 ms |
  | 12-24 22:32 | First form of placed resources | 84-98 / 7-10 / 1-4 | 105-162 ms |
  | 12-24 night | + helper threads, release budget, load hold | 11-17 / 4 / 3 | 144-185 ms |
  | 12-25 02:00 | + heap pool, after the device-loss fix | 4-9 / 0-1 / 0 | 44-75 ms |
  | 12-25 03:40 | With Ray Reconstruction and HDR, fills at a half | 10-12 / 0 / 0 | 41 ms |

  What remains on the walk is the game's own work (the main thread waiting in
  `BSBatchRenderer::RegisterPassGeometryGroup`).

#### Less waiting on the processor (1.4)

Two changes by StarMrGamer, measured in turns within one launch (downtown Boston, Ryzen 7 9800X3D, RTX 5090, 3840 x 2160 with FSR Performance and our own filters):

- **Pull request 7, in the game's own files.** The game asked for Alt+Tab and looked for new controllers in every frame; now 20 times a second for
  Alt+Tab and once a second for controllers (`F4RHI_INPUTPOLL=1`: every frame, as before; under Proton this alone was 0.29 ms, by StarMrGamer's figures). The lists of visible objects hold numbers, and each number is looked up in a table far apart in memory; the
  next entries are now fetched ahead (`include/f4rhi_ids.h`, `F4RHI_IDLOOKUP=0`: not). Moving objects are tested while the shadow tiles are still being searched
  (`F4RHI_SHADOWOVERLAP=0`: afterwards). 0.1 to 0.25 ms a frame less.
- **Pull request 10, in the module.** A few of the game's constants are changed on their way to the shaders. That was done in upload memory, which the processor
  reads slowly. The game now fills ordinary memory, the change is made there, and the result is copied over once. About 0.3 ms a frame less, faster in 13 of 14 pairs.

#### Pipelines

- **On-disk cache** (in the play configuration by default): described in 3.1. A pipeline first seen at a draw costs
  14 to 28 ms; with the cache a later run creates almost none in draws.
- **`F4RHI_PSOPLAN` (on when there is a plan file, since 1.4.1):** a scan of the game's materials and meshes on the builder's machine
  (`devtools/pso_scan.py`) yields a plan of about 88,000 pipelines, compiled at first launch behind a progress bar.
  Offline it compiled in 5.1 s on 14 threads with a warm driver cache and covered 98.2 % of a recorded play session's
  pipelines (in-sample). In the game the first start took 10.2 s, and no frame of the walks after it waited for a shader (`pso_precompile.md` section 6).
- **`F4RHI_PSOSPEC`, `F4RHI_PSOASYNC` (built, switched off):** pipelines created ahead on speculation, or on worker
  threads at first use. The one in-game launch of the latter lost the device, before the fixes above; not re-run.

#### Loading time and frame-rate dependence (`F4RHI_FRAMETIME`)

- **Finding 1, loads take minutes at high frame rates.** The loading-screen thread presents in a tight loop. The
  game's resource-creation thread sleeps while the "present barrier" flag is up, and other threads cannot get the
  renderer lock, which the loop releases and retakes at once. Under the load profiler the lock was held 96 % of the
  time and the barrier was up 77 %.
  - **Fix:** `DisplayLoadingScreen` 0x140cbfe30 sleeps for the number of milliseconds in bits 8 to 15 of
    `F4RHI_FRAMETIME` after releasing the lock.
  - **Measured (P9, 2026-12-24, 2560 x 1440):** the downtown cell loaded in **175 s** without it and **14 s** with an
    8 ms sleep.
  - An alternative, not raising the barrier at all (`F4RHI_LOAD` bit 0, in `FUN_141d0b670`), is correct but gained
    nothing over the sleep; built, off.
- **Finding 2, game time runs fast above 125 frames a second.** `BSTimer::Update` 0x141b138d0 takes its delta in
  whole milliseconds clamped to at least 8.
  - **Fix (bit 0):** the delta comes from the performance counter with a 1 ms floor. `GameVM::UpdateTime` 0x141371fd0
    carries the fraction of a millisecond for the script clocks.
  - **Measured (P8):** game speed up to 1.283 to 1.286 times real time at 160 presents a second without it; 0.999 to
    1.001 at every rate with it.
- **Why the play value is 0x801:** bit 0 and the 8 ms sleep are the only parts fully measured. Bits 1 to 6 correct
  other per-frame behaviour (cloth and wind stepping, the slow-motion ramp, movement factors, lock-pick and workshop
  input, the streaming budget, a fixed-rate loading screen; functions in 2.4). They are in the executable but need a
  person at the controls to judge, and have not been judged.
- **Game-side loading switches** (texture upgrade pace, swap count, load poll; five functions in 2.4): built,
  switched off, never run in the game.

#### Texture loading (`F4RHI_TEX_THREADS=4`)

- **Problem:** the game's texture streamer is one thread. Its reads overlap, but it unpacks one texture at a time, and
  all its reads share a buffer of 32 MB: with 4K textures, two to four reads at a time. About 280 MB/s unpacked.
- **What, in the DLL (`rhi/hitch/tex_ahead.inl`, `fast_inflate.h`):** four helper threads unpack finished reads while the
  streamer hands earlier ones to the card. The unpacker is our own and checks every chunk's checksum; what it does not
  take is left to the game's code. At most 384 MB is held ahead.
- **What, in the executable:** `Manager::ThreadProc` 0x141cba640 tells the DLL of finished reads
  (`F4RHI_TexAhead`, `F4RHI_TexAheadDone`), `PreloadState::ReadMipsToTexture` 0x141caf2c0 collects them
  (`F4RHI_TexInflate`), and the buffer is 128 MB (`LocalHeap`: constructor 0x141cb26c0, `Allocate` 0x141cb4380,
  `Deallocate` 0x141cb60b0). An older executable with this DLL, or the reverse, works as before.
- **Measured (3840 x 2160, play configuration, Faneuil Hall):**

  | | the game's own | helpers | helpers and the 128 MB buffer |
  |---|---|---|---|
  | Unpacked while busy | about 280 MB/s | about 540 MB/s | about 1,000 MB/s |
  | About 2,000 textures raised at once (`F4RHI_TEX_RANGE=12`, a stress case) | 38 s | 21 s | about 10 s |
  | Loading the cell | 11.7 to 12.1 s (3 runs) | 8.0, 9.4 s | 9.0 to 9.4 s (3 runs) |

  On a fixed flight over five cells (22,000 units in 30 s, two runs each way) frames are the same: average 7.01, 7.02 ms
  before and 7.02, 7.04 after, 99th percentile 10.4, 10.1 and 10.4, 10.3, none over 25 ms.
- **Checked offline:** `rhi/hitch/test/inflate_test.cpp` unpacks every texture chunk of a game folder (103,833 chunks,
  57 GB: all checksums right) and 113,412 damaged ones (none accepted).
- **DirectStorage** was considered and not used: it cannot unpack the archives' zlib data, and handing textures to the
  card is about a tenth of the streamer's time.
- `F4RHI_TEX_RANGE=<1 to 40>` (live, 1): how many times farther than the game textures keep their full and half size.
  4 costs about 1.3 GB of video memory at Faneuil Hall, 12 about 9.5 GB; from a rooftop neither shows more detail.
#### The visibility query (`F4RHI_UMBRA_NOSHADOW=1`, `F4RHI_UMBRA_JOBS=6`)

- **Problem (2026-12-25, 3840 x 2160, DLSS balanced):** looking at Cambridge from Boston the frame was about 1 ms
  longer than facing the city, CPU-bound, with the extra time in the wait for the game's precomputed-visibility
  (Umbra) query.
- **Findings (`umbra_query.md`):** `Main::OnIdle` 0x140d38e60 launches the query as four tile jobs
  (`MultiCellVisibilityData::LaunchQuery` 0x1427ae2f0); `DoQuery` 0x1427ae4b0 waits for it. Half of the query
  computes visibility for the sun's shadow view, whose only reader is the cascade accumulation, which is never
  called with the cascades left out: computed and thrown away.
- **What:** `F4RHI_UMBRA_NOSHADOW=1` leaves the shadow half out on frames after one without cascades;
  `F4RHI_UMBRA_JOBS=6` splits the view query into six tiles.
- **Result:** 7.96 ms to 7.09 / 7.18 ms at that view (125-127 to 137-142 presents a second); same draws, same
  picture. The first measurements of the view, before the new executable, were 8.17 to 8.81 ms.
- **Tried and left out:** launching earlier in the frame (`F4RHI_UMBRA_EARLY=1`: no gain); eight tiles (no better
  than six).
- **Not checked:** the first frame of the cascades right after a load.

#### The scene's work off the main thread (version 1.2)

- **Problem:** the main thread spent 0.8 to 1.1 ms a frame on the build of the ray-tracing scene, and 0.6 ms on noting what the game registers.
- **`F4RHI_SCENEEARLY`:** the frame's first draw wakes the caster feed's thread. It applies the registrations and walks the instance table with
  the helper threads while the main thread sends the frame's draws. The build collects the finished chunks and redoes only those with a
  later registration.
- **`F4RHI_SCENEDEFER`:** the hook in the game's `RegisterObject_Standard` only notes the geometry; what it is gets looked at on the helpers. A
  geometry destroyed in between is struck out before anybody reads it.
- **`F4RHI_FEEDLATE`:** every skinned mesh in range casts a shadow, seen or not, so its pose is kept current: a third of them a frame. In the
  Financial District that is 630 poses a frame, 5 to 6 ms on the feed's thread, which then missed the start of the next frame, and the main
  thread did that frame's scan itself: one frame in three to six was 5 to 8 ms longer. Now the feed only notes whose turn it is before the build.
  The poses are made after it by the feed's thread and the helpers, while the game only draws, and the present stops them.
- **Destroyed geometry:** it waited until all readers had finished their chunk, one after another (up to 12 ms in about 30 frames of a walk
  through the city). It now waits only for a reader that reads that very geometry.
- **City streaming:** the read-backs of new meshes stop after 1 ms a frame (`F4RHI_READMS`), staging buffers are used again.
- **Video memory:** the module keeps all video memory of the process under 94 % of the card's, and under 16 GB on any card; texture
  distances shrink before that is reached (`F4RHI_VRAM_MB` lowers it).
- **Measured** (3840 x 2160, the play configuration):

  | | before | after |
  |---|---|---|
  | Scene build on the main thread (`_SCENEEARLY`, `_SCENEDEFER`) | 0.8 to 1.1 ms | 0.24 to 0.30 ms |
  | Offline, 15,000 instances: main thread's whole frame of a stand-in game | 2.83 ms | 1.88 ms |
  | Financial District, turning on the spot, DLSS balanced: average / slowest 1 % (`_FEEDLATE`) | 7.44 / 13.52 ms | 6.36 / 7.77 ms |
  | The recorded walk, DLSS quality: average / 99th percentile (`_FEEDLATE`) | 7.69 / 10.26 ms | 7.61 / 9.98 ms |

  On this machine the graphics card sets the average nearly everywhere on the walk; the gain is in the long frames, and in busy places.
- **Checked offline** (`rhi/hitch/test`): the records equal the old path's at every checkpoint, but for an object destroyed right after it was
  registered (one frame at its previous place); 2.8 million geometries destroyed beside the readers without a fault.

#### Studies that led to no change

- **Main-thread cost (`main_thread_cost.md`):** sun shadow maps about 40 % of the main thread, command-buffer replay
  26 to 28 %, the visibility query 15 to 17 %. Acted on: the cascade plan (3.4), draw packets (3.1), the visibility
  switches above. A change raising the engine's accumulation jobs to five was prepared and never run.
- **GPU cost at 3840 x 2160 (`gpu_cost_4k.md`):** a 30-pass map of the frame. Nearly every game pass keeps to the
  scaled rectangle. All housekeeping (clears, copies) is about 0.25 ms a frame, of which about 0.1 ms is
  recoverable; no saving was implemented, since each is below what a run can show.

#### State of everything in this section

| In the play configuration | Built, switched off |
|---|---|
| `F4RHI_BLASPOOL=1`, `F4RHI_BLASRATE=64`, `F4RHI_READBATCH=1`, `F4RHI_SMOOTH=1`, `F4RHI_RELEASEMS=1`, `F4RHI_PLACED=2`, `F4RHI_LOADHOLD=5`, `F4RHI_FRAMETIME=0x801`, `F4RHI_UMBRA_NOSHADOW=1`, `F4RHI_UMBRA_JOBS=6`, `F4RHI_TEX_THREADS=4`, `F4RHI_SCENEEARLY`, `F4RHI_SCENEDEFER`, `F4RHI_FEEDLATE`, `F4RHI_READMS=1`, the pipeline cache | `F4RHI_PSOPLAN`, `F4RHI_PSOSPEC`, `F4RHI_PSOASYNC`, `F4RHI_RTWORKERS` (more scene helpers: no gain), `F4RHI_CASTERCULL` (correct, but longer on the main thread), `F4RHI_LOAD`, `F4RHI_FRAMETIME` bits 1 to 6, `F4RHI_GAME_*`, `F4RHI_UMBRA_EARLY` |

### 3.13 In-game Display options

**State: in the play configuration** (`F4RHI_OPTIONS_INGAME=1`, `F4RHI_OPTIONS_WINDOW`). Since version 1.3 nearly all rows stand in a window
of our own, which has been run in the game in one short session; the game's list keeps three. No test sends input to the game. Code `rhi/options/`.

- **Asked for as:** most of the project's options and features as switches in the game's own options menu.
- **The store:** the table of [2.3](#23-the-options-system-and-its-precedence), 63 rows. 43 of them stand in the window, five (for Fallout
  Classic) in Settings > Gameplay, the others in no menu. Among the *live* ones (applied
  at once) are god-ray strength, fitting-shadow distance, fill-light level, caster range, first-person body shadow,
  Pip-Boy light, indoor light bounces, the colour rows, frame cap, water waves, the fog rows, grass distance, the three fields of view, and the four
  screen fixes. Those marked "(restart)" take effect at the next start. Changes are written to
  `f4rhi.ini` one second after the last change.
- **The rows in the game's menu** (three with the window; all of them without it, `F4RHI_OPTIONS_WINDOW=0`):
  - `SendDisplayOptions` 0x140bc2040 builds the list for Settings > Display. After its own 17 rows it appends ours,
    asking `F4RHI_OptionsMenuRow` for each, with the same interface calls the Audio tab uses. Their order is
    `f4opt::MenuOrder` (`options.h`): most noticeable first, frame rate before looks (`options_menu.md` section 6).
  - `StartMenuBase::OnSettingsValueChange` 0x140bc3910 routes a reserved range of row ids (0xFF400000 to 0xFF4000FF)
    to `F4RHI_OptionsMenuChange` before its own switch.
  - Rows that need a restart are marked "(restart)". Each row reports its current value as its
    default, so the menu's "reset to defaults" leaves them alone.
  - The same code serves the main menu's Settings.
- **Field of view** (`F4RHI_FOV_FIRST`, `_HANDS`, `_THIRD`; `rhi/camera/fov.inl`): three live sliders, 70 to 130 degrees, each independent of
  the others: the world in first person (the game's `fDefault1stPersonFOV`), the hands and weapon (kept by the game in the save), and
  third person (`fDefaultWorldFOV`). Not moved, they show and leave alone the game's own numbers. Once moved, the value in `f4rhi.ini`
  wins over the game's ini files, which are not written.
- **First-person camera on a door sill** (`F4RHI_DOORSTEP`, on; no menu row; `rhi/camera/doorstep.inl`): in a run the view leapt forward and fell back on the
  sill of every sliding door. `FirstPersonState::Update` 0x141243220 lets the camera trail 22 units behind the body, and lets go of that
  on whatever could move (`Actor::IsOnMovingObject(false)`, the one call at 0x14124347b), moving or not. The fade is taken once a frame, so it is harder at a high
  frame rate. Now it asks for a thing that does move. Vault 111, 120 to 135 frames a second, running: view 219 to 569 units a second over a sill without it, 282 to 398
  with it, 336 to 400 on open floor. Costs nothing.
- **First-person camera at a sprint** (`F4RHI_SPRINTCAM`, on; no menu row; `rhi/camera/bumps.inl`): the known stutter of a fast sprint over
  uneven ground. `FirstPersonState::Update` 0x141243220 smooths the camera over bumps only up to 500 units a second
  (`fMaxMovementVelocityToDampen` 0x1438046cc, a plain number without an ini setting). A faster camera loses the smoothing; one that is
  close to 500 gets and loses it again and again. The module lifts the limit and gives the game's 500 back while the player falls faster
  than 600, so that the camera does not trail behind a long fall. Written in memory only; the executable needs no change.
  Measured in the game (Boston, the same stretch each time, 3.3 seconds, the limit as it was / lifted; "shake" is the change of the camera's upward speed from
  one frame to the next, "slide" how far the camera strays from the player): an ordinary sprint is right at the limit, 465 units a second on average with
  peaks above 500. It crossed the limit 114 times in 3.3 seconds: shake 33.6 / 20.1, slide 30.1 / 9.5 units. With a speed of 120 %: shake 62.7 / 19.1, slide
  31.4 / 11.9. So everybody has it at every sprint over uneven ground. No cost in frame time.
- **Animation faults of the original game** (`rhi/gamefix/`; all on, no menu rows; each has its own switch). Everything is done in memory by
  `f4rhi.dll`, the executable needs no change; where the code or a number in the game is not the one expected, that repair stays off and the log says so.
  Together they take 0.001 ms a frame on the game's thread. Measured in the game at 120 to 157 frames a second, switch off / on:
  - **Walking on the spot at a terminal or a power armor frame** (`F4RHI_STUCKFIX`, `stuck.inl`). The game notices that a walk is held up once
    1 second of it has gone by, but keeps only the last 60 frames (`MovementErrorTracker::Reset` 0x14256a760). Above 60 frames a second those are
    less than a second, so it never notices. The number of frames kept now follows the frame rate (`fTotalTimePadding:Pathfinding`; the player's own
    value is kept when it is larger). A terminal in Vault 111 with a barrier in the way: stuck until the test ended / held up for
    1.5 s, then at the terminal. A walk that is already stuck when the switch is turned on stays so; the next one is right.
  - **The walk that stays sideways or diagonal** (`F4RHI_WALKFIX`, `walk.inl`). With a weapon drawn the direction of the steps is blended by
    `BSCyclicBlendTransitionGenerator` (update 0x141f63e60). One event holds the direction, another lets it go. Let go of the aim, stop
    and set off again within a quarter of a second, and only the first one comes: the character keeps the old direction, and since the steps come out of the
    animation he really goes there. A held direction is now let go after 0.25 s. "Forward" after a step to the right: 65 to 80 degrees beside
    it for as long as forward was held (1.4 s) / forward after 0.5 s.
  - **The reload that starts again and again in third person** (`F4RHI_RELOADFIX`, `reload.inl`). All states of a reload share one node of
    the animation graph. Most changes of state go on with it, a few start it anew: setting off and stopping while sneaking, into and out of a sprint. Whoever goes
    in short steps while crouched never gets done. These changes now go on with the reload too. Combat rifle, crouched, a step every 0.55 s:
    not done after 7.7 s / done after 2.9 s, as standing. In random movement, the same keys both times: two reloads of 6.8 and 4.7 s / 2.9 s each. Fifteen guns reloaded while walking upright do not have the fault.
  - **The T-pose** (`F4RHI_TPOSEFIX`, `tpose.inl`). A clip that is started before its file has been read gets the skeleton's pose of rest instead
    (`hkbClipGenerator::activate` 0x1418aa790) and keeps it for as long as it plays, also when the file has long arrived. Such a character also walks on the spot. Playing
    clips with that stand-in now ask again every 6 frames and are started anew once their animation is there. Tested by holding the
    files back for a second: arms out and no step until the key was let go / walking 0.25 s after the files came. Not seen on its own in our
    runs (a fast drive), so whether every T-pose players report is this one is open.
  - **The fall that does not end** (`F4RHI_LANDFIX`, `landed.inl`). The landing is sent to the animations once, and nothing checks whether they took it
    (`Actor::ProcessEvent` 0x140dbe7b0). Whoever has fallen and stands on the ground for 1.2 s with animations still in the air gets it again, three times at
    most. Tested by swallowing one landing: falling until the next jump / landed after 1.3 s. By itself it did not happen to the player in
    180 landings (falls, jumps, places changed in mid-air); two ghouls that had just appeared were late once.
  - **Two kinds of grenade at once** (`F4RHI_TWICEFIX`, `twice.inl`). When the body is loaded, every weapon marked as worn is put in the list of
    what is in hand without a look at whether its place is taken (`InitWornWeaponSlot` 0x14041f340), so two kinds can share the grenade slot. After a second both
    are taken off and one is put on again. The doubled slot was made and repaired in nine runs; the slow, stuttering steps players connect with it
    **did not show** in any of them (two guns and a knife, first and third person, running and sprinting: the same speed within 3 %).
- **Not offered in menus** (still valid in the file and the environment): the first-person body shadow; the ReSTIR
  value of indirect light (the row is Off / On).
- **Rejected:** a separate "Ray Tracing" tab would mean editing the game's menu file, which is game data and cannot
  be distributed.
- **The options window** (version 1.3, `F4RHI_OPTIONS_WINDOW`, on by default; `rhi/options/options_window.inl`,
  `options_menu.md` section 7): 43 rows on six pages (Ray tracing, Reflections, Lamps, Air and water, Performance, Picture) on the
  left of the picture. The chosen row is explained: what it does, what it costs, which other option it needs. The game's list keeps "DLSS
  quality", "DLSS frame generation" and "Ray tracing options", which opens the window; F10 opens it in play.
  - *Drawing:* painted with GDI into memory when something changed, the changed lines copied to a texture, the texture onto the finished
    picture. No second window of Windows', no shader, no state of the game's.
  - *Standing still:* opened from the pause menu it closes that menu the way the menu's own way out does, and holds the game's freeze flag
    (`Main` +0x2a) until it is closed. Over the main menu nothing is closed or frozen.
  - *Input:* the function that hands the game's input events to its receivers (0x141b2d300) is entered first. The game's receivers are told that
    every held key is up, then nothing until the window is closed and the closing key is up.
  - *The row that opens it:* the game's list has no button, so it is a choice of three that all read "Open", standing at the middle one. Turned
    either way it opens the window and goes back to the middle: over the main menu the page behind the window is given its values anew, which
    also brings DLSS quality and frame generation up to date there.
  - *If it cannot start* (another executable, an unknown picture format), `f4rhi.log` says so and all rows stand in the game's list.
  - *State:* run in the game in one short session: opened from the main menu and from the pause menu, the pause menu closed, one live option
    changed, closed, play went on. Not confirmed yet: F10, the mouse, a controller, the picture under HDR. The row was a
    checkbox then, and stayed ticked; its present form has been compiled, not run. Before that session the pages were drawn into picture files
    and checked with made-up keys by `rhi/options/test/window_test.cpp`.
- **Other exports:** `F4RHI_OptionCount`, `F4RHI_OptionFind`, `F4RHI_OptionInfo`, `F4RHI_OptionGet`,
  `F4RHI_OptionSet`, `F4RHI_OptionsFlush`.

### 3.14 Test gates

Two kinds of test exist: offline programs, which need no game, and unattended launches of the game.

#### Offline gates

| Gate | Command | What it checks | Result on release 1.0 (2026-12-25) |
|---|---|---|---|
| Layer suite | `rhi/test_native.ps1` | 112 scenarios, each run on real Direct3D 11 and on the layer and compared; run plain and with two recording workers | 112 pass, 0 fail, both settings |
| Ray-tracing passes | `rhi/rt/test/build.ps1 -Run` | Synthetic scenes drawn in the game's G-buffer conventions: penumbra width, convergence to many-ray references, cut-outs, colour bleed, energy, camera motion, moved occluders, render scale and jitter; the lamp test (23 numbered checks, at 3840 x 2160) | All pass except one cost check of an option that is off ([5.2](#52-known-faults)) |
| Ray Reconstruction | `rhi/rt/test/build_rr.ps1 -Run` | The real model on the passes' output against a converged reference | 0 checks failed |
| Reflections | `rhi/rt/test/build_refl.ps1 -Run` | 13 checks: estimator, coverage, denoiser, lite profile, water, ground and car roof | **2 lines fail** ([5.2](#52-known-faults)) |
| Hitches | `rhi/hitch/test/build.ps1 -Run` | A cell change of thousands of geometries, the helper pool, scene lifetime checks, the pipeline plan | Passes except its two "cull" cases, which belong to `F4RHI_CASTERCULL` (off) |
| HDR | `rhi/hdr/test/build.ps1 -Run` | 85 checks of the tone-map replacement and encoding | 85 of 85 (on a development build) |
| GGX | `rhi/lighting/test/` | 1,065 checks: binding compatibility, parity, furnace, reciprocity | All pass (on a development build) |
| Shaders | `devtools/shaders/verify.py`, `rhi/dxil_test` | Rebuilt shaders against originals; package loading | See 3.2 |
| Recorded walk, counter | `rhi/camera/test/build.ps1` | 37 checks of 3.15; no graphics card, no window | (added 2026-12-26: all pass) |
| Options | `rhi/options/test/run.ps1` | The store, the file, the exports of the built DLL, the menu rows, every live option applied at once; since 1.3 the pages of the options window | Pass |

The offline programs use the GPU; a timed game launch must not run beside them.

#### In-game testing (`docs/port/ingame_testing.md`)

- `devtools/run_game_test.ps1` starts the game with the DLL loaded before the game makes its window. The window is
  never activated and the game receives no keyboard, mouse or controller input, so a test cannot disturb a person at
  the machine and cannot open menus.
- A test is a list of console commands and DLL entries (`shot`, `measure`, `turn`, `settle`, ...) run once the world
  is in view.
- Rules that came from spoiled runs:
  - **Every benchmark and every picture is taken with the whole play configuration on together.** A run that changes
    one thing is an isolation run and is not quoted as a benchmark.
  - Performance rows include a **moving route at a low sun**, not only standing cameras: the dips a player saw were
    missed by fixed spots.
  - Pictures are measured (mean brightness of a fixed crop, share of pixels changing between frames) and not judged
    by eye from two stills.
  - A figure only counts from a quiet machine; differences under 0.3 ms need a repeat.
  - "Prepared, not run" is not a result (**P7**).
- **What no test can see:** the Pip-Boy, map, workshop menu, VATS, scopes, terminals, lock-picking, the Display
  rows, a walk on foot, a long session. These are a person's checks.

#### Guard rails (**G1** to **G6**)

Only the intended game functions change (**G1**); the build still boots and loads a save (**G2**); no game content
is committed (**G3**); the Direct3D 11 path still builds and runs (**G6**). Most check boxes in `BASELINE_CHECKS.md`
are still open although the dated notes under them record passes; the notes are the record.

### 3.15 Comparison films: a recorded walk and a frame counter

**State: built, switched off** (`F4RHI_PATH`, `F4RHI_COUNTER`; `rhi/camera/path.inl`). Not part of the play configuration. With neither
set, three environment variables are read once and each frame costs two tests of a number; nothing of the game is read or written.

- **What for:** a film of the original renderer and one of this one, the same walk at the same speed, side by side. Both switches
  therefore work in every mode, Direct3D 11 through the module included (`F4RHI_MODE=dx11`).
- **Recording** (`F4RHI_PATH=record`): F7 starts and ends it, F8 drops the take and runs `F4RHI_CONSOLE_MENU` again, which is where the
  session began. Only the player's own steps are written (place, heading, pitch, once a frame) to `f4rhi_path.txt` beside the game, so a
  route cannot lead through a wall. It ends by itself at a door or when the player is moved. Outdoors only.
- **Playing** (`F4RHI_PATH=play`): the player is brought to the start; F7 plays, F7 again stops.
  - *Smoothing:* at every place the widest of seven gaussians that stays within 10 units (about 14 cm) of the recorded steps, so
    corners are not cut into walls; standing still is cut to a second and a half.
  - *Timing:* the place comes from the clock and not from a count of frames, so a slow and a fast renderer are at the same place at
    the same second.
  - *Moving the player:* through the console's own `setpos` (0x1404f3c30), put into the game's task queue, which the main thread
    empties at the start of its next frame. Done at once at the end of a frame, another thread saw the player's nodes half moved, and
    single frames showed the world from far away. Collision is off during a play.
  - *A route belongs to its world:* one of the Commonwealth is gone to from anywhere outdoors; for any other the player has to be in
    that world already, otherwise nothing is played and the log says so.
- **The same light every time:** both modes set the hour (`F4RHI_PATH_HOUR`, 12) and the weather (`F4RHI_PATH_WEATHER`, clear), stop the
  clock, and keep people from noticing or fighting the player. The idle camera is held off: it circled the player after two minutes
  without a key.
- **Stopping at a place** (words of the `F4RHI_CONSOLE` list): `walk N` holds the walk at second N, `walk go` lets it run on, so two
  settings are pictured from the same spot in one launch. `env NAME=VALUE` changes a tuning variable that is read again while the
  game runs (the ground fog's, `F4RHI_GODRAYS_STEPS`, `_JITTER`, `_KEEP`, `F4RHI_DITHER`).
- **No save can be made in such a session:** the game's own flag against saving is set and automatic saves are off, for that run only.
- **Figures:** every frame of a play goes to `f4rhi_path_native.csv` or `f4rhi_path_original.csv` (time, length, the player's and the
  camera's place); average, median, slowest hundredth and longest frame go to the log.
- **The counter** (`F4RHI_COUNTER=1`, or a caption of up to 63 characters): frames a second, frame time and its curve, drawn into the
  picture itself so that every recorder sees it. Drawn by the processor and copied, with no shader and no state of the game's touched. Its own
  cost is in the log every 600 frames and is part of the frame times it shows. Under HDR output it is drawn too, at the brightness of the
  interface. It is off by default (a start in Fallout Classic switches it on). Since 1.3
  the row "Frame counter" on the options window's page "Performance" switches it, at once.
- **Checked:** `rhi/camera/test/build.ps1`, 37 checks, all pass: whole sessions (record, F8, play, doors, another world) against a
  stand-in for the pieces of the game it touches, the queue's lock after a fault, a damaged route file, how far the smoothing strays,
  and the counter's pixels in three picture formats. In the game the walk has been played some dozens of times since (the figures of 1.2);
  F8, the world check and the lock after a fault were seen in the test only.

---

## 4. Switches

### 4.1 The play configuration

The configuration the game was played with at the end of development (2026-12-25, the final build "d") comes from
two places. The values in `f4rhi.ini` are the ones the rows in the game control; a batch file sets the rest as
environment variables and starts the executable. Environment wins over the file.

For release this configuration became the module's built-in default (`docs\port\release_defaults.md`), so that a start
with nothing set gets it. Three values differ in the built-in form: `F4RHI_DLSS` is `quality`, `F4RHI_CASTER_RANGE`
stays at the code's 10000, and `F4RHI_ADAPTER` is not set (Windows' high-performance adapter is taken). In the tables
of 4.2, "Built-in default" is the code's own default (what `F4RHI_DEFAULTS=0` gives) and "Play" is the development
configuration below.

Two things changed on the last day and are reflected below: reflections went from `lite` to off
([3.7](#37-reflections)), and `F4RHI_DLSS_RR_HEADROOM=1` was added ([3.10](#310-dlss-ray-reconstruction-hdr-reflex)).
What 1.2 and 1.3 added is not in the table below but in 4.2 and in `release_defaults.md`, which lists what a start with nothing set gets today.

| Source | Values |
|---|---|
| `f4rhi.ini` | `F4RHI_DLSS=balanced`, `F4RHI_DLSS_RR=1`, `F4RHI_HDR=1`, `F4RHI_REFLEX=1`, `F4RHI_SHADOWS=1`, `F4RHI_SOFTSHADOWS=1`, `F4RHI_SUNCASCADES=95`, `F4RHI_CASTERS=1`, `F4RHI_CASTER_RANGE=16000`, `F4RHI_GI=1`, `F4RHI_GODRAYS=1`, `F4RHI_GODRAYS_SCALE=20`, `F4RHI_GGX=1`, `F4RHI_LIGHTSHADOWS=1`, `F4RHI_LIGHTFILL=2`, `F4RHI_LIGHTFILL_SCALE=0.5`, `F4RHI_LIGHTSHADOWS_SHADE=40`, `F4RHI_RTREFLECT=0`, `F4RHI_SMOOTH=1`, `F4RHI_RELEASEMS=1`, `F4RHI_PLACED=2`, `F4RHI_LOADHOLD=5`, `F4RHI_LOADSCALE=1`, `F4RHI_PIPBOYSCALE=1`, `F4RHI_POSTSCALE=1`, `F4RHI_FLARESCALE=1`, `F4RHI_PLAYERSHADOW=0` |
| Launcher (`set` lines) | `F4RHI_MODE=native`, `F4RHI_ADAPTER=NVIDIA`, `F4RHI_DXIL=1`, `F4RHI_GODRAYS_PACK=1`, `F4RHI_GODRAYS_WARM=1`, `F4RHI_GODRAYS_DARK=1`, `F4RHI_GODRAYS_STRIDE=4`, `F4RHI_BLASPOOL=1`, `F4RHI_BLASRATE=64`, `F4RHI_READBATCH=1`, `F4RHI_FRAMETIME=0x801`, `F4RHI_MOVEKEEP=1`, `F4RHI_CONTACTSHADOWS=1`, `F4RHI_OPTIONS_INGAME=1`, `F4RHI_LODCASTERS=1`, `F4RHI_MENUSCALE=1`, `F4RHI_UMBRA_NOSHADOW=1`, `F4RHI_UMBRA_JOBS=6`, `F4RHI_LODCASTERS_TREES=1`, `F4RHI_DLSS_RR_HEADROOM=1` |

`F4RHI_ADAPTER=NVIDIA` is specific to the test machine, which also has an integrated adapter.

### 4.2 Every switch

The table lists the 374 `F4RHI_*` names that non-test code read at `8c85eaf2` (verified against the code then; play
values against the batch file and `f4rhi.ini`), and the six added since: `F4RHI_DLSS_RR_HEADROOM`, `_DLSS_RR_FIREFLY`,
`_DLSS_RR_KNEE`, `_DLSS_RR_DUMP`, `F4RHI_RTREFLECT_STEADY`, `_RTREFLECT_SOFTGATE`. Tuning switches of one feature share a row, with defaults in the same
order as the names. "Options" says whether the switch is a row of the options table and whether it is live or needs
a restart. "?" marks a default that was not determined from the code for this document.
`docs/port/integration_switches.md` has longer descriptions but is stale in its status words, and 119 of these names
are missing from it.

#### Mode and device

| Switch | Values | Built-in default | Play | Options | What it does |
|---|---|---|---|---|---|
| `F4RHI_MODE` | `dx11` / `on12` / `native` | unset: two devices | `native` (launcher) | — | Which device path the game's Direct3D calls take |
| `F4RHI_ADAPTER` | part of an adapter name | the game's adapter | `NVIDIA` (launcher) | — | Picks the GPU by name |
| `F4RHI_GEO` | 0 / 1 | 1 in native mode | — | — | Draw packets |
| `F4RHI_GEO_WORKERS`, `_GEO_SPLIT`, `_GEO_MINRUN`, `_GEO_CHUNK` | numbers | 0, 192, 128, 256 | — | — | Threads and batch sizes for recording packets (`_GEO_SPLIT` is also read by a test split in `f4rhi.cpp` with default 0) |
| `F4RHI_ALLOCSPARES` | 2 to 256 | 48 | — | — | Command allocators of finished lists kept to use again |
| `F4RHI_SUBMITTHREAD` | 0 / 1 | 0 | — | — | Lists handed to the queue on a thread of their own (slower; 3.1) |
| `F4RHI_SYNC` | N | the game's interval; 1 where `iPresentInterval` is 1 | — | — | Forces the present sync interval |
| `F4RHI_NOPRESENT` | 1 | 0 | — | — | Frames rendered, not presented (measurement) |
| `F4RHI_SKIPINTRO` | 0 | on | — | — | Intro sequence skipped unless 0 |
| `F4RHI_ALWAYSACTIVE` | 1 | 0 | — | — | Game keeps running without focus |
| `F4RHI_BACKGROUND` | 1 / 2 | 0 | — | — | Test window never activated (2: kept in front) |
| `F4RHI_DEPTHMIN` | float | 0.01 | — | — | The game's depth-range minimum assumed by the DLL |

#### Shaders and pipelines

| Switch | Values | Built-in default | Play | Options | What it does |
|---|---|---|---|---|---|
| `F4RHI_DXIL` | 0 / 1 | off | 1 (launcher) | — | Loads the DXIL package beside the executable |
| `F4RHI_DXIL_PACKAGE` | path | none | — | — | Names a package |
| `F4RHI_DXIL_FAMILY`, `_DXIL_RANGE`, `_DXIL_PSO` | mask, range, range | all | — | — | Restrict what is replaced (bisecting) |
| `F4RHI_DXIL_LOG` | 1 | 0 | — | — | A log line per replaced shader |
| `F4RHI_DXIL_RT` | 1 | 0 | — | — | Forward surfaces rebuilt to take the traced sun |
| `F4RHI_FWD_FLOOR_EFFECT`, `_FWD_FLOOR_WATER`, `_FWD_FLOOR_LIGHTING`, `_FWD_BIAS`, `_FWD_SLOPE`, `_FWD_MAXDIST`, `_FWD_CUTOUT` | numbers | 0.35, 0, 0, 2.0, 0.002, 0, 1 | — | — | Tuning of the forward-surface sun shadow |
| `F4RHI_GGX` | 0 / 1 / 2 | 0 | 1 (ini) | restart | GGX replacement light shaders (2: comparison mode) |
| `F4RHI_GGX_PACKS`, `_GGX_SET` | file list, index | none, 0 | — | — | Further GGX sets and the starting set |
| `F4RHI_PSOCACHE` | 0 | on | — | — | Pipelines kept on disk between runs |
| `F4RHI_PSOASYNC` | 0 / 1 / 2 | 0 | — | — | Pipelines compiled off the draw thread |
| `F4RHI_PSOSPEC`, `_PSOSPEC_MS`, `_PSOSPEC_HOLD`, `F4RHI_PSOPAIRS` | N, ms, 1, file | 0, 60000, 0, a file beside the executable | — | — | Pipelines created ahead on speculation |
| `F4RHI_PSOPLAN` | 1, 0 | 1 with a plan file, else 0 | — | — | Compiles an offline plan's pipelines at first launch |
| `F4RHI_PSOPLAN_FILE`, `_DATA`, `_CMD`, `_LAYERS` | path, folder, command, mask | a file beside the executable, `Data`, none, 7 | — | — | Plan file, data folder, generator command, layers |
| `F4RHI_PSOPLAN_HOLD`, `_THREADS`, `_BG`, `_KEEP`, `_SLICE`, `_TIMES` | various | hold 60 s; CPUs less 2; CPUs / 4; 0; none; 0 | — | — | The plan's hold, thread counts and measurement aids |

#### Upscaling, HDR, latency

| Switch | Values | Built-in default | Play | Options | What it does |
|---|---|---|---|---|---|
| `F4RHI_DLSS` | 0 / 1 / `dlaa` / `quality` / `balanced` / `performance` | off | `balanced` (ini) | live since 1.4.5 | DLSS in place of the game's anti-aliasing, and the render size |
| `F4RHI_UPSCALER` | `dlss` / `fsr` / `xess` | `dlss` | — | live since 1.4.5 | Whose upscaler runs in the mode `F4RHI_DLSS` names (`upscalers.md`) |
| `F4RHI_UPSCALER_SHARPEN`, `F4RHI_UPSCALER_CHECK` | 0 to 1; 1 | 0; 0 | — | — | FSR's own sharpening pass; the maker's checks of its inputs, in the log |
| `F4RHI_RAYREGEN` | 0 / `nolamps` / 1 | 0 | — | live | AMD's Ray Regeneration cleans the traced light, without or with the lamps (`fsr_rayregen.md`) |
| `F4RHI_RAYREGEN_LEVEL`, `F4RHI_RAYREGEN_METAL` | 0 / 1 | 1, 1 | — | live | 0: the bounced light's brightness as AMD's library gives it; metal's bounced light from it too |
| `F4RHI_RAYREGEN_SIGNALS`, `F4RHI_RAYREGEN_STABILITY`, `F4RHI_RAYREGEN_VALIDATE` | `sun`, `gi`, `reflections`, `lamps`; 0 to 1; 1 | unset; 0 with reflections, else 1; 0 | — | the first live | only these signals; AMD's stability bias; AMD's checks of every call, in the log |
| `F4RHI_UPSCALER_TEST` | nodlss, intel | unset | — | — | as if DLSS could not run (and the card were Intel's), to try the fallback on an NVIDIA card |
| `F4RHI_DLSS_PRESET` | letter / `latest` | NGX's default | — | — | DLSS model preset |
| `F4RHI_DLSSFLAGS`, `F4RHI_DLSSJITTER`, `F4RHI_DLSSPHASES`, `F4RHI_DLSSMIPBIAS` | bits, sign, N, float | 16, 1.0, by ratio, by ratio | — | — | Create flags, jitter sign, sequence length, mip bias |
| `F4RHI_DLSSMENUS` | 1 | 0 | — | — | DLSS also runs in menus (stalls; test only) |
| `F4RHI_DLSSTEST` | 1 / 2 / 3 | 0 | — | — | Skips parts of the DLSS call |
| `F4RHI_RENDERSCALE` | ratio | from the DLSS mode | — | — | Holds the engine's dynamic resolution at one ratio |
| `F4RHI_DLSS_RR` | 1 | 0 | 1 (ini) | live since 1.4.5 | Ray Reconstruction denoises the traced light |
| `F4RHI_DLSS_RR_PRESET`, `F4RHI_DLSS_RR_RAW` | letter; 1 | default; 0 | — | — | Model preset; skip the linear detour |
| `F4RHI_DLSS_RR_HEADROOM` | 1 | 0 | 1 (set line; built into the release) | — | With HDR output, Ray Reconstruction's round trip keeps highlights up to the display's peak; nothing without both |
| `F4RHI_DLSS_RR_HUE` | 0 to 100 | 60 | — | live | How far Ray Reconstruction's input goes to linear light by one factor for the three channels; 0: each by its own |
| `F4RHI_HDR_COLOUR` | 0 to 100 | 100 | — | live | HDR highlights keep the hue and saturation of the SDR picture |
| `F4RHI_GI_SUNSCALE` | 0 to 4 | 1 | 2.3 | live | Strength of bounced sunlight. Above 1 the even sky light outdoors goes down to 0.9 unless `F4RHI_GI_AMBSCALE` is set |
| `F4RHI_GI_COLOUR` | 0 to 100 | 50 | 55 | live | Bounced light: 100 its own colour, 0 the hue of the game's ambient |
| `F4RHI_GI_SPOTS` | 0 or more | 1 | — | live | A bounced ray far brighter than those around it shares its light out among them before our own filter; 0: not. Not under Ray Reconstruction |
| `F4RHI_GI_YOUNG` | 0 to 255 (frames) | 12 | — | live | For so many frames after a surface has come into view our own filter smooths its bounced light without regard to brightness; 0: not (3.5) |
| `F4RHI_FAR_COLOUR` | 0.5 to 1.5 | 1.25 | — | live | Saturation of distant sunlit surfaces |
| `F4RHI_DLSS_RR_FIREFLY`, `F4RHI_DLSS_RR_KNEE` | k; 0..1 | 0 (off); unset (the old curve) | — | — | Limit on single bright pixels of the model's input (darkens; rejected); gentler round-trip curve (not measured) |
| `F4RHI_DLSS_RR_DUMP` | 1 | 0 | — | — | Diagnostic: writes the model's inputs and output of one frame at each named shot |
| `F4RHI_RR_GIHALF` | 1 / 2 | 0 | — | — | Indirect light on a half grid under Ray Reconstruction |
| `F4RHI_DLSS_HDR` | 0 / 1 | 0 | — | live | DLSS before post-processing ("Upscale before effects") |
| `F4RHI_DLSS_HDR_FLAGS`, `_STRETCH`, `_KEEPJITTER` | bits, bits, 1 | 25, 31, 0 | — | — | Tuning of that path |
| `F4RHI_MV` | bit mask 0..15 | 0 | — | — | Motion-vector corrections (1 wind, 2 distant objects, 4 clear, 8 fill) |
| `F4RHI_HDR` | 0 / 1 / `hdr10` / `scrgb` / `force` / `forcescrgb` | off | 1 (ini) | restart | HDR output |
| `F4RHI_HDR_BRIGHTNESS` | 50..250 | 100 | — | live | Percent of paper white: "HDR brightness (%)" |
| `F4RHI_HDR_PAPERWHITE` | 40..1000 | 200 | — | restart | Nits of scene white at 100 % |
| `F4RHI_HDR_PEAK` | nits | 0: as the display reports | — | restart | Brightest value sent |
| `F4RHI_HDR_UI`, `_HDR_SHOULDER`, `_HDR_GAMUT`, `_HDR_GAMMA`, `_HDR_TONEMAP`, `_HDR_UICLAMP` | various | paper white, 0.5, 0, 2.2, on, on | — | — | Interface level and tone-curve tuning |
| `F4RHI_FG` | `auto` / 2.. | 0 | — | live since 1.4.5 (Off / 2x) | DLSS frame generation |
| `F4RHI_FGCEILING`, `_FGHUD`, `_FGMATRIX`, `_FGSLACK` | fps, 0, 1, fraction | unset, 1, 0, 0.5 (per the document) | — | — | Frame-generation pacing and inputs |
| `F4RHI_REFLEX` | 0 / 1 / 2 | 0 | 1 (ini) | restart | NVIDIA Reflex (2: with boost) |
| `F4RHI_FRESH` | 0, 3 | 0 | 3 | live | Low input latency, no row in the menus: the wait for the frame rate comes before the game reads the mouse and the gamepad, not after (3.10) |
| `F4RHI_REFLEXFPS` | fps | just under the display's refresh | — | restart | Frame limit held by Reflex |
| `F4RHI_REFLEXMARKERS` | 1 | 0 | — | — | Driver may optimise from the markers |
| `F4RHI_FPSCAP` | fps | 0 | — | live | Own frame cap before the present |

#### Ray scene and casters

| Switch | Values | Built-in default | Play | Options | What it does |
|---|---|---|---|---|---|
| `F4RHI_CASTERS` | 1 | 0 | 1 (ini) | restart | Objects outside the view still cast traced shadows |
| `F4RHI_CASTER_RANGE` | 1000..40000 | 10000 | 16000 (ini; the release default stays 10000) | live | Distance objects are kept as casters |
| `F4RHI_CASTER_SKINRANGE`, `_CASTER_SCAN`, `_CASTER_NEED`, `_CASTER_NOT` | units, N, mask, mask | the range, 4096, 0x200 (bit 9), 0xC000000 (bits 26 and 27) | — | — | Caster feed tuning |
| `F4RHI_PLAYERSHADOW` | 0 / 1 | 0 | 0 (ini) | live, not offered in menus | First-person body casts a shadow (withdrawn) |
| `F4RHI_LODCASTERS` | 1 / 2 | 0 | 1 (launcher) | — | Distant stand-in blocks cast sun shadows (2: terrain too) |
| `F4RHI_LODCASTERS_TREES` | 0 / 1 | unset: solid sheets | 1 (launcher) | — | Distant trees cast by their leaf cut-outs (0: left out) |
| `F4RHI_LODCASTERS_RANGE` | 0, 1000 to 300000 (units) | 24000 | — | live | "Distant shadows": how far away distant stand-ins cast sun shadows (0: none) |
| `F4RHI_LODCASTERS_TREES_TEX`, `_LODCASTERS_MAXTRIS`, `_LODCASTERS_RANGES` | size, N, flag | ?, 1500000, off | — | — | Distant-caster atlas size and limits |
| `F4RHI_LODDIST`, `F4RHI_LODDIST_TERRAIN` | 0.25..4 | 1.0, 1.0 | — | — | Multiplier on the game's LOD switch distances |
| `F4RHI_MOVEKEEP` | 1 / 2 | 0 | 1 (launcher) | — | Moved objects keep their place in the ray scene |
| `F4RHI_SKINFEED` | 0 / 1 | 1 | — | — | Skinned casters outside the view are fed to the ray scene every third frame, and a lost turn is made up; 0: as before, with gaps |
| `F4RHI_KEEPABOVE` | 0 / 1 | 1 | — | — | Instances hidden by a node above them, or left behind by a change of space, are dropped |
| `F4RHI_MOVEDTOL` | 0..100 | byte compare | — | — | Tolerance before an instance counts as moved |
| `F4RHI_BLASPOOL` | 1 | 0 | 1 (launcher) | — | Bottom-level structures pooled in shared buffers |
| `F4RHI_BLASRATE` | N | 512 | 64 (launcher) | — | Most new bottom-level structures a frame |
| `F4RHI_TLASTRACE` | 0 / 1 | 1 | — | live | The top level of the ray scene is built for fast tracing (`PREFER_FAST_TRACE`); 0: for a fast build, as before |
| `F4RHI_READBATCH` | 1 | 0 | 1 (launcher) | — | Mesh read-backs batched: one GPU wait a frame |
| `F4RHI_CUTOUTS`, `F4RHI_PERSIST`, `F4RHI_BUFFERHOLD`, `F4RHI_TILEDHOLD`, `F4RHI_LIFEGUARD` | 0 | all on | — | — | Cut-outs, instance persistence, buffer references, the tiled-lighting hold, the lifetime lock |
| `F4RHI_CUTOUT_VALPHA`, `F4RHI_POSEFRESH` | 0 | on | — | — | Vertex alpha in the rays' cut-out test; one pose per game frame |
| `F4RHI_CUTOUT_CULL` | 0 | on | — | — | Triangles of cut-outs that the alpha test can never show are left out of the structures |
| `F4RHI_POSECHECK`, `F4RHI_PICK` | 1; `x,y;x,y` | off | — | — | Diagnostics: poses compared with the game's; meshes along a pixel's ray listed at a `shot pick...` |
| `F4RHI_NOREFIT`, `F4RHI_SKINCPU`, `F4RHI_SCENEFIX` | 1 | 0 | — | — | No refits; CPU skinning; freed pool ranges held back |
| `F4RHI_GEOCHECK` | 0 / 1 / 2 | 1 | — | — | Checks on game geometry before it enters the scene |
| `F4RHI_RTGLASS` | 1 | 0 | — | — | Blended glass joins the ray scene |
| `F4RHI_RTTRANSMIT` | 0 / 1 / 2 | 0 | — | restart | Light through foliage (2: thin sheets too) |
| `F4RHI_RTTRANSMIT_STRENGTH`, `_LAYERS`, `_TINT`, `_FLAT` | floats | 0.35, 3, 1, 0.25 | — | — | Transmission tuning |
| `F4RHI_RTBIASMAX` | float | 16 (64 with LOD casters) | — (64 in effect) | — | Cap on the ray start offset |
| `F4RHI_RTDENOISE` | 0 / `nrd` | own denoiser | — | — | Denoiser off, or NRD |
| `F4RHI_NRDJITTER`, `F4RHI_NRDNORMAL` | sign; 0..3 | -1, 2 | — | — | NRD input conventions |
| `F4RHI_RTGEONORMAL`, `F4RHI_RTRESCUE`, `F4RHI_RTJITTEREXACT`, `F4RHI_RTSKIPFLAT` | 0 / 1 | 1, 1, 0, 1 | — | — | Denoiser edge tests and history fetch |

#### Sun shadows, god rays, contact shadows

| Switch | Values | Built-in default | Play | Options | What it does |
|---|---|---|---|---|---|
| `F4RHI_SHADOWS` | 1 | 0 | 1 (ini) | restart | Ray-traced sun shadows in place of shadow maps |
| `F4RHI_SOFTSHADOWS` | 1 | 0 | 1 (ini) | restart | Sun shadows soften with distance |
| `F4RHI_SUNCASCADES` | bit mask (0x5f) | 0 | 95 (ini) | restart | Which of the game's cascade work is left out |
| `F4RHI_SUNRADIUS`, `F4RHI_RTSPP`, `F4RHI_BACKSUN` | degrees, 1..16, 0 / 1 / 2 | 0.27, 1, on | — | — | Sun size, rays a pixel, sunward trace of back faces |
| `F4RHI_CONTACTSHADOWS` | 1 | 0 | 1 (launcher) | — | Depth-buffer march where things touch |
| `F4RHI_CONTACTSHADOWS_LEN`, `_REACH` | floats | 0, 1000 | — | — | March length and reach |
| `F4RHI_GODRAYS` | 1 | 0 | 1 (ini) | restart | Sun shafts traced against the scene |
| `F4RHI_GODRAYS_SCALE` | 0 or more | 1 | 20 (ini) | live | Shaft intensity |
| `F4RHI_GODRAYS_PACK`, `_WARM`, `_DARK` | 0 / 1 | 0, 0, 0 | 1, 1, 1 (launcher) | — | Packed trace; pipelines on own threads; dark frames skipped |
| `F4RHI_GODRAYS_STRIDE` | 4 | 2 | 4 (launcher) | — | One pixel in 16 traced |
| `F4RHI_GODRAYS_CS` | 0 / 1 | by the card: 1 on all but NVIDIA's | — | — | The shafts are traced by a compute shader; the same picture |
| `F4RHI_GODRAYS_OPAQUE`, `_OLD` | 1 | 0, 0 | — | — | Cut-outs stop shafts; the three above forced off |
| `F4RHI_GODRAYS_STEPS`, `_DIST`, `_UNIT` | numbers | 4 (8 without `F4RHI_GODRAYS_KEEP`), 12000, 0.01428 | — | — | Shaft march tuning |
| `F4RHI_AIR` | 0 to 3 | 0 | 0.25 | live | Ground fog and the sun's beams in it, carried by the shaft rays |
| `F4RHI_FOG_STYLE` | 0, 1 | 0 | 0 | live | 1: the outdoor air of version 1.0, no ground fog and the distance fog at 0.12; the rows of both keep their values and rest |
| `F4RHI_AIR_WARM` | 0 / 0.5 / 1 | 0 | 0.5 | live | Beams in the ground fog are amber toward the sun, as the original game's |
| `F4RHI_AIR_HEIGHT`, `_SUN`, `_SHADE`, `_GLOW`, `_WIND`, `_LEAST`, `_SKY` | numbers | tuned | — | — | Ground fog tuning (`water.md`) |
| `F4RHI_GODRAYS_JITTER` | 0, 1 | 1 | — | — | The shaft rays' samples move every frame, for the upscaler to average |
| `F4RHI_GODRAYS_KEEP` | frames | 16 | — | — | Shafts and ground fog averaged over that many frames, following the camera; 0: each frame by itself (`water.md`) |
| `F4RHI_GODRAYS_LONE` | 0, 1 | 1 | — | live | That average is no longer thrown away by one unlucky frame, nor by things alone at their distance: no flicker behind beams (`water.md`) |
| `F4RHI_GODRAYS_EDGES` | 0, 1 | 1 | — | live | Traced blocks that hold a near and a far surface take one of the two in a fixed pattern |
| `F4RHI_SCENEHOLD` | 0, 1 | 1 | — | live | Large pieces (radius of 60 units or more) stay in the ray tracing scene for 900 frames after a view last drew them, out to 14,000 units: their shadows and bounced light no longer come and go. Returns of large pieces over the walk 1,830 -> 51, frame time unchanged |
| `F4RHI_DITHER` | 0, 1 | 1 | — | — | Noise of less than one step before Ray Reconstruction's picture is rounded: no contour lines in dark haze |
| `F4RHI_GRASS_FAR` | 0 / 3 / 4 | 0 | — | live | Grass beyond the loaded cells, from `f4rhi_grass.bin` |
| `F4RHI_GRASS_BUILD` | `x0,y0,x1,y1[,World]` | off | — | — | Records `f4rhi_grass.bin` (a test run; never save in it) |
| `F4RHI_AO` | 1 | 0 | — | restart (labelled "Contact shadows") | Ray-traced ambient occlusion |
| `F4RHI_AORADIUS`, `F4RHI_AORAYS`, `F4RHI_AOPOWER`, `F4RHI_AOCULL` | numbers | 200, 6, 1.5, 1 (ray flag 0x10: triangles facing away are skipped) | — | — | AO tuning |
| `F4RHI_SAO` | 0 | the game's setting | — | — | 0 holds the game's own ambient obscurance off |

#### Indirect light

| Switch | Values | Built-in default | Play | Options | What it does |
|---|---|---|---|---|---|
| `F4RHI_GI` | 0 / 1 / `restir` | 0 | 1 (ini) | restart (menus offer 0, 1) | One bounce of traced indirect light |
| `F4RHI_GI_RESTIR` | 1 | 0 | — | — | Same as `F4RHI_GI=restir` |
| `F4RHI_GI_SPP`, `_GI_BLEND`, `_GI_AMBSCALE`, `_GI_FLOOR`, `_GI_SUN` | numbers | 1, 1, 1 (0.9), auto, auto | — | — | Indirect pass tuning |
| `F4RHI_GI_LIGHTS`, `_GI_EMISSIVE`, `_GI_ALBEDO`, `_GI_LIT`, `_GI_BACKFACE` | numbers | 2, 1.0, 0.5, 0, 0 | — | — | What hits are lit by, and their colour |
| `F4RHI_GI_BOUNCES` | N / `all` | 1 | — | — | Further bounces (2 or more switch the cache on) |
| `F4RHI_GI_INDOORS` | 0 / 1 / 2 | 0 | — | live | Interiors only: further bounces added (2: brighter) |
| `F4RHI_GI_INDOORS_BRIGHT` | number | 2 | — | — | What value 2 multiplies the cache's light by |
| `F4RHI_CHARLIGHT` | 0 / 1 | not set (the game's) | 0 | live | NPC self-lighting: the game's extra light on characters, which no shadow stops |
| `F4RHI_GI_CACHE` | 0 / 1 / 2 | 0 | — | — | Radiance cache mode |
| `F4RHI_GI_CACHE_SCALE`, `_AMB`, `_HISTORY`, `_CELL`, `_BUDGET`, `_CELLS`, `_JITTER`, `_VIS` | numbers | 1, ?, 4, 16, 65536, 19 (log2), 0.5, 1 | — | — | Cache tuning |
| `F4RHI_GI_RESTIR_TEMPORAL`, `_SPATIAL`, `_VISIBILITY`, `_VALIDATE`, `_RATE`, `_NEIGHBOURS`, `_HISTORY`, `_DENOISE_HISTORY` | numbers | 1, 1, 1, 1, 1, 3, 6, 12 | — | — | ReSTIR parts and counts |

#### Lamps

| Switch | Values | Built-in default | Play | Options | What it does |
|---|---|---|---|---|---|
| `F4RHI_LIGHTSHADOWS` | 1 | 0 | 1 (ini) | restart | Local lights lit and shadowed by the traced pass |
| `F4RHI_LIGHTSHADOWS_SHADE` | 0..252 | 64 | 40 (ini) | live | How far a lamp's own fitting may shadow it |
| `F4RHI_LIGHTSHADOWS_RANGE`, `_CANDIDATES`, `_RAYS`, `_HALF`, `_MAPS` | numbers | 8000, 32, 1, 1, 0 | — | — | Reach, lights tried a pixel, rays, half resolution, game shadow maps skipped |
| `F4RHI_LIGHTSHADOWS_DENOISE`, `_HISTORY`, `_ATROUS`, `_TEMPORAL`, `_SPATIAL` | numbers | 2, 24, 3, 0, 1 | — | — | Lamp denoiser and reuse |
| `F4RHI_LIGHTSHADOWS_SIZE`, `_NEAR`, `_BODYSIZE`, `_BOX`, `_FP`, `_GGX` | numbers | 0, 16, 8, 1, 0, follows `F4RHI_GGX=1` | — | — | Light size, near offset, body source size, box lights, first-person trace, GGX highlights |
| `F4RHI_LIGHTFILL` | 0..4 | 3 (removed) | 2 (ini) | restart | What happens to fill lights |
| `F4RHI_LIGHTFILL_SCALE` | 0..4 | 0.25 | 0.5 (ini) | live | Brightness kept by dimmed fills |
| `F4RHI_LIGHTFILL_NEAR`, `_SIZE`, `_GI` | numbers | auto, 32, 1 | — | — | Fill-light tuning |
| `F4RHI_LIGHTCLASS` | 1 | 0 | — | — | Forces the classifier on |
| `F4RHI_LIGHTCLASS_EMISSIVE`, `_EMISSIVE_MIN`, `_EMISSIVE_MAX`, `_SIGNS`, `_SHADOW`, `_MODEL`, `_OWNER`, `_FILL_RADIUS`, `_FILL_INTENSITY`, `_EMIT`, `_SHAPE`, `_SETTLE` | numbers | 0.25, 48, 256, 1, 1, 1, 1, 0, 0, 0.02, 96, 30 | — | — | The classifier's rules |
| `F4RHI_LIGHTCLASS_FILE` | path | `f4rhi_lightclass.txt` | — | — | Per-light overrides |
| `F4RHI_LIGHTRING` | 0 | on | — | — | Light buffers taken in turn from three sets |
| `F4RHI_EMISSIVE_LIGHTS` | 1 | 0 | — | — | Glowing shapes become lights |
| `F4RHI_EMISSIVE_LIGHTS_SCALE`, `_CAP`, `_RADIUS`, `_MIN`, `_GLOWMAP`, `_MATCH`, `_MAX`, `_FADE`, `_GI`, `_LIST` | numbers | 1, 0.6, 256, 40, 0.3, 1, 32, 45, 1, 0 | — | — | Emissive-light tuning |
| `F4RHI_PIPBOYLIGHT_MODE` | 0 / 1 / 2 | 0 | — | live | Pip-Boy light: game's own, with shadows, flashlight |
| `F4RHI_PIPBOYLIGHT_WIDTH` | 25 to 250 | 100 | — | live | "Flashlight size (%)": the width of the flashlight's circle; 200 is twice as wide. Also a power armour's headlamp in flashlight mode |
| `F4RHI_PIPBOYSHADOW` | 1 | 0 | — | — | Mode 1 when the mode is unset |
| `F4RHI_PIPBOYSHADOW_HEADLAMP`, `F4RHI_PIPBOYLIGHT_ANGLE`, `_INNER`, `_SPILL`, `_REACH`, `_GAIN`, `_FOLLOW`, `_SIZE`, `_OFFSET` | numbers | 1, 35, 22, 0.005, 2, 4, 0.07, 3, -10,-8,0 | — | — | Shape of the Pip-Boy light and headlamp |
| `F4RHI_PIPBOYLIGHT_FP` | 0 / 1 / 2 | 1 | — | — | What the light gives first-person pixels: nothing, what the game gives them, light from the pass's place |
| `F4RHI_PIPBOYLIGHT_RAYS` | 1 / 2 | 1 | — | — | 2: its shadow rays every other frame (measured dearer offline) |
| `F4RHI_PIPBOYLIGHT_TEST` | `sphere` | — | — | — | Test only: a headlamp is taken as the Pip-Boy's round light |
| `F4RHI_LOCAL`, `F4RHI_LIGHTNEAR`, `F4RHI_LLRECT` | 1, float, 0 | 0, 16, on | — | — | The older local-light shadow pass (2026-12-23) |

#### Reflections

Defaults are given as full profile / lite profile where they differ.

| Switch | Values | Built-in default | Play | Options | What it does |
|---|---|---|---|---|---|
| `F4RHI_METAL` | 0 / 1 | 0 | — | restart | Metal told apart and drawn as metal (3.2, `materials.md`) |
| `F4RHI_METAL_AMOUNT`, `_BODY`, `_F0`, `_GAIN`, `_VIEW` | numbers | 100, 35, 60, 5, 0 | — | live | How far metal is changed; a test view |
| `F4RHI_RTREFLECT` | 0 / 1 / `lite` / `metal` | 0 | 0 (ini; `lite` until the last day) | restart | Ray-traced reflections (3.7) |
| `F4RHI_RTREFLECT_RAYS` | 1 / 2 / 4 | 1 | — | live | Metal: a ray for every pixel, one in 2, one in 4 |
| `F4RHI_RTREFLECT_LIMIT` | number | 0 (2 with `_RAYS=4`) | — | live | A ray at most so many times its brightest neighbour; 0: no limit |
| `F4RHI_RTREFLECT_HIT` | 0 / 1 | 1 | — | live | Ray Reconstruction is told how far the rays went |
| `F4RHI_RTREFLECT_STEADY`, `F4RHI_RTREFLECT_SOFTGATE` | 1; 1 | 0; 0 | — | — | One-ray samples limited and history kept while standing; gloss gate filtered over the surface (3.7) |
| `F4RHI_RTREFLECT_RES` | 1 / 2 / 4 | 2 / 4 | — | — | One ray per N x N pixels |
| `F4RHI_RTREFLECT_GLOSS` | 0..1 | 0.3 / 0.4 | — | — | Least gloss traced |
| `F4RHI_RTREFLECT_RAYLEN`, `_MAXDIST` | units | 16384 / 4096; ? / 8192 | — | — | Ray length; distance from the camera traced |
| `F4RHI_RTREFLECT_MISSKEEP`, `_ENVONLY`, `_GROUND`, `_SHADED` | 0 / 1; 0..1 | 0 / 1; 0 / 1; 1 / 0; 1 / 0.5 | — | — | Misses keep the cube map; cube-mapped surfaces only; ground traced; share an off-screen hit takes |
| `F4RHI_RTREFLECT_ENVGAIN` | 0..100 | 1.0 (0 with lite and GGX) | — | — | Weight of the game's cube-map term |
| `F4RHI_RTREFLECT_RRRAW` | 0 / 1 | 1 / 0 | — | — | Raw trace handed to Ray Reconstruction |
| `F4RHI_RTREFLECT_DENOISE`, `_REUSE`, `_CUBE`, `_MODEL`, `_HISTORY`, `_JITTER` | numbers | on, on, 0, ?, 24, 1 | — | — | Denoiser, reuse of last frame, weighting, history |
| `F4RHI_RTREFLECT_WATER` | 1 | 0 | — | — | Water mirrors what stands over it (lite only) |
| `F4RHI_RTREFLECT_WATER_GAIN`, `_WATER_REACH`, `_WATER_MAXDIST` | numbers | 1, 4096, 12000 | — | — | Water tuning |

#### Screens under a render scale

| Switch | Values | Built-in default | Play | Options | What it does |
|---|---|---|---|---|---|
| `F4RHI_LOADSCALE` | 1 | 0 | 1 (ini) | live | Loading screens fill the output |
| `F4RHI_PIPBOYSCALE` | 0 / 1 / 2 | 0 | 1 (ini) | live | World keeps the render scale behind the Pip-Boy (2: all such screens) |
| `F4RHI_POSTSCALE` | 1 | 0 | 1 (ini) | live | Effects after DLSS (VATS) fill the output |
| `F4RHI_POSTSCALE_DEPTH` | 0 | on | — | — | Depth stretched for those effects |
| `F4RHI_FLARESCALE` | 1 | 0 | 1 (ini) | live | Sun glare tested at the render scale |
| `F4RHI_MENUSCALE` | 1 | 0 | 1 (launcher) | — | Held frames (pause menu) fill the screen |
| `F4RHI_MENUAA` | 1 | 0 | 1 (switch) | live | The upscaler goes on behind workbenches and the pause menu (3.11) |
| `F4RHI_COMPOSITEVIEW` | 0 | on | — | live | Diagnostic. 0: reflections and fog take the direction as the game does, wrong below full resolution (3.2) |

#### Smoothness, hitches, loading

| Switch | Values | Built-in default | Play | Options | What it does |
|---|---|---|---|---|---|
| `F4RHI_SMOOTH` | 1 | 0 | 1 (ini) | restart | Master switch: gives the next four rows their "smooth" values |
| `F4RHI_RTWORKERS`, `F4RHI_SCENEJOBS` | `auto` / N; N | 0; 3 with `SMOOTH` | — (3 in effect) | — | Scene helper threads (two names for one count) |
| `F4RHI_CASTER_THREAD`, `F4RHI_SCENEPREP`, `F4RHI_BLASBATCH`, `F4RHI_BLASNEAR`, `F4RHI_READASYNC` | 0 / 1 | 0; 1 with `SMOOTH` | — (1 in effect) | — | Feed on its own thread, mesh preparation, batched builds, nearest first, asynchronous read-backs |
| `F4RHI_BLASMS`, `F4RHI_SWEEPMS` | ms | 0; 1.5 and 0.5 with `SMOOTH` | — | — | Per-frame budgets for builds and the sweep |
| `F4RHI_SCENERING` | 0 / 2..4 | 0; 3 with `SMOOTH` | — | — | Build buffers used in turn |
| `F4RHI_STATICCHECK` | N | every frame | — | — | Unregistered instances looked at every Nth frame |
| `F4RHI_SCENEEARLY` | 0 / 1 | 1 | — | — (read again while running) | The walk of the instance table runs on the scene threads from the frame's first draw on; the build collects it (`main_thread_cost.md`, last section) |
| `F4RHI_SCENEDEFER` | 0 / 1 | 1 | — | — (read again while running) | Registered objects are only noted by the game's threads and looked at on the scene threads. Needs `F4RHI_SCENEEARLY` |
| `F4RHI_FEEDLATE` | 0 / 1 | 1 | — | — (read again while running) | The poses of skinned casters no view shows are only noted before the scene build and made after it, up to the present (`main_thread_cost.md` 11). Needs `F4RHI_SCENEDEFER` |
| `F4RHI_READMS` | ms; 0: no limit | 1 | — | — | Mesh read-backs of one frame stop after this long |
| `F4RHI_CASTERCULL`, `_CASTERCULL_REACH` | 1; units | 0; 4000 | — | — | Casters culled by shadow direction |
| `F4RHI_RELEASEMS` | 0..20 ms | 0 | 1 (ini) | restart | Freed objects destroyed within a budget a frame |
| `F4RHI_RELEASETHREAD` | 0 / 1 | on with `PLACED=2` or `SMOOTH=1` | — (on in effect) | — | Releases on their own thread |
| `F4RHI_PLACED` | 0 / 1 / 2 | 0 | 2 (ini) | restart | Textures and buffers placed in shared heaps (2: the pool) |
| `F4RHI_PLACED_AHEAD`, `_NODATA`, `_UPLOAD`, `_ZEROED`, `_MB`, `_COMMITMB`, `_TRIMSEC` | numbers | 1, 1, 1, 0, 8192, 3072, 20 | — | — | Pool parts and budgets |
| `F4RHI_VRAM_MB` | 2048 up | the card, at most just under 16 GB | — | — | Ceiling for our video memory. It can only lower the built-in one |
| `F4RHI_LOADHOLD` | 0..30 s | 0 | 5 (ini) | restart | Loading screen stays until the scene has caught up |
| `F4RHI_LOADHOLD_BLACK` | 0..20 s | off | — | — | A black hold after a load |
| `F4RHI_LOAD` | bit 0 | 0 | — | — | The game's present barrier not raised |
| `F4RHI_FRAMETIME` | bit mask (0xff7f) | 0 | 0x801 (launcher) | — | Frame-rate corrections by bit (3.12) |
| `F4RHI_GAME_TEXPACE`, `_GAME_TEXSWAPS`, `_GAME_LOADPOLL` | various | off | — | — | Game-side texture pace, swaps a frame, load poll |
| `F4RHI_GAME_POSTLOAD` | 1 to 4 | off (the game's 5) | — | — | Milliseconds a frame for handing loaded files to the world (`hitches.md` 11.6) |
| `F4RHI_REPORTS` | 1 | 0 | — | — | The scene census in the log. It costs 3 to 6 ms in the frame it runs in |
| `F4RHI_HITCH_WHOLE` | 1 | 0 | — | — | The main thread's samples are kept for whole frames, sorted into long, loading and ordinary ones: which functions the time goes to |
| `F4RHI_PROFILE_RAW` | 1 | 0 | — | — | The main thread's samples go to `f4rhi_prof.bin` for `devtools\prof_raw.py` |
| `F4RHI_TEX_THREADS` | 0 to 12 | 0 | 4 | — | Streamed textures unpacked on helper threads |
| `F4RHI_DOORSTEP` | 0, 1 | 0 | 1 | live | The first-person view does not leap on the sill of a sliding door (3.13) |
| `F4RHI_SPRINTCAM` | 0, 1 | 0 | 1 | live | The first-person camera is smoothed above 500 units a second too (3.13) |
| `F4RHI_STUCKFIX` | 0, 1 | 0 | 1 | live | A walk to a terminal, a power armor frame or a chair that is held up is noticed above 60 frames a second too (3.13) |
| `F4RHI_WALKFIX` | 0, 1 | 0 | 1 | live | A held walking direction is let go after a quarter of a second (3.13) |
| `F4RHI_RELOADFIX` | 0, 1 | 0 | 1 | live | A reload in third person goes on when the character sets off, stops or sprints (3.13) |
| `F4RHI_TPOSEFIX` | 0, 1 | 0 | 1 | live | Clips whose animation arrives late are started again (3.13) |
| `F4RHI_LANDFIX` | 0, 1 | 0 | 1 | live | A landing the animations have missed is sent again (3.13) |
| `F4RHI_TWICEFIX` | 0, 1 | 0 | 1 | live | Two kinds of grenade in the grenade slot: one of them stays (3.13) |
| `F4RHI_TEX_DETAIL` | 0 to 100 | 0 | 100 | live | "Texture sharpness (%)": mip bias of the world's textures under an upscaler, hundredths of a level |
| `F4RHI_SHARPEN` | 0 to 100 | 0 | 50 | live | "Sharpening (%)": the finished picture, behind the upscaler and before the HUD |
| `F4RHI_SHARPEN_MOVE` | 0 to 400 | 0 | 100 | live | How much more of the sharpening goes where the picture moves, percent; no row of its own |
| `F4RHI_TEX_RANGE`, `_TEX_STATS` | 1 to 40; 0/1 | 1; 0 | — | — | Distance at which textures lose size; counts in the log |
| `F4RHI_UMBRA_NOSHADOW` | 1 | 0 | 1 (launcher) | — | Visibility query skips the shadow view |
| `F4RHI_UMBRA_JOBS` | 5..8 | 0 (the game's 4 tiles) | 6 (launcher) | — | Visibility query in more tiles |
| `F4RHI_UMBRA_EARLY` | 1 | 0 | — | — | Query launched before the frame's job lists |
| `F4RHI_CULL` | 0 / 1 / 2 | 0 | — | — | Feedback occlusion culling (2: count only) |
| `F4RHI_CULL_FRAMES`, `_MARGIN`, `_GUARD`, `_SILHOUETTE`, `_EDGE`, `_AGE`, `_TYPES`, `_AT` | numbers | 3, 1, 1, 0.05, 1, 3, 0x128, 0 | — | — | Culling rules |

#### Options

| Switch | Values | Built-in default | Play | Options | What it does |
|---|---|---|---|---|---|
| `F4RHI_INI` | 0 | file used | — | — | 0: `f4rhi.ini` neither read nor written |
| `F4RHI_OPTIONS_INGAME` | 1 | 0 | 1 (launcher) | — | Rows appended to Settings > Display; also needed for the options window |
| `F4RHI_FOV_FIRST`, `_HANDS`, `_THIRD` | 70 to 130 | the game's | — | live | Field of view in degrees: the world in first person, hands and weapon, third person |
| `F4RHI_OPTIONS_WINDOW` | 0, 1, 2 | 1 | — | — | The options window (F10, or the row "Ray tracing options"). 0: off, all rows in Settings > Display. 2: taken as ready without the game, for its test |

#### Diagnostics and test-only

| Switch | Built-in default | What it does |
|---|---|---|
| `F4RHI_DEBUG`, `F4RHI_D3D12_DEBUG` | 0 | Debug layers, liveness checks, command history |
| `F4RHI_HITCH`, `F4RHI_HITCH_THREADS` | off; on | A log line per long frame; other threads sampled |
| `F4RHI_FRAMELIST` | 0 | Every frame's length to a file |
| `F4RHI_SLOWLOG`, `F4RHI_SKIPLOG`, `F4RHI_MOVEKEEP_LOG`, `F4RHI_SUNLINE_LOG`, `F4RHI_MENUSCALE_LOG` | 0 | Extra log lines |
| `F4RHI_GAME_SHIFTLOG` | off | Times each part of a loaded-area shift |
| `F4RHI_GAME_JOBLOG` | off | Times every job of the game's frame job lists (`f4rhi_jobs.bin`; `devtools\prof_jobs.py`) |
| `F4RHI_UMBRA_STATS` | 0 | Times the visibility query |
| `F4RHI_LOADPROF` | 0 | Load profiler |
| `F4RHI_PROFILE`, `F4RHI_PROFILE_BUCKETS`, `F4RHI_STACKS` | 0 | Sampling profiler |
| `F4RHI_STANDSTILL` | 1 | Report in the log when no new picture comes for 10 seconds |
| `F4RHI_GPUPROF`, `F4RHI_GPUPROF_FRAMES`, `F4RHI_GPUTIME` | 0, 600, on | GPU pass timing |
| `F4RHI_GEOSTATS`, `F4RHI_LODCENSUS`, `F4RHI_LIGHTCENSUS`, `F4RHI_DUMP` | 0 | Census and dump logs |
| `F4RHI_LISTWAIT` | 0 | Restores the GPU wait before each command list |
| `F4RHI_SCENECHECK`, `F4RHI_SCENE_DIAG`, `F4RHI_SCENE_SKIP` | 0 | Scene consistency checks (slow) |
| `F4RHI_NOCOMBINED`, `F4RHI_NOPREVIS` | 0 | The game's precombined meshes / precomputed visibility off |
| `F4RHI_FRAMESHOTS`, `F4RHI_SHOTSCALE`, `F4RHI_AB`, `F4RHI_MASKSHOT`, `F4RHI_HDR_SHOTFLOAT` | 0, 4, 0, 0, 0 | Frame captures and A/B alternation |
| `F4RHI_DUMPRT` | unset | Diagnostic: "5,7,13": these render targets and the upscaler's input at each named shot, of the frame the shot shows |
| `F4RHI_VIEW`, `F4RHI_MODES`, `F4RHI_NUMBERS` | off | Debug views |
| `F4RHI_AODEBUG`, `F4RHI_LOCALDEBUG`, `F4RHI_MASKDEBUG`, `F4RHI_MVDEBUG`, `F4RHI_GI_DEBUG`, `F4RHI_GI_CACHE_DEBUG`, `F4RHI_GI_RESTIR_DEBUG`, `F4RHI_GODRAYS_DEBUG`, `F4RHI_LIGHTSHADOWS_DEBUG`, `F4RHI_RTREFLECT_DEBUG`, `F4RHI_RTREFLECT_WATER_DEBUG`, `F4RHI_RTTRANSMIT_DEBUG`, `F4RHI_HDR_DEBUG` | 0 | Per-feature debug pictures |
| `F4RHI_HDR_PRETEND` | unset | `sdr`: the display is taken as SDR |
| `F4RHI_CONSOLE`, `F4RHI_CONSOLE_MENU`, `F4RHI_CONSOLE_AFTER` | none | Console lists for unattended runs |
| `F4RHI_TESTMENU`, `F4RHI_TESTMENU_AFTER` | off, 10 s | Opens the pause menu without input |
| `F4RHI_PATH`, `F4RHI_PATH_HOUR`, `F4RHI_PATH_WEATHER` | off, 12, 2b52a | `record` or `play`: a walk for comparison films ([3.15](#315-comparison-films-a-recorded-walk-and-a-frame-counter)); the hour and the weather it is filmed in |
| `F4RHI_PATH_AUTO`, `F4RHI_PATH_SECONDS` | off | Tests of it: starts without a key after N seconds; ends a recording after N |
| `F4RHI_COUNTER` | off (a start in Fallout Classic: on; "Frame counter" on the window's Performance page) | 1 or a caption: frames a second, frame time and curve in the picture |
| `F4RHI_PATH_KEYS` | off | While a walk is played: Space stops it, notes the second, a picture and 24 frames; Left and Right step half a second; Space goes on |
| `F4RHI_PATH_UP` | off | `units[,second]`: the walk's camera that much higher, up to that second |
| `F4RHI_BLINKLOG` | off | Objects that leave the ray tracing scene and come back, with the reason, to `f4rhi_blink.csv` |
| `F4RHI_BURST_SRC` | off | With `burst`: also the upscaler's input, sun shadow, bounced light and reflections of the same frames (`*.src`) |
| `F4RHI_FREEZE` | off, live | One finished picture shown over and over while the game runs on: what still flickers is the display's |

---

## 5. Known issues and open work

### 5.1 Unfinished in 1.3

| Item | State |
|---|---|
| **Other makers' cards** | FSR and XeSS are built in; we tried them on an NVIDIA card. One AMD card is known to run it (Radeon RX 7800 XT, Linux, FSR 4). No report of AMD under Windows or of an Intel card ([3.10](#310-dlss-ray-reconstruction-hdr-reflex)) |
| **The options window** | On by default, run in the game in one short session; F10, mouse, controller and HDR not confirmed yet ([3.13](#313-in-game-display-options)). `F4RHI_OPTIONS_WINDOW=0` brings the list of rows back |
| **Reflections on metal** | Off by default. With fewer rays than one for every pixel fine dark grain shows on bright metal; without Ray Reconstruction the pass falls back to a coarse form that speckles. The offline tests of the ray passes have not been run since the pass got its present form ([3.7](#37-reflections)) |
| **Which materials are metal** | Worked out from the material files, with a short list of corrections. Mistakes are possible; materials brought by mods have not been checked ([3.2](#metal-told-apart-from-paint-rust-and-wood-f4rhi_metal)) |
| **The older reflection profiles** | Off by default, still choices of the row "Reflections". Lite leaves a static speck pattern on chipped-paint dark metal; the full profile was never run in the game ([3.7](#37-reflections)) |
| **Pip-Boy light with shadows / flashlight mode** | Shadows is the default; the row also offers "Game's own" and "Flashlight". Good with the power-armour headlamp; the real Pip-Boy light has not been tested, and with a stand-in for it the first-person hand was white ([3.6](#36-lamp-shadows-fill-lights-and-other-local-lights)) |
| **Start from the game's own launcher** | `Fallout4.exe` started with nothing set and no `f4rhi.ini` comes up in the full play configuration (one unattended launch, 2026-12-25). A start through `Fallout4Launcher.exe` itself had not been made when this was written |

### 5.2 Known faults

| Fault | What is known |
|---|---|
| Pinpricks and a slow warble on dark surfaces under Ray Reconstruction, most visible on dark metal indoors | One-ray estimates on mostly shadowed dark surfaces hand the model sparse, very bright input pixels. A limiter on the input removes the sparkle but darkens the dark half of the picture by about 12 %; rejected. Left as it is ([3.10](#310-dlss-ray-reconstruction-hdr-reflex)) |
| Rusty car wrecks are not reflective | Their bodies are not traced at any gate tried; a rule for vehicle bodies is needed (3.7). Reflections are off by default |
| One cost check of the lamp test (`lights_test` at 3840 x 2160) fails | It belongs to `F4RHI_PIPBOYLIGHT_RAYS=2`, which is off: the option costs more than it saves in the test room (0.37 against 0.30 ms) |
| Two lines of the offline reflection test (`refl_test`) fail | Far wall panel 950 of 1,290 pixels; floor around a car roof 1,518 of 250,735. A fix made a third line fail in the lite run; reverted, waiting (3.7) |
| Black shapes on the ground seen up close while playing | Never reproduced in a test picture; the ground change of 3.7 removes one candidate; not confirmed |
| Picture brighter under Ray Reconstruction than with the own denoiser | Cause open (3.10) |
| Shadows of people who move outside the view move in steps of three frames | Their poses are kept current a third at a time ([3.4](#34-sun-shadows)); more often costs more |
| Distant mist cards shimmer under Ray Reconstruction | Suspected cause only; a game-side change exists on a branch, uncompiled |
| No flames visible at the Faneuil Hall fire | Open; no reference picture from the original renderer exists |
| Pip-Boy, VATS and Display-row fixes not confirmed by a person | No test can open these menus (3.11, 3.13) |
| (fixed on the release branch) The options row labelled "Contact shadows" controlled `F4RHI_AO` | `F4RHI_AO` is now labelled "Ambient occlusion (ray-traced)" and `F4RHI_CONTACTSHADOWS` has its own row "Contact shadows"; the rows pass the offline test and have not been seen in the game |
| (fixed on the release branch) The options row for GGX labelled value 2 "On, second set" | Value 2 is now labelled as the comparison mode and is not offered in menus |
| HDR runs without DLSS before post-processing | The HDR design recommends the pair. Under Ray Reconstruction highlights were clipped at paper white in this arrangement; fixed by `F4RHI_DLSS_RR_HEADROOM` (3.10). Without Ray Reconstruction (plain super resolution) highlight handling is unverified |
| Native mode slower than Direct3D 11 without any new feature | About 2.3 ms at the heaviest exterior at 2560 x 1440 (**A6**); not re-measured since |
| Worker-thread recording loses the device with ray-traced shadows at a cell change | Cause not found; the feature is off |
| The hitch suite's two "cull" cases fail | They belong to `F4RHI_CASTERCULL`, which is off |
| An access violation is sometimes logged when the game is quit while a line is being spoken (a crash in the original game's teardown) | Traced to the original game's own shutdown order (`SubtitleManager::HideSubtitle` called through a null pointer after the manager is destroyed); every function on the stack is byte-identical to the original and the DLL is not on it; two unattended quits ended cleanly; left unchanged |
| One access violation in `VATS::GetUpdateMult` 0x140fe3da0 through a null instance, and one at `Fallout4.exe+0x6122e2` after a quick pair of cell changes | Each seen once; in the game, not the DLL; not attributed |
| HUD health bar and part of the compass missing after a window resize in native mode | Seen in captures on 2026-12-24; not followed up |
| The game's own screenshot key and save thumbnails under HDR | Expected black; not checked |

### 5.3 Open work

- **The first start through the game's own launcher** (5.1).
- **`F4RHI_GAME_POSTLOAD`**, less time a frame for handing loaded files to the world at high frame rates: the job itself gets shorter, fewer long
  frames were not shown in ten walks. Off until somebody has looked for things that appear late.
- **Open decisions:** emissive lights on or off; which GGX set; whether the ground shapes are gone.
- **Built and never run in the game:** the full reflection profile, ReSTIR GI outside Ray Reconstruction, the
  radiance cache as a default, NRD, light through thin surfaces, DLSS before post-processing, the motion-vector
  corrections, the pipeline plan, the game-side loading switches, `F4RHI_SCENEFIX`.
- **Needs a person at the controls:** `F4RHI_FRAMETIME` bits 1 to 6 (cloth, slow motion, movement, lock-picking,
  workshop rotation); frame generation's pictures; every menu.
- **Not built:** hull and domain shaders in the DXIL package (tessellated pipelines stay on the originals); a
  reactive mask for transparent surfaces; the depth pre-pass as packets; engine pass code on worker threads.
- **Unaccounted:** video memory by pass, and why an interior is the peak (**P11**); the check boxes of
  `BASELINE_CHECKS.md` against its notes.
- **Reflections and the dark-surface warble** (5.1, 5.2): the untried ideas of 3.7; a limiter for Ray
  Reconstruction's input that keeps the light.
- **How the changes to the decompiled source are published:** in two forms made by scripts, a change set against
  the upstream decompilation and a full tree as one commit on it (`devtools\make_patchset.ps1`,
  `devtools\make_fulltree.ps1`).

---

## 6. Third-party components and what a builder must obtain

### 6.1 The game

**The game's files are required and are never included.** To build and run this project you need a legally owned
copy of Fallout 4 for PC, version 1.10.163: its data files, and an executable image with plain code for the
executable builder to read. The project works from such an image that already existed outside the tree (**T3**) and
gives no instructions for producing one. The original installation is never modified.

Nothing derived from the game is in the repository or may be added to it: no executable, no data archive, no shader
bytecode, no recovered shader source, no DXIL package, no pipeline plan from a data scan, no log or picture from a
run. The tools generate all of these on the builder's own machine under `.local/`, which Git ignores (**G3**).

### 6.2 Components a builder obtains themselves

None of the following is bundled, and none may be committed. Build scripts take their locations as parameters.

| Component | Needed for | Required? | Notes |
|---|---|---|---|
| The decompilation's compilers (Visual C++ 2012 Update 5 and the older toolsets it names) | Building `Fallout4.exe` | Yes | As the upstream decompilation project describes (**T2**) |
| Visual Studio 2022 with a current Windows SDK (includes dxc and fxc) | Building `f4rhi.dll` and the shader tools | Yes | **T7** |
| Python 3.10 or newer, 7-Zip | The executable builder and `devtools/` | Yes | **T1** |
| **NVIDIA DLSS SDK** (headers, `nvngx_dlss.dll`, `nvngx_dlssd.dll` for Ray Reconstruction, `nvngx_dlssg.dll` for frame generation) | DLSS, Ray Reconstruction, frame generation | For those features; `rhi/build.ps1 -NoRr` builds without Ray Reconstruction | Under NVIDIA's RTX SDKs licence. The runtime DLLs go beside the executable. Redistribution has conditions (**F9**) |
| **AMD FidelityFX SDK** 2.4.0 (headers, for Ray Regeneration those of its folder `denoisers`; `amd_fidelityfx_loader_dx12.dll`, `amd_fidelityfx_upscaler_dx12.dll` and `amd_fidelityfx_denoiser_dx12.dll` to run) | `F4RHI_UPSCALER=fsr`, `F4RHI_RAYREGEN` | Optional: without the folder the build says at run time that it has no FSR | AMD's licence: the signed DLLs may be passed on unchanged with its notice |
| **Intel XeSS SDK** 3.0.2 (headers; `libxess.dll` to run) | `F4RHI_UPSCALER=xess` | Optional, the same | Intel Simplified Software License: may be passed on unchanged with its notice |
| **NvAPI** | Reflex | Optional: stubs are built when it is absent | MIT licence |
| **Direct3D 12 Agility SDK** | A newer Direct3D 12 runtime beside the executable | See note | `devtools/add_d3d12_exports.py` adds the two exports (`D3D12SDKVersion`, `D3D12SDKPath`) by which Windows loads the runtime from `.\D3D12\` beside the executable. The script writes SDK version 616 unless another is given. It is a development aid only (the Direct3D 12 debug layer on a machine without one): the renderer uses nothing newer than DXR 1.1, which Windows' own Direct3D 12 has, and the exports and the folder are **not needed to play**. A release executable should not be given the exports; without them, or without the folder, Windows' own runtime is used |
| **NRD** (NVIDIA Real-Time Denoisers, v4.18.1) and **MathLib** (v11) | `F4RHI_RTDENOISE=nrd` | Optional (`rhi/build.ps1 -Nrd`); off in play | MathLib is MIT; NRD under its own licence. Built by `rhi/rt/nrd/build_nrd.ps1` |
| **RTXDI** | Nothing at present | No | Obtained for the lamp pass's light sampling and not used; the pass has its own |

Not used: Streamline (DLSS is driven through NGX directly), the DirectStorage SDK.

Already part of the game, not of this project, and still running through the layer: Scaleform (the interface), Bink
(video), NVIDIA HBAO+ and the NVIDIA god-ray library (the last replaced in play by the traced shafts of 3.8).

### 6.3 Files beside the executable at run time

| File | From |
|---|---|
| `Fallout4.exe` | Built from this source by the builder (`devtools/build_custom.ps1`, which ends with `devtools/add_dpi_manifest.py`: the original executable does not say that it handles display scaling, so in a folder without a HIGHDPIAWARE registry flag Windows at 150 % made a 5760 x 3240 window on a 3840 x 2160 screen) |
| `f4rhi.dll` | `rhi/build.ps1` |
| `nvngx_dlss.dll`, `nvngx_dlssd.dll` (and `nvngx_dlssg.dll` for frame generation) | The DLSS SDK |
| `amd_fidelityfx_loader_dx12.dll`, `amd_fidelityfx_upscaler_dx12.dll`, for Ray Regeneration `amd_fidelityfx_denoiser_dx12.dll`; `libxess.dll` | The FidelityFX SDK; the XeSS SDK (each optional) |
| `f4rhi_shaders.bin` | Generated from the builder's own game files by `devtools/shaders/` (needed for `F4RHI_DXIL=1`) |
| `f4rhi_grass.bin` | Recorded from the builder's own game by `devtools/build_grass.ps1` (3.8); optional, only for "Grass distance"; never pass it on |
| `f4rhi.ini` | Written by the options menu; optional |
| `f4rhi_pipelines.bin*` | Written by the layer at run time; safe to delete |

### 6.4 Requirements of the result

Windows with a GPU that supports DXR 1.1 inline ray tracing; for DLSS, Ray Reconstruction and Reflex an NVIDIA RTX
card. All testing was on an RTX 5090 at 3840 x 2160; video memory in play was 9.8 to 12.4 GB there, and
the module keeps it under 16 GB on any card. At 1920 x 1080 it was 6.6 to 8.7 GB (`system_requirements.md`); smaller cards were not tested. Script extenders and address-based plug-ins are assumed not to work
with a rebuilt executable (**G5**).
- Opening the options window at the main menu ended the game in 1.11.240 (issue 48). Three helpers it shares with the classic mode (`classic\gamemenu.inl`) called places of 1.10.163 without `RVA(...)`. All are
  translated now, and `build.ps1` stops when a file used in both versions holds such a bare address.
- No upscaler ran when the game's own anti-aliasing was off or FXAA (issue 49; `sAntiAliasing` in `Fallout4Prefs.ini`). The game then leaves out the step our upscaler works in, so the world was drawn small and
  only stretched. While an upscaler is on, the temporal anti-aliasing counts as chosen and FXAA is off (`dlss\menu_scale.inl`, `menuaa::Chosen`), in memory only. Both go back when upscaling is switched off.
- FSR 4 on Windows 10 (issue 49). It needs Shader Model 6.6, Windows 10 stops at 6.5, and AMD's library then offers FSR 3.1 at most. On Windows 10 the setup now puts Microsoft's newer Direct3D 12 runtime beside
  the game (`D3D12\D3D12Core.dll`, Agility SDK 1.621), and the loader has Windows use it when an AMD card and no NVIDIA card is there (`loader\runtime12.inl`, test in `loader\test`). If no device can be made
  with it, Windows' own is used as before. `F4RHI_AGILITY=0`: never. The log names the runtime and its shader model. Not tested on Windows 10.
