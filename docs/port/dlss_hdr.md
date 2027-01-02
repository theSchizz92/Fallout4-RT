# DLSS before post-processing (`F4RHI_DLSS_HDR`)

Written 2026-12-24 on branch `w3-hdr` (worktree `<worktrees>\hdr`, from `main` at `3a60aacd`). **Nothing here has run in
the game.** What was run: the DLL and the changed game functions compile, the layer's suite passes, and the standalone
test of section 8 on the RTX 5090 with NVIDIA's `nvngx_dlss.dll` and `nvngx_dlssd.dll` (310.9.16).

**Section 11 (2026-12-28, branch `hdr-first`) is newer than the rest**: 16-bit targets behind the upscaler, the switch in the
options window, live. Where it differs from sections 2 to 6, section 11 holds. It has run in the game (section 12).

DLSS sits in the game's anti-aliasing slot today. In this engine that slot comes after the HDR effect (bloom, eye
adaptation, tone map), depth of field and the colour LUT, so the upscaler is fed tone-mapped 0..1 colour and every
effect before it works at render size on colour that is not anti-aliased (and, with ray tracing, noisy). With
`F4RHI_DLSS_HDR=1` the upscaler runs where the scene colour is complete and still linear, and everything after it
runs at output size. Default off.

Marks: (S) read in the source, (T) shown by the test here, (G) needs the game.

## 1. The frame as it is

`Main::DrawWorld_And_UI` 0x140d3cbe0 -> `DrawWorld::Render_PreUI` 0x142857480 -> `DrawWorld::Imagespace` 0x142857110
-> menus. All of the game's full-screen targets have the output size; under a render scale the scene is drawn into
their top-left `floor(size x ratio)` rectangle. (S) throughout.

| # | Step | Where | Target | Size today |
| --- | --- | --- | --- | --- |
| 1 | G-buffer, decals, ambient occlusion, lights, composite, ray-traced terms (sun mask, local lights, AO, GI) | `Render_PreUI` up to `DeferredComposite` | RT 1 (R11G11B10 float, linear) | render |
| 2 | Forward, sky, water, blended geometry, lens flare, refraction | `Forward`, `Refraction` | RT 1 | render |
| 3 | God-ray apply (the game's, or the DLL's `F4RHI_SunGodrays(1)`) | end of `Render_PreUI` | RT 1 | render |
| 4 | VATS queries and mask | callback `DAT_146723290` = `VatsEffectControl::RenderQueriesAndMask` 0x1401e87f0 | RT 15, DS 1 / DS 4 | render |
| | **the linear HDR colour is complete here: RT 1, R11G11B10 float, values 0 and up, not clamped** | | | |
| 5 | Freeze-frame menus only: `Copy(1,15)` the first frame, `Copy(15,1)` after (whole targets) | `DrawWorld_And_UI` | RT 15 | whole |
| 6 | Image-space effects 0 to 13, RT 1 <-> RT 2, result in RT 1: sunbeams (2: reads DS 1), **HDR** (3 pixel shader or 4 compute: bloom chain RT 68 to 76 at a quarter of the full size and below, luminance to a 1x1 target, eye adaptation, tone map), refraction (5: RT 14), depth of field (6, 7: read DS 1), radial blur (8), full-screen blur (9), motion blur (10: reads RT 32), get-hit (11), full-screen colour (13) | `RenderEffectRange(0,13,1,1)` 0x1427d9e70 | RT 1 | render |
| 7 | Companion-app local map (when pending); 3D interface that wants anti-aliasing: Pip-Boy screen, scope, workbench and inspect models. Jittered. May clear DS 1 and overwrite G-buffer targets 26, 27, 29, 30 when it lights its own scene | callbacks `DAT_1467232a8`, `DAT_146723298(1)` = `Interface3D::Renderer::RenderAll(target, false)` 0x140ae6c60 | RT 1, DS 1 | render |
| 8 | Effects 15 to 21: colour LUT (15), FXAA (17), **temporal AA (18: reads RT 32, DS 1, RT 30, history RT 58 / 59; `F4RHI_DlssGame` then replaces its output)**, bokeh depth of field (20: reads DS 1) | `RenderEffectRange(15,21,1,dest)`; `ImageSpaceEffectTemporalAA::Render` 0x142874940 | destination (back buffer) | render -> **output** |
| 9 | "Use the dynamic viewport" cleared; 3D interface drawn after anti-aliasing (HUD models, power-armour HUD) | `DAT_1467232a0(dest)` = `RenderAll(target, true)` | destination | output |
| 10 | HUD-less capture for frame generation, Scaleform menus, present | `F4RHI_FgHudless`, `UI::ScreenSpace_RenderMenus` | back buffer | output |

Other paths through `Imagespace`:

- **Freeze-frame menus** (menu flag 0x20): the world is drawn once, RT 1 saved to RT 15; later frames skip
  `Render_PreUI`, restore RT 1 and still run all of `Imagespace`, with the game's anti-aliasing state set to 0 (no
  jitter, effect 18 inactive).
- **Pause menu** (`Main::DrawGamePause` 0x140d3e270): no `Render_PreUI`; `DAT_1438c5200` is false, so `Imagespace` is
  only the 3D interface and `Gamma(1, dest)`. The first pass blurs RT 1 (effect 9, called directly) and saves it to
  RT 54; later passes restore it.
- **Loading screen**: its own function (3D interface into RT 2, effects 15 and 18); no world picture, no `Imagespace`.

### How the render scale reaches a pass (S)

`BSGraphics::RenderTargetManager` (`DAT_14384fd30`): current ratios at +0xf88 / +0xf8c (`DAT_143850cb8`, `DAT_143850cbc`),
wanted ratios +0xf90 / +0xf94, "use the dynamic viewport as the default viewport" +0xfa7 (`DAT_143850cd7`). The DLL
writes ratios and flags at every present (`F4RHI_Frame`, `F4RHI_RENDERSCALE` / `F4RHI_DLSS=quality...`).

1. **Viewport.** `Renderer::UpdateViewPort` 0x141d0b020 multiplies the target's size by the ratios when +0xfa7 is set
   (`DrawWorld::Begin` sets it each frame, `Imagespace` clears it after effect 21).
2. **The screen triangle.** `ImageSpaceManager` holds a plain triangle (texture coordinates 0..2) and a dynamic one
   whose coordinates are `2 x ratio`, rewritten once a frame by `ImageSpaceManager::UpdateDynamicGeometry` 0x1427da9b0
   (called from `Render_PreUI`). An effect whose `bUseDynamicResolution` (+0xa8) is set gets the dynamic one while
   +0xfa7 is set (0x1427da240).
3. **Constants.** Each effect reads the two ratio floats when it draws (pixel-size, clamp and "last texel" constants:
   HDR, depth of field, blurs, LUT, temporal AA; some thirty places).

All three are read at the time of the draw. So the ratio can change inside a frame if the two floats, the flag and the
dynamic triangle change together, at a point where nothing is half drawn.

## 2. The frame with `F4RHI_DLSS_HDR=1`

| # | Step | Size |
| --- | --- | --- |
| 1 to 4 | as today | render |
| **A** | **stage 0** (end of `Render_PreUI`): motion fill (`F4RHI_MV` bit 8) and frame generation's copies of depth and motion; **DLSS evaluates RT 1's rectangle into the whole of RT 1** (HDR flag, auto-exposure for SR); depth (DS 1), motion (RT 32), the mask (RT 30) and the VATS target (RT 15) are stretched from the rectangle over their whole targets | render -> **output** |
| 5 | freeze-frame copies (they copy whole targets: now the output-size picture) | output |
| **B** | **stage 1** (start of `Imagespace`): ratios := 1, +0xfa7 := 0, jitter offsets := 0, dynamic triangle rewritten | |
| 6 | effects 0 to 13 on the upscaled linear colour: bloom, eye adaptation, tone map, depth of field, blurs | **output** |
| 7 | 3D interface before anti-aliasing, unjittered | **output** |
| 8 | effects 15 to 21: LUT, (FXAA,) the game's temporal pass draws and its output is replaced by a copy of its source (`F4RHI_DlssGame` passes through), bokeh | output |
| **C** | **stage 2** (after effect 21): ratios, flag and offsets put back, dynamic triangle rewritten | |
| 9, 10 | as today | output |

On a frame where stage 0 did not upscale (switch off, DLSS toggled off with numpad minus, evaluate failed, no world
drawn and no upscaled picture kept) stages 1 and 2 do nothing and the frame is today's, DLSS in the anti-aliasing
slot included.

Freeze-frame and pause frames have no stage 0; "RT 1 holds an output-size picture" is remembered from the last world
frame, so stages 1 and 2 keep working on them. The pause menu's blur gets its own stage 1 / stage 2 pair.

## 3. Each consumer after the upscale

| Consumer | Reads | Treatment | State |
| --- | --- | --- | --- |
| HDR effect (3 / 4) | colour; RT 30 mask only with `DAT_1438c9814` | Ratio 1. Its first step downsamples the colour to RT 70 (a quarter of the full size): at ratio 1 that is a true 4x reduction of anti-aliased colour instead of a 2.67x reduction of the aliased rectangle (quality mode). Bloom radius is in fractions of the picture, so its width on screen is unchanged; its brightness can change slightly (section 9) | (S), look (G) |
| Eye adaptation | the 1x1 luminance target (ids alternate, `DAT_1438c9848` pixel-shader path, `DAT_1438cb908` compute path); no CPU-side value exists | Unchanged: mean luminance of the same picture. The blood-splatter shader and one scene shader read the same target, before stage 0 | (S) |
| Sunbeams (2) | DS 1, copied to RT 19 | Stretched depth | (S), (G) |
| Depth of field (6, 7) | DS 1; RT 70 / 68 | Stretched depth, ratio 1: colour and depth share one coordinate again. The split-screen variant's `1 / ratio` constant becomes 1 | (S), (G) |
| Motion blur (10; `bMBEnable`) | RT 32 | Stretched motion (bilinear). Vectors are fractions of the picture, so they stay valid | (S), (G) |
| Refraction (5: heat above a fire, cloaked bodies) | RT 14, drawn at render size in `RenderNormals` 0x14282e820 | Stretched, on frames that drew some (the game's flag exe+0x6733409). Left out at first: the shimmer then lay to the upper left of its fire, at two thirds of its place in quality mode (seen by a player, 1 January 2027) | (S), (G) |
| Radial blur, full-screen blur, get-hit, full-screen colour, LUT | colour | Ratio 1 (get-hit and bokeh take no ratio at all today, so they are wrong at ratio < 1 and right at 1) | (S) |
| 3D interface before anti-aliasing | RT 1, DS 1 (cleared by default), own G-buffer | Whole viewport, no jitter. **Not anti-aliased any more**: it used to pass through the temporal slot (DLSS). Section 9, risk 1 | (S), (G) |
| Temporal AA slot (18) | RT 32, DS 1, RT 30, history | The game's pass still draws (its state changes are what the next passes expect; skipping it broke loading from the menu). `F4RHI_DlssGame` then writes the pass's **source** over its output: nothing of the game's temporal filter reaches the screen. Its history targets are written and never shown | built, (G) |
| Bokeh depth of field (20) | DS 1 | Stretched depth (or the interface's cleared depth, as today) | (S), (G) |
| 3D interface after anti-aliasing, menus | destination | After stage 2: exactly today's state | (S) |
| Stencil of DS 1 | | Not stretched (a pixel shader cannot write it). Outside the old rectangle it is stale. No reader was found after stage 0 except interface passes that clear it | (S), (G) |

The stretch: depth is read into a 32-bit float copy and written back through `SV_Depth` with the nearest sample
(depth test "always", stencil off); RT 32, RT 30 and RT 15 (the VATS target, section 9 risk 5) are copied and drawn
back bilinearly. Five small draws and three copies a frame (about 0.1 ms by the unit costs of `gpu_cost_4k.md`).
`F4RHI_DLSS_HDR_STRETCH=<mask>` (1 depth, 2 motion, 4 mask, 8 VATS target, 16 refraction; default 31) leaves some out for diagnosis.

## 4. DLSS inputs in the new position

| Input | Value |
| --- | --- |
| Colour | RT 1, R11G11B10 float, linear, the top-left rectangle. No conversion |
| Output | since 2026-12-28 a 16-bit float texture of the output size, written as it is (section 11). Before: a writable R11G11B10 texture, copied into RT 1 |
| Flags | `F4RHI_DLSS_HDR_FLAGS`, default 25: HDR (1) + auto-exposure (8) + motion vectors at render size (16). Not jittered vectors, depth not inverted |
| Exposure | The game's eye adaptation exists only as the 1x1 luminance target, written **after** this point each frame (it holds last frame's value at stage 0, which is what an exposure input wants). SR: auto-exposure (the guide's recommendation when no exposure value is at hand). A 1x1 pass turning that luminance into DLSS's exposure scale (`key / luminance`) and passing it as `pInExposureTexture` is the alternative if auto-exposure ghosts in dark interiors: not built, because the key value has to be matched to the game's tone map in the game. RR takes no exposure |
| Pre-exposure | 1 (the game does not pre-expose its scene colour) |
| Depth, motion, jitter, mip bias, jitter sequence | exactly as in `F4RHI_DlssGame` (same code path: `F4RHI_Dlss`); jitter from the same `BSGraphics::State` offsets, read before stage 1 zeroes them |
| Reset | not run for more than two presents (menu, loading screen); camera cut (moved more than 400 units or turned past 60 degrees); the feature made again (flags differ from the anti-aliasing slot's, so switching the order makes a new feature) |
| Reactive / transparency mask | Not supplied. The opportunity is real: blended surfaces (particles, glass, water spray) write no motion vectors, and the colour before them exists inside `Forward`: just before `BSShaderAccumulator::RenderAlphaGeometry` 0x14282f2e0 (frame row 22). One more game call there lets the DLL copy RT 1's rectangle (0.01 ms); at stage 0 a pass writes `saturate(k x |after - before| / (after + before))` into an R8 texture for `pInBiasCurrentColorMask` (0.01 ms). Water already leaves such a copy on frames with water (`Copy(1,13)`). Not built: it needs a call inside `Forward` and a threshold tuned on real smoke and glass |

Ray Reconstruction (branch `w3-rr`, not merged here): its evaluate stands in `DlssNative`, which stage 0 reaches through
`F4RHI_Dlss`, so it moves with SR. Two lines of its hunks follow: `RrCollect(rendererData, renderTargetManager)` in
`DlssHdrUpscale` before `F4RHI_Dlss` (and before the stretch, which rewrites RT 30), and `RrNative` sets
`Inputs::hdr = (flags & 1)`, `rrLinearize = !hdr`. The tone-map detour and its two textures (95 MB at quality) are then
unused, and the question whether targets 26 and 27 still hold the frame's G-buffer at the hook is settled: at stage 0
nothing has overwritten them.

## 5. Frame generation and the ray-traced passes

- **Frame generation** (`rhi\fg`): `FgTake` (depth and motion copies at render size, the camera) is called from stage 0
  instead of from the anti-aliasing slot, before the stretch, with the same offsets. The HUD-less capture
  (`F4RHI_FgHudless`) and Present are untouched. No file under `rhi\fg` changes. On frames with stage 0 the slot's own
  `FgTake` does not run (the pass-through returns before it).
- **Ray-traced passes**: every compose point (sun mask into RT 33 / 34, local lights, ambient occlusion, indirect
  light, the DLL's god rays) is before stage 0. Nothing moves. They keep reading `g_renderRatio`, which `F4RHI_Frame`
  takes from the manager at present: stage 2 has put the ratios back by then.
- **Motion debug views** (`F4RHI_MVDEBUG`): drawn over RT 1 at stage 0, so they pass through the tone map.
- **`dlssdump`**: saves the inputs of stage 0 (the colour picture shows linear values clipped at 1).

## 6. What is built

DLL (`rhi\dlss\dlss_hdr.inl`, included into `rhi\f4rhi.cpp`):

- `F4RHI_DlssHdr(stage, rendererData, renderTargetManager, offsets)`, exported.
- Two hunks in `rhi\f4rhi.cpp`, between `>>> F4RHI_DLSS_HDR hunk N of 2` and `<<< F4RHI_DLSS_HDR`:

| Hunk | Where | What |
| --- | --- | --- |
| 1 | above `F4RHI_DlssGame`, after the `mv` includes | `#include "dlss/dlss_hdr.inl"` |
| 2 | `F4RHI_DlssGame`, after the null checks and before `wantFg` | while between stages 1 and 2: `DlssHdrPassThrough` (source drawn into the destination through the game's own views) and return |

Game (pattern of `include\f4rhi_mv.h`: `GetModuleHandleA` + `GetProcAddress` once, nothing when the export is missing):

| File | Function | Change |
| --- | --- | --- |
| `include\f4rhi_dlss_hdr.h` | | `F4RHI_DlssHdrStage(stage)`: the call, and after a stage 1 or 2 that changed the ratios `ImageSpaceManager::UpdateDynamicGeometry` |
| `src\f4staging\f4blk_142850000_7_o2_mnipoint3.cpp` | `DrawWorld::Render_PreUI` 0x142857480 | stage 0 after the VATS callback |
| `src\f4staging\f4blk_142850000_7_f4.cpp` | `DrawWorld::Imagespace` 0x142857110 | stage 1 at the top; stage 2 after `RenderEffectRange(15,21)` and after `Gamma` in the pause branch |
| `src\f4staging\f4blk_140d30000_e_o2.cpp` | `Main::DrawGamePause` 0x140d3e270 | stage 1 / stage 2 around the first pass's blur (effect 9 on RT 1) |
| `build\units\007.json`, `016.json` | | the two import symbols for the two files that did not have them |

With the switch off the three functions make one call each that returns 0 (stage 0 clears one flag), and the DLL's
slot is unchanged.

## 7. In the game: the recipe at 3840x2160

Not run. Needs the executable built from this branch (`devtools\build_custom.ps1`) and its `f4rhi.dll`.

```
F4RHI_MODE=native
F4RHI_DLSS=quality          (2560x1440 -> 3840x2160)
F4RHI_DLSS_HDR=1
```

then the same with the ray-traced set (`F4RHI_SHADOWS=1 F4RHI_SOFTSHADOWS=1 F4RHI_GI=1 ...`), and after `w3-rr` is
merged with `F4RHI_DLSS_RR=1`. Baseline for every comparison: the same spot without `F4RHI_DLSS_HDR`. Numpad minus
switches DLSS off and on (off: the game's own anti-aliasing at render scale, as today).

Log lines: `DLSS (Direct3D 12): feature 2560x1440 -> 3840x2160 ... flags 0x...` with the HDR and auto-exposure bits and
`colour format 26, output format 26`; `DLSS before post-processing (F4RHI_DLSS_HDR): target 1 (format 26) 2560x1440 ->
3840x2160 in place ...`; every 600 frames its frame and pass counts.

Look at, in this order (each is a place where the blind parts can be wrong, and what wrong looks like):

1. **First frame in the world.** The picture fills the screen and is the right way up. Top-left corner zoomed over the
   whole screen, or the picture shrunk into the corner: the ratio switch missed a pass (which effect: turn effects off
   one at a time, or `F4RHI_GPUPROF=2` and read the viewport column: every `post` line should read `vp 3840x2160`).
2. **Brightness and colour against the baseline**, day and interior, and after 5 s (eye adaptation settled). Bloom
   around the sun, lamps and fire: same extent, brightness close.
3. **Edges and fine detail** (roof lines, wires, foliage) standing still and walking: this is what the change is for.
   Ghosting or dimming trails in dark interiors: try `F4RHI_DLSS_HDR_FLAGS=17` (no auto-exposure).
4. **Depth of field**: a conversation (dialogue camera), aiming down sights, and underwater. Focus plane in the wrong
   place or a doubled silhouette: the depth stretch (`F4RHI_DLSS_HDR_STRETCH=6` shows the picture without it).
5. **Pip-Boy, a scope, a workbench, inspecting an item**: geometry in place, edges (now without anti-aliasing), no
   shimmer (jitter is zeroed; `F4RHI_DLSS_HDR_KEEPJITTER=1` shows what it would be).
6. **Pause menu, a freeze-frame menu (container, barter), VATS, a loading screen and back**: the frozen background is
   the whole picture, not a corner; the first frame after returning is clean (history reset).
7. **Particles, glass, water, hair** in motion: the upscaler now sees them in linear light without the tone map's
   compression; smearing here is the case for the reactive mask of section 4.
8. With `F4RHI_FG=2`: generated frames as before (depth and motion come from stage 0).
9. Frame time against the baseline: the effects after the upscale now shade 2.25 times the pixels (quality).
   `gpu_cost_4k.md` prices a simple full-screen draw at 0.02 ms for 4K against 0.008, a 16-tap one at 0.08 against
   0.04; the whole chain should stay under half a millisecond.

Pass: 1, 2, 4, 5 and 6 show no fault; 3 is at least as good as the baseline in crops; then the switch can become the
default for `F4RHI_DLSS` upscaling modes.

## 8. The test

`rhi\dlss\test\build_hdr.ps1 -RrTree <checkout of w3-rr> -Run` builds and runs `rhi\out\dlss\hdr_test.exe`. It is
`rr_test.cpp`'s machinery (scene, one shadow and one indirect ray a pixel, the project's denoiser, `f4rr`, NGX on the
real card) with a stand-in for the game's HDR effect in the place of its display transform: a 9x9-tap bloom of what
exceeds 1, 35 % of it added, then the tone map. Rendered at 2560x1440, output 3840x2160. "Today's order": the post
effects run at render size on the jittered frame and the upscaler gets their 0..1 result in an R11G11B10 target (SR
with the project's denoiser; RR through `f4rr`'s tone-map detour, as the current hook). "HDR first": the upscaler gets
linear colour with the HDR flag and the post effects run at output size. The reference is converged in linear light at
3840x2160 and gets the same post effects at output size.

Reference: 128 frames of 64 + 64 rays a pixel; against one of half as many frames it differs by 0.58 grey levels, so
differences below about that mean nothing. Mean absolute error in display space, grey levels of 255 (99th percentile
in brackets). "Camera moving": last of 48 frames of a sideways move. "Where it moved": the pixels a moving bar changes,
last of 32 frames. Run of 2026-12-24, full (not `-Quick`), 0 checks failed; the card was shared with other work.

| Post effects | Pipeline | Still, frame 8 | Still, frame 64 | On edges | Flicker | Camera moving | Object moving | Where it moved |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| tone map only | SR, today's order | 2.09 | 1.71 (6.5) | 5.57 | 0.046 | 2.00 (7.7) | 2.01 | 3.48 |
| | **SR, HDR first** | **1.26** | **0.94** (5.9) | **4.75** | 0.032 | **1.25** (7.2) | **1.36** | **2.90** |
| | RR, today's order (detour) | 1.38 | 1.20 (3.8) | 4.78 | 0.037 | 1.24 (4.2) | 1.31 | 1.87 |
| | **RR, HDR first** | **0.72** | **0.68** (3.1) | **4.30** | 0.037 | **0.67** (3.4) | **0.77** | **1.15** |
| bloom + tone map | SR, today's order | 2.02 | 1.71 (6.4) | 5.08 | 0.046 | 2.02 (7.9) | 2.02 | 3.47 |
| | **SR, HDR first** | **1.29** | **0.95** (5.9) | **4.35** | 0.033 | **1.24** (7.1) | **1.37** | **2.87** |
| | RR, today's order (detour) | 1.34 | 1.17 (5.3) | 3.94 | 0.048 | 1.22 (5.4) | 1.24 | 2.04 |
| | **RR, HDR first** | **0.73** | **0.68** (3.0) | 3.92 | 0.037 | **0.68** (3.3) | **0.78** | **1.16** |

- **Super Resolution fed linear colour before the post effects is about 45 % nearer the reference standing still
  (0.94 against 1.71) and 38 % with the camera moving (1.25 against 2.00)**, and flickers less (0.032 against 0.046).
- **Ray Reconstruction: 0.68 against 1.20 still, 0.67 against 1.24 moving**: the figures `dlss_rr.md` measured for
  true linear input against its tone-map detour (0.62 against 1.16 with a longer reference), reproduced here with post
  effects in the loop. In the new order RR is at the reference's own noise floor.
- **The gain is the colour space, not the bloom**: with the bloom stand-in in front of the tone map the rows barely
  move (1.71 and 1.71; 0.94 and 0.95). The stand-in adds 1.0 grey level to the reference on average (5.5 at the 99th
  percentile), and at render size on unresolved colour it comes out the same to within the noise, except in RR's
  tail: the 99th percentile of "RR, today's order" rises from 3.8 to 5.3 with bloom while "HDR first" stays at 3.0.
  So on this scene, post-processing at render size costs little by itself; handing the upscaler tone-mapped colour
  costs the most. The game's bloom is wider and its scene has small bright sources this one lacks. (G)
- Upscaler GPU time is the same in both orders (SR 0.75 to 0.95 ms, RR 3.2 to 3.7 ms on the least-disturbed frame);
  the detour's two passes are inside RR's "today" figure.

What the test is not: the scene has no textures worth the name, no specular light, no particles; the bloom is a
stand-in, not the game's chain; SR ran without auto-exposure (the test's colour is well exposed as it is) on 16-bit
float colour, where the game hands over R11G11B10. It shows that the order matters for both upscalers and by how much
on this scene; how the game's picture looks is (G).

## 9. Risks to the picture

1. **The 3D interface that used to be anti-aliased is not any more** (Pip-Boy, scope, workbench and inspect models).
   It is drawn at the full 3840x2160 instead of 2560x1440, unjittered, with hard edges. If that shows: the game's FXAA
   (effect 17) could be run on those frames, or those renderers moved to the after-anti-aliasing list. (G)
2. **Bloom and eye adaptation see anti-aliased output-size colour.** The bloom chain's first target is a quarter of
   the full size in both orders, but today it is filled from 44 % of the pixels. Small bright things (a distant lamp of
   a few pixels) keep more of their peak after the upscaler than in an aliased render-size frame, so their bloom can be
   a little stronger and steadier; the mean luminance, and with it exposure, should not move. (T) for the direction on
   the stand-in, (G) for the game.
3. **Film grain / noise**: the game has no film-grain effect in this chain (effect 62 "Noise" is a scrolling normal
   map for water). Pip-Boy scanlines (effect 66) are drawn into the Pip-Boy's own targets; their frequency is a
   setting, their pixel size follows the destination: unchanged in kind, finer on screen at ratio 1. (S)
4. **Pause menu, freeze-frame menus**: handled by stages 1 and 2 (section 2), blind. A fault shows as a zoomed corner
   behind the menu. (G)
5. **VATS**: its queries and mask are drawn before stage 0 at render size into RT 15 / DS 4; effect 12 (called from
   the 3D interface) reads RT 15 with the ratio constants, which are 1 by then. RT 15 is therefore stretched like
   RT 32 (bit 8 of `F4RHI_DLSS_HDR_STRETCH`), every frame, whether VATS is up or not. Whether the highlight then lines
   up is (G): a highlight sitting in the top-left two thirds, or doubled, is this. Freeze-frame menus use RT 15 as
   their save target after stage 0, as today. (S), (G)
6. **Scope overlays, power-armour HUD**: drawn after stage 2: as today.
7. **Loading screens**: no stage of `F4RHI_DlssHdr` runs. As it was, that left them wrong under any render scale: no
   world frame runs on the loading-screen thread, so "use the dynamic viewport" (+0xfa7) keeps the 1 that `F4RHI_Frame`
   writes at each present (`rhi\f4rhi.cpp`, "render scale: before this frame's write"; a world frame sets it in
   `DrawWorld::Begin` and clears it in `Imagespace` before the interface), the ratios stay under 1 and the screen
   triangle keeps their texture coordinates: `LoadingMenu::Render` 0x141297be0 draws the model, effects 15 and 18 and
   the menu into the top-left ratio x ratio of the back buffer and nothing scales it up. `F4RHI_LOADSCALE=1` (default off until seen in the game,
   `rhi\dlss\load_scale.inl`, export `F4RHI_LoadScale(stage, renderTargetManager)`):
   `DisplayLoadingScreen` 0x140cbfe30 (`src\f4global\f4g_140cbfe30.cpp`) calls stage 1 before `LoadingMenu::Render`
   (ratios 1, flag 0, triangle rewritten) and stage 2 after it, before the present (all put back, triangle rewritten).
   The loading screen is the game's own picture at output size, with no upscaler; at every present and for the first
   world frame the state is what it was, so the traced passes, the denoiser and DLSS see no change of render size
   (DLSS drops its history by the rule "not run for more than two presents", as before). A loading screen that draws
   the world (`DAT_145adbe0f`, `Main::DrawWorld_And_UI`) is left at the render scale. Not run in the game. (G)
   **Pip-Boy and the effects after DLSS** (`rhi\dlss\menu_scale.inl`, branch `w3-menuscale`; both default off, neither
   run in the game). (G)
   - `F4RHI_PIPBOYSCALE=1`. `PipboyManager::InitPipboy` 0x140c20b00 adds one to a count at `RenderTargetManager`
     +0xfb4 (the close, 0x140c1fb30, takes it off; no other caller) and `FUN_141d31b90` writes the current ratios to 1.0
     while it is not zero: world and traced passes at the output size, Ray Reconstruction's feature made again on the
     way in and out. The game does it because the Pip-Boy's screen has targets of its own (60 / 61,
     `Interface3D::Renderer` with `omsize` 0, `RenderPrepassesAndMenus` 0x140ae8110, run inside the world frame while
     +0xfa7 is set): `SetCurrentViewportDefault` 0x141d31ac0 -> `UpdateViewPort` 0x141d0b020 multiplies the size of
     whatever target is current by the ratios, so under a ratio the menu, the offscreen model and the scanline effect
     would land in the top-left part of target 60, of which the arm's screen mesh samples the whole. With the switch
     `FUN_141d31b90` asks `F4RHI_PipboyScale(0)` and leaves the held ratio; `RenderPrepassesAndMenus` of an `omsize` 0
     renderer is bracketed by stages 1 and 2 (ratios 1, flag 0, triangle rewritten; put back), only while the count is
     not zero (`=2`: any `omsize` 0 screen). Needs the executable rebuilt (`f4blk_141d30000_1_f2.cpp`,
     `f4blk_140ae0000_8_f4.cpp`, `include\f4rhi_menu_scale.h`, two entries of `build\units`).
   - `F4RHI_POSTSCALE=1`. When an effect after temporal anti-aliasing is active in `RenderEffectRange(15,21,1,dest)`
     (bokeh depth of field, 20), effect 18 and so DLSS write target 2 or 1 instead of the destination; the later effect
     draws with the default viewport (size x ratio, `BSImagespaceShader::Render` 0x1428c8b30) from an output-size
     source: the whole picture in the top-left ratio x ratio of the back buffer. With the switch, after such an
     evaluate (destination not 0 and the range's last active index `DAT_1438c5204` above 18) `F4RHI_DlssGame`
     stretches depth target 1 over its whole target and makes the ratios 1 and the flag 0 (the plain triangle is then
     chosen, 0x1427da240); `F4RHI_DlssHdr` stage 2, which `Imagespace` already calls after the range, puts them back.
     No executable change. `F4RHI_DLSS_HDR=1` covers the same effects but is not the same thing: it also moves DLSS in
     front of effects 0 to 13 (linear HDR input, other create flags, bloom and depth of field at the output size),
     takes the pre-anti-aliasing 3D interface (Pip-Boy, scopes) out of DLSS and stretches motion, mask and the VATS
     target every frame. Shared with it: the stage 2 call and the depth stretch pass.
   - `F4RHI_MENUSCALE=1` (branch `w3-pausescale`, default off, not run in the game). The pause menu: `Main::DrawGamePause`
     0x140d3e270 (`f4blk_140d30000_e_o2.cpp:117`, called twice a frame from `DrawWorld_And_UI`, `f4blk_140d30000_c_f4.cpp:253,309`)
     calls `DrawWorld::Begin` (flag +0xfa7 set) and `Imagespace` with `DAT_1438c5200` false: `f4blk_142850000_7_f4.cpp:133-137`,
     the 3D interface and `Gamma(1, dest, false)` only, with no `SetUseDynamicResolutionViewportAsDefaultViewport(false)` (the
     world branch has it at line 131) and no upscaler. Target 1 holds the blurred render-size rectangle, Gamma draws it with
     the viewport size x ratio, and `UI::ScreenSpace_RenderMenus` (`f4blk_140d30000_c_f4.cpp:316`) then draws the menu with
     the flag still set. With the switch, `F4RHI_DlssHdr` stage 1 of a pause frame (`DAT_145aa467d` set, `DAT_1438c5200`
     clear) stretches the rectangle of target 1 over the whole target (bilinear; the rectangle is kept in a copy), ratios 1,
     flag 0; stage 2 copies the rectangle back (the opening's first pass blurs it and saves it to target 54 afterwards),
     puts the ratios back and leaves the flag 0 (on the first pass, UI +0x24a clear, the flag is put back for the blur; the
     second `DrawGamePause` of the frame clears it). The same rule as `F4RHI_POSTSCALE` would not reach it: DLSS does not
     run in a pause frame. Depth target 1 is not stretched (a 3D interface model drawn in the pause menu would test against
     the rectangle's depth). Test without the keyboard: `F4RHI_TESTMENU=PauseMenu` or the console-list entry `pausemenu`.
   - **Correction, 2026-12-25 15:00 (seen in the game): the pause menu does not take `Main::DrawGamePause`'s path.** With
     the menu up every `F4RHI_DlssHdr` stage 1 call had the effects byte (exe+0x38c5200) 1 and `DAT_145aa467d` 0, so the
     part above never engaged; the picture showed the menu and HUD over the whole output and only the blurred background
     in the top-left 58 %. The frame is a held ("freeze") frame of `Main::DrawWorld_And_UI`
     (`f4blk_140d30000_c_f4.cpp:257-289`): the world is drawn once, kept in target 15 and copied back each frame, the
     anti-aliasing state is 0 (line 273), effect 18 is inactive, `F4RHI_DlssGame` is not called, and effects 15 to 21
     write the render-size picture into the destination's top-left rectangle with the scaled viewport. `F4RHI_MENUSCALE=1`
     now also has part D2 (`menu_scale.inl`): stage 1 of a world-branch frame opens a range; when at stage 2 no evaluate
     has written this frame and the ratios are below 1, the destination's rectangle is stretched over the whole
     destination (one copy, one bilinear draw; ratios, flag, target 1 and depth untouched). It rests on what the DLL sees
     (no upscale happened), not on a game byte, and so also covers a failed evaluate and DLSS switched off by key. The
     held picture is not anti-aliased, as in the game without a render scale. Log, once per run of such frames:
     `menu scale: held frame, run N: no upscaler wrote this frame ...`. DLL only. Not run in the game.
8. **Lens flare**: its visibility pass forces the full viewport and tests depth before stage 0: as today (a fault under
   any render scale, `gpu_cost_4k.md` row 23). Seen in the game: the sun's flare through a building once the sun's
   screen position passes the ratio. The pass (`BSImagespaceShaderLensFlareVisibility::Render` 0x14281a180) uploads
   screen positions (x, 1 - y in 0..1, `SetupVisLightData` 0x142818b80; no other reader) and its pixel shader
   (LensFlareVisibility ps 0, disassembled) uses them as texture coordinates of depth target 1 plus sixteen literal
   offsets of up to 0.02, with no ratio. `F4RHI_FLARESCALE=1` (default off, `rhi\dlss\menu_scale.inl`, export
   `F4RHI_FlareScale`, `include\f4rhi_flare_scale.h`): the positions are multiplied by the current ratios at the
   upload. The tap offsets stay fractions of the whole target (a disc 1 / ratio times wider on the picture; exact taps
   need the shader replaced). Needs the executable rebuilt. Not run in the game. (G)
9. **The dynamic triangle is rewritten two more times a frame** (`UpdateDynamicGeometry`, the same call the game makes
   once). If the layer or the game's buffer does not take a second write in one frame, effects that use the triangle
   show stretched or shrunk pictures. (G)
10. **The stretch draws go through the layer** with a pixel shader that writes depth and no colour target. The layer's
    suite has no such draw. A failure shows in depth of field and sunbeams only, and `F4RHI_DLSS_HDR_STRETCH` isolates
    it. (G)
11. **A frame where the evaluate fails** keeps today's order, and the feature is made again for the other flags: one
    hitch, a log line. After a device loss DLSS is off as before.
12. **Screenshots and `F4RHI_FRAMESHOTS`** read the back buffer: unchanged.

## 10. What must be tried in the game before this is the default

Everything in section 7. The parts done blind, in the order of how likely they are to need a second pass: the VATS
target read at ratio 1 (risk 5), the 3D interface without anti-aliasing (risk 1), auto-exposure in dark scenes (section 4), the second
write of the dynamic triangle (risk 9), the depth-writing stretch through the layer (risk 10).

## 11. 28 December 2026: 16-bit behind the upscaler, switched live

Branch `hdr-first`; default off. Options window: "Upscale before
effects", page Upscaling, no restart (the switch is read every 15 presents, and changes only between two frames).

**Why more than the switch was needed.** Today DLSS is the last thing that averages: whatever rounding the game's
targets do before it is smoothed away. In the new order nothing averages after it, so three things would have shown:

| What | Why | Answer |
| --- | --- | --- |
| Contour lines in smooth areas (sky, walls in shade) | R11G11B10 has 6 bits (5 in blue) between two powers of two; tone map and colour tables then stretch those steps | From stage 0 to stage 2 two R16G16B16A16 float textures stand in for the game's targets 1 and 2 (`N11_StandIns`, `rhi/native/n11_context.h`: every view of the one is exchanged for the same view of the other while a pass is set up). The upscaler writes straight into the first; the second is the scratch for the stretches. After stage 2 the finished picture is drawn into target 1, for whoever reads it later |
| Dark pixels below zero | The game's tone map has a contrast step that goes below 0 in the dark (in one graded setting 48 % of all values, to -0.12). R11G11B10 cuts that to 0, 16-bit keeps it, and a blur would spread it | The three replaced shaders of `rhi/hdr` end in `max(0, x)` (`HDR_POSITIVE`). Without HDR output the game's own arithmetic plus that one step is used in their place (`HdrOutPlain`), only when the switch was on at the start |
| Steps in the 8-bit back buffer | no averaging after the last rounding | The pass-through in the anti-aliasing slot adds noise of one step when the back buffer has 8 bits (`F4RHI_DITHER=0`: off). HDR output has a 16-bit buffer and needs none |

Also changed: stage 1 goes by "target 1 holds a full-size picture" alone, so held frames (menus) are right in either
direction of a switch; `DlssHdrPresent` closes anything a skipped stage left open; the depth scratch has the render
size (15 MB, was 33). Ray Reconstruction gets linear colour with its HDR flag, so its tone-map detour, and with it
`F4RHI_DLSS_RR_HUE`, `_HEADROOM` and `_KNEE`, do nothing in this order: colours can differ a little from today's.
Freeze-frame copies (targets 15 and 54) stay 8-bit, as in the game.

**Tests** (RTX 5090, 3840x2160 output, quality):

- `rhi/dlss/test/build_stage.ps1 -Run` (new; `-Time` for the times): a small stand-in for the game drives the exported
  stages with four effects between them. 15 of 15 with Super Resolution and with Ray Reconstruction: switching on and
  off while running, ratios and jitter put back, a held picture, the switch turned off while one is held, a stage left
  out. Error in a smooth area of the finished 8-bit picture, in steps of 1/255: Ray Reconstruction 0.35 (worst 1.37),
  was 1.01 (4.31) without the 16-bit textures and the noise; Super Resolution 0.34 (1.42), was 0.80 (4.79).
- `rhi/hdr/test`: 125 of 125, with the game's own shader code, with values below zero.
- `rhi/test_native.ps1`: 114 of 114 with and without two workers; new: `S22k_ViewsStoodIn`.
- Section 8's test again: Ray Reconstruction 1.20 -> **0.68** still, 1.24 -> **0.67** moving; Super Resolution 1.71 ->
  0.94 and 2.02 -> 1.27.
- **Dark rooms** (`-light <factor>`, the scene's light times that): with 1/64 Ray Reconstruction is at 0.68 / 0.67, with
  1/512 at 0.92 / 0.84, still under today's 1.20 / 1.24. Super Resolution at 1/512 is worse than today where something
  moves (5.03 against 3.52).
- **Speckles** (`rr_test -specks -today`): raw highlights now reach the model without the tone map's compression.
  Reflections with one ray per pixel: error 0.335 against 0.446, change from picture to picture 0.054 against 0.040
  grey levels. One ray for 4x4 pixels is about equally bad in both. Dark room with indirect light at full resolution
  (the default): no specks in either order, error 2.08 against 3.34. Indirect light at half resolution (not the default):
  **more** specks, 4491 against 3382.

**Cost.** In that small chain the whole frame takes 0.13 to 0.17 ms more with Ray Reconstruction and 0.31 ms more with
Super Resolution; the game's own figures are in section 12. Video memory:
+132 MB for the two textures, less 66 MB (no writable copy) and about 95 MB (no detour textures) when the game starts in
this order; switched on later, those two stay allocated.

**Look for in the game**, besides section 7: edges of the Pip-Boy, scopes and workbench models (risk 1), bloom around small
lamps, colours in shade, reflections on metal while walking, a hitch at the first switch (shaders and the feature are
made then).

## 12. In the game, 28 December 2026

RTX 5090, 3840x2160 at quality (2561x1440 rendered), HDR output, Ray Reconstruction and all ray-traced features on, the switch
turned over while the game ran, six short launches. No fault, no device error, no stall beyond the first switch.

| Place | Frame time today | New order | Difference (two passes) |
| --- | --- | --- | --- |
| Mass Fusion, lobby | 11.06 / 11.12 ms | 11.44 / 11.48 ms | +0.38 / +0.36 |
| Concord, street, 11:00 | 8.12 / 8.28 ms | 8.37 / 8.41 ms | +0.25 / +0.13 |
| Diamond City, entrance, 21:00 | 9.49 / 9.58 ms | 9.83 / 9.86 ms | +0.34 / +0.28 |

Video memory: at most 13.9 GB on the card in that run (everything on it counted).

**Steadier.** View standing still, 16 frames in a row; share of pixels that change by more than 4 levels of 255 from one frame to
the next, in the dark parts of the picture: Mass Fusion 0.116 % -> 0.001 %, Diamond City 0.127 % -> 0.039 %, Concord 0.006 % ->
0.019 % (branches moving in the wind, drawn finer). In middle tones 0.045 -> 0.007, 0.037 -> 0.000, 0.084 -> 0.151 %.

**Dark rooms are darker, and that is right.** At Mass Fusion the floor and the walls in shade lose 3 to 10 levels. The model's
input and output of one frame (`F4RHI_DLSS_RR_DUMP=1`) show why. The light itself goes through unchanged (floor 0.118 / 0.151 /
0.158 thousandths in, 0.111 / 0.146 / 0.155 out). Today's order lifts the black: the game's own tone-mapped picture has 0.3 / 0.5
/ 0.8 on the wall to the right, Ray Reconstruction makes 3.7 / 4.1 / 4.3 of it, the new order shows 0.0 / 1.0 / 2.2. The cause is
the averaging after the tone map: its contrast step has cut the dark samples to 0 and left the bright ones. The grey in
shade was also less colourful (the sign's red leaned to orange). At night and in daylight outdoors the means agree within 1 to
4 levels.

**Skies.** Blue of the day sky at Concord: two values, 199 and 203, hold two thirds of the patch today (contour lines); in the
new order the values run evenly from 201 to 210.

**Menus.** The pause menu with its blurred picture is right in both orders.

**The normal picture (SDR) and the defaults of a release.** One launch without any setting of our own but this switch, on from the
start and turned over while the game ran: no fault. Red Rocket at noon 7.94 -> 8.30 ms. The Pip-Boy with its glass, indoors and
outdoors, is the same in both orders, its edge line a little finer in the new one.

**FSR and XeSS.** One launch each (FSR 3.1.6, XeSS 2.0.2, both at quality, SDR), Red Rocket at noon, old and new order: no fault, no
frame failed, the same picture with slightly finer twigs. FSR takes 0.52 ms on the card before and 0.53 ms after, XeSS 1.29 and
1.29. The frame times (6.37 and 6.36 ms, 6.36 and 6.59 ms) stand at the display's own limit and say little. Not tried with HDR output.

**Not seen in the new order:** VATS, scopes, workbenches, depth of field in talks, Super Resolution without Ray Reconstruction.
